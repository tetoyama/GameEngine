// =======================================================================
//
// PhysicsJointTypes.h
//
// Backend-free joint and character-controller settings (ISSUE-062).
//
// Everything here depends only on Vector3 / DirectXMath so the rules
// (normalisation, break thresholds, joint frames, distance limits) can be
// smoke tested without PhysX or a SceneContext. PhysicSystem converts the
// results into PxJoint / PxController objects (PhysicsJoints.cpp,
// PhysicsCharacterController.cpp).
//
// Conventions
//   - Angles in settings are degrees; frames use quaternions (x, y, z, w).
//   - A joint's anchor / axis are local to the entity that owns the
//     PhysicsJointComponent and are scaled by its Transform scale, like
//     ColliderShape offsets (PhysX actors carry no scale).
//   - The joint axis is the PhysX joint X axis: the hinge axis, the twist
//     axis of Spherical / D6, and D6 linear X.
//   - connectedEntity is the scene-file entity index (like Transform Parent);
//     0 attaches the joint to the world, and connectedAnchor is then a world
//     position.
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <DirectXMath.h>

#include "Backends/myVector3.h"

//======================================================================
// Joint settings
//======================================================================
enum class PhysicsJointType : uint8_t {
	Fixed,
	Hinge,      // PxRevoluteJoint
	Distance,   // PxDistanceJoint
	Spherical,  // PxSphericalJoint (ball and socket)
	D6          // PxD6Joint (configurable)
};

constexpr int kPhysicsJointTypeCount = 5;

inline const char* PhysicsJointTypeName(PhysicsJointType type) noexcept {
	switch(type){
	case PhysicsJointType::Fixed:     return "Fixed";
	case PhysicsJointType::Hinge:     return "Hinge";
	case PhysicsJointType::Distance:  return "Distance";
	case PhysicsJointType::Spherical: return "Spherical";
	case PhysicsJointType::D6:        return "D6";
	}
	return "Unknown";
}

// Accepts the type name ("Hinge") or its number ("1"). Returns false for anything else.
inline bool TryParsePhysicsJointType(const char* text, PhysicsJointType& out) noexcept {
	if(!text) return false;
	for(int i = 0; i < kPhysicsJointTypeCount; ++i){
		const PhysicsJointType type = static_cast<PhysicsJointType>(i);
		if(std::strcmp(text, PhysicsJointTypeName(type)) == 0){ out = type; return true; }
	}
	if(text[0] >= '0' && text[0] < '0' + kPhysicsJointTypeCount && text[1] == '\0'){
		out = static_cast<PhysicsJointType>(text[0] - '0');
		return true;
	}
	return false;
}

enum class PhysicsD6Motion : uint8_t { Locked, Limited, Free };

// Same order as physx::PxD6Axis.
enum PhysicsD6Axis : uint8_t { D6X, D6Y, D6Z, D6Twist, D6Swing1, D6Swing2, D6AxisCount };

inline const char* PhysicsD6MotionName(PhysicsD6Motion motion) noexcept {
	switch(motion){
	case PhysicsD6Motion::Locked:  return "Locked";
	case PhysicsD6Motion::Limited: return "Limited";
	case PhysicsD6Motion::Free:    return "Free";
	}
	return "Locked";
}

inline const char* PhysicsD6AxisName(int axis) noexcept {
	static const char* names[D6AxisCount] = { "X", "Y", "Z", "Twist", "Swing1", "Swing2" };
	return axis >= 0 && axis < D6AxisCount ? names[axis] : "?";
}

struct PhysicsJointSettings {
	PhysicsJointType type = PhysicsJointType::Hinge;

	// ---- bodies / frames ----
	uint32_t connectedEntity = 0;                  // scene entity index, 0 = world
	Vector3  anchor = Vector3(0.0f, 0.0f, 0.0f);   // local to this entity (scaled)
	Vector3  axis = Vector3(1.0f, 0.0f, 0.0f);     // local joint X axis
	bool     autoConfigureConnectedAnchor = true;  // connected frame = this frame at creation
	Vector3  connectedAnchor = Vector3(0.0f, 0.0f, 0.0f); // local to the connected entity, or world
	bool     enableCollision = false;              // collide the two joined bodies

	// ---- breaking (<= 0 means unbreakable) ----
	float breakForce = 0.0f;   // N
	float breakTorque = 0.0f;  // N*m

