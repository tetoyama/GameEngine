// =======================================================================
//
// PostGraphExport.cpp
//
// =======================================================================
#include "PostGraphExport.h"

#include <fstream>
#include <iterator>

#include "Backends/yaml-cpp/yaml.h"
#include "PostGraphShaderLibrary.h"
#include "Project/ProjectAssetPaths.h"
#include "Resources/Data/pixelShaderData.h"
#include "Resources/Data/textureData.h"
#include "Resources/Data/vertexShaderData.h"
#include "Scene/Component/CameraComponent.h"

namespace {

std::string ReadAll(const std::filesystem::path& path){
	std::ifstream file(path, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(file), {});
}

// GPU を使わずにグラフを組む。コンパイラが見るのは、読めたかどうかと入力・変数の宣言だけ。
void AddCamera(const YAML::Node& node, const std::filesystem::path& cache, PostGraphExportResult& result){
	CameraComponent camera;
	if(!camera.decode(nullptr, node)) return;
	CameraPostEffectNodes::EnsureInitialized(camera);
	const YAML::Node effects = node["PostEffects"];
	for(std::size_t index = 0; index < camera.postEffects.size(); ++index){
		CameraPostEffect& effect = camera.postEffects[index];
		if(!effect.imagePath.empty()) effect.image = std::make_shared<TextureData>();
		if(effect.kind != PostNodeKind::Shader || !effects || index >= effects.size() || !effects[index]["PS"]) continue;
		effect.vs = std::make_shared<VertexShaderData>();
		effect.ps = std::make_shared<PixelShaderData>();
		effect.ps->FilePath = effects[index]["PS"].as<std::string>("");
		const std::string code = ReadAll(project::ResolveAssetFsPath(effect.ps->FilePath));
		effect.ps->m_Interface = ReflectPixelShader(code.data(), code.size());
	}

	const auto input = CameraPostEffectNodes::MakeCompilerInput(camera);
	std::vector<postgraph::Plan> plans;
	// TAA の有無と HDR の有無は設定で変わるので、両方作る。
	for(const bool linear : {true, false}){
		for(const bool temporal : {false, true}){
			postgraph::Options options;
			options.linear = linear;
			options.temporal = temporal;
			options.fuseShaders = true;
			options.outputPin = input.outputPin;
			plans.push_back(postgraph::Compile(input.nodes, input.output, options));
		}
	}
	++result.graphs;
	result.shaders += PostGraphShaderLibrary::Precompile(plans, input.nodes, cache, result.errors);
}

void Visit(const YAML::Node& node, const std::filesystem::path& cache, PostGraphExportResult& result){
	if(node.IsMap()){
		if(node["Component"] && node["Component"].IsScalar() && node["Component"].Scalar() == "CameraComponent"){
			AddCamera(node, cache, result);
			return;
		}
		for(const auto& item : node) Visit(item.second, cache, result);
	}
	else if(node.IsSequence()) for(const YAML::Node& item : node) Visit(item, cache, result);
}

} // namespace

PostGraphExportResult ExportPostGraphShaders(const std::vector<std::filesystem::path>& files, const std::filesystem::path& cache){
	PostGraphExportResult result;
	for(const std::filesystem::path& file : files){
		const std::string text = ReadAll(file);
		if(text.find("CameraComponent") == std::string::npos) continue;
		try{
			Visit(YAML::Load(text), cache, result);
		} catch(const std::exception& e){
			result.errors.push_back(project::PathToUtf8(file.filename()) + ": " + e.what());
		}
	}
	return result;
}
