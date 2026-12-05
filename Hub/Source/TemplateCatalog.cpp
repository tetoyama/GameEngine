// =======================================================================
//
// TemplateCatalog.cpp
//
// =======================================================================
#include "TemplateCatalog.h"

#include "HubPlatform.h"
#include "HubText.h"

#include "Service/Project/ProjectManifest.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <regex>
#include <sstream>
#include <yaml-cpp/yaml.h>

#include <Windows.h>

namespace hub {

namespace {

std::string ReadTextFile(const std::filesystem::path& file) {
	std::ifstream stream(file, std::ios::binary);
	if(!stream) return {};
	std::stringstream buffer;
	buffer << stream.rdbuf();
	std::string text = buffer.str();
	if(text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
		static_cast<unsigned char>(text[2]) == 0xBF){
		text.erase(0, 3);
	}
	return text;
}

std::string Trim(std::string text) {
	const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
	text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
	text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
	return text;
}

std::vector<std::string> SplitLines(const std::string& text) {
	std::vector<std::string> lines;
	std::string line;
	std::istringstream stream(text);
	while(std::getline(stream, line)){
		if(!line.empty() && line.back() == '\r') line.pop_back();
		lines.push_back(line);
	}
	return lines;
}

// README の最初の本文段落 (見出し・コードブロック・引用を除く)。
std::string FirstParagraph(const std::string& readme) {
	std::string paragraph;
	bool inCode = false;
	for(const std::string& raw : SplitLines(readme)){
		const std::string line = Trim(raw);
		if(line.rfind("```", 0) == 0){
			inCode = !inCode;
			if(!paragraph.empty()) break;
			continue;
		}
		if(inCode) continue;
		if(line.empty()){
			if(!paragraph.empty()) break;
			continue;
		}
		if(line[0] == '#' || line[0] == '>' || line[0] == '|' || line[0] == '-') {
			if(!paragraph.empty()) break;
			continue;
		}
		if(!paragraph.empty()) paragraph += ' ';
		paragraph += line;
	}
	// Markdown の強調記号とバッククォートを落とす。
	std::string clean;
	for(char c : paragraph){
		if(c != '`' && c != '*') clean.push_back(c);
	}
	if(clean.size() > 220){
		size_t cut = 217;
		while(cut > 0 && (static_cast<unsigned char>(clean[cut]) & 0xC0) == 0x80) --cut; // UTF-8 境界
		clean = clean.substr(0, cut) + "...";
	}
	return clean;
}

int CategoryRank(const std::string& category) {
	if(category == "Starter") return 0;
	if(category == "Sample") return 1;
	if(category == "Test") return 2;
	return 3;
}

std::string ReadString(const YAML::Node& node, const char* key, const std::string& fallback = {}) {
	const YAML::Node value = node[key];
	if(!value || !value.IsScalar()) return fallback;
	return value.as<std::string>();
}

void ApplyTemplateYaml(ProjectTemplate& projectTemplate, const std::filesystem::path& file) {
	YAML::Node root;
	try {
		std::ifstream stream(file, std::ios::binary);
		root = YAML::Load(stream);
	} catch(const YAML::Exception& exception){
		projectTemplate.loadWarning = std::string("Template.yaml parse error: ") + exception.what();
		return;
	}
	if(!root || !root.IsMap()){
		projectTemplate.loadWarning = "Template.yaml root must be a map";
		return;
	}
	projectTemplate.hasTemplateYaml = true;
	try {
		projectTemplate.displayName = ReadString(root, "DisplayName", projectTemplate.displayName);
		projectTemplate.description = ReadString(root, "Description", projectTemplate.description);
		projectTemplate.category = ReadString(root, "Category", projectTemplate.category);
		if(const YAML::Node order = root["Order"]; order && order.IsScalar()) projectTemplate.order = order.as<int>(projectTemplate.order);
		if(const YAML::Node tags = root["Tags"]; tags && tags.IsSequence()){
			projectTemplate.tags.clear();
			for(const YAML::Node& tag : tags){
				if(tag.IsScalar()) projectTemplate.tags.push_back(tag.as<std::string>());
			}
		}
		const std::string thumbnail = ReadString(root, "Thumbnail");
		if(!thumbnail.empty()) projectTemplate.thumbnail = projectTemplate.directory / PathFromUtf8(thumbnail);
		if(const YAML::Node cases = root["Verification"]; cases && cases.IsSequence()){
			for(const YAML::Node& entry : cases){
				if(!entry.IsMap()) continue;
				TemplateVerificationCase verification;
				verification.name = ReadString(entry, "Name");
				verification.scene = ReadString(entry, "Scene");
				verification.captureView = ReadString(entry, "CaptureView");
				if(const YAML::Node frame = entry["CaptureFrame"]; frame && frame.IsScalar()) verification.captureFrame = frame.as<int>(0);
				if(!verification.name.empty()) projectTemplate.verification.push_back(std::move(verification));
			}
		}
	} catch(const YAML::Exception& exception){
		projectTemplate.loadWarning = std::string("Template.yaml format error: ") + exception.what();
	}
}

std::vector<std::string> TailLines(const std::string& text, size_t count) {
	std::vector<std::string> lines;
	for(const std::string& line : SplitLines(text)){
		if(!Trim(line).empty()) lines.push_back(line);
	}
	if(lines.size() > count) lines.erase(lines.begin(), lines.end() - static_cast<std::ptrdiff_t>(count));
	return lines;
}

std::string JoinLines(const std::vector<std::string>& lines) {
	std::string result;
	for(const auto& line : lines){
		if(!result.empty()) result += '\n';
		result += line;
	}
	return result;
}

} // namespace

// ---------------------------------------------------------------- catalog

std::vector<ProjectTemplate> LoadTemplates(const std::filesystem::path& engineRoot) {
	std::vector<ProjectTemplate> result;
	std::error_code ec;
	const std::filesystem::path templatesDirectory = engineRoot / L"Templates";
	if(!std::filesystem::is_directory(templatesDirectory, ec)) return result;

	for(const auto& entry : std::filesystem::directory_iterator(templatesDirectory, ec)){
		if(!entry.is_directory(ec)) continue;
		ProjectTemplate projectTemplate;
		projectTemplate.directory = entry.path();
		projectTemplate.name = PathToUtf8(entry.path().filename());
		projectTemplate.displayName = projectTemplate.name;
		projectTemplate.readme = ReadTextFile(entry.path() / L"README.md");
		projectTemplate.description = FirstParagraph(projectTemplate.readme);

		std::vector<std::filesystem::path> generators;
		for(const auto& file : std::filesystem::directory_iterator(entry.path(), ec)){
			if(!file.is_regular_file(ec)) continue;
			const std::string fileName = PathToUtf8(file.path().filename());
			if(fileName.rfind("generate_", 0) == 0 && file.path().extension() == L".py") generators.push_back(file.path());
		}
		if(generators.size() == 1) projectTemplate.generator = generators.front();
		else if(generators.size() > 1) projectTemplate.generatorWarning = "More than one generate_*.py; none will run automatically";

		// Template.yaml 未整備の雛形は、生成スクリプト付きを Sample、それ以外を Starter とみなす。
		projectTemplate.category = projectTemplate.generator.empty() ? "Starter" : "Sample";

		const std::filesystem::path yamlPath = entry.path() / L"Template.yaml";
		if(std::filesystem::is_regular_file(yamlPath, ec)) ApplyTemplateYaml(projectTemplate, yamlPath);

		if(projectTemplate.thumbnail.empty()) projectTemplate.thumbnail = entry.path() / L"thumbnail.png";
		if(!std::filesystem::is_regular_file(projectTemplate.thumbnail, ec)) projectTemplate.thumbnail.clear();

		result.push_back(std::move(projectTemplate));
	}

	std::sort(result.begin(), result.end(), [](const ProjectTemplate& a, const ProjectTemplate& b) {
		const int rankA = CategoryRank(a.category);
		const int rankB = CategoryRank(b.category);
		if(rankA != rankB) return rankA < rankB;
		if(a.order != b.order) return a.order < b.order;
		return a.displayName < b.displayName;
	});
	return result;
}

int FindDefaultTemplate(const std::vector<ProjectTemplate>& templates) {
	auto indexOf = [&](const char* name) -> int {
		for(size_t i = 0; i < templates.size(); ++i){
			if(templates[i].name == name) return static_cast<int>(i);
		}
		return -1;
	};
	if(int index = indexOf("StarterScene"); index >= 0) return index;
	if(int index = indexOf("BlankProject"); index >= 0) return index;
	for(size_t i = 0; i < templates.size(); ++i){
		if(templates[i].category == "Starter") return static_cast<int>(i);
	}
	return templates.empty() ? -1 : 0;
}

bool TemplateMatches(const ProjectTemplate& projectTemplate, const std::string& query) {
	if(query.empty()) return true;
	if(ContainsInsensitive(projectTemplate.displayName, query) || ContainsInsensitive(projectTemplate.name, query)) return true;
	for(const auto& tag : projectTemplate.tags){
		if(ContainsInsensitive(tag, query)) return true;
	}
	return false;
}

// ---------------------------------------------------------------- generator

GeneratorResult RunTemplateGenerator(const ProjectTemplate& projectTemplate, const std::filesystem::path& projectRoot,
	const std::atomic<bool>* cancel, std::uint32_t timeoutMs) {
	GeneratorResult result;
	if(projectTemplate.generator.empty()) return result;
	result.ran = true;

	// コピー先にある同名スクリプトを実行する (雛形フォルダは書き換えない)。
	std::error_code ec;
	std::filesystem::path script = projectRoot / projectTemplate.generator.filename();
	if(!std::filesystem::is_regular_file(script, ec)) script = projectTemplate.generator;

	std::string startScene = "Asset/Scene/Main.scene";
	if(auto manifest = project::LoadManifest(project::ManifestPathFor(projectRoot)); manifest && !manifest->startScene.empty()){
		startScene = manifest->startScene;
	}
	result.scene = (projectRoot / PathFromUtf8(startScene)).lexically_normal();
	std::filesystem::create_directories(result.scene.parent_path(), ec);

	std::filesystem::path python = FindOnPath(L"python.exe");
	std::vector<std::wstring> arguments;
	if(python.empty()){
		python = FindOnPath(L"py.exe");
		if(!python.empty()) arguments.push_back(L"-3");
	}
	if(python.empty()){
		result.message = "Python was not found on PATH (python.exe / py.exe). Run " + PathToUtf8(script.filename()) +
			" --out <scene> by hand.";
		return result;
	}
	arguments.push_back(L"-I");
	arguments.push_back(script.wstring());
	arguments.push_back(L"--out");
	arguments.push_back(result.scene.wstring());

	const std::filesystem::path logFile = projectRoot / L"Logs" / L"generate.log";
	std::filesystem::create_directories(logFile.parent_path(), ec);

	ProcessOptions options;
	options.executable = python;
	options.arguments = std::move(arguments);
	options.workingDirectory = projectRoot;
	options.hidden = true;
	options.outputFile = logFile;

	const auto start = std::chrono::steady_clock::now();
	const ProcessResult process = RunAndWait(options, timeoutMs, cancel);
	result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	result.exitCode = process.exitCode;
	result.outputTail = JoinLines(TailLines(ReadTextFile(logFile), 6));

	if(!process.started){
		result.message = process.error;
	} else if(process.cancelled){
		result.message = "Scene generation was cancelled";
	} else if(process.timedOut){
		result.message = "Scene generation timed out after " + std::to_string(timeoutMs / 1000) + " s";
	} else if(process.exitCode != 0){
		result.message = PathToUtf8(script.filename()) + " failed (exit " + std::to_string(process.exitCode) + ")";
	} else if(!std::filesystem::is_regular_file(result.scene, ec)){
		result.message = PathToUtf8(script.filename()) + " exited 0 but did not write " + startScene;
	} else {
		result.ok = true;
		result.message = "Generated " + startScene;
	}
	return result;
}

// ---------------------------------------------------------------- regression

std::filesystem::path FindRegressionScript(const std::filesystem::path& engineRoot) {
	std::error_code ec;
	const std::filesystem::path script = engineRoot / L"Tools" / L"Verify" / L"Invoke-RenderRegression.ps1";
	return std::filesystem::is_regular_file(script, ec) ? script : std::filesystem::path{};
}

RegressionResult RunRenderRegression(const std::filesystem::path& engineRoot, const std::string& templateName,
	const std::filesystem::path& logFile, const std::atomic<bool>* cancel, std::uint32_t timeoutMs) {
	RegressionResult result;
	result.log = logFile;
	const std::filesystem::path script = FindRegressionScript(engineRoot);
	if(script.empty()){
		result.error = "Tools/Verify/Invoke-RenderRegression.ps1 not found";
		return result;
	}
	std::filesystem::path powershell = FindOnPath(L"powershell.exe");
	if(powershell.empty()){
		wchar_t system[MAX_PATH] = {};
		GetSystemDirectoryW(system, MAX_PATH);
		powershell = std::filesystem::path(system) / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
	}

	auto quote = [](std::wstring text) {
		std::wstring out = L"'";
		for(wchar_t c : text){
			out.push_back(c);
			if(c == L'\'') out.push_back(L'\'');
		}
		return out + L"'";
	};
	// 出力をUTF-8で受けるため -Command 経由で呼ぶ (日本語パスのレポートを見つけられるように)。
	const std::wstring command = L"[Console]::OutputEncoding = [Text.Encoding]::UTF8; & " + quote(script.wstring()) +
		L" -Template " + quote(Widen(templateName)) + L"; exit $LASTEXITCODE";

	std::error_code ec;
	std::filesystem::create_directories(logFile.parent_path(), ec);

	ProcessOptions options;
	options.executable = powershell;
	options.arguments = { L"-NoProfile", L"-ExecutionPolicy", L"Bypass", L"-Command", command };
	options.workingDirectory = engineRoot;
	options.hidden = true;
	options.outputFile = logFile;

	const auto startWall = std::filesystem::file_time_type::clock::now();
	const auto start = std::chrono::steady_clock::now();
	const ProcessResult process = RunAndWait(options, timeoutMs, cancel);
	result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	result.started = process.started;
	result.cancelled = process.cancelled;
	result.timedOut = process.timedOut;
	result.exitCode = process.exitCode;
	if(!process.started){
		result.error = process.error;
		return result;
	}

	const std::string output = ReadTextFile(logFile);

	// 要約: PASS / FAIL / summary を含む行を優先し、無ければ末尾。
	std::vector<std::string> highlights;
	for(const std::string& line : SplitLines(output)){
		if(ContainsInsensitive(line, "pass") || ContainsInsensitive(line, "fail") || ContainsInsensitive(line, "summary") ||
			ContainsInsensitive(line, "regress")){
			highlights.push_back(Trim(line));
		}
	}
	if(highlights.size() > 12) highlights.erase(highlights.begin(), highlights.end() - 12);
	result.summary = JoinLines(highlights.empty() ? TailLines(output, 8) : highlights);

	// HTMLレポート: 出力中の最後の *.html パス。
	try {
		const std::regex htmlPath(R"(([A-Za-z]:[\\/][^\r\n"'<>|*?]*?\.html?))", std::regex::icase);
		for(auto it = std::sregex_iterator(output.begin(), output.end(), htmlPath); it != std::sregex_iterator(); ++it){
			const std::filesystem::path candidate = PathFromUtf8(Trim((*it)[1].str()));
			if(std::filesystem::is_regular_file(candidate, ec)) result.report = candidate;
		}
	} catch(const std::regex_error&){
	}
	// 見つからなければ %LOCALAPPDATA%\GameEngineVerify 以下で今回更新された .html を探す。
	if(result.report.empty()){
		if(const char* localAppData = std::getenv("LOCALAPPDATA")){
			const std::filesystem::path root = std::filesystem::path(Widen(localAppData)) / L"GameEngineVerify";
			std::filesystem::file_time_type newest = startWall;
			for(auto it = std::filesystem::recursive_directory_iterator(root, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)){
				if(!it->is_regular_file(ec) || it->path().extension() != L".html") continue;
				const auto time = it->last_write_time(ec);
				if(!ec && time >= newest){
					newest = time;
					result.report = it->path();
				}
			}
		}
	}
	return result;
}

} // namespace hub
