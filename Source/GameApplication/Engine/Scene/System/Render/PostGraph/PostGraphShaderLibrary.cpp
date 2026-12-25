// =======================================================================
//
// PostGraphShaderLibrary.cpp
//
// =======================================================================
#include "PostGraphShaderLibrary.h"

#include <map>

#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"

namespace {

namespace fs = std::filesystem;
using namespace postgraph;

// 自作ノードの元ファイル。名前だけで探すので、一覧は 1 回だけ作り、無い名前が来たら作り直す。
std::string Locate(const std::string& name){
	thread_local std::map<std::string, std::string> files;
	const fs::path root = project::EngineRoot() / "Source" / "Shader";
	for(int attempt = 0; attempt < 2; ++attempt){
		if(const auto found = files.find(name); found != files.end()) return found->second;
		if(attempt > 0) break;
		files.clear();
		std::error_code error;
		for(fs::recursive_directory_iterator it(root, error), end; !error && it != end; it.increment(error)){
			if(it->path().extension() != L".hlsl") continue;
			files.emplace(project::PathToUtf8(it->path().stem()), project::PathToUtf8(it->path().lexically_relative(root).generic_wstring()));
		}
	}
	return {};
}

std::string WriteSource(const Step& step, const std::vector<Node>& nodes, std::string& error){
	return ShaderWriter(GeneratedShaderLibrary::ReadSource, Locate).Write(step, nodes, error);
}

} // namespace

Microsoft::WRL::ComPtr<ID3D11PixelShader> PostGraphShaderLibrary::Find(const Step& step, const std::vector<Node>& nodes, bool request){
	const std::string key = ShaderKey(step, nodes);
	if(!request) return m_library.Find(key);
	return m_library.Find(key, [step, nodes](std::string& error){ return WriteSource(step, nodes, error); });
}

std::string PostGraphShaderLibrary::Source(const Step& step, const std::vector<Node>& nodes) const {
	std::string error;
	std::string text = WriteSource(step, nodes, error);
	return text.empty() ? "// " + error : text;
}

int PostGraphShaderLibrary::Precompile(const std::vector<Plan>& plans, const std::vector<Node>& nodes,
	const fs::path& cache, std::vector<std::string>& errors){
	int made = 0;
	for(const Plan& plan : plans){
		for(const Step& step : plan.steps){
			if(step.kind != Step::Kind::Stack) continue;
			made += GeneratedShaderLibrary::Precompile(ShaderKey(step, nodes), [&](std::string& error){ return WriteSource(step, nodes, error); }, cache, errors);
		}
	}
	return made;
}
