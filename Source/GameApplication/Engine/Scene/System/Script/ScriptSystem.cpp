// =======================================================================
//
// ScriptSystem.cpp
//
// =======================================================================
#include "ScriptSystem.h"
#include "Scene/Component/scriptComponent.h"
#include "Component/componentList.h"
#include "Scene/Reference/EntityRef.h"
#include "Build/ScriptLocation.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {
	struct ScriptReloadRecord {
		SceneContext* context = nullptr;
		Entity entity{};
		std::string serializedState;
	};

	void LogScriptSystemError(const std::string& message){
		OutputDebugStringA(("ScriptSystem: " + message + "\n").c_str());
	}
// Script.dll は Engine と CRT / STL の型を共有する。Debug と Release が混ざると、読み込めても使った途端に落ちる。
bool UsesDebugRuntime(HMODULE module){
	const auto* base = reinterpret_cast<const unsigned char*>(module);
	const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
	const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
	const IMAGE_DATA_DIRECTORY& imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if(imports.VirtualAddress == 0) return false;
	for(auto* entry = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + imports.VirtualAddress); entry->Name != 0; ++entry){
		const char* name = reinterpret_cast<const char*>(base + entry->Name);
		if(_stricmp(name, "ucrtbased.dll") == 0 || _stricmp(name, "vcruntime140d.dll") == 0 || _stricmp(name, "msvcp140d.dll") == 0) return true;
	}
	return false;
}
#ifdef _DEBUG
constexpr bool kDebugEngine = true;
#else
constexpr bool kDebugEngine = false;
#endif

}

void ScriptSystem::RegisterTasks(SystemScheduleBuilder& builder){
	m_commandCommitSystem.RegisterTasks(builder);

	builder.AddTask(
		"ScriptSystem.Fixed.Dispatch",
		SystemTaskDomain::Fixed,
		SystemPhase::Default,
		0,
		SystemAccess::LegacyExclusive(),
		ThreadAffinity::MainThread,
		[this](const SystemTaskContext& context){
			FixedUpdate(context.deltaTime);
		}
	);

	builder.AddTask(
		"ScriptSystem.Frame.Dispatch",
		SystemTaskDomain::Frame,
		SystemPhase::Default,
		0,
		SystemAccess::LegacyExclusive(),
		ThreadAffinity::MainThread,
		[this](const SystemTaskContext& context){
			Update(context.deltaTime);
		}
	);

	builder.AddTask(
		"ScriptSystem.Editor.Dispatch",
		SystemTaskDomain::Editor,
		SystemPhase::Default,
		0,
		SystemAccess::LegacyExclusive(),
		ThreadAffinity::MainThread,
		[this](const SystemTaskContext& context){
			EditorUpdate(context.deltaTime);
		}
	);

	builder.AddTask(
		"ScriptSystem.Render.Dispatch",
		SystemTaskDomain::Render,
		SystemPhase::Default,
		0,
		SystemAccess::LegacyExclusive(),
		ThreadAffinity::MainThread,
		[this](const SystemTaskContext&){
			Draw();
		}
	);
}

void ScriptSystem::Start(){
	m_commandCommitSystem.PrepareBuffers();

	ForEachScript(SystemTaskDomain::Frame, [](IScriptComponent* script){
		script->Start();
	});

	m_commandCommitSystem.CommitNow();
}

void ScriptSystem::Stop(){
	ForEachScript(SystemTaskDomain::Frame, [](IScriptComponent* script){
		script->Stop();
	});

	m_commandCommitSystem.CommitNow();
}

void ScriptSystem::Update(float deltaTime){
	ForEachScript(SystemTaskDomain::Frame, [this, deltaTime](IScriptComponent* script){
		script->Start();        // プレイ中に出てきた物 (Prefab など)。もう始まっている Script では何もしない
		if(m_moduleAPI.dispatchUIEvents) m_moduleAPI.dispatchUIEvents(script);
		script->Update(deltaTime);
	});
}

void ScriptSystem::FixedUpdate(float fixedDeltaTime){
	ForEachScript(SystemTaskDomain::Fixed, [fixedDeltaTime](IScriptComponent* script){
		script->FixedUpdate(fixedDeltaTime);
	});
}

void ScriptSystem::EditorUpdate(float deltaTime){
	ForEachScript(SystemTaskDomain::Editor, [deltaTime](IScriptComponent* script){
		script->EditorUpdate(deltaTime);
	});
}

void ScriptSystem::Draw(){
	if(m_setImGuiContextFunc){
		m_setImGuiContextFunc(static_cast<void*>(ImGui::GetCurrentContext()));
	}

	ForEachScript(SystemTaskDomain::Render, [](IScriptComponent* script){
		script->Draw();
	});
}

