// dllmain.cpp : DLL アプリケーションのエントリ ポイントを定義します。

#include "ScriptRegistry.h"
#include "Scene/System/Script/ScriptModuleAPI.h"

#include "DebugTools/DebugSystem.cpp"

#include <cstring>
#include <new>
#include <string>
#include <variant>


extern "C" __declspec(dllexport)
IScriptComponent* CreateScript(const char* name){
	if(!name)
		return nullptr;

	return ScriptRegistry::Instance().Create(name);
}

// CreateScriptで生成したインスタンスは、必ず同じDLL内のCRTで破棄する。
extern "C" __declspec(dllexport)
void DestroyScript(IScriptComponent* script){
	if(!script)
		return;

	ScriptRegistry::Instance().Destroy(script);
}

// ScriptのYAML状態をDLL内で文字列化する。
// outDataの所有権はDLL側にあり、FreeScriptStateBufferで解放する。
extern "C" __declspec(dllexport)
bool SerializeScriptState(
	IScriptComponent* script,
	char** outData,
	size_t* outSize
){
	if(!script || !outData || !outSize){
		return false;
	}

	*outData = nullptr;
	*outSize = 0;

	try {
		YAML::Emitter emitter;
		emitter << script->Encode();
		if(!emitter.good()){
			return false;
		}

		const char* source = emitter.c_str();
		const size_t size = std::strlen(source);
		char* buffer = new(std::nothrow) char[size + 1];
		if(!buffer){
			return false;
		}

		std::memcpy(buffer, source, size);
		buffer[size] = '\0';

		*outData = buffer;
		*outSize = size;
		return true;
	} catch(...){
		return false;
	}
}

extern "C" __declspec(dllexport)
void FreeScriptStateBuffer(char* data){
	delete[] data;
}

// Engine側から受け取ったUTF-8文字列をDLL内のyaml-cppで復元する。
extern "C" __declspec(dllexport)
bool DeserializeScriptState(
	IScriptComponent* script,
	const char* data,
	size_t size
){
	if(!script || (!data && size != 0)){
		return false;
	}

	try {
		const std::string text = data
			? std::string(data, size)
			: std::string{};
		const YAML::Node node = text.empty()
			? YAML::Node{}
			: YAML::Load(text);
		script->Decode(node);
		return true;
	} catch(...){
		return false;
	}
}

extern "C" __declspec(dllexport)
size_t GetScriptParameterCount(IScriptComponent* script){
	return script ? script->GetParams().size() : 0;
}

// 旧 export: int / float / bool / string だけ (旧配置の大きさまで書く)。
// 拡張型 (ISSUE-069) と HideInInspector のフィールドは false (旧 Engine の Inspector は飛ばす)。
extern "C" __declspec(dllexport)
bool GetScriptParameter(
	IScriptComponent* script,
	size_t index,
	ScriptParameterData* outParameter
){
	if(!script || !outParameter){
		return false;
	}
	return script_bridge::GetParameterLegacy(script->GetParams(), index, outParameter);
}

namespace {
	bool SetLegacyParameter(IScriptComponent* script, const char* name, const ScriptValue& value){
		if(!script || !name){
			return false;
		}
		return script_bridge::SetLegacy(script->GetParams(), name, value);
	}
}

extern "C" __declspec(dllexport)
bool SetScriptIntegerParameter(
	IScriptComponent* script,
	const char* name,
	int32_t value
){
	ScriptValue converted = ScriptValue::Default(ScriptParameterType::Integer);
	converted.intValue = value;
	return SetLegacyParameter(script, name, converted);
}

extern "C" __declspec(dllexport)
bool SetScriptFloatParameter(
	IScriptComponent* script,
	const char* name,
	float value
){
	ScriptValue converted = ScriptValue::Default(ScriptParameterType::Float);
	converted.floatValue = value;
	return SetLegacyParameter(script, name, converted);
}

extern "C" __declspec(dllexport)
bool SetScriptBooleanParameter(
	IScriptComponent* script,
	const char* name,
	uint8_t value
){
	ScriptValue converted = ScriptValue::Default(ScriptParameterType::Boolean);
	converted.boolValue = value != 0;
	return SetLegacyParameter(script, name, converted);
}

extern "C" __declspec(dllexport)
bool SetScriptStringParameter(
	IScriptComponent* script,
	const char* name,
	const char* value,
	size_t size
){
	if(!value && size != 0){
		return false;
	}
	ScriptValue converted = ScriptValue::Default(ScriptParameterType::String);
	converted.text = value ? std::string(value, size) : std::string{};
	return SetLegacyParameter(script, name, converted);
}

// =======================================================================
// ISSUE-069: 拡張 Parameter (Vector / Color / enum / Entity / Asset / 配列と属性)
// =======================================================================

extern "C" __declspec(dllexport)
bool GetScriptParameterEx(
	IScriptComponent* script,
	size_t index,
	ScriptParameterData* outParameter,
	size_t outSize
){
	if(!script || !outParameter){
		return false;
	}
	return script_bridge::GetParameterEx(script->GetParams(), index, outParameter, outSize);
}

extern "C" __declspec(dllexport)
bool GetScriptArrayElement(
	IScriptComponent* script,
	size_t index,
	size_t element,
	ScriptParameterData* outParameter,
	size_t outSize
){
	if(!script || !outParameter){
		return false;
	}
	return script_bridge::GetArrayElement(script->GetParams(), index, element, outParameter, outSize);
}

