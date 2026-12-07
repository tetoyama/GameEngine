// Physics joint / character controller settings contract (ISSUE-062).
//
// Regressions this catches:
//   - a joint created with frames that are not at rest (bodies snap together on the
//     first step) because anchor scale, axis rotation or the connected frame is wrong;
//   - "0 = unbreakable" turning into "breaks immediately" (PhysX treats 0 as a threshold);
//   - hand-edited scenes producing limits PhysX rejects (lower > upper, cone >= 180 deg);
//   - a distance joint auto-configured to zero length;
//   - capsule settings PxControllerDesc::isValid() rejects (step offset above the capsule,
//     height below two radii) and a slope limit cosine of 0 (PhysX: "no limit");
//   - the character pushing the body it stands on into the ground.
#include <cassert>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <vector>

#include "Engine/Scene/System/Physic/PhysicsJointTypes.h"
#include "Engine/Scene/System/Physic/PhysicsGizmoLines.h"

namespace {

bool Near(float a, float b, float eps = 1.0e-4f){ return std::fabs(a - b) <= eps; }
bool Near(const Vector3& a, const Vector3& b, float eps = 1.0e-4f){
	return Near(a.x, b.x, eps) && Near(a.y, b.y, eps) && Near(a.z, b.z, eps);
}
bool SameRotation(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b){
	const float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
	return std::fabs(std::fabs(dot) - 1.0f) < 1.0e-4f;
}
DirectX::XMFLOAT4 AxisAngle(const Vector3& axis, float radians){
	const Vector3 n = axis.normalize();
	const float s = std::sin(radians * 0.5f);
	return { n.x * s, n.y * s, n.z * s, std::cos(radians * 0.5f) };
}

void TypeNamesRoundTrip(){
	for(int i = 0; i < kPhysicsJointTypeCount; ++i){
		const PhysicsJointType type = static_cast<PhysicsJointType>(i);
		PhysicsJointType parsed = PhysicsJointType::Fixed;
		assert(TryParsePhysicsJointType(PhysicsJointTypeName(type), parsed));
		assert(parsed == type);
	}
	PhysicsJointType parsed = PhysicsJointType::Fixed;
	assert(TryParsePhysicsJointType("3", parsed) && parsed == PhysicsJointType::Spherical);
	assert(!TryParsePhysicsJointType("Slider", parsed));
	assert(!TryParsePhysicsJointType("7", parsed));
	assert(!TryParsePhysicsJointType(nullptr, parsed));
}

void BreakThresholds(){
	assert(ResolveJointBreakThreshold(0.0f) == FLT_MAX);
	assert(ResolveJointBreakThreshold(-5.0f) == FLT_MAX);
	assert(ResolveJointBreakThreshold(std::nanf("")) == FLT_MAX);
	assert(ResolveJointBreakThreshold(INFINITY) == FLT_MAX);
	assert(ResolveJointBreakThreshold(120.0f) == 120.0f);

	PhysicsJointSettings s;
	assert(!IsJointBreakable(s));
	s.breakTorque = 3.0f;
	assert(IsJointBreakable(s));
	assert(ResolveDriveForceLimit(0.0f) == FLT_MAX);
	assert(ResolveDriveForceLimit(10.0f) == 10.0f);
}

void NormalizationKeepsPhysXHappy(){
	PhysicsJointSettings s;
	s.type = static_cast<PhysicsJointType>(42);
	s.axis = Vector3(0, 0, 0);
	s.lowerAngle = 80.0f;
	s.upperAngle = -30.0f;
	s.swingLimitY = 400.0f;
	s.swingLimitZ = -3.0f;
	s.minDistance = 3.0f;
	s.maxDistance = 1.0f;
	s.springStiffness = -1.0f;
	s.d6Motion[D6Twist] = static_cast<PhysicsD6Motion>(9);
	NormalizePhysicsJointSettings(s);
	assert(s.type == PhysicsJointType::Hinge);
	assert(Near(s.axis, Vector3(1, 0, 0)));
	assert(s.lowerAngle == -30.0f && s.upperAngle == 80.0f);
	assert(s.swingLimitY < 180.0f && s.swingLimitZ > 0.0f);
	assert(s.minDistance == 1.0f && s.maxDistance == 3.0f);
	assert(s.springStiffness == 0.0f);
	assert(s.d6Motion[D6Twist] == PhysicsD6Motion::Locked);

	PhysicsJointSettings axis;
	axis.axis = Vector3(0, 0, 5);
	NormalizePhysicsJointSettings(axis);
	assert(Near(axis.axis, Vector3(0, 0, 1)));

	// Equal limits get a minimal range instead of an invalid (lower == upper) pair.
	PhysicsJointSettings equal;
	equal.lowerAngle = equal.upperAngle = 10.0f;
	NormalizePhysicsJointSettings(equal);
	assert(equal.upperAngle > equal.lowerAngle);
}

void DistanceLimits(){
	PhysicsJointSettings s;
	s.type = PhysicsJointType::Distance;
	PhysicsDistanceLimits limits = ResolveDistanceLimits(s, 2.5f);
	assert(limits.maxDistance == 2.5f && limits.minDistance == 0.0f);   // max 0 = as placed
	s.maxDistance = 1.5f;
	s.minDistance = 0.5f;
	limits = ResolveDistanceLimits(s, 2.5f);
	assert(limits.maxDistance == 1.5f && limits.minDistance == 0.5f);
	s.maxDistance = 0.0f;
	s.minDistance = 4.0f;
	limits = ResolveDistanceLimits(s, 2.0f);
	assert(limits.minDistance <= limits.maxDistance);
}

void AxisRotation(){
	using namespace PhysicsJointMath;
	const Vector3 axes[] = { Vector3(1, 0, 0), Vector3(0, 1, 0), Vector3(0, 0, 1), Vector3(-1, 0, 0),
		Vector3(0, -1, 0), Vector3(1, 1, 0).normalize(), Vector3(0.3f, -0.2f, 0.9f).normalize() };
	for(const Vector3& axis : axes){
		const Vector3 mapped = Rotate(RotationFromXAxis(axis), Vector3(1, 0, 0));
		assert(Near(mapped, axis));
	}
}

void FramesAreAtRest(){
	using namespace PhysicsJointMath;
	PhysicsJointSettings s;
	s.type = PhysicsJointType::Hinge;
	s.anchor = Vector3(0.0f, 1.0f, 0.0f);
	s.axis = Vector3(0.0f, 0.0f, 1.0f);

	PhysicsJointPose body;
	body.position = Vector3(1.0f, 2.0f, 3.0f);
	body.rotation = AxisAngle(Vector3(0, 1, 0), DirectX::XM_PIDIV2);
	const Vector3 scale(2.0f, 2.0f, 2.0f);

	// World joint, auto-configured: both frames coincide in world space.
	PhysicsJointFrames world = ComputePhysicsJointFrames(s, body, scale, nullptr, Vector3(1, 1, 1));
	assert(Near(world.local0.position, Vector3(0.0f, 2.0f, 0.0f)));            // anchor * scale
	assert(Near(world.world0.position, Vector3(1.0f, 4.0f, 3.0f)));
	assert(Near(world.worldAnchor1, world.world0.position));
	assert(Near(world.local1.position, world.world0.position));                // world frame = local1
	assert(SameRotation(world.local1.rotation, world.world0.rotation));
	// The hinge axis (joint X) is the body's local Z, rotated by the body.
	assert(Near(Rotate(world.world0.rotation, Vector3(1, 0, 0)), Rotate(body.rotation, Vector3(0, 0, 1))));

	// Connected body, auto-configured: frame 1 expressed in the connected body is the same world frame.
	PhysicsJointPose other;
	other.position = Vector3(-2.0f, 0.5f, 1.0f);
	other.rotation = AxisAngle(Vector3(1, 0, 1), 0.7f);
	const PhysicsJointFrames connected = ComputePhysicsJointFrames(s, body, scale, &other, Vector3(3, 3, 3));
	const PhysicsJointPose back = Compose(other, connected.local1);
	assert(Near(back.position, connected.world0.position));
	assert(SameRotation(back.rotation, connected.world0.rotation));
	assert(Near(connected.worldAnchor1, connected.world0.position));

	// Manual connected anchor: local to the connected body and scaled by it.
	s.autoConfigureConnectedAnchor = false;
	s.connectedAnchor = Vector3(0.0f, 0.0f, 1.0f);
	const PhysicsJointFrames manual = ComputePhysicsJointFrames(s, body, scale, &other, Vector3(3, 3, 3));
	assert(Near(manual.local1.position, Vector3(0.0f, 0.0f, 3.0f)));
	assert(SameRotation(Compose(other, manual.local1).rotation, manual.world0.rotation));

	// Without a connected body the manual anchor is a world position.
	const PhysicsJointFrames manualWorld = ComputePhysicsJointFrames(s, body, scale, nullptr, Vector3(1, 1, 1));
	assert(Near(manualWorld.worldAnchor1, Vector3(0.0f, 0.0f, 1.0f)));

	// Distance joints never auto-configure (that would be a zero-length rope).
	PhysicsJointSettings rope;
	rope.type = PhysicsJointType::Distance;
	rope.connectedAnchor = Vector3(0.0f, 5.0f, 0.0f);
	const PhysicsJointFrames ropeFrames = ComputePhysicsJointFrames(rope, body, scale, nullptr, Vector3(1, 1, 1));
	assert(Near(ropeFrames.worldAnchor1, Vector3(0.0f, 5.0f, 0.0f)));
	assert((ropeFrames.world0.position - ropeFrames.worldAnchor1).length() > 1.0f);
}

void StructureVersusParameters(){
	PhysicsJointSettings a;
	PhysicsJointSettings b = a;
	assert(SamePhysicsJointSettings(a, b) && SamePhysicsJointStructure(a, b));
	b.motorVelocity = 10.0f;          // live parameter: re-apply, keep the joint
	assert(!SamePhysicsJointSettings(a, b) && SamePhysicsJointStructure(a, b));
	b = a;
	b.d6Motion[D6Y] = PhysicsD6Motion::Free;
	assert(!SamePhysicsJointSettings(a, b) && SamePhysicsJointStructure(a, b));
	b = a;
	b.anchor = Vector3(0.0f, 0.1f, 0.0f); // frames change: rebuild
	assert(!SamePhysicsJointStructure(a, b));
	b = a;
	b.connectedEntity = 7;
	assert(!SamePhysicsJointStructure(a, b));
}

void CharacterSettings(){
	CharacterControllerSettings s;
	s.radius = 0.5f;
	s.height = 0.4f;          // below two radii
	s.stepOffset = 5.0f;      // above the capsule
	s.slopeLimit = 120.0f;
	s.skinWidth = 0.0f;
	s.pushForce = -3.0f;
	NormalizeCharacterControllerSettings(s);
	assert(s.height > 2.0f * s.radius);
	assert(s.stepOffset <= s.height);
	assert(s.slopeLimit <= 89.0f);
	assert(s.skinWidth > 0.0f);
	assert(s.pushForce == 0.0f);
	assert(CharacterCapsuleCylinderHeight(s) > 0.0f);

	CharacterControllerSettings unity;
	unity.radius = 0.5f;
	unity.height = 2.0f;
	assert(Near(CharacterCapsuleCylinderHeight(unity), 1.0f));

	assert(Near(CharacterSlopeLimitCosine(45.0f), std::sqrt(0.5f)));
	assert(Near(CharacterSlopeLimitCosine(0.0f), 1.0f));
	assert(CharacterSlopeLimitCosine(90.0f) > 0.0f);   // never 0 ("no limit" in PhysX)

	Vector3 push;
	assert(CharacterPushDirection(Vector3(2.0f, 0.0f, 0.0f), push) && Near(push, Vector3(1, 0, 0)));
	assert(CharacterPushDirection(Vector3(1.0f, 0.2f, 1.0f), push) && Near(push.y, 0.0f));
	assert(!CharacterPushDirection(Vector3(0.1f, -1.0f, 0.0f), push));   // standing on it
	assert(!CharacterPushDirection(Vector3(0.0f, 1.0f, 0.0f), push));    // straight up
}

void Gizmos(){
	std::vector<PhysicsGizmoLine> lines;
	PhysicsGizmo::AppendCapsule(lines, Vector3(0, 1, 0), 0.4f, 1.8f, PhysicsGizmo::kCharacterColor);
	assert(lines.size() == 2u * PhysicsGizmo::kCircleSegments + 4u + 4u * 8u);
	// Rings sit at center +- (height / 2 - radius).
	assert(Near(lines.front().from.y, 1.0f + 0.5f));

	PhysicsJointSettings hinge;
	hinge.type = PhysicsJointType::Hinge;
	hinge.useLimits = true;
	PhysicsJointPose frame;
	frame.position = Vector3(0, 2, 0);
	lines.clear();
	PhysicsGizmo::AppendJoint(lines, hinge, frame, Vector3(0, 2, 0), Vector3(0, 0, 0), false);
	const size_t intact = lines.size();
	assert(intact > 8u);
	bool hasLimitColor = false;
	for(const PhysicsGizmoLine& line : lines) hasLimitColor |= line.color == PhysicsGizmo::kJointLimitColor;
	assert(hasLimitColor);

	lines.clear();
	PhysicsGizmo::AppendJoint(lines, hinge, frame, Vector3(0, 2, 0), Vector3(0, 0, 0), true);
	assert(lines.size() < intact);
	for(const PhysicsGizmoLine& line : lines) assert(line.color == PhysicsGizmo::kJointBrokenColor);

	PhysicsJointSettings cone;
	cone.type = PhysicsJointType::Spherical;
	cone.useLimits = true;
	lines.clear();
	PhysicsGizmo::AppendJoint(lines, cone, frame, Vector3(0, 1, 0), Vector3(0, 0, 0), false);
	for(const PhysicsGizmoLine& line : lines){
		assert(std::isfinite(line.from.x) && std::isfinite(line.to.y));
	}
}

} // namespace

int main(){
	TypeNamesRoundTrip();
	BreakThresholds();
	NormalizationKeepsPhysXHappy();
	DistanceLimits();
	AxisRotation();
	FramesAreAtRest();
	StructureVersusParameters();
	CharacterSettings();
	Gizmos();
	std::puts("PhysicsJointSmokeTest: OK");
	return 0;
}
