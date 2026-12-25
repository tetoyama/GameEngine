#include "WalkAnimator.h"

#include "Scene/Component/transformComponent.h"

#include <algorithm>
#include <cmath>

void WalkAnimator::OnStart(){
	if(const auto* transform = GetComponent<TransformComponent>()) m_last = transform->position;
}

void WalkAnimator::OnUpdate(float dt){
	auto* transform = GetComponent<TransformComponent>();
	if(!transform || dt <= 0.0f) return;
	const float dx = transform->position.x - m_last.x, dz = transform->position.z - m_last.z;
	m_last = transform->position;
	const float speed = std::hypot(dx, dz) / dt;
	const bool teleported = speed > runSpeed * 5.0f;
	const float follow = 1.0f - std::exp(-turnRate * dt);
	m_speed += ((teleported ? 0.0f : speed) - m_speed) * follow;
	SetAnimatorFloat("Speed", (std::min)(m_speed / runSpeed, 1.0f));
	if(speed > 0.2f && !teleported){
		const float current = transform->GetRotationEuler().y;
		const float turn = std::remainder(std::atan2(dx, dz) - current, 6.2831853f);
		transform->SetRotationEuler(Vector3(0.0f, current + turn * follow, 0.0f));
	}
}
