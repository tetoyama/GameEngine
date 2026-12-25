// =======================================================================
//
// TemplateCatalog.h
//
// `<EngineRoot>/Templates/<Name>/` のプロジェクト雛形。
// 契約は Templates/README.md の Template.yaml を参照。
//
//   - Template.yaml が無い雛形も表示する (フォルダ名 / README先頭段落で補完)
//   - Scene は雛形にファイルとして入れる。StartScene のファイルが無い雛形は、作っても開けないので一覧に出さない
//   - Category: Test の雛形は Tools/Verify/Invoke-RenderRegression.ps1 -Template <Name> で検証できる
//
// =======================================================================
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hub {

struct TemplateVerificationCase {
	std::string name;
	std::string scene;
	std::string captureView;
	int captureFrame = 0;
};

struct ProjectTemplate {
	std::string name;                 // フォルダ名 (-Template に渡す値)
	std::filesystem::path directory;

	std::string displayName;
	std::string description;
	std::string category = "Starter"; // Starter | Sample | Test
	std::vector<std::string> tags;
	std::filesystem::path thumbnail;  // 存在しなければ空
	int order = 1000;

	std::string readme;               // README.md の全文 (無ければ空)
	std::vector<TemplateVerificationCase> verification;

	bool hasTemplateYaml = false;
	std::string loadWarning;          // Template.yaml の読み込みエラーなど
};

// Category昇順 (Starter, Sample, Test, その他)、Order、表示名の順に並べて返す。
std::vector<ProjectTemplate> LoadTemplates(const std::filesystem::path& engineRoot);

// 既定選択: StarterScene → BlankProject → 最初の Starter → 先頭。見つからなければ -1。
int FindDefaultTemplate(const std::vector<ProjectTemplate>& templates);

// 検索 (表示名・フォルダ名・タグの部分一致、大文字小文字無視)。
bool TemplateMatches(const ProjectTemplate& projectTemplate, const std::string& query);


// ---------------------------------------------------------------- regression

// `<EngineRoot>/Tools/Verify/Invoke-RenderRegression.ps1`。無ければ空。
std::filesystem::path FindRegressionScript(const std::filesystem::path& engineRoot);

struct RegressionResult {
	bool started = false;
	bool cancelled = false;
	bool timedOut = false;
	std::uint32_t exitCode = 0;
	double seconds = 0.0;
	std::string summary;              // 出力の末尾 (PASS/FAIL を含む行を優先)
	std::filesystem::path report;     // 出力中に見つかった .html (存在するもの)
	std::filesystem::path log;        // 出力全体
	std::string error;

	bool Passed() const { return started && !cancelled && !timedOut && exitCode == 0; }
};

// 回帰スクリプトは自分で Global\GameEngineVerifyQueue を取るので、ここでは Mutex を取らない。
RegressionResult RunRenderRegression(const std::filesystem::path& engineRoot, const std::string& templateName,
	const std::filesystem::path& logFile, const std::atomic<bool>* cancel = nullptr, std::uint32_t timeoutMs = 3600000);

} // namespace hub
