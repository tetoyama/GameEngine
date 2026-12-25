// =======================================================================
//
// PostGraphExport.h
//
// 書き出すゲームのカメラのグラフから、専用 Shader を先に作っておく。遊ぶ人の PC ではコンパイルしない。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>
#include <vector>

struct PostGraphExportResult {
	int graphs = 0;
	int shaders = 0;
	std::vector<std::string> errors;
};

// files: Scene と Prefab。cache: 書き出し先の Library/PostGraph。
PostGraphExportResult ExportPostGraphShaders(const std::vector<std::filesystem::path>& files, const std::filesystem::path& cache);
