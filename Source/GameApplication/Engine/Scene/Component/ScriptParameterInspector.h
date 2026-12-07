// =======================================================================
//
// ScriptParameterInspector.h
//
// Script のフィールドを Inspector に描く (ISSUE-069)。
//
//   - 拡張 export (GetScriptParameterEx 等) がある Script.dll: Vector / Color / enum /
//     Entity (Hierarchy からの drag & drop 可) / Asset (AssetDatabase から選ぶ・Assets Browser から
//     drag & drop 可) / 配列 と、属性 (Range / Tooltip / Header / HideInInspector)
//   - 旧 Script.dll: 従来どおり int / float / bool / string だけ
//   - Custom Inspector (DrawScriptInspector export) があればそれを先に呼ぶ
//
// Script に渡す GUI 関数表 (ScriptEditorGUIAPI) の ImGui 実装もここに置く。
//
// =======================================================================
#pragma once

#include "Scene/System/Script/ScriptModuleAPI.h"

class IScriptComponent;
struct SceneContext;

namespace script_inspector {

// Script 1 つ分の Inspector。
void DrawScript(IScriptComponent* script, const ScriptModuleAPI& api, SceneContext* context);

// GUI 関数表の持ち主。script が nullptr のとき (Editor ウィンドウ / メニュー項目) は
// DrawDefaultInspector / DrawField が何もしない。
struct GuiOwner {
	IScriptComponent* script = nullptr;
	const ScriptModuleAPI* api = nullptr;
	SceneContext* context = nullptr;
};

ScriptEditorGUIAPI MakeGUIAPI(GuiOwner* owner);

} // namespace script_inspector
