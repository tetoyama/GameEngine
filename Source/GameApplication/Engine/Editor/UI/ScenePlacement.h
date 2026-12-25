// =======================================================================
//
// ScenePlacement.h
//
// 資産を Scene へ置く。Editor View へのドロップと自動化 API が同じ関数を使う。
//   モデル / Prefab       : 面の上に底を合わせて新しく置く
//   画像 / 材質グラフ     : 面を持つ Entity の TextureComponent / MaterialComponent に入れる
// どれも 1 回の Undo で戻る。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>

#include <Backends/myVector3.h>

#include "Entity/Entity.h"

class EditorService;
struct SceneContext;

namespace ScenePlacement {

struct Surface {
	Vector3 position;
	Vector3 normal{ 0.0f, 1.0f, 0.0f };
	SceneContext* context = nullptr;   // 置く先の Scene
	Entity entity{};                   // 面を持つ Entity (無ければ 0)
};

enum class Kind { None, Model, Prefab, Texture, MaterialGraph };
Kind KindOf(const std::filesystem::path& path);

// 落とすと何が起きるか。置けない物なら nullptr。
const char* Describe(EditorService* editor, const std::filesystem::path& path, const Surface& surface);

// path は UTF-8。alignToSurface なら上向きを面の向きに合わせる。grid > 0 なら水平位置をその刻みに揃える。
// 置いた (または変えた) Entity を選択する。失敗したら 0 と理由。
Entity Place(EditorService* editor, const std::string& path, const Surface& surface, bool alignToSurface, float grid, std::string* error);

} // namespace ScenePlacement
