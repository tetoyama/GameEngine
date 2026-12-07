// =======================================================================
//
// PhysicsGizmoLines.h
//
// Debug-line gizmos for joints and character controllers (ISSUE-062).
// Backend-free: PhysicSystem::CollectGizmoLines builds them from component
// settings + Transforms (so they also show in Edit mode, before any PxJoint
// exists) and PhysXDebugPass draws them with the PhysX debug lines.
//
// =======================================================================
#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

#include "System/Physic/PhysicsJointTypes.h"

struct PhysicsGizmoLine {
	Vector3  from;
	Vector3  to;
	uint32_t color = 0xFFFFFFFFu;   // 0xAARRGGBB, same packing as PxDebugColor
};

namespace PhysicsGizmo {

constexpr uint32_t kJointColor      = 0xFF33D6FFu;  // cyan: joint frame / link
constexpr uint32_t kJointAxisColor  = 0xFFFFD633u;  // yellow: joint axis
constexpr uint32_t kJointLimitColor = 0xFFFF8C1Au;  // orange: limits
constexpr uint32_t kJointBrokenColor = 0xFFFF3333u; // red: broken joint
constexpr uint32_t kCharacterColor  = 0xFF66FF66u;  // green: grounded character
constexpr uint32_t kCharacterAirColor = 0xFFB0B0FFu; // lilac: airborne character
constexpr int      kCircleSegments  = 24;

inline void Line(std::vector<PhysicsGizmoLine>& out, const Vector3& a, const Vector3& b, uint32_t color){
	out.push_back(PhysicsGizmoLine{ a, b, color });
}

inline void Cross(std::vector<PhysicsGizmoLine>& out, const Vector3& p, float size, uint32_t color){
	Line(out, p - Vector3(size, 0, 0), p + Vector3(size, 0, 0), color);
	Line(out, p - Vector3(0, size, 0), p + Vector3(0, size, 0), color);
	Line(out, p - Vector3(0, 0, size), p + Vector3(0, 0, size), color);
}

// Arc in the plane spanned by unit vectors u (angle 0) and v (angle +90 deg).
inline void Arc(std::vector<PhysicsGizmoLine>& out, const Vector3& center, const Vector3& u, const Vector3& v,
	float radius, float fromRadians, float toRadians, int segments, uint32_t color){
	if(segments < 1) segments = 1;
	Vector3 previous = center + (u * std::cos(fromRadians) + v * std::sin(fromRadians)) * radius;
	for(int i = 1; i <= segments; ++i){
		const float t = fromRadians + (toRadians - fromRadians) * (static_cast<float>(i) / segments);
		const Vector3 next = center + (u * std::cos(t) + v * std::sin(t)) * radius;
		Line(out, previous, next, color);
		previous = next;
	}
}

inline void Circle(std::vector<PhysicsGizmoLine>& out, const Vector3& center, const Vector3& u, const Vector3& v,
	float radius, uint32_t color){
	Arc(out, center, u, v, radius, 0.0f, 2.0f * DirectX::XM_PI, kCircleSegments, color);
}

// frame0: world joint frame on the owning body; anchor1: world anchor on the connected side.
// bodyCenter: the owning body's position (the link line starts there).
inline void AppendJoint(std::vector<PhysicsGizmoLine>& out, const PhysicsJointSettings& s,
	const PhysicsJointPose& frame0, const Vector3& anchor1, const Vector3& bodyCenter, bool broken, float size = 0.25f){
	using namespace PhysicsJointMath;
	const uint32_t main = broken ? kJointBrokenColor : kJointColor;
	const Vector3 anchor0 = frame0.position;
	Line(out, bodyCenter, anchor0, main);
	Cross(out, anchor0, size * 0.4f, main);
	Cross(out, anchor1, size * 0.25f, main);
	Line(out, anchor0, anchor1, broken ? kJointBrokenColor : kJointLimitColor);
	if(broken) return;

	const Vector3 axisX = Rotate(frame0.rotation, Vector3(1, 0, 0));
	const Vector3 axisY = Rotate(frame0.rotation, Vector3(0, 1, 0));
	const Vector3 axisZ = Rotate(frame0.rotation, Vector3(0, 0, 1));
	constexpr float kDegToRad = DirectX::XM_PI / 180.0f;

	switch(s.type){
	case PhysicsJointType::Fixed:
		break;
	case PhysicsJointType::Hinge:
		Line(out, anchor0 - axisX * size * 2.0f, anchor0 + axisX * size * 2.0f, kJointAxisColor);
		if(s.useLimits){
			Arc(out, anchor0, axisY, axisZ, size * 1.5f, s.lowerAngle * kDegToRad, s.upperAngle * kDegToRad,
				12, kJointLimitColor);
			Line(out, anchor0, anchor0 + (axisY * std::cos(s.lowerAngle * kDegToRad) + axisZ * std::sin(s.lowerAngle * kDegToRad)) * size * 1.5f, kJointLimitColor);
			Line(out, anchor0, anchor0 + (axisY * std::cos(s.upperAngle * kDegToRad) + axisZ * std::sin(s.upperAngle * kDegToRad)) * size * 1.5f, kJointLimitColor);
		} else {
			Circle(out, anchor0, axisY, axisZ, size * 1.5f, kJointAxisColor);
		}
		break;
	case PhysicsJointType::Distance:
		// The link line (anchor0 -> anchor1) already shows the rope.
		break;
	case PhysicsJointType::Spherical:
	case PhysicsJointType::D6:
		Line(out, anchor0, anchor0 + axisX * size * 2.0f, kJointAxisColor);
		if(s.useLimits || s.type == PhysicsJointType::D6){
			// Swing cone: four generator lines and the rim (elliptic for Y != Z).
			const float y = s.swingLimitY * kDegToRad;
			const float z = s.swingLimitZ * kDegToRad;
			const float length = size * 1.6f;
			Vector3 previous;
			for(int i = 0; i <= kCircleSegments; ++i){
				const float t = 2.0f * DirectX::XM_PI * i / kCircleSegments;
				// swing about Y tilts toward Z and about Z tilts toward Y
				const Vector3 dir = (axisX * std::cos(z * std::fabs(std::cos(t)) + y * std::fabs(std::sin(t)))
					+ (axisY * std::cos(t) + axisZ * std::sin(t)) *
					std::sin(z * std::fabs(std::cos(t)) + y * std::fabs(std::sin(t)))).normalize();
				const Vector3 p = anchor0 + dir * length;
				if(i > 0) Line(out, previous, p, kJointLimitColor);
				if(i % (kCircleSegments / 4) == 0 && i < kCircleSegments) Line(out, anchor0, p, kJointLimitColor);
				previous = p;
			}
		}
		break;
	}
}

// Wire capsule: two rings and four side lines. center = capsule center, height includes the caps.
inline void AppendCapsule(std::vector<PhysicsGizmoLine>& out, const Vector3& center, float radius, float height,
	uint32_t color){
	const float half = (std::max)(0.0f, height * 0.5f - radius);
	const Vector3 top = center + Vector3(0, half, 0);
	const Vector3 bottom = center - Vector3(0, half, 0);
	const Vector3 x(1, 0, 0), y(0, 1, 0), z(0, 0, 1);
	Circle(out, top, x, z, radius, color);
	Circle(out, bottom, x, z, radius, color);
	Line(out, top + x * radius, bottom + x * radius, color);
	Line(out, top - x * radius, bottom - x * radius, color);
	Line(out, top + z * radius, bottom + z * radius, color);
	Line(out, top - z * radius, bottom - z * radius, color);
	// hemispheres: two half arcs each
	Arc(out, top, x, y, radius, 0.0f, DirectX::XM_PI, 8, color);
	Arc(out, top, z, y, radius, 0.0f, DirectX::XM_PI, 8, color);
	Arc(out, bottom, x, y, radius, DirectX::XM_PI, 2.0f * DirectX::XM_PI, 8, color);
	Arc(out, bottom, z, y, radius, DirectX::XM_PI, 2.0f * DirectX::XM_PI, 8, color);
}

} // namespace PhysicsGizmo