	// ---- limits ----
	bool  useLimits = false;
	float lowerAngle = -45.0f;   // deg: Hinge, D6 twist
	float upperAngle = 45.0f;
	float swingLimitY = 45.0f;   // deg: Spherical cone, D6 swing (0..180 exclusive)
	float swingLimitZ = 45.0f;
	float minDistance = 0.0f;    // m: Distance joint
	float maxDistance = 0.0f;    // m: Distance joint, <= 0 = the distance at creation
	float linearLimit = 0.5f;    // m: D6 limited linear axes move within +-linearLimit
	float limitStiffness = 0.0f; // soft limit spring (0 = hard limit)
	float limitDamping = 0.0f;

	// ---- Hinge motor ----
	bool  useMotor = false;
	float motorVelocity = 90.0f;   // deg/s
	float motorForceLimit = 0.0f;  // <= 0 = unlimited
	bool  motorFreeSpin = false;

	// ---- Distance spring (when useSpring the max distance is soft) ----
	bool  useSpring = false;
	float springStiffness = 50.0f;
	float springDamping = 1.0f;

	// ---- D6 ----
	PhysicsD6Motion d6Motion[D6AxisCount] = {
		PhysicsD6Motion::Locked, PhysicsD6Motion::Locked, PhysicsD6Motion::Locked,
		PhysicsD6Motion::Free, PhysicsD6Motion::Free, PhysicsD6Motion::Free };
	float   driveLinearStiffness = 0.0f;   // X/Y/Z drives (0 = off)
	float   driveLinearDamping = 0.0f;
	float   driveAngularStiffness = 0.0f;  // SLERP drive (0 = off)
	float   driveAngularDamping = 0.0f;
	float   driveForceLimit = 0.0f;        // <= 0 = unlimited
	Vector3 driveTargetPosition = Vector3(0.0f, 0.0f, 0.0f); // in the connected joint frame
	Vector3 driveTargetVelocity = Vector3(0.0f, 0.0f, 0.0f);
};

// Fields that define the joint frames / bodies. When these change on a live joint PhysicSystem
// releases and recreates the PxJoint (re-anchoring at the current poses). Every other field
// (limits, motor, drives, break thresholds) is applied to the live joint in place.
inline bool SamePhysicsJointStructure(const PhysicsJointSettings& a, const PhysicsJointSettings& b) noexcept {
	return a.type == b.type && a.connectedEntity == b.connectedEntity &&
		a.anchor == b.anchor && a.axis == b.axis &&
		a.autoConfigureConnectedAnchor == b.autoConfigureConnectedAnchor &&
		a.connectedAnchor == b.connectedAnchor;
}

// Field-wise equality (PhysicSystem re-applies parameters when this turns false).
inline bool SamePhysicsJointSettings(const PhysicsJointSettings& a, const PhysicsJointSettings& b) noexcept {
	for(int i = 0; i < D6AxisCount; ++i) if(a.d6Motion[i] != b.d6Motion[i]) return false;
	return a.type == b.type && a.connectedEntity == b.connectedEntity &&
		a.anchor == b.anchor && a.axis == b.axis &&
		a.autoConfigureConnectedAnchor == b.autoConfigureConnectedAnchor &&
		a.connectedAnchor == b.connectedAnchor && a.enableCollision == b.enableCollision &&
		a.breakForce == b.breakForce && a.breakTorque == b.breakTorque &&
		a.useLimits == b.useLimits && a.lowerAngle == b.lowerAngle && a.upperAngle == b.upperAngle &&
		a.swingLimitY == b.swingLimitY && a.swingLimitZ == b.swingLimitZ &&
		a.minDistance == b.minDistance && a.maxDistance == b.maxDistance && a.linearLimit == b.linearLimit &&
		a.limitStiffness == b.limitStiffness && a.limitDamping == b.limitDamping &&
		a.useMotor == b.useMotor && a.motorVelocity == b.motorVelocity &&
		a.motorForceLimit == b.motorForceLimit && a.motorFreeSpin == b.motorFreeSpin &&
		a.useSpring == b.useSpring && a.springStiffness == b.springStiffness && a.springDamping == b.springDamping &&
		a.driveLinearStiffness == b.driveLinearStiffness && a.driveLinearDamping == b.driveLinearDamping &&
		a.driveAngularStiffness == b.driveAngularStiffness && a.driveAngularDamping == b.driveAngularDamping &&
		a.driveForceLimit == b.driveForceLimit &&
		a.driveTargetPosition == b.driveTargetPosition && a.driveTargetVelocity == b.driveTargetVelocity;
}