bool ScriptSystem::ReloadScriptDLL(const char* originalPath){
	const auto fail = [this](const std::string& message){
		LogScriptSystemError(message);
		if(m_context && m_context->debug) m_context->debug->LOG_ERROR("ScriptSystem: " + message);
	};
	if(!originalPath || originalPath[0] == '\0'){
		fail("DLL path is empty.");
		return false;
	}

	std::error_code error;
	const std::filesystem::path sourcePath =
		std::filesystem::absolute(project::PathFromEngineString(originalPath), error);
	if(error || !std::filesystem::exists(sourcePath)){
		fail("Script DLL does not exist: " + std::string(originalPath));
		return false;
	}
	if(!scriptbuild::BuiltForEngine(sourcePath)){
		fail("Script.dll was built for another build of the engine: " + std::string(originalPath) +
			". Scripts do not run until it is built again (Scripts menu, script.build, or Tools/Build-ProjectScripts.ps1).");
		return false;
	}

	// 元DLLを直接ロードするとビルド時に上書きできないため、一意な一時名へコピーする。
	const std::filesystem::path reloadDirectory =
		sourcePath.parent_path() / ".hotreload";
	std::filesystem::create_directories(reloadDirectory, error);

	const std::wstring copiedFileName =
		sourcePath.stem().wstring() +
		L"_" + std::to_wstring(GetCurrentProcessId()) +
		L"_" + std::to_wstring(++m_reloadGeneration) +
		sourcePath.extension().wstring();
	std::filesystem::path copiedPath = reloadDirectory / copiedFileName;

	std::filesystem::copy_file(
		sourcePath,
		copiedPath,
		std::filesystem::copy_options::overwrite_existing,
		error
	);
	// 書き込めない場所 (Program Files などに入れたゲーム) では、元の DLL をそのまま読む。
	const bool copied = !error;
	if(!copied && !project::LaunchOptions().gameMode){
		fail("Failed to copy Script DLL for hot reload: " + error.message());
		return false;
	}
	if(!copied) copiedPath = sourcePath;
	const auto discard = [&]{ if(copied) std::filesystem::remove(copiedPath, error); };

	HMODULE newModule = LoadLibraryW(copiedPath.c_str());
	if(!newModule){
		discard();
		fail("LoadLibrary failed for copied Script DLL.");
		return false;
	}
	if(UsesDebugRuntime(newModule) != kDebugEngine){
		FreeLibrary(newModule);
		discard();
		const std::string message = std::string("Script.dll was built for ") + (kDebugEngine ? "Release" : "Debug") + ", but this engine is " +
			(kDebugEngine ? "Debug" : "Release") + ". Scripts do not run until Script.vcxproj is built for " + (kDebugEngine ? "Debug." : "Release.");
		fail(message);
		return false;
	}

	CreateScriptFunc newCreateFunction = reinterpret_cast<CreateScriptFunc>(
		GetProcAddress(newModule, "CreateScript")
	);

	ScriptModuleAPI newModuleAPI;
	newModuleAPI.destroy = reinterpret_cast<ScriptDestroyFunction>(
		GetProcAddress(newModule, "DestroyScript")
	);
	newModuleAPI.serialize = reinterpret_cast<ScriptSerializeFunction>(
		GetProcAddress(newModule, "SerializeScriptState")
	);
	newModuleAPI.freeBuffer = reinterpret_cast<ScriptFreeBufferFunction>(
		GetProcAddress(newModule, "FreeScriptStateBuffer")
	);
	newModuleAPI.deserialize = reinterpret_cast<ScriptDeserializeFunction>(
		GetProcAddress(newModule, "DeserializeScriptState")
	);
	newModuleAPI.getParameterCount = reinterpret_cast<ScriptGetParameterCountFunction>(
		GetProcAddress(newModule, "GetScriptParameterCount")
	);
	newModuleAPI.getParameter = reinterpret_cast<ScriptGetParameterFunction>(
		GetProcAddress(newModule, "GetScriptParameter")
	);
	newModuleAPI.setIntegerParameter = reinterpret_cast<ScriptSetIntegerParameterFunction>(
		GetProcAddress(newModule, "SetScriptIntegerParameter")
	);
	newModuleAPI.setFloatParameter = reinterpret_cast<ScriptSetFloatParameterFunction>(
		GetProcAddress(newModule, "SetScriptFloatParameter")
	);
	newModuleAPI.setBooleanParameter = reinterpret_cast<ScriptSetBooleanParameterFunction>(
		GetProcAddress(newModule, "SetScriptBooleanParameter")
	);
	newModuleAPI.setStringParameter = reinterpret_cast<ScriptSetStringParameterFunction>(
		GetProcAddress(newModule, "SetScriptStringParameter")
	);
	// ISSUE-069: 任意の export (旧 Script.dll には無いので nullptr のまま動く)。
	newModuleAPI.getParameterEx = reinterpret_cast<ScriptGetParameterExFunction>(
		GetProcAddress(newModule, "GetScriptParameterEx")
	);
	newModuleAPI.getArrayElement = reinterpret_cast<ScriptGetArrayElementFunction>(
		GetProcAddress(newModule, "GetScriptArrayElement")
	);
	newModuleAPI.setParameterValue = reinterpret_cast<ScriptSetParameterValueFunction>(
		GetProcAddress(newModule, "SetScriptParameterValue")
	);
	newModuleAPI.resizeArrayParameter = reinterpret_cast<ScriptResizeArrayParameterFunction>(
		GetProcAddress(newModule, "ResizeScriptArrayParameter")
	);
	newModuleAPI.drawInspector = reinterpret_cast<ScriptDrawInspectorFunction>(
		GetProcAddress(newModule, "DrawScriptInspector")
	);
	newModuleAPI.editorItemCount = reinterpret_cast<ScriptEditorItemCountFunction>(
		GetProcAddress(newModule, "GetScriptEditorItemCount")
	);
	newModuleAPI.getEditorItem = reinterpret_cast<ScriptGetEditorItemFunction>(
		GetProcAddress(newModule, "GetScriptEditorItem")
	);
	newModuleAPI.dispatchUIEvents = reinterpret_cast<ScriptDispatchUIEventsFunction>(
		GetProcAddress(newModule, "DispatchScriptUIEvents")
	);
	newModuleAPI.invokeEditorItem = reinterpret_cast<ScriptInvokeEditorItemFunction>(
		GetProcAddress(newModule, "InvokeScriptEditorItem")
	);

	auto newImGuiContextFunction = reinterpret_cast<SetImGuiContextFunc>(
		GetProcAddress(newModule, "SetImGuiContext")
	);

	// 新DLLを完全に検証するまで旧DLLと旧Scriptには触れない。
	if(!newCreateFunction || !newModuleAPI.IsValid()){
		FreeLibrary(newModule);
		discard();
		fail("Required Script DLL exports are missing.");
		return false;
	}

	std::vector<ScriptReloadRecord> records;
	if(m_scriptModule && m_context && m_context->sceneManager){
		for(auto& [sceneName, scene] : m_context->sceneManager->GetActiveScenes()){
			if(!scene) continue;

			SceneContext* context = scene->GetSceneContext();
			if(!context || !context->component || !context->entity) continue;

			const auto entities =
				context->component->FindEntitiesWithComponent<ScriptComponent>();
			for(Entity entity : entities){
				if(!context->entity->IsAlive(entity)) continue;

				ScriptComponent* component =
					context->component->GetComponent<ScriptComponent>(entity);
				if(!component) continue;

				component->SetModuleAPI(m_moduleAPI);

				YAML::Emitter emitter;
				emitter << component->encode();
				if(!emitter.good()){
					fail("Failed to serialize ScriptComponent before reload.");
					continue;
				}

				records.push_back({context, entity, emitter.c_str()});
			}
		}
	}

	m_commandCommitSystem.PrepareBuffers();

	// 状態退避後、旧DLLが有効な間に旧Scriptを破棄する。
	DestroyAllScriptInstances();

	HMODULE oldModule = m_scriptModule;
	const std::wstring oldModulePath = m_loadedModulePath;

	m_scriptModule = newModule;
	m_createScriptFunc = newCreateFunction;
	m_moduleAPI = newModuleAPI;
	m_loadedModulePath = copied ? copiedPath.wstring() : std::wstring{};   // 片付ける複製。元の DLL は消さない

	if(newImGuiContextFunction){
		m_setImGuiContextFunc = [newImGuiContextFunction](void* context){
			newImGuiContextFunction(context);
		};
	} else {
		m_setImGuiContextFunc = nullptr;
	}

	if(oldModule){
		FreeLibrary(oldModule);
	}
	if(!oldModulePath.empty()){
		std::filesystem::remove(oldModulePath, error);
	}

	const bool shouldStartScripts =
		m_context && m_context->sceneManager &&
		m_context->sceneManager->State != SceneManagerState::Stopped;

	for(const ScriptReloadRecord& record : records){
		if(!record.context || !record.context->component ||
			!record.context->entity ||
			!record.context->entity->IsAlive(record.entity)){
			continue;
		}

		ScriptComponent* component =
			record.context->component->GetComponent<ScriptComponent>(record.entity);
		if(!component) continue;

		component->SetModuleAPI(m_moduleAPI);

		try {
			const YAML::Node state = record.serializedState.empty()
				? YAML::Node{}
				: YAML::Load(record.serializedState);
			if(!component->decode(record.context, state)){
				fail("Failed to restore ScriptComponent after reload.");
				continue;
			}
		} catch(const std::exception& exception){
			fail(
				"Failed to parse ScriptComponent state after reload: " +
				std::string(exception.what())
			);
			continue;
		}

		if(shouldStartScripts){
			for(auto& [scriptName, script] : component->scripts){
				if(!script) continue;
				script->ref = EntityRef(record.entity, record.context);
				script->Start();
			}
		}
	}

	m_commandCommitSystem.CommitNow();
	return true;
}

