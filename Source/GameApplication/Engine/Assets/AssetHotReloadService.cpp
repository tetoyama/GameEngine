// =======================================================================
//
// AssetHotReloadService.cpp
//
// =======================================================================
#include "Assets/AssetHotReloadService.h"

#include <windows.h>
#include <shellapi.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <unordered_map>

#include "Assets/AssetDatabaseService.h"
#include "Assets/FileWatchService.h"
#include "Assets/HotReloadRules.h"
#include "DebugTools/DebugSystem.h"
#include "Graphics/graphicsContext.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Resources/resourceService.h"
#include "Resources/Loader/textureLoader.h"
#include "Resources/Loader/shaderLoader.h"
#include "Resources/Loader/modelLoader.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Registry/componentRegistry.h"
#include "Registry/systemRegistry.h"
#include "Scene/Component/modelRendererComponent.h"
#include "System/Render/RenderSystem/renderSystem.h"

namespace fs = std::filesystem;
using namespace assets::filewatch;
using assets::hotreload::Category;

namespace {

constexpr size_t kRecordCapacity = 256;
constexpr int kMaxAttempts = 3;
constexpr auto kRetryDelay = std::chrono::milliseconds(300);
constexpr const char* kLogSource = "AssetHotReload";
constexpr const char* kShaderRootId = "engine.shader";

AssetHotReloadService* g_active = nullptr;

// `--hot-reload on|off` (無ければ nullopt)。
std::optional<bool> HotReloadLaunchOverride(){
	std::optional<bool> result;
	int argc = 0;
	if(LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)){
		for(int i = 0; i + 1 < argc; ++i){
			if(std::wstring_view(argv[i]) != L"--hot-reload") continue;
			const std::wstring_view value(argv[i + 1]);
			if(value == L"on" || value == L"1" || value == L"true") result = true;
			else if(value == L"off" || value == L"0" || value == L"false") result = false;
		}
		LocalFree(argv);
	}
	return result;
}

std::wstring KeyOf(const fs::path& path){
	std::error_code error;
	fs::path absolute = path.is_absolute() ? path : fs::absolute(path, error);
	const fs::path canonical = fs::weakly_canonical(absolute, error);
	return PathKey(canonical.empty() ? absolute : canonical);
}

// Resource Cache の論理パス ("Asset\\Texture\\a.png" や Engine 資産の絶対パス) → 比較用 key。
std::wstring KeyOfResourcePath(const std::string& path){
	return KeyOf(project::ResolveAssetFsPath(path));
}

std::string ReadText(const fs::path& path){
	std::ifstream file(path, std::ios::binary);
	if(!file) return {};
	std::ostringstream text;
	text << file.rdbuf();
	return text.str();
}

double MillisecondsSince(std::chrono::steady_clock::time_point start){
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

std::string FormatMs(double ms){
	char buffer[32];
	std::snprintf(buffer, sizeof(buffer), "%.1f ms", ms);
	return buffer;
}

// Shader の include を辿った集合 (自分自身を含む)。
// key は KeyOf の結果。includes は 1 回の走査の中で使い回し、同じ Header を Shader の数だけ読み直さない。
struct ShaderInclude { std::wstring key; fs::path path; };
using ShaderIncludeCache = std::unordered_map<std::wstring, std::vector<ShaderInclude>>;

void CollectIncludeClosure(const ShaderInclude& file, const fs::path& shaderRoot, ShaderIncludeCache& cache, std::set<std::wstring>& visited){
	if(!visited.insert(file.key).second) return;
	auto found = cache.find(file.key);
	if(found == cache.end()){
		std::vector<ShaderInclude> includes;
		for(const std::string& include : assets::hotreload::ParseShaderIncludes(ReadText(file.path))){
			const fs::path relative = project::PathFromEngineString(include);
			fs::path candidate = file.path.parent_path() / relative;
			std::error_code error;
			if(!fs::exists(candidate, error)) candidate = shaderRoot / relative;
			if(!fs::exists(candidate, error)) continue;
			candidate = candidate.lexically_normal();
			includes.push_back(ShaderInclude{ KeyOf(candidate), candidate });
		}
		found = cache.emplace(file.key, std::move(includes)).first;
	}
	// 再帰の中で cache が伸びても、unordered_map の要素への参照は有効なまま。
	for(const ShaderInclude& include : found->second) CollectIncludeClosure(include, shaderRoot, cache, visited);
}

} // namespace

