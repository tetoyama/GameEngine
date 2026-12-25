#include "ParkourSpot.h"

#include "Scene/Component/transformComponent.h"

#include <algorithm>

namespace {
std::vector<const ParkourSpot*>& Spots(){
	static std::vector<const ParkourSpot*> spots;
	return spots;
}
}

const std::vector<const ParkourSpot*>& ParkourSpot::All(){ return Spots(); }

ParkourSpot::~ParkourSpot(){ std::erase(Spots(), this); }

void ParkourSpot::OnStart(){
	m_kind = kind == "verticalPole" ? Kind::VerticalPole : kind == "rail" ? Kind::Rail : kind == "anchor" ? Kind::Anchor : Kind::Pole;
	Build();
	if(std::find(Spots().begin(), Spots().end(), this) == Spots().end()) Spots().push_back(this);
}

void ParkourSpot::OnUpdate(float){ Build(); }      // 動く棒にも付いていける

void ParkourSpot::Build(){
	const auto* transform = GetComponent<TransformComponent>();
	if(!transform) return;
	const Vector3 right = transform->right(), up = transform->up(), front = transform->front(), at = transform->position;
	m_line.clear();
	if(m_kind == Kind::Anchor){ m_line.push_back(at); return; }
	if(m_kind == Kind::Rail && points.size() > 1){
		for(const Vector3& point : points) m_line.push_back(at + right * point.x + up * point.y + front * point.z);
		return;
	}
	const Vector3 half = (m_kind == Kind::VerticalPole ? up : right) * (length * 0.5f);
	m_line = {at - half, at + half};
}
