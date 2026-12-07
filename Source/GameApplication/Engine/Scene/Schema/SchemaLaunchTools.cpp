// =======================================================================
//
// SchemaLaunchTools.cpp
//
// =======================================================================
#include "Scene/Schema/SchemaLaunchTools.h"

#include <atomic>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "Project/ProjectPaths.h"
#include "Scene/Schema/SchemaExport.h"

#include <windows.h>

namespace schema {

namespace {

std::atomic<int> g_exitCode{ 0 };

void SetExitCode(int code){
	int current = g_exitCode.load();
	while(code > current && !g_exitCode.compare_exchange_weak(current, code)){}
}

// 非表示起動でも親プロセスがリダイレクトしていれば stdout / stderr に届く。デバッガ出力にも流す。
void WriteOut(FILE* stream, const std::string& text){
	std::fwrite(text.data(), 1, text.size(), stream);
	std::fflush(stream);
	OutputDebugStringA(text.c_str());
}

std::string PathText(const std::filesystem::path& path){
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

void RunExport(const std::filesystem::path& directory, SceneManager* scenes){
	std::vector<std::string> written;
	std::string error;
	if(!ExportSchemaFiles(directory, FirstActiveSceneContext(scenes), &written, &error)){
		WriteOut(stderr, "[schema] export failed: " + error + "\n");
		SetExitCode(2);
		return;
	}
	const ComponentSchemaCatalog& catalog = GetComponentSchemaCatalog();
	int complete = 0;
	for(const ComponentDesc& component : catalog.set.components) if(catalog.IsComplete(component.name)) ++complete;
	std::string files;
	for(const std::string& name : written) files += (files.empty() ? "" : ", ") + name;
	WriteOut(stdout, "[schema] wrote " + files + " to " + PathText(directory) + "\n");
	WriteOut(stdout, "[schema] components: " + std::to_string(catalog.set.components.size()) +
		", fully described: " + std::to_string(complete) +
		", problems: " + std::to_string(catalog.problems.size()) + "\n");
	for(const Diagnostic& problem : catalog.problems){
		WriteOut(stderr, "[schema] " + problem.code + " " + problem.path + ": " + problem.message + "\n");
	}
	if(!catalog.problems.empty()) SetExitCode(1);
}

void RunValidation(const project::ProjectLaunchOptions& options){
	const Json result = ValidateSceneFilesJson(options.validateScenePaths);
	const std::string text = result.dump(2) + "\n";
	WriteOut(stdout, text);
	if(!options.validateOutputPath.empty()){
		std::ofstream stream(options.validateOutputPath, std::ios::binary | std::ios::trunc);
		stream << text;
		if(!stream){
			WriteOut(stderr, "[schema] cannot write " + PathText(options.validateOutputPath) + "\n");
			SetExitCode(2);
		}
	}
	WriteOut(stderr, "[schema] validated " + std::to_string(result.value("fileCount", 0)) + " file(s): " +
		std::to_string(result.value("errors", 0)) + " error(s), " + std::to_string(result.value("warnings", 0)) + " warning(s)\n");
	if(result.value("errors", 0) > 0) SetExitCode(1);
}

} // namespace

SchemaLaunchTools::SchemaLaunchTools(const project::ProjectLaunchOptions& options)
	: m_options(options)
	, m_enabled(!options.schemaExportDirectory.empty() || !options.validateScenePaths.empty()){
}

void SchemaLaunchTools::Update(std::uint64_t frameIndex, SceneManager* scenes){
	if(!m_enabled || m_completed || frameIndex < 2) return;
	m_completed = true;
	if(!m_options.schemaExportDirectory.empty()) RunExport(m_options.schemaExportDirectory, scenes);
	if(!m_options.validateScenePaths.empty()) RunValidation(m_options);
}

int SchemaLaunchTools::ExitCode() noexcept {
	return g_exitCode.load();
}

} // namespace schema