AssetHotReloadService* AssetHotReloadService::Active(){
	return g_active;
}

bool AssetHotReloadService::EnabledAtLaunch(){
	// 非対話起動 (検証) は既定で無効: 描画回帰の結果を変えない。
	return HotReloadLaunchOverride().value_or(project::IsInteractiveLaunch());
}

AssetHotReloadService::AssetHotReloadService(){
	g_active = this;
}

AssetHotReloadService::~AssetHotReloadService(){
	Shutdown();
}

void AssetHotReloadService::Shutdown(){
	if(m_deps.watch && m_subscription != 0){
		m_deps.watch->Unsubscribe(m_subscription);
		for(const std::string& root : m_roots) m_deps.watch->RemoveRoot(root);
	}
	m_subscription = 0;
	m_roots.clear();
	m_watching = false;
	m_initialized = false;
	m_pending.clear();
	m_retries.clear();
	m_changedShaderSources.clear();
	if(m_compiledBuild.Active()) m_compiledBuild.TakeResults();
	m_compiledTargets.clear();
	if(g_active == this) g_active = nullptr;
}

void AssetHotReloadService::Initialize(const Dependencies& dependencies){
	m_deps = dependencies;
	m_initialized = m_deps.resources && m_deps.scenes && m_deps.watch;
	if(!m_initialized){
		if(m_deps.debug) m_deps.debug->Log(LogLevel::Warning, "Hot reload disabled: missing services", kLogSource, __FILE__, __LINE__);
		return;
	}
	const fs::path engineRoot = project::EngineRoot().empty() ? fs::current_path() : project::EngineRoot();
	m_shaderRoot = engineRoot / "Source" / "Shader";

	SetEnabled(EnabledAtLaunch());
}

void AssetHotReloadService::EnsureWatching(){
	if(m_watching || !m_initialized) return;
	m_watching = true;
	if(m_deps.database){
		for(const assets::AssetDatabase::Root& root : m_deps.database->Database().Roots()){
			const std::string id = root.label + ".asset";
			if(std::find(m_roots.begin(), m_roots.end(), id) != m_roots.end()) continue;
			if(m_deps.watch->AddRoot(id, root.directory / "Asset")) m_roots.push_back(id);
		}
	} else if(m_deps.watch->AddRoot("project.asset", fs::current_path() / "Asset")){
		m_roots.push_back("project.asset");
	}
	std::error_code error;
	if(fs::is_directory(m_shaderRoot, error) && m_deps.watch->AddRoot(kShaderRootId, m_shaderRoot)){
		m_roots.push_back(kShaderRootId);
	}
	m_subscription = m_deps.watch->Subscribe([this](const FileChangeBatch& batch){ OnBatch(batch); }, m_roots);

	std::string text = "Hot reload: watching";
	for(const FileWatchService::RootInfo& info : m_deps.watch->Roots()){
		if(std::find(m_roots.begin(), m_roots.end(), info.id) != m_roots.end()) text += " " + info.id + "=" + project::PathToUtf8(info.directory);
	}
	if(m_deps.debug) m_deps.debug->Info(text, kLogSource);
}

void AssetHotReloadService::SetEnabled(bool enabled){
	if(!m_initialized){
		m_enabled = false;
		return;
	}
	const bool changed = m_enabled != enabled;
	m_enabled = enabled;
	if(enabled) EnsureWatching();
	if(changed && m_deps.debug) m_deps.debug->Info(std::string("Hot reload ") + (enabled ? "enabled" : "disabled"), kLogSource);
	if(enabled) ApplyPending();
}

void AssetHotReloadService::ApplyPending(){
	if(m_pending.empty() && !m_pendingRescan) return;
	std::vector<Change> pending;
	pending.swap(m_pending);
	const bool rescan = m_pendingRescan;
	m_pendingRescan = false;
	Process(pending, rescan);
}