void ScriptSystem::Initialize(){
#define REGISTER(T, STORAGE) \
    RegisterEngineComponent<T>(#T);
	COMPONENT_LIST(REGISTER)
#undef REGISTER

	ReloadScriptDLL(DefaultScriptDllPath().c_str());
}


// 置き場所の決まりは Build/ScriptLocation.h。
std::string ScriptSystem::DefaultScriptDllPath(){
	return project::PathToUtf8(scriptbuild::ModulePath());
}

void ScriptSystem::Finalize(){
	m_commandCommitSystem.CommitNow();
	DestroyAllScriptInstances();
	UnloadCurrentModule();
}

void ScriptSystem::DestroyAllScriptInstances(){
	if(!m_context || !m_context->sceneManager){
		return;
	}

	for(auto& [sceneName, scene] : m_context->sceneManager->GetActiveScenes()){
		if(!scene) continue;

		SceneContext* context = scene->GetSceneContext();
		if(!context || !context->component) continue;

		const auto entities =
			context->component->FindEntitiesWithComponent<ScriptComponent>();

		for(Entity entity : entities){
			ScriptComponent* component =
				context->component->GetComponent<ScriptComponent>(entity);
			if(!component) continue;

			component->SetModuleAPI(m_moduleAPI);
			component->DestroyAllScripts();
			component->SetModuleAPI({});
		}
	}
}

void ScriptSystem::UnloadCurrentModule(){
	m_createScriptFunc = nullptr;
	m_moduleAPI = {};
	m_setImGuiContextFunc = nullptr;

	if(m_scriptModule){
		FreeLibrary(m_scriptModule);
		m_scriptModule = nullptr;
	}

	if(!m_loadedModulePath.empty()){
		std::error_code error;
		std::filesystem::remove(m_loadedModulePath, error);
		m_loadedModulePath.clear();
	}
}

template<typename Func>
void ScriptSystem::ForEachScript(SystemTaskDomain domain, Func&& func){
	struct Entry {
		IScriptComponent* script = nullptr;
		Entity entity{};
		std::string name;
	};

	std::vector<Entry> entries;

	for(auto& [sceneName, scene] : m_context->sceneManager->GetActiveScenes()){
		auto* context = scene->GetSceneContext();
		auto entities =
			context->component->FindEntitiesWithComponent<ScriptComponent>();

		for(Entity entity : entities){
			auto* component =
				context->component->GetComponent<ScriptComponent>(entity);
			if(!component) continue;

			if(!component->GetModuleAPI().IsValid()){
				component->SetModuleAPI(m_moduleAPI);
			}

			for(auto& [scriptName, script] : component->scripts){
				if(!script) continue;

				if(!script->HasRegistrationOrder()){
					script->SetRegistrationOrder(m_nextScriptRegistrationOrder++);
				}

				script->ref = EntityRef(entity, context);
				entries.push_back({script, entity, scriptName});
			}
		}
	}

	std::sort(
		entries.begin(),
		entries.end(),
		[domain](const Entry& lhs, const Entry& rhs){
			const SystemTaskOrder lhsOrder =
				lhs.script->GetExecutionOrder(domain);
			const SystemTaskOrder rhsOrder =
				rhs.script->GetExecutionOrder(domain);

			if(IsScriptOrderEarlier(lhsOrder, rhsOrder)) return true;
			if(IsScriptOrderEarlier(rhsOrder, lhsOrder)) return false;

			if(lhs.entity.GetPackedValue() != rhs.entity.GetPackedValue()){
				return lhs.entity.GetPackedValue() < rhs.entity.GetPackedValue();
			}
			return lhs.name < rhs.name;
		}
	);

	for(const Entry& entry : entries){
		func(entry.script);
	}
}
