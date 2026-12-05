// Assembly Arena core (engine independent): part rules, build editor with
// symmetry and undo / redo, structural split, mass properties and capabilities.
#include "Game/AssemblyArena/Core/BuildEditor.h"
#include "Game/AssemblyArena/Core/Capabilities.h"
#include "Game/AssemblyArena/Core/MassProperties.h"
#include "Game/AssemblyArena/Core/PremadeBlueprints.h"
#include "Game/AssemblyArena/Core/StructuralGraph.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

using namespace AssemblyArena;

bool Near(float a, float b, float epsilon = 0.01f) {
	return std::fabs(a - b) <= epsilon;
}

// Every premade part must pass the build rules (ValidateBlueprint re-applies them).
void TestPremadeBlueprintsAreBuildable() {
	for(const Blueprint& source : {MakeScoutBlueprint(), MakeBulwarkBlueprint()}){
		std::vector<std::string> warnings;
		const Blueprint built = ValidateBlueprint(source, &warnings);
		for(const std::string& warning : warnings) std::printf("%s: %s\n", source.name.c_str(), warning.c_str());
		std::fflush(stdout);
		assert(warnings.empty());
		assert(built.parts.size() == source.parts.size());
	}
	// A floating part and a second cockpit are dropped with a reason.
	Blueprint broken = MakeScoutBlueprint();
	broken.parts.push_back({PartType::Frame, {0, 6, 0}, 0});
	broken.parts.push_back({PartType::Cockpit, {0, 2, 0}, 0});
	std::vector<std::string> warnings;
	const Blueprint repaired = ValidateBlueprint(broken, &warnings);
	assert(repaired.parts.size() == 32 && warnings.size() == 2);
	const Blueprint scout = MakeScoutBlueprint();
	assert(scout.parts.size() == 32);
	assert(MakeBulwarkBlueprint().parts.size() == 27);
}

void TestMassAndCapabilities() {
	const Blueprint scout = MakeScoutBlueprint();
	const MassProperties mass = ComputeMassProperties(scout.parts);
	assert(Near(mass.mass, 600.0f));
	assert(Near(mass.centerOfMass.x, 0.0f, 1e-4f));      // left-right symmetric
	assert(mass.centerOfMass.y > 0.5f && mass.centerOfMass.y < 0.75f);
	for(int i = 0; i < 3; ++i){
		assert(mass.inertia[i][i] > 0.0f);
		for(int j = 0; j < 3; ++j) assert(Near(mass.inertia[i][j], mass.inertia[j][i], 1e-3f));
	}

	const Capabilities caps = ComputeCapabilities(scout);
	assert(caps.hasCockpit && caps.wheels == 4 && caps.cannons == 2 && caps.thrusters == 2);
	assert(Near(caps.topSpeed, std::sqrt(4.0f * VehicleTuning::WheelDriveForce / VehicleTuning::DragCoefficient)));
	assert(caps.CanDrive() && caps.CanFire());

	// One wheel fewer: less drive force, lower top speed.
	Construct construct = Construct::FromBlueprint(scout);
	const int wheelIndex = construct.IndexAt({-2, 1, 2});
	assert(wheelIndex >= 0);
	construct.RemoveParts({construct.Parts()[static_cast<size_t>(wheelIndex)].id});
	const Capabilities fewer = ComputeCapabilities(construct, ComputeMassProperties(construct.Parts()));
	assert(fewer.wheels == 3 && fewer.topSpeed < caps.topSpeed);
}