// <= 0, NaN or infinity => unbreakable (FLT_MAX, PhysX's default).
inline float ResolveJointBreakThreshold(float value) noexcept {
	return (std::isfinite(value) && value > 0.0f) ? value : FLT_MAX;
}

inline bool IsJointBreakable(const PhysicsJointSettings& s) noexcept {
	return ResolveJointBreakThreshold(s.breakForce) < FLT_MAX ||
		ResolveJointBreakThreshold(s.breakTorque) < FLT_MAX;
}

inline float ResolveDriveForceLimit(float value) noexcept {
	return (std::isfinite(value) && value > 0.0f) ? value : FLT_MAX;
}

// Clamp to what PhysX accepts so a hand-edited scene cannot make joint creation fail:
//   revolute / twist limits within (-360, 360) with lower < upper, cone angles in (0, 180),
//   distances >= 0 with min <= max, springs >= 0, a non-zero axis.
inline void NormalizePhysicsJointSettings(PhysicsJointSettings& s) noexcept {
	const int typeIndex = static_cast<int>(s.type);
	if(typeIndex < 0 || typeIndex >= kPhysicsJointTypeCount) s.type = PhysicsJointType::Hinge;

	auto finiteOr = [](float value, float fallback){ return std::isfinite(value) ? value : fallback; };
	if(!(s.axis.length() > 1.0e-6f)) s.axis = Vector3(1.0f, 0.0f, 0.0f);
	s.axis = s.axis.normalize();

	s.lowerAngle = (std::clamp)(finiteOr(s.lowerAngle, -45.0f), -359.0f, 359.0f);
	s.upperAngle = (std::clamp)(finiteOr(s.upperAngle, 45.0f), -359.0f, 359.0f);
	if(s.lowerAngle > s.upperAngle) std::swap(s.lowerAngle, s.upperAngle);
	if(s.upperAngle - s.lowerAngle < 0.01f) s.upperAngle = s.lowerAngle + 0.01f;

	s.swingLimitY = (std::clamp)(finiteOr(s.swingLimitY, 45.0f), 0.1f, 179.0f);
	s.swingLimitZ = (std::clamp)(finiteOr(s.swingLimitZ, 45.0f), 0.1f, 179.0f);

	s.minDistance = (std::max)(0.0f, finiteOr(s.minDistance, 0.0f));
	s.maxDistance = finiteOr(s.maxDistance, 0.0f);
	if(s.maxDistance > 0.0f && s.maxDistance < s.minDistance) std::swap(s.minDistance, s.maxDistance);
	s.linearLimit = (std::max)(0.0f, finiteOr(s.linearLimit, 0.5f));

	s.limitStiffness = (std::max)(0.0f, finiteOr(s.limitStiffness, 0.0f));
	s.limitDamping = (std::max)(0.0f, finiteOr(s.limitDamping, 0.0f));
	s.springStiffness = (std::max)(0.0f, finiteOr(s.springStiffness, 0.0f));
	s.springDamping = (std::max)(0.0f, finiteOr(s.springDamping, 0.0f));
	s.driveLinearStiffness = (std::max)(0.0f, finiteOr(s.driveLinearStiffness, 0.0f));
	s.driveLinearDamping = (std::max)(0.0f, finiteOr(s.driveLinearDamping, 0.0f));
	s.driveAngularStiffness = (std::max)(0.0f, finiteOr(s.driveAngularStiffness, 0.0f));
	s.driveAngularDamping = (std::max)(0.0f, finiteOr(s.driveAngularDamping, 0.0f));
	s.motorVelocity = finiteOr(s.motorVelocity, 0.0f);
	for(PhysicsD6Motion& motion : s.d6Motion){
		if(static_cast<int>(motion) > static_cast<int>(PhysicsD6Motion::Free)) motion = PhysicsD6Motion::Locked;
	}
}

// Distance joint limits. A non-positive maxDistance takes the anchor distance at creation,
// so "connect these two bodies with a rope as they are placed" needs no number.
struct PhysicsDistanceLimits { float minDistance; float maxDistance; };

inline PhysicsDistanceLimits ResolveDistanceLimits(const PhysicsJointSettings& s, float currentDistance) noexcept {
	PhysicsDistanceLimits limits{ (std::max)(0.0f, s.minDistance), s.maxDistance };
	if(!(limits.maxDistance > 0.0f)) limits.maxDistance = (std::max)(0.0f, currentDistance);
	if(limits.minDistance > limits.maxDistance) limits.minDistance = limits.maxDistance;
	return limits;
}