void AssetHotReloadService::OnBatch(const FileChangeBatch& batch){
	std::vector<Change> changes;
	changes.reserve(batch.changes.size());
	for(const FileChange& fileChange : batch.changes){
		Change change;
		change.root = fileChange.root;
		change.path = fileChange.path;
		change.kind = fileChange.kind;
		// 一時ファイルからの置き換えは内容の変更。別の資産からの rename は移動 (Database の更新が要る)。
		change.renamed = !fileChange.renamedFrom.empty() && !IsTemporaryFileName(fileChange.renamedFrom);
		changes.push_back(std::move(change));
	}
	const bool rescan = !batch.overflowRoots.empty();
	if(!m_enabled){
		// 無効の間は溜めておく (同じパスは 1 つにまとめる)。
		for(Change& change : changes){
			auto same = std::find_if(m_pending.begin(), m_pending.end(), [&change](const Change& existing){
				return PathKey(existing.path) == PathKey(change.path);
			});
			if(same != m_pending.end()) *same = std::move(change);
			else m_pending.push_back(std::move(change));
		}
		m_pendingRescan = m_pendingRescan || rescan;
		return;
	}
	Process(changes, rescan);
}

void AssetHotReloadService::Update(){
	if(!m_initialized) return;
	PollShaderBuilds(); // 監視が無効でも、起動時や Recompile ボタンで始めたものを差し替える
	if(!m_enabled || m_retries.empty()) return;
	const auto now = std::chrono::steady_clock::now();
	std::vector<Change> due;
	for(auto it = m_retries.begin(); it != m_retries.end();){
		if(it->due <= now){
			due.push_back(*it);
			it = m_retries.erase(it);
		} else{
			++it;
		}
	}
	if(!due.empty()) Process(due, false);
}

RenderSystem* AssetHotReloadService::FindRenderSystem() const {
	SystemRegistry* registry = m_deps.scenes ? m_deps.scenes->GetSystemRegistry() : nullptr;
	return registry ? registry->GetSystem<RenderSystem>() : nullptr;
}

std::string AssetHotReloadService::LogicalPath(const fs::path& path) const {
	if(m_deps.database){
		if(auto logical = m_deps.database->Database().ToLogicalPath(project::PathToUtf8(path))) return *logical;
	}
	return project::PathToUtf8(path);
}

std::string AssetHotReloadService::GuidFor(const std::string& logicalPath) const {
	if(m_deps.database){
		if(auto guid = m_deps.database->Database().GuidForPath(logicalPath)) return guid->ToString();
	}
	return {};
}

void AssetHotReloadService::AddRecord(Record record, bool log){
	record.seq = m_nextSeq++;
	if(!record.ok) ++m_failures;
	else if(record.kind != "database") ++m_reloads;
	if(log && m_deps.debug){
		std::string line = "Hot reload: " + record.kind + " " + record.path;
		if(!record.guid.empty()) line += " {" + record.guid + "}";
		if(!record.message.empty()) line += " - " + record.message;
		if(record.milliseconds > 0.0) line += " (" + FormatMs(record.milliseconds) + ")";
		if(record.ok) m_deps.debug->Info(line, kLogSource);
		else m_deps.debug->Log(LogLevel::Error, line, kLogSource, __FILE__, __LINE__);
	}
	m_records.push_back(std::move(record));
	while(m_records.size() > kRecordCapacity) m_records.pop_front();
}

