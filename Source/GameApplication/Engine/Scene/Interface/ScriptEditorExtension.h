// =======================================================================
//
// ScriptEditorExtension.h
//
// Script からの Editor 拡張の入口 (ISSUE-069)。
//
//   Custom Inspector:
//     class Turret : public IScriptComponent {
//         bool OnInspectorGUI(ScriptEditorGUI& gui) override {
//             gui.DrawDefaultInspector();               // 既定の Inspector も出す (任意)
//             if(gui.Button("Reset")) range = 10.0f;
//             return true;                              // true = Custom Inspector を描いた
//         }
//     };
//
//   メニュー項目 (Editor の "Scripts" メニュー。'/' で入れ子):
//     void ResetScores(ScriptEditorContext& context) { ... }
//     SCRIPT_MENU_ITEM("Tools/Reset Scores", ResetScores)
//
//   Editor ウィンドウ ("Scripts > Windows" から開く。開いている間、毎フレーム呼ばれる):
//     void DrawDebugger(ScriptEditorContext& context) { context.gui.Text("..."); }
//     SCRIPT_EDITOR_WINDOW("Score Debugger", DrawDebugger)
//
// GUI は Engine が ImGui で実装した C ABI の関数表 (ScriptEditorGUIAPI) を呼ぶ。
// Script.dll は ImGui をリンクしない。表は描画の呼び出しの間だけ有効。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "ScriptReflection.h"

struct SceneContext;

class ScriptEditorGUI {
public:
	explicit ScriptEditorGUI(const ScriptEditorGUIAPI* api) : m_api(api && api->IsValid() ? api : nullptr) {}

	bool IsValid() const { return m_api != nullptr; }

	void Text(const char* text) const { if(m_api) m_api->text(m_api->owner, text ? text : ""); }
	void Text(const std::string& text) const { Text(text.c_str()); }
	void TextDisabled(const char* text) const { if(m_api) m_api->textDisabled(m_api->owner, text ? text : ""); }
	void Separator(const char* label = nullptr) const { if(m_api) m_api->separator(m_api->owner, label); }
	void SameLine() const { if(m_api) m_api->sameLine(m_api->owner); }
	void Tooltip(const char* text) const { if(m_api && text) m_api->tooltip(m_api->owner, text); }
	void Log(const char* text) const { if(m_api && text) m_api->log(m_api->owner, text); }
	void Log(const std::string& text) const { Log(text.c_str()); }

	bool Button(const char* label) const { return m_api && m_api->button(m_api->owner, label) != 0; }

	bool Checkbox(const char* label, bool& value) const {
		if(!m_api) return false;
		uint8_t flag = value ? 1 : 0;
		if(!m_api->checkbox(m_api->owner, label, &flag)) return false;
		value = flag != 0;
		return true;
	}

	bool DragFloat(const char* label, float& value, float speed = 0.1f, float min = 0.0f, float max = 0.0f) const {
		return m_api && m_api->dragFloat(m_api->owner, label, &value, 1, speed, min, max) != 0;
	}
	bool DragFloat2(const char* label, Vector2& value, float speed = 0.1f) const {
		return m_api && m_api->dragFloat(m_api->owner, label, value.v, 2, speed, 0.0f, 0.0f) != 0;
	}
	bool DragFloat3(const char* label, Vector3& value, float speed = 0.1f) const {
		return m_api && m_api->dragFloat(m_api->owner, label, value.v, 3, speed, 0.0f, 0.0f) != 0;
	}
	bool DragFloat4(const char* label, Vector4& value, float speed = 0.1f) const {
		return m_api && m_api->dragFloat(m_api->owner, label, &value.x, 4, speed, 0.0f, 0.0f) != 0;
	}
	bool DragInt(const char* label, int& value, float speed = 1.0f, int min = 0, int max = 0) const {
		if(!m_api) return false;
		int32_t temporary = value;
		if(!m_api->dragInt(m_api->owner, label, &temporary, speed, min, max)) return false;
		value = temporary;
		return true;
	}
	bool ColorEdit(const char* label, ScriptColor& color) const {
		return m_api && m_api->colorEdit(m_api->owner, label, &color.r) != 0;
	}
	bool InputText(const char* label, std::string& text, size_t maxLength = 255) const {
		if(!m_api) return false;
		std::vector<char> buffer(maxLength + 1, '\0');
		std::memcpy(buffer.data(), text.data(), (std::min)(text.size(), maxLength));
		if(!m_api->inputText(m_api->owner, label, buffer.data(), buffer.size())) return false;
		text = buffer.data();
		return true;
	}

	bool TreeNode(const char* label) const { return m_api && m_api->treeNode(m_api->owner, label) != 0; }
	void TreePop() const { if(m_api) m_api->treePop(m_api->owner); }

	// Inspector の中だけ: リフレクションしたフィールドを既定の Widget で描く。
	void DrawDefaultInspector() const { if(m_api) m_api->drawDefaultInspector(m_api->owner); }
	bool DrawField(const char* name) const { return m_api && m_api->drawField(m_api->owner, name) != 0; }

private:
	static_assert(sizeof(ScriptColor) == sizeof(float) * 4);
	static_assert(sizeof(Vector4) == sizeof(float) * 4);
	const ScriptEditorGUIAPI* m_api = nullptr;
};

// メニュー項目 / Editor ウィンドウに渡す。scene は Editor で選択中の Scene (無ければ最初の Scene。nullptr もある)。
struct ScriptEditorContext {
	ScriptEditorGUI& gui;
	SceneContext* scene = nullptr;
};

using ScriptEditorCallback = void(*)(ScriptEditorContext&);

struct ScriptEditorItem {
	std::string path;
	ScriptEditorItemKind kind = ScriptEditorItemKind::MenuItem;
	ScriptEditorCallback callback = nullptr;
};

// Script.dll の中の登録表 (DLL ごとに 1 つ。ホットリロードで作り直される)。
class ScriptEditorRegistry {
public:
	static ScriptEditorRegistry& Instance(){
		static ScriptEditorRegistry instance;
		return instance;
	}

	// 同じ path と kind は後のもので置き換える (ヘッダーから複数の翻訳単位に入っても 1 件)。
	void Add(const char* path, ScriptEditorItemKind kind, ScriptEditorCallback callback){
		if(!path || !path[0] || !callback) return;
		for(ScriptEditorItem& item : m_items){
			if(item.path == path && item.kind == kind){
				item.callback = callback;
				return;
			}
		}
		m_items.push_back({ path, kind, callback });
	}

	const std::vector<ScriptEditorItem>& Items() const { return m_items; }

private:
	std::vector<ScriptEditorItem> m_items;
};

#define SCRIPT_EDITOR_CONCAT_INNER(a, b) a##b
#define SCRIPT_EDITOR_CONCAT(a, b) SCRIPT_EDITOR_CONCAT_INNER(a, b)

#define SCRIPT_MENU_ITEM(Path, Function) \
namespace { \
	inline const bool SCRIPT_EDITOR_CONCAT(_scriptMenuItem_, __COUNTER__) = []() { \
		ScriptEditorRegistry::Instance().Add(Path, ScriptEditorItemKind::MenuItem, Function); \
		return true; \
	}(); \
}

#define SCRIPT_EDITOR_WINDOW(Title, Function) \
namespace { \
	inline const bool SCRIPT_EDITOR_CONCAT(_scriptEditorWindow_, __COUNTER__) = []() { \
		ScriptEditorRegistry::Instance().Add(Title, ScriptEditorItemKind::Window, Function); \
		return true; \
	}(); \
}
