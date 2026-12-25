#include "SceneBackgroundLoad.h"

#include <algorithm>
#include <mutex>
#include <vector>

#include <objbase.h>

#include "Resources/resourceService.h"
#include "Resources/Data/audioData.h"
#include "Resources/Data/modelData.h"
#include "Resources/Data/textureData.h"
#include "Scene/Prefab/PrefabSystem.h"

namespace {

constexpr float kReadShare = 0.4f;   // 進み具合のうち、Scene ファイルを読む分

// 画像の展開 (WIC) は COM を使う。描画を邪魔しないよう優先度を下げる。
struct WorkerScope {
	const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	WorkerScope(){ SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }
	~WorkerScope(){ if(SUCCEEDED(com)) CoUninitialize(); }
};

std::shared_ptr<void> LoadAsset(ResourceService& resources, const SceneDocument::Asset& asset){
	switch(asset.type){
	case SceneDocument::Asset::Type::Texture: return resources.Load<TextureData>(asset.path);
	case SceneDocument::Asset::Type::Model: return resources.Load<ModelData>(asset.path, asset.isBlender);
	case SceneDocument::Asset::Type::Audio: return resources.Load<AudioData>(asset.path);
	}
	return nullptr;
}

} // namespace

SceneBackgroundLoad::SceneBackgroundLoad(std::string path, ResourceService* resources)
	: m_path(std::move(path)), m_resources(resources), m_thread([this]{ Run(); }){}

SceneBackgroundLoad::~SceneBackgroundLoad(){
	Cancel();
	if(m_thread.joinable()) m_thread.join();
}

std::shared_ptr<SceneDocument> SceneBackgroundLoad::Take(){
	if(!m_done) return nullptr;
	return std::move(m_document);
}

void SceneBackgroundLoad::Run(){
	const WorkerScope scope;
	try {
		m_document = SceneDocument::Read(m_path, PrefabSystem::PrivateLoader());
		m_progress = kReadShare;
		if(m_document->valid && !m_cancel) LoadAssets(*m_document);
	}
	catch(const std::exception& exception){
		m_document = std::make_shared<SceneDocument>();
		m_document->path = m_path;
		m_document->messages.push_back({ SceneDocument::Level::Error, "Scene を読み込めません: " + m_path + " " + exception.what() });
	}
	m_progress = 1.0f;
	m_done = true;
}

void SceneBackgroundLoad::LoadAssets(SceneDocument& document){
	if(!m_resources) return;
	const std::vector<SceneDocument::Asset> assets = document.CollectAssets();
	document.resources.resize(assets.size());
	std::atomic<size_t> next{ 0 }, finished{ 0 };
	std::mutex progressMutex;
	const auto work = [&]{
		for(size_t i = next++; i < assets.size() && !m_cancel; i = next++){
			// 読めない資産は nullptr のまま。Entity を作る時に、裏で読まない場合と同じ扱いになる。
			document.resources[i] = LoadAsset(*m_resources, assets[i]);
			const std::lock_guard lock(progressMutex);
			m_progress = kReadShare + (1.0f - kReadShare) * static_cast<float>(++finished) / static_cast<float>(assets.size());
		}
	};
	const size_t helpers = (std::min)({ assets.size(), size_t{ 4 }, size_t{ (std::max)(std::thread::hardware_concurrency(), 2u) } / 2 });
	std::vector<std::jthread> threads;
	for(size_t i = 1; i < helpers; ++i) threads.emplace_back([&]{ const WorkerScope scope; work(); });
	work();
}