void AssetHotReloadService::Process(const std::vector<Change>& changes, bool rescan){
	if(!m_initialized) return;
	++m_batches;
	const auto now = std::chrono::steady_clock::now();

	struct Reimport {
		fs::path path;
		Category category = Category::Ignore;
		int attempt = 0;
		std::string root;
	};
	std::vector<Reimport> reimports;
	std::vector<fs::path> shaderSources;
	std::set<std::wstring> seen;

	auto addReimport = [&](const fs::path& path, Category category, const Change& change){
		if(!seen.insert(PathKey(path)).second) return;
		reimports.push_back(Reimport{ path, category, change.attempt, change.root });
	};

	for(const Change& change : changes){
		const bool shaderRoot = change.root == kShaderRootId;
		const Category category = assets::hotreload::Classify(change.path, shaderRoot, m_shaderRoot);
		switch(category){
		case Category::Ignore:
			break;
		case Category::Folder:
			rescan = true;
			break;
		case Category::Meta:{
			rescan = true;
			// Import 設定の変更: 読み込み済みなら新しい設定で読み直す。
			fs::path asset = change.path;
			asset.replace_extension();
			const Category assetCategory = assets::hotreload::Classify(asset, false);
			if(change.kind == ChangeKind::Modified &&
				(assetCategory == Category::Texture || assetCategory == Category::Model)){
				addReimport(asset, assetCategory, change);
			}
			break;
		}
		case Category::ShaderSource:
			if(seen.insert(PathKey(change.path)).second) shaderSources.push_back(change.path);
			break;
		case Category::Texture:
		case Category::Model:
		case Category::ModelMaterial:
		case Category::CompiledShader:
		case Category::MaterialAsset:
		case Category::OtherAsset:
			if(change.kind != ChangeKind::Modified || change.renamed) rescan = true;
			if(change.kind != ChangeKind::Removed && category != Category::OtherAsset) addReimport(change.path, category, change);
			break;
		}
	}

	bool renderStateChanged = false;

	// 1. Database (追加・削除・移動・.meta)
	if(rescan && m_deps.database){
		const auto start = std::chrono::steady_clock::now();
		const assets::AssetRefreshReport report = m_deps.database->Refresh();
		Record record;
		record.kind = "database";
		record.path = "AssetDatabase";
		record.message = std::to_string(report.assets) + " assets, " + std::to_string(report.metasCreated) + " .meta created";
		record.milliseconds = MillisecondsSince(start);
		AddRecord(std::move(record));
	}

	auto scheduleRetry = [&](const Reimport& item, const std::string& kind, const std::string& logical){
		std::error_code error;
		if(item.attempt + 1 < kMaxAttempts && fs::exists(item.path, error)){
			Change retry;
			retry.root = item.root;
			retry.path = item.path;
			retry.kind = ChangeKind::Modified;
			retry.attempt = item.attempt + 1;
			retry.due = now + kRetryDelay;
			m_retries.push_back(std::move(retry));
			return;
		}
		Record record;
		record.kind = kind;
		record.path = logical;
		record.guid = GuidFor(logical);
		record.ok = false;
		record.message = "reload failed, keeping the loaded version";
		AddRecord(std::move(record));
	};

	// 2. 読み込み済み資産の読み直し
	if(!reimports.empty() && m_deps.resources){
		ResourceLoader<TextureData>* textures = m_deps.resources->GetLoader<TextureData>();
		ResourceLoader<ModelData>* models = m_deps.resources->GetLoader<ModelData>();
		ResourceLoader<PixelShaderData>* pixelShaders = m_deps.resources->GetLoader<PixelShaderData>();
		ResourceLoader<VertexShaderData>* vertexShaders = m_deps.resources->GetLoader<VertexShaderData>();

		// Model ごとの依存ファイル (Model 本体 / OBJ の mtllib / Model フォルダの Texture)。
		struct ModelDependencies {
			ResourceLoader<ModelData>::CacheEntry entry;
			std::set<std::wstring> files;
		};
		std::vector<ModelDependencies> modelDependencies;
		const bool needModels = std::any_of(reimports.begin(), reimports.end(), [](const Reimport& item){
			return item.category == Category::Model || item.category == Category::ModelMaterial || item.category == Category::Texture;
		});
		if(models && needModels){
			for(ResourceLoader<ModelData>::CacheEntry& entry : models->Entries()){
				if(!entry.resource) continue;
				ModelDependencies dependencies;
				const fs::path modelPath = project::ResolveAssetFsPath(entry.path);
				dependencies.files.insert(KeyOf(modelPath));
				const fs::path directory = modelPath.parent_path();
				if(assets::hotreload::LowerExtension(modelPath) == L".obj"){
					for(const std::string& library : assets::hotreload::ParseObjMaterialLibraries(ReadText(modelPath))){
						dependencies.files.insert(KeyOf(directory / project::PathFromEngineString(library)));
					}
				}
				for(const auto& [name, texture] : entry.resource->m_Texture){
					(void)texture;
					if(!name.empty() && name[0] != '*') dependencies.files.insert(KeyOf(directory / project::PathFromEngineString(name)));
				}
				dependencies.entry = std::move(entry);
				modelDependencies.push_back(std::move(dependencies));
			}
		}

		std::set<std::string> modelsToReload;
		std::map<std::string, const Reimport*> modelReason;
		for(const Reimport& item : reimports){
			const std::wstring key = KeyOf(item.path);
			const std::string logical = LogicalPath(item.path);

			if(item.category == Category::Texture && textures){
				for(const auto& entry : textures->Entries()){
					if(KeyOfResourcePath(entry.path) != key) continue;
					const auto start = std::chrono::steady_clock::now();
					const auto outcome = textures->ReloadEntry(entry.key);
					if(outcome == ResourceLoader<TextureData>::ReloadOutcome::Failed){
						scheduleRetry(item, "texture", logical);
						continue;
					}
					Record record;
					record.kind = "texture";
					record.path = logical;
					record.guid = GuidFor(logical);
					record.message = std::to_string(entry.resource ? entry.resource->Width : 0) + "x" +
						std::to_string(entry.resource ? entry.resource->Height : 0);
					record.milliseconds = MillisecondsSince(start);
					AddRecord(std::move(record));
					renderStateChanged = true;
				}
			}
			if(item.category == Category::CompiledShader){
				auto reloadShaders = [&](auto* loader, const char* kind){
					if(!loader) return;
					for(const auto& entry : loader->Entries()){
						if(KeyOfResourcePath(entry.path) != key) continue;
						const auto start = std::chrono::steady_clock::now();
						using Loader = std::remove_pointer_t<decltype(loader)>;
						if(loader->ReloadEntry(entry.key) == Loader::ReloadOutcome::Failed){
							scheduleRetry(item, kind, logical);
							continue;
						}
						Record record;
						record.kind = kind;
						record.path = logical;
						record.milliseconds = MillisecondsSince(start);
						AddRecord(std::move(record));
						renderStateChanged = true;
					}
				};
				reloadShaders(pixelShaders, "compiled-shader");
				reloadShaders(vertexShaders, "compiled-shader");
			}
			if(item.category == Category::MaterialAsset){
				Record record;
				record.kind = "material-asset";
				record.path = logical;
				record.guid = GuidFor(logical);
				record.message = "no .mat importer yet (MaterialDescriptor is stored inline in scenes); database updated only";
				AddRecord(std::move(record));
			}
			for(const ModelDependencies& dependencies : modelDependencies){
				if(dependencies.files.contains(key) && modelsToReload.insert(dependencies.entry.key).second){
					modelReason[dependencies.entry.key] = &item;
				}
			}
		}

		// Model: Cache を新しい ModelData に差し替え、古い ModelData を使っていた Component を作り直す。
		for(const ModelDependencies& dependencies : modelDependencies){
			if(!modelsToReload.contains(dependencies.entry.key)) continue;
			const Reimport& reason = *modelReason[dependencies.entry.key];
			const std::string modelLogical = LogicalPath(project::ResolveAssetFsPath(dependencies.entry.path));
			const auto start = std::chrono::steady_clock::now();
			const auto outcome = models->ReloadEntry(dependencies.entry.key);
			if(outcome == ResourceLoader<ModelData>::ReloadOutcome::Failed){
				scheduleRetry(reason, "model", modelLogical);
				continue;
			}
			size_t rebuilt = 0;
			const ModelData* old = dependencies.entry.resource.get();
			for(const auto& [name, scene] : m_deps.scenes->GetActiveScenes()){
				(void)name;
				if(!scene) continue;
				SceneContext* context = scene->GetSceneContext();
				if(!context || !context->component) continue;
				for(Entity entity : context->component->FindAllEntitiesWithComponent<ModelRendererComponent>()){
					ModelRendererComponent* renderer = context->component->GetComponent<ModelRendererComponent>(entity);
					if(renderer && renderer->model.get() == old){
						renderer->CreateModel(context);
						++rebuilt;
					}
				}
			}
			Record record;
			record.kind = reason.category == Category::Model ? "model" : (reason.category == Category::ModelMaterial ? "material" : "model-texture");
			record.path = modelLogical;
			record.guid = GuidFor(modelLogical);
			record.message = std::to_string(rebuilt) + " renderer(s) rebuilt";
			if(reason.category != Category::Model) record.message += ", changed " + LogicalPath(reason.path);
			record.milliseconds = MillisecondsSince(start);
			AddRecord(std::move(record));
			renderStateChanged = true;
		}
	}

	// 3. Shader ソース: 裏でコンパイルし、終わったら PollShaderBuilds が差し替える。
	if(!shaderSources.empty()){
		if(RenderSystem* render = FindRenderSystem()){
			const RenderSystem::ShaderRecompileReport report =
				render->ReCompilePixelShaders(RenderSystem::ShaderRecompileMode::Background);
			if(report.started > 0) m_materialBuildStart = std::chrono::steady_clock::now();
			renderStateChanged = ReportMaterialShaders(*render, report) || renderStateChanged;
		}
		m_changedShaderSources.insert(m_changedShaderSources.end(), shaderSources.begin(), shaderSources.end());
		PostGraphRenderer::Instance().SourceChanged();
		MaterialGraphRuntime::Instance().SourceChanged();
		StartCompiledShaderBuild();
	}

	// 4. 描画 Packet / GPU Runtime を次の Frame で作り直す (052 の差分抽出は前 Frame の Packet を使い回すため)。
	if(renderStateChanged){
		if(RenderSystem* render = FindRenderSystem()) render->InvalidateRenderStateForAssetReload();
	}
}

