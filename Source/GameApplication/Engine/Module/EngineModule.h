// =======================================================================
//
// EngineModule.h
//
// Projectごとに有効/無効を切り替えられる Engine Module の契約。
// Roadmap R1 (Optional Module Lifecycle / Capability / Dependency Validation)
// の最初の実装単位。
//
// - Moduleは EngineContext へ Service を登録する唯一の窓口になる。
// - 有効なModuleは ProjectManifest::modules で決まる。
// - required=true のModule (Window, Graphics, Scene など) は無効化できない。
// - 依存は id で宣言し、ModuleRegistry が順序解決と循環検出を行う。
//
// 実装: ModuleRegistry.h/.cpp, BuiltinModules.cpp (engine-modules 担当セッション)
//
// =======================================================================
#pragma once

#include <string>
#include <vector>

class EngineContext;

namespace module {

enum class ModuleCategory {
	Core,      // 常に必要な基盤 (Window, Graphics, Scene...)
	Feature,   // Optional Engine機能 (Physics, Audio, Effekseer, LLM...)
	Editor,    // Editorビルドでのみ意味を持つ (AgentOS, Profiler...)
	Game,      // Game固有Module (ElemenTactics, Platformer...)
};

struct ModuleDescriptor {
	// 安定ID。manifestに保存されるので変更しない。例: "engine.physics.physx"
	std::string id;
	std::string displayName;
	std::string version;
	std::string description;
	ModuleCategory category = ModuleCategory::Feature;

	// trueならmanifestに関係なく常に有効。
	bool required = false;
	// 新規Project作成時の既定値。
	bool enabledByDefault = true;

	// 依存Module id。登録はこれらの後に行われ、Shutdownは逆順になる。
	std::vector<std::string> dependencies;
	// このModuleが提供する能力タグ (例: "physics", "audio", "llm")。
	std::vector<std::string> capabilities;
};

class IEngineModule {
public:
	virtual ~IEngineModule() = default;

	virtual const ModuleDescriptor& Descriptor() const = 0;

	// EngineContextへServiceを登録する。依存Moduleの登録は完了済み。
	// 失敗時はfalseを返し、起動を中止する。
	virtual bool RegisterServices(EngineContext& context) = 0;
};

} // namespace module