//======================================================================
// Joint frames (pure math; PhysicSystem converts to PxTransform)
//======================================================================
struct PhysicsJointPose {
	Vector3 position = Vector3(0.0f, 0.0f, 0.0f);
	DirectX::XMFLOAT4 rotation = { 0.0f, 0.0f, 0.0f, 1.0f };
};

namespace PhysicsJointMath {

inline DirectX::XMVECTOR Load(const Vector3& v){ return DirectX::XMVectorSet(v.x, v.y, v.z, 0.0f); }
inline Vector3 Store3(DirectX::FXMVECTOR v){
	DirectX::XMFLOAT3 f; DirectX::XMStoreFloat3(&f, v); return Vector3(f.x, f.y, f.z);
}
inline DirectX::XMFLOAT4 Store4(DirectX::FXMVECTOR v){
	DirectX::XMFLOAT4 f; DirectX::XMStoreFloat4(&f, v); return f;
}

// q * v (rotate v by q).
inline Vector3 Rotate(const DirectX::XMFLOAT4& q, const Vector3& v){
	return Store3(DirectX::XMVector3Rotate(Load(v), DirectX::XMLoadFloat4(&q)));
}

// Hamilton product a * b (apply b first, then a), like PxQuat::operator*.
inline DirectX::XMFLOAT4 Multiply(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b){
	// XMQuaternionMultiply(q1, q2) returns q2 * q1 (q1 applied first).
	return Store4(DirectX::XMQuaternionMultiply(DirectX::XMLoadFloat4(&b), DirectX::XMLoadFloat4(&a)));
}

inline DirectX::XMFLOAT4 Conjugate(const DirectX::XMFLOAT4& q){ return { -q.x, -q.y, -q.z, q.w }; }

inline DirectX::XMFLOAT4 Normalize(const DirectX::XMFLOAT4& q){
	const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
	if(!(len > 1.0e-8f)) return { 0.0f, 0.0f, 0.0f, 1.0f };
	return { q.x / len, q.y / len, q.z / len, q.w / len };
}

// a * b as rigid transforms (b expressed in a's frame).
inline PhysicsJointPose Compose(const PhysicsJointPose& a, const PhysicsJointPose& b){
	PhysicsJointPose out;
	out.position = a.position + Rotate(a.rotation, b.position);
	out.rotation = Normalize(Multiply(a.rotation, b.rotation));
	return out;
}

inline PhysicsJointPose Inverse(const PhysicsJointPose& a){
	PhysicsJointPose out;
	out.rotation = Conjugate(a.rotation);
	out.position = Rotate(out.rotation, -a.position);
	return out;
}

// Shortest rotation taking +X onto `axis` (any perpendicular half turn for -X).
inline DirectX::XMFLOAT4 RotationFromXAxis(const Vector3& axis){
	const Vector3 to = axis.length() > 1.0e-6f ? axis.normalize() : Vector3(1.0f, 0.0f, 0.0f);
	const Vector3 from(1.0f, 0.0f, 0.0f);
	const float d = from.dot(to);
	if(d >= 1.0f - 1.0e-6f) return { 0.0f, 0.0f, 0.0f, 1.0f };
	if(d <= -1.0f + 1.0e-6f) return { 0.0f, 1.0f, 0.0f, 0.0f }; // 180 deg about Y
	const Vector3 c = Vec3Cross(from, to);
	return Normalize({ c.x, c.y, c.z, 1.0f + d });
}

} // namespace PhysicsJointMath

// The two PhysX joint local frames.
struct PhysicsJointFrames {
	PhysicsJointPose local0;   // relative to this entity's actor
	PhysicsJointPose local1;   // relative to the connected actor (or world)
	PhysicsJointPose world0;   // world joint frame on this body at creation
	Vector3 worldAnchor1 = Vector3(0.0f, 0.0f, 0.0f);
};

// body / connected poses are the actor poses (Transform position + rotation, no scale).
// connected == nullptr means the world (identity pose, unit scale).
inline PhysicsJointFrames ComputePhysicsJointFrames(
	const PhysicsJointSettings& s,
	const PhysicsJointPose& body, const Vector3& bodyScale,
	const PhysicsJointPose* connected, const Vector3& connectedScale
){
	using namespace PhysicsJointMath;
	PhysicsJointFrames frames;
	frames.local0.position = s.anchor * bodyScale;
	frames.local0.rotation = RotationFromXAxis(s.axis);
	frames.world0 = Compose(body, frames.local0);

	const PhysicsJointPose world{};
	const PhysicsJointPose& other = connected ? *connected : world;
	const PhysicsJointPose otherInverse = Inverse(other);
	// Keep the joint at rest at creation: the connected frame starts with the same world
	// orientation as frame 0. Distance joints measure anchor to anchor, so auto-configure
	// would collapse them to zero length; they always use connectedAnchor.
	const bool autoAnchor = s.autoConfigureConnectedAnchor && s.type != PhysicsJointType::Distance;
	if(autoAnchor){
		frames.local1 = Compose(otherInverse, frames.world0);
	} else {
		frames.local1.position = connected ? s.connectedAnchor * connectedScale : s.connectedAnchor;
		frames.local1.rotation = Normalize(Multiply(otherInverse.rotation, frames.world0.rotation));
	}
	frames.worldAnchor1 = Compose(other, frames.local1).position;
	return frames;
}