bool AssetHotReloadService::ReportMaterialShaders(RenderSystem& render, const RenderSystem::ShaderRecompileReport& report){
	render.LogShaderRecompileReport(report, "hot reload");
	for(const std::string& error : report.errors){
		Record record;
		record.kind = "material-shader";
		record.path = error.substr(0, error.find(':'));
		record.ok = false;
		record.message = "compile failed, keeping the previous shader";
		AddRecord(std::move(record), false); // Console へは LogShaderRecompileReport が全文を出す
	}
	if(report.compiled == 0) return false;
	Record record;
	record.kind = "material-shader";
	record.path = "Source/Shader/AutoGen";
	record.message = std::to_string(report.compiled) + " material shader(s) recompiled";
	record.milliseconds = MillisecondsSince(m_materialBuildStart);
	AddRecord(std::move(record));
	return true;
}

// FxCompile で作った Shader (Asset/Shader/<名前>.cso) のうち、変わったファイルを include で辿るものを裏でコンパイルする。
// 実行中なら m_changedShaderSources に溜めたままにして、終わってから始める。
void AssetHotReloadService::StartCompiledShaderBuild(){
	if(m_changedShaderSources.empty() || m_compiledBuild.Active() || !m_deps.resources) return;
	std::set<std::wstring> changedKeys;
	for(const fs::path& source : m_changedShaderSources) changedKeys.insert(KeyOf(source));
	m_changedShaderSources.clear();

	std::map<std::wstring, fs::path> sourcesByStem;
	std::error_code error;
	for(fs::recursive_directory_iterator it(m_shaderRoot, fs::directory_options::skip_permission_denied, error), end;
		!error && it != end; it.increment(error)){
		if(!it->is_regular_file(error)) continue;
		const fs::path& file = it->path();
		if(assets::hotreload::LowerExtension(file) != L".hlsl" || assets::hotreload::IsGeneratedShaderPath(file, m_shaderRoot)) continue;
		sourcesByStem.emplace(PathKey(file.stem()), file);
	}

	ShaderIncludeCache includeCache;
	std::vector<graphics::ShaderCompileRequest> requests;
	m_compiledTargets.clear();
	auto collect = [&](auto* loader, const char* target){
		if(!loader) return;
		for(const auto& entry : loader->Entries()){
			if(!entry.resource) continue;
			const fs::path cso = project::PathFromEngineString(entry.path);
			if(assets::hotreload::LowerExtension(cso) != L".cso") continue;
			auto source = sourcesByStem.find(PathKey(cso.stem()));
			if(source == sourcesByStem.end()) continue;
			std::set<std::wstring> visited;
			CollectIncludeClosure(ShaderInclude{ KeyOf(source->second), source->second }, m_shaderRoot, includeCache, visited);
			if(std::none_of(visited.begin(), visited.end(), [&](const std::wstring& key){ return changedKeys.contains(key); })) continue;

			CompiledShaderTarget item;
			item.source = "Source/Shader/" + project::PathToUtf8(source->second.lexically_relative(m_shaderRoot).generic_wstring());
			item.cso = project::PathToUtf8(cso.filename());
			if constexpr(std::is_same_v<std::remove_pointer_t<decltype(loader)>, ResourceLoader<PixelShaderData>>) item.pixel = entry.resource;
			else item.vertex = entry.resource;
			m_compiledTargets.push_back(std::move(item));

			graphics::ShaderCompileRequest request;
			request.key = entry.key;
			request.source = source->second;
			request.target = target;
#if defined(_DEBUG)
			request.flags |= D3DCOMPILE_DEBUG;
#endif
			requests.push_back(std::move(request));
		}
	};
	collect(m_deps.resources->GetLoader<PixelShaderData>(), "ps_5_0");
	collect(m_deps.resources->GetLoader<VertexShaderData>(), "vs_5_0");
	if(requests.empty()) return;
	if(m_deps.debug) m_deps.debug->Info("Hot reload: compiling " + std::to_string(requests.size()) + " shader(s) in the background", kLogSource);
	m_compiledBuild.Start(std::move(requests), true);
}

