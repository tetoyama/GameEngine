#include "ReflectionShowcase.h"

#include "Scene/scene.h"
#include "Scene/Registry/entityRegistry.h"

#include <string>

bool ReflectionShowcase::OnInspectorGUI(ScriptEditorGUI& gui){
	gui.DrawDefaultInspector();

	gui.Separator("Showcase Tools");
	gui.TextDisabled(("Updates since start: " + std::to_string(internalCounter)).c_str());
	if(gui.Button("Add Waypoint At Offset")){
		waypoints.push_back(offset);
	}
	gui.Tooltip("Appends the current Offset to Waypoints");
	gui.SameLine();
	if(gui.Button("Reset Showcase")){
		speed = 3.5f;
		lives = 3;
		mode = ShowcaseMode::Patrol;
		waypoints.clear();
	}
	return true;
}

void ReflectionShowcase::OnStart(){
	internalCounter = 0;
}

void ReflectionShowcase::OnUpdate(float){
	++internalCounter;
}

namespace {

// Scripts > Showcase > Log Entity Count
void LogEntityCount(ScriptEditorContext& context){
	const size_t count = context.scene && context.scene->entity
		? context.scene->entity->GetAliveCount()
		: 0;
	context.gui.Log("ReflectionShowcase: entities in scene = " + std::to_string(count));
}

// Scripts > Windows > Reflection Showcase
void DrawShowcaseWindow(ScriptEditorContext& context){
	static float previewSpeed = 3.5f;
	static ScriptColor previewColor(1.0f, 0.5f, 0.0f, 1.0f);
	static std::string note = "Script editor window";

	context.gui.Text("Editor window registered by Script.dll (ISSUE-069).");
	context.gui.DragFloat("Preview Speed", previewSpeed, 0.1f, 0.0f, 20.0f);
	context.gui.ColorEdit("Preview Color", previewColor);
	context.gui.InputText("Note", note);
	if(context.gui.Button("Log Note")){
		context.gui.Log("ReflectionShowcase: " + note);
	}
}

} // namespace

SCRIPT_MENU_ITEM("Showcase/Log Entity Count", LogEntityCount)
SCRIPT_EDITOR_WINDOW("Reflection Showcase", DrawShowcaseWindow)