extern "C" __declspec(dllexport)
bool SetScriptParameterValue(
	IScriptComponent* script,
	const char* name,
	int32_t element,
	const ScriptParameterData* value,
	size_t valueSize
){
	if(!script || !name || !value){
		return false;
	}
	return script_bridge::SetParameterValue(script->GetParams(), name, element, value, valueSize);
}

extern "C" __declspec(dllexport)
bool ResizeScriptArrayParameter(
	IScriptComponent* script,
	const char* name,
	size_t count
){
	if(!script || !name){
		return false;
	}
	return script_bridge::ResizeArray(script->GetParams(), name, count);
}

// =======================================================================
// ISSUE-069: Custom Inspector / Editor 拡張 (メニュー項目・ウィンドウ)
// =======================================================================

extern "C" __declspec(dllexport)
uint8_t DrawScriptInspector(
	IScriptComponent* script,
	const ScriptEditorGUIAPI* api
){
	if(!script || !api || !api->IsValid()){
		return 0;
	}
	try {
		ScriptEditorGUI gui(api);
		return script->DrawInspectorGUI(gui) ? 1 : 0;
	} catch(...){
		return 0;
	}
}

extern "C" __declspec(dllexport)
void DispatchScriptUIEvents(IScriptComponent* script){
	if(script) script->DispatchUIEvents();
}

extern "C" __declspec(dllexport)
size_t GetScriptEditorItemCount(){
	return ScriptEditorRegistry::Instance().Items().size();
}

extern "C" __declspec(dllexport)
bool GetScriptEditorItem(
	size_t index,
	ScriptEditorItemData* outItem
){
	const auto& items = ScriptEditorRegistry::Instance().Items();
	if(!outItem || index >= items.size()){
		return false;
	}
	outItem->path = items[index].path.c_str();
	outItem->kind = items[index].kind;
	return true;
}

extern "C" __declspec(dllexport)
bool InvokeScriptEditorItem(
	size_t index,
	const ScriptEditorGUIAPI* api,
	SceneContext* scene
){
	const auto& items = ScriptEditorRegistry::Instance().Items();
	if(index >= items.size() || !items[index].callback){
		return false;
	}
	try {
		ScriptEditorGUI gui(api);
		ScriptEditorContext context{ gui, scene };
		items[index].callback(context);
		return true;
	} catch(...){
		return false;
	}
}

extern "C" __declspec(dllexport)
const char* GetRegisteredScriptName(int index){

	auto& factories = ScriptRegistry::Instance().m_factories;
	if(index < 0 || index >= (int)factories.size())
		return nullptr;
	auto it = factories.begin();
	std::advance(it, index);
	return it->first.c_str();
}

extern "C" __declspec(dllexport)
int GetRegisteredScriptCount(){
	return (int)ScriptRegistry::Instance().m_factories.size();
}

// =======================================================================
// Script は Engine とは別の CRT を使う。自動実行 (Engine が例外ダイアログを止めている時) では、
// Script の assert もダイアログを出さず、理由と呼び出し元を stderr へ書く。
// =======================================================================
#ifdef _DEBUG
#include <windows.h>
#include <dbghelp.h>
#include <crtdbg.h>
#include <cstdio>
#pragma comment(lib, "dbghelp.lib")

namespace {

int __cdecl OnCrtReport(int type, char* message, int*){
	static bool writing = false;
	if(type == _CRT_WARN || writing) return FALSE;
	writing = true;
	std::fprintf(stderr, "[script] CRT %s: %s\n", type == _CRT_ASSERT ? "assert" : "error", message ? message : "");
	void* frames[40];
	const USHORT count = CaptureStackBackTrace(1, static_cast<DWORD>(std::size(frames)), frames, nullptr);
	const HANDLE process = GetCurrentProcess();
	SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
	SymInitialize(process, nullptr, TRUE);
	for(USHORT i = 0; i < count; ++i){
		alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512] = {};
		auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
		symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
		symbol->MaxNameLen = 512;
		IMAGEHLP_LINE64 line{sizeof(IMAGEHLP_LINE64)};
		DWORD offset = 0;
		const auto address = reinterpret_cast<DWORD64>(frames[i]);
		const bool named = SymFromAddr(process, address, nullptr, symbol), placed = SymGetLineFromAddr64(process, address, &offset, &line);
		std::fprintf(stderr, "[script]   %s  %s:%lu\n", named ? symbol->Name : "?", placed ? line.FileName : "?", placed ? line.LineNumber : 0ul);
	}
	std::fflush(stderr);
	writing = false;
	return FALSE;    // 続きは CRT に任せる (stderr に書いて異常終了)
}

const bool g_quiet = []{
	if(!(GetErrorMode() & SEM_NOGPFAULTERRORBOX)) return false;
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
	_set_error_mode(_OUT_TO_STDERR);
	for(const int type : {_CRT_ERROR, _CRT_ASSERT}){
		_CrtSetReportMode(type, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
		_CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
	}
	_CrtSetReportHook2(_CRT_RPTHOOK_INSTALL, &OnCrtReport);
	return true;
}();

} // namespace
#endif