bool AssetHotReloadService::FinishCompiledShaderBuild(){
	bool changed = false;
	const std::vector<graphics::ShaderCompileResult> results = m_compiledBuild.TakeResults();
	const std::vector<CompiledShaderTarget> targets = std::move(m_compiledTargets);
	m_compiledTargets.clear();
	ID3D11Device* device = m_deps.graphics ? m_deps.graphics->GetDevice() : nullptr;
	for(size_t i = 0; i < results.size() && i < targets.size(); ++i){
		const graphics::ShaderCompileResult& result = results[i];
		const CompiledShaderTarget& target = targets[i];
		Record record;
		record.kind = "shader";
		record.path = target.source;
		record.milliseconds = result.milliseconds;
		if(!result.ok){
			record.ok = false;
			record.message = "compile failed, keeping the previous shader:\n" + result.error;
			AddRecord(std::move(record));
			continue;
		}
		bool created = false;
		if(target.pixel){
			PixelShaderData fresh;
			created = device && SUCCEEDED(device->CreatePixelShader(result.bytecode.data(), result.bytecode.size(), nullptr,
				fresh.m_PixelShader.GetAddressOf()));
			if(created){
				fresh.m_Interface = ReflectPixelShader(result.bytecode.data(), result.bytecode.size());
				target.pixel->HotReloadSwap(fresh);
			}
		} else if(target.vertex){
			VertexShaderData fresh;
			created = m_deps.graphics && m_deps.graphics->CreateVertexShaderFromBytecode(result.bytecode.data(), result.bytecode.size(),
				fresh.m_VertexShader.GetAddressOf(), fresh.m_VertexLayout.GetAddressOf());
			if(created) target.vertex->HotReloadSwap(fresh);
		}
		record.ok = created;
		record.message = created ? "recompiled " + target.cso + " (runtime only; rebuild to update the .cso)"
			: "shader object creation failed, keeping the previous shader";
		AddRecord(std::move(record));
		changed = changed || created;
	}
	return changed;
}

