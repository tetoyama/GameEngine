// =======================================================================
//
// modelImportCache.h
//
// Model Import の Cache (ISSUE-096 起動の高速化)。
//
// FBX / OBJ などの Import (Assimp の解析 + aiProcessPreset_TargetRealtime_MaxQuality の後処理) は
// 起動時間の最大の要因だった (Debug で 1 Model 100-300 ms)。後処理まで済んだ aiScene を
// Assimp 自身の Binary 形式 (assbin) で
//
//   <ProjectRoot>/Library/ImportCache/Models/<pathHash>-<stampHash>.assbin
//
// に保存し、次回からはそれを読む (memcpy に近い)。aiScene をそのまま返すので、Model を使う側
// (Skinning / Animation / Material 正規化 / Static Batch ...) は何も変わらない。
//
//   - Key: Assimp の版 + Cache 形式の版 + 絶対パス + Import Flags + Scale (pathHash) と
//          元ファイルのサイズ + 更新時刻 (stampHash。OBJ は .mtl も含む)。元ファイルを書き換えると別 Key になり、
//          作り直すときに同じ pathHash の古い Cache を消す
//   - 作った直後に Cache を読み戻して元の aiScene と比べ (Mesh / Material / Bone / Animation / Node)、
//     1 つでも違えば Cache を使わない印 (.nocache) を残して以後は毎回 Import する
//   - この版の Assimp の assbin は aiMesh::mName と aiTexture::mFilename を保存しないので、
//     assbin の後ろに名前の Trailer を付けて読み込み後に戻す (比較も戻した後の aiScene で行う)
//   - Library/ は生成物 (.gitignore)。消せば次の起動で作り直す。環境変数 GE_DISABLE_IMPORT_CACHE=1 で無効
//
// Pack (.gepak) の形式は変えない (Portable Player は従来どおり元ファイルを Import する)。
//
// =======================================================================
#pragma once

#include <string>

struct aiScene;

namespace model_import_cache {

// aiImportFile(path, flags) と同じ結果を返す (scale != 1 なら aiProcess_GlobalScale + AI_CONFIG_GLOBAL_SCALE_FACTOR_KEY)。
// 失敗時は nullptr。戻り値は aiReleaseImport で解放する。スレッド安全。
const aiScene* ImportScene(const std::string& path, unsigned int flags, float scale = 1.0f);

} // namespace model_import_cache
