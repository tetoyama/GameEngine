// =======================================================================
//
// SequenceSystem.h
//
// SequenceComponent (タイムライン) の再生と、Editor での下見。
//
// =======================================================================
#pragma once

#include "Entity/Entity.h"
#include "Interface/ISystem.h"
#include "Scene/System/Animation/SequenceMath.h"

struct SceneManagerContext;
struct SceneContext;
struct SequenceComponent;
struct SequenceTrack;
enum class SequenceProperty : uint8_t;

class SequenceSystem : public ISystem {
public:
	explicit SequenceSystem(SceneManagerContext* context) : m_context(context) {}
	const char* GetSystemName() const override { return "SequenceSystem"; }
	void RegisterTasks(SystemScheduleBuilder& builder) override;

private:
	void Update(float deltaTime);
	SceneManagerContext* m_context;
};

namespace sequence {

// target が空なら owner。owner の子孫、次に Scene 全体から探す。
Entity FindTarget(SceneContext* context, Entity owner, const std::string& target);
bool ReadProperty(SceneContext* context, Entity entity, SequenceProperty property, Value& out);
bool WriteProperty(SceneContext* context, Entity entity, SequenceProperty property, const Value& value);
Value Resolve(const SequenceTrack& track, float time);

// 停止中に、ある時刻の姿を画面へ出す。動かした値は End で元へ戻す。
// 保存・再生の開始・Scene の破棄でも必ず戻すので、下見の姿がファイルに残ることはない。
namespace preview {
void Show(SceneContext* context, Entity owner, SequenceComponent& component, float time);
void KeepAlive();                    // Inspector が毎 Frame 呼ぶ。呼ばれなくなったら自動で戻す
void End();
bool Active();
}

} // namespace sequence