void AssetHotReloadService::PollShaderBuilds(){
	bool changed = false;
	RenderSystem* render = FindRenderSystem();
	if(render){
		RenderSystem::ShaderRecompileReport report;
		if(render->PollBackgroundShaders(report)) changed = ReportMaterialShaders(*render, report);
	}
	if(m_compiledBuild.Done()){
		changed = FinishCompiledShaderBuild() || changed;
		StartCompiledShaderBuild(); // コンパイル中に変わった分
	}
	if(changed && render) render->InvalidateRenderStateForAssetReload();
}

AssetHotReloadService::Status AssetHotReloadService::GetStatus() const {
	Status status;
	status.enabled = m_enabled;
	status.initialized = m_initialized;
	status.batches = m_batches;
	status.reloads = m_reloads;
	status.failures = m_failures;
	status.pending = m_pending.size();
	status.lastSeq = m_nextSeq - 1;
	return status;
}

std::vector<AssetHotReloadService::Record> AssetHotReloadService::RecordsSince(std::uint64_t seq) const {
	std::vector<Record> records;
	for(const Record& record : m_records){
		if(record.seq > seq) records.push_back(record);
	}
	return records;
}

std::vector<std::string> AssetHotReloadService::WatchedRoots() const {
	std::vector<std::string> roots;
	if(!m_deps.watch) return roots;
	for(const FileWatchService::RootInfo& info : m_deps.watch->Roots()){
		if(std::find(m_roots.begin(), m_roots.end(), info.id) == m_roots.end()) continue;
		roots.push_back(info.id + "=" + project::PathToUtf8(info.directory) + (info.active ? "" : " (inactive: " + info.error + ")"));
	}
	return roots;
}
