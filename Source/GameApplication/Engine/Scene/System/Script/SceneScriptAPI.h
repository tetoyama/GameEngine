// =======================================================================
//
// SceneScriptAPI.h
//
// Script DLL から Scene の Entity と Component を読み書きする API Table ("engine.scene")。
// Script からは IScriptComponent の FindEntity() / GetComponent<T>() を使う:
//
//   const Entity door = FindEntity("Door");
//   if(auto* transform = GetComponent<TransformComponent>(door)) transform->position.y -= dt;
//
// ComponentRegistry の template は型番号を Engine 側で振るため、DLL からは呼べない。型は type_info で渡す。
// 拡張は末尾への追加だけ。追加したら kTableVersion を上げる。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <typeinfo>

#include "../../Entity/Entity.h"

struct SceneContext;

struct ScriptSceneAPI {
	uint32_t structSize;
	// NameComponent が一致する最初の Entity。無ければ 0。
	uint8_t (*findEntity)(SceneContext* scene, const char* name, Entity* out);
	// その型の Component。無ければ nullptr。Entity や Component の追加・削除で無効になるので保持しない。
	void* (*getComponent)(SceneContext* scene, Entity entity, const std::type_info* type);
	// version 2: 今の Scene をすべて閉じ、path の Scene に切り替える (この Frame の終わりに行う)。ファイルが無ければ 0 で、何も変えない。
	uint8_t (*loadScene)(SceneContext* scene, const char* path);
	// version 3: loadScene と同じ切り替えを、次の Scene を裏で読み終えてから行う。それまで今の Scene は動き続ける。
	uint8_t (*loadSceneInBackground)(SceneContext* scene, const char* path);
	// 0..1。裏で読んでいる Scene が無ければ -1。
	float (*backgroundLoadProgress)(SceneContext* scene);

	static constexpr const char* kTableId = "engine.scene";
	static constexpr uint32_t kTableVersion = 3;

	static const ScriptSceneAPI* Table(); // Engine 側だけ
};