//======================================================================
// Character controller (PxCapsuleController) settings
//======================================================================

// Same bits as physx::PxControllerCollisionFlag.
enum PhysicsCharacterCollisionFlags : uint8_t {
	PhysicsCharacterCollision_None  = 0,
	PhysicsCharacterCollision_Sides = 1u << 0,
	PhysicsCharacterCollision_Above = 1u << 1,
	PhysicsCharacterCollision_Below = 1u << 2,
};

struct CharacterControllerSettings {
	// Capsule in world units (the Transform scale is not applied, so a 0.01-scaled
	// imported model still gets a 1.8 m character). Unity convention: height includes
	// both hemispheres, center is the offset from the Transform position.
	float   radius = 0.4f;
	float   height = 1.8f;
	Vector3 center = Vector3(0.0f, 0.9f, 0.0f);
	float   stepOffset = 0.3f;      // m, highest step climbed without jumping
	float   slopeLimit = 45.0f;     // deg, steeper surfaces are not walkable
	float   skinWidth = 0.02f;      // m, PxController contactOffset
	float   minMoveDistance = 0.0f; // m, moves shorter than this are skipped
	bool    slideOnSteepSlopes = false; // ePREVENT_CLIMBING_AND_FORCE_SLIDING
	uint32_t collisionLayer = 0;    // layer bit of the capsule (0 = Default)
	bool    pushRigidbodies = true;
	float   pushForce = 40.0f;      // N applied to a dynamic body the capsule walks into
	bool    useGravity = true;      // SimpleMove applies PhysicSystem gravity
};

inline void NormalizeCharacterControllerSettings(CharacterControllerSettings& s) noexcept {
	auto finiteOr = [](float value, float fallback){ return std::isfinite(value) ? value : fallback; };
	s.radius = (std::max)(0.01f, finiteOr(s.radius, 0.4f));
	s.height = (std::max)(2.0f * s.radius + 0.01f, finiteOr(s.height, 1.8f));
	s.skinWidth = (std::max)(0.0001f, finiteOr(s.skinWidth, 0.02f));
	// PxControllerDesc::isValid rejects a step offset above the capsule.
	s.stepOffset = (std::clamp)(finiteOr(s.stepOffset, 0.3f), 0.0f, s.height);
	s.slopeLimit = (std::clamp)(finiteOr(s.slopeLimit, 45.0f), 0.0f, 89.0f);
	s.minMoveDistance = (std::max)(0.0f, finiteOr(s.minMoveDistance, 0.0f));
	s.pushForce = (std::max)(0.0f, finiteOr(s.pushForce, 0.0f));
}

// PxCapsuleControllerDesc::height is the cylinder part only.
inline float CharacterCapsuleCylinderHeight(const CharacterControllerSettings& s) noexcept {
	return (std::max)(0.001f, s.height - 2.0f * s.radius);
}

// PxControllerDesc::slopeLimit is a cosine. 0 disables the check in PhysX, so a
// 0 deg limit is clamped just above it rather than meaning "anything goes".
inline float CharacterSlopeLimitCosine(float degrees) noexcept {
	const float clamped = (std::clamp)(degrees, 0.0f, 89.0f);
	return (std::max)(0.0001f, std::cos(clamped * DirectX::XM_PI / 180.0f));
}

// Push direction for a dynamic body the capsule hit while moving along moveDirection.
// Bodies the character stands on (hit from above) are not pushed down into the ground.
inline bool CharacterPushDirection(const Vector3& moveDirection, Vector3& outDirection) noexcept {
	if(moveDirection.y < -0.3f * moveDirection.length()) return false;
	Vector3 horizontal(moveDirection.x, 0.0f, moveDirection.z);
	if(!(horizontal.length() > 1.0e-5f)) return false;
	outDirection = horizontal.normalize();
	return true;
}