void TestPlacementReasons() {
	BuildEditor editor(MakeScoutBlueprint());
	const size_t start = editor.GetBlueprint().parts.size();

	// Symmetric wheel pair: one command, two parts.
	PlacementCheck check = editor.Place({PartType::Wheel, {-2, 1, 0}, 3}, true);
	assert(check.ok);
	assert(editor.GetBlueprint().parts.size() == start + 2);
	const int mirror = editor.GetBlueprint().FindIndex({2, 1, 0});
	assert(mirror >= 0 && editor.GetBlueprint().parts[static_cast<size_t>(mirror)].rotation == 1);

	assert(editor.Place({PartType::Frame, {0, 1, 0}, 0}, false).error == PlacementError::Occupied);
	assert(editor.Place({PartType::Frame, {0, 5, 0}, 0}, false).error == PlacementError::NotAttached);
	assert(editor.Place({PartType::Frame, {9, 1, 0}, 0}, false).error == PlacementError::OutOfBounds);
	assert(editor.Place({PartType::Cockpit, {0, 2, 0}, 0}, false).error == PlacementError::CockpitLimit);
	assert(editor.Place({PartType::Wheel, {0, 1, -4}, 0}, false).error == PlacementError::WheelOrientation);
	// A frame in front of the left cannon's muzzle.
	check = editor.Place({PartType::Frame, {-1, 2, 2}, 0}, false);
	assert(check.error == PlacementError::BlocksClearance);
	assert(check.reason.find("Pulse Cannon") != std::string::npos);
	// A cannon between the two cannons, aimed sideways into the right one.
	check = editor.Place({PartType::Cannon, {0, 2, 1}, 1}, false);
	assert(check.error == PlacementError::ClearanceBlocked && check.reason == "muzzle blocked");

	assert(editor.Remove({0, 1, 0}, false).error == PlacementError::CockpitRemoval);
	check = editor.Remove({-1, 1, 2}, false);      // holds the front-left wheel
	assert(check.error == PlacementError::WouldDetach && check.reason == "would detach 1 part");

	// Undo / redo restore the same blueprint.
	const size_t withWheels = editor.GetBlueprint().parts.size();
	assert(editor.Undo() == "place wheel");
	assert(editor.GetBlueprint().parts.size() == start);
	assert(editor.Redo() == "place wheel");
	assert(editor.GetBlueprint().parts.size() == withWheels);
	assert(editor.Remove({2, 1, 0}, true).ok);        // symmetric removal
	assert(editor.GetBlueprint().parts.size() == start);
	assert(editor.Undo() == "remove wheel");
	assert(editor.GetBlueprint().parts.size() == withWheels);
	assert(editor.UndoDepth() == 1 && editor.RedoDepth() == 1);

	// Empty blueprint: the cockpit comes first.
	BuildEditor empty(Blueprint{});
	assert(empty.Place({PartType::Frame, {0, 1, 0}, 0}, false).error == PlacementError::NeedsCockpit);
	assert(empty.Place({PartType::Cockpit, {0, 1, 0}, 0}, true).ok);
	assert(empty.GetBlueprint().parts.size() == 1);
}

void TestNeckSplitsThePod() {
	Construct dummy = Construct::FromBlueprint(MakeBulwarkBlueprint());
	const uint32_t revision = dummy.Revision();
	std::vector<uint32_t> destroyed;
	for(int x = -1; x <= 1; ++x){
		const int index = dummy.IndexAt({x, 2, 0});
		assert(index >= 0);
		const uint32_t id = dummy.Parts()[static_cast<size_t>(index)].id;
		assert(!dummy.ApplyDamage(id, 30.0f));
		assert(dummy.ApplyDamage(id, 100.0f));      // reaches zero with this hit
		assert(!dummy.ApplyDamage(id, 10.0f));      // already destroyed
		destroyed.push_back(id);
	}
	assert(dummy.Revision() == revision);           // damage alone is not a structural change
	dummy.RemoveParts(destroyed);
	assert(dummy.Revision() == revision + 1);

	const SplitPlan plan = PlanSplit(dummy);
	assert(plan.HasSplit());
	assert(plan.detached.size() == 1 && plan.detached[0].size() == 10);
	assert(plan.kept.size() == 14);

	std::vector<ConstructPart> podParts;
	for(uint32_t id : plan.detached[0]) podParts.push_back(*dummy.FindById(id));
	const Construct pod = Construct::FromParts(podParts, dummy.NextId());
	assert(!pod.HasCockpit());
	const Capabilities podCaps = ComputeCapabilities(pod, ComputeMassProperties(pod.Parts()));
	assert(!podCaps.CanDrive() && Near(podCaps.mass, 400.0f));

	const Construct base = Construct::FromParts([&]{
		std::vector<ConstructPart> parts;
		for(uint32_t id : plan.kept) parts.push_back(*dummy.FindById(id));
		return parts;
	}(), dummy.NextId());
	assert(base.HasCockpit() && base.CountType(PartType::Wheel) == 4);
}

void TestCockpitLossKeepsLargestPiece() {
	Construct scout = Construct::FromBlueprint(MakeScoutBlueprint());
	scout.RemoveParts({scout.Cockpit()->id});
	const SplitPlan plan = PlanSplit(scout);
	// The chassis stays in one piece around the hole; nothing breaks away.
	assert(!plan.HasSplit());
	assert(plan.kept.size() == 31);
}

void TestMirrorHelpers() {
	assert(MirrorRotationX(1) == 3 && MirrorRotationX(3) == 1 && MirrorRotationX(0) == 0 && MirrorRotationX(2) == 2);
	const PartPlacement mirrored = MirrorPlacement({PartType::Thruster, {2, 1, -3}, 1});
	assert(mirrored.cell == (Int3{-2, 1, -3}) && mirrored.rotation == 3);
	assert(FacingDirection(1) == (Int3{1, 0, 0}));
	assert(CellKey({1, 2, 3}) != CellKey({3, 2, 1}));
}

} // namespace

int main() {
	TestPremadeBlueprintsAreBuildable();
	TestMassAndCapabilities();
	TestPlacementReasons();
	TestNeckSplitsThePod();
	TestCockpitLossKeepsLargestPiece();
	TestMirrorHelpers();
	std::printf("AssemblyArenaCoreSmokeTest passed\n");
	return 0;
}
