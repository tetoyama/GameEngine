#include "PoseAdjust.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "DebugTools/debugSystem.h"
#include "Resources/Data/modelData.h"
#include "Scene/Component/modelRendererComponent.h"
#include "Scene/Component/poseAdjustComponent.h"
#include "Scene/System/Animation/PoseTransforms.h"

namespace {

using footik::Q;
using footik::V3;

void Collect(const ModelData& model, const aiNode* node, int parent, PoseAdjustComponent& adjust){
	const int index = posetools::IndexOf(model, node);
	if(index >= 0 && static_cast<size_t>(index) < adjust.parents.size()){
		adjust.order.push_back(index);
		adjust.parents[index] = parent;
		if(!posetools::IsHelper(node)) parent = index;
	}
	for(unsigned int i = 0; i < node->mNumChildren; ++i) Collect(model, node->mChildren[i], parent, adjust);
}

// 骨の番号を覚える。モデルか名前が変わった時だけ。
void Resolve(const ModelData& model, PoseAdjustComponent& adjust, const std::string& label, DebugLogService* debug){
	std::string names;
	for(const auto& turn : adjust.turns) names += turn.bone + "|";
	for(const auto& reach : adjust.reaches) names += reach.bone + "|";
	for(const auto& part : adjust.keepOut) names += part.bone + "|";
	names += adjust.sway.bone + "|" + adjust.sway.body;
	if(adjust.model == &model && adjust.resolvedNames == names && adjust.parents.size() == model.m_Bones.size()) return;
	if(adjust.model != &model || adjust.parents.size() != model.m_Bones.size()){
		adjust.order.clear();
		adjust.parents.assign(model.m_Bones.size(), -1);
		Collect(model, model.AiScene->mRootNode, -1, adjust);
	}
	adjust.model = &model;
	adjust.resolvedNames = std::move(names);
	const auto find = [&](const std::string& name){
		const auto found = model.m_BoneIndexMap.find(name);
		if(found != model.m_BoneIndexMap.end()) return static_cast<int>(found->second);
		if(debug && !name.empty()) debug->LOG_WARNING("[pose-adjust] " + label + ": the bone '" + name + "' was not found");
		return -1;
	};
	for(auto& turn : adjust.turns) turn.index = find(turn.bone);
	for(auto& reach : adjust.reaches){
		reach.index = find(reach.bone);
		reach.child = -1;
		for(const int bone : adjust.order) if(reach.index >= 0 && adjust.parents[bone] == reach.index){ reach.child = bone; break; }
	}
	for(auto& part : adjust.keepOut) part.index = find(part.bone);
	adjust.sway.index = find(adjust.sway.bone);
	adjust.sway.bodyIndex = find(adjust.sway.body);
}

Q Axis(V3 axis, float degrees){
	const float half = degrees * 0.5f * 0.01745329f, s = std::sin(half);
	return { axis.x * s, axis.y * s, axis.z * s, std::cos(half) };
}
V3 Position(const BONE& bone){ return { bone.WorldMatrix.a4, bone.WorldMatrix.b4, bone.WorldMatrix.c4 }; }
V3 From(const Vector3& v){ return { v.x, v.y, v.z }; }
Vector3 To(V3 v){ return Vector3(v.x, v.y, v.z); }
Q Back(Q q){ return { -q.x, -q.y, -q.z, q.w }; }
Q RotationOf(const aiMatrix4x4& matrix){
	aiVector3D scale, at;
	aiQuaternion q;
	matrix.Decompose(scale, q, at);
	return { q.x, q.y, q.z, q.w };
}
// 前と上の向きから回転を作る (右 = 上 × 前)。
bool Facing(V3 forward, V3 up, Q& out){
	const V3 f = footik::Unit(forward, { 0, 0, 0 }), side = footik::Cross(up, f);
	if(footik::Length(f) < 0.5f || footik::Length(side) < 1.0e-3f) return false;
	const V3 r = footik::Unit(side, { 1, 0, 0 }), u = footik::Cross(f, r);
	const aiQuaternion q(aiMatrix3x3(r.x, u.x, f.x, r.y, u.y, f.y, r.z, u.z, f.z));
	out = { q.x, q.y, q.z, q.w };
	return true;
}
// 回る角度を most (度) までにする。weight はその割合。
Q Limited(Q q, float most, float weight = 1.0f){
	if(q.w < 0.0f) q = { -q.x, -q.y, -q.z, -q.w };
	const float s = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
	if(s < 1.0e-6f) return { 0, 0, 0, 1 };
	const float degrees = 2.0f * std::atan2(s, q.w) / 0.01745329f;
	return Axis({ q.x / s, q.y / s, q.z / s }, (std::min)(degrees, most) * weight);
}

// 縁の手前の面と上の面を持つ箱。
struct Block {
	V3 edge, out;
	float depth = 0.0f;
	// 半径 r の球を外へ出す、一番短い動き。lifting なら、少し長くても上へ (角をまたぐ途中で手前へ戻さない)。
	V3 Push(V3 at, float r, bool lifting = false) const {
		const float ahead = footik::Dot(at - edge, out), up = edge.y + r - at.y, front = r - ahead, back = depth > 0.0f ? depth + r + ahead : 1.0e6f;
		if(up <= 0.0f || front <= 0.0f || back <= 0.0f) return {};
		const float over = lifting ? up - 0.25f : up;
		return over <= front && over <= back ? V3{ 0, up, 0 } : front <= back ? out * front : out * -back;
	}
};

// 避けている量を進める。増える時は遅れると中へ入るので、飛ばない速さ (m/s) までですぐ追い、減る時はゆっくり戻す。
Vector3 Avoid(const Vector3& now, const Vector3& need, float fastest, float deltaTime){
	const Vector3 gap = need - now;
	const float size = gap.length();
	if(need.length() > now.length() * 0.95f) return size > fastest * deltaTime ? now + gap * (fastest * deltaTime / size) : need;
	return now + gap * footik::Follow(14.0f, deltaTime);
}

} // namespace

bool ApplyPoseAdjust(const DirectX::XMMATRIX& entityMatrix, const std::string& label, float deltaTime, DebugLogService* debug,
	PoseAdjustComponent& adjust, ModelRendererComponent& renderer){
	const ModelData& model = *renderer.model;
	std::vector<BONE>& bones = renderer.evaluatedBones;
	Resolve(model, adjust, label, debug);
	if(adjust.parents.size() != bones.size()) return false;
	const float strength = std::clamp(adjust.weight, 0.0f, 1.0f);
	bool changed = false;
	thread_local std::vector<uint8_t> below;
	const auto apply = [&](int root, const aiMatrix4x4& delta){        // root とその先を動かす
		below.assign(bones.size(), 0);
		for(const int bone : adjust.order){
			const int parent = adjust.parents[bone];
			if(bone != root && (parent < 0 || !below[parent])) continue;
			below[bone] = 1;
			bones[bone].WorldMatrix = delta * bones[bone].WorldMatrix;
			bones[bone].Matrix = delta * bones[bone].Matrix;
		}
		changed = true;
	};
	for(const auto& turn : adjust.turns){
		const float weight = strength * std::clamp(turn.weight, 0.0f, 1.0f);
		if(turn.index < 0 || weight <= 0.0f || std::fabs(turn.degrees.x) + std::fabs(turn.degrees.y) + std::fabs(turn.degrees.z) < 1.0e-3f) continue;
		Q q = Axis({ 0, 1, 0 }, turn.degrees.y * weight) * Axis({ 1, 0, 0 }, turn.degrees.x * weight) * Axis({ 0, 0, 1 }, turn.degrees.z * weight);
		if(turn.local){
			aiVector3D scale, at;
			aiQuaternion own;
			bones[turn.index].WorldMatrix.Decompose(scale, own, at);
			const Q turnOwn{ own.x, own.y, own.z, own.w };
			q = turnOwn * q * Q{ -own.x, -own.y, -own.z, own.w };
		}
		const V3 at = Position(bones[turn.index]);
		apply(turn.index, posetools::Move(q, at, at));
	}
	// 体ごとの移動。
	const float ease = footik::Follow(18.0f, deltaTime);
	const bool moving = adjust.shift.length() > 0.0f || adjust.shifted.length() > 1.0e-4f || adjust.wallWeight > 0.0f || adjust.pushed > 1.0e-4f ||
		adjust.pullWeight > 0.0f || std::fabs(adjust.pulled) > 1.0e-4f;
	if(moving || !adjust.reaches.empty() || adjust.sway.index >= 0){
		const aiMatrix4x4 toWorld = posetools::FromRowMajor(entityMatrix);
		if(std::fabs(toWorld.Determinant()) < 1.0e-12f) return changed;
		aiMatrix4x4 toModel = toWorld;
		toModel.Inverse();
		const auto world = [&](int bone) -> V3 {
			const V3 p = Position(bones[bone]);
			const aiVector3D w = toWorld * aiVector3D(p.x, p.y, p.z);
			return { w.x, w.y, w.z };
		};
		const aiMatrix3x3 directions(toModel);
		const auto model = [&](V3 v) -> V3 { const aiVector3D m = directions * aiVector3D(v.x, v.y, v.z); return { m.x, m.y, m.z }; };
		const auto move = [&](V3 by){
			if(footik::Length(by) < 1.0e-5f) return;
			aiMatrix4x4 delta;
			const V3 t = model(by);
			delta.a4 = t.x; delta.b4 = t.y; delta.c4 = t.z;
			for(const int bone : adjust.order){
				bones[bone].WorldMatrix = delta * bones[bone].WorldMatrix;
				bones[bone].Matrix = delta * bones[bone].Matrix;
			}
			changed = true;
		};
		const auto limb = [&](const PoseAdjustComponent::Reach& reach, footik::Leg& out){
			if(reach.index < 0) return false;
			const int middle = adjust.parents[reach.index], root = middle >= 0 ? adjust.parents[middle] : -1;
			if(root < 0) return false;
			out = { world(root), world(middle), world(reach.index) };
			return true;
		};
		adjust.shifted += (adjust.shift * strength - adjust.shifted) * ease;
		move(From(adjust.shifted));
		{
			float need = 0.0f;
			if(const float weight = strength * std::clamp(adjust.wallWeight, 0.0f, 1.0f); weight > 0.0f && adjust.wallNormal.length() > 0.5f){
				adjust.pushedWay = adjust.wallNormal * (1.0f / adjust.wallNormal.length());
				for(const auto& part : adjust.keepOut) if(part.index >= 0)
					need = (std::max)(need, part.radius - footik::Dot(world(part.index) - From(adjust.wallPoint), From(adjust.pushedWay)));
				need = (std::min)(need, adjust.wallMost) * weight;
			}
			adjust.pushed += (need - adjust.pushed) * ease;
			move(From(adjust.pushedWay * adjust.pushed));
		}
		{
			float need = 0.0f;
			if(const float weight = strength * std::clamp(adjust.pullWeight, 0.0f, 1.0f); weight > 0.0f && adjust.pull.length() > 0.5f){
				adjust.pulledWay = adjust.pull * (1.0f / adjust.pull.length());
				const V3 way = From(adjust.pulledWay);
				float most = -1.0e6f;
				for(const auto& reach : adjust.reaches){
					footik::Leg part;
					if(!reach.pulls || reach.weight <= 0.0f || !limb(reach, part)) continue;
					const float length = (footik::Length(part.knee - part.hip) + footik::Length(part.ankle - part.knee)) * 0.97f;
					const V3 to = From(reach.target) - part.hip;
					const float along = footik::Dot(to, way), aside = footik::Length(to - way * along);
					most = (std::max)(most, along - std::sqrt((std::max)(length * length - aside * aside, 0.0f)));
				}
				if(most > -1.0e5f) need = std::clamp(most, adjust.pullRange.x, (std::max)(adjust.pullRange.x, adjust.pullRange.y)) * weight;
			}
			adjust.pulled += (need - adjust.pulled) * ease;
			move(From(adjust.pulledWay * adjust.pulled));
		}
		const float blocking = adjust.blockNormal.length() > 0.5f ? strength * std::clamp(adjust.blockWeight, 0.0f, 1.0f) : 0.0f;
		const Block block{ From(adjust.blockEdge), footik::Unit(From(adjust.blockNormal), { 0, 0, 1 }), adjust.blockDepth };
		if(blocking > 0.0f || adjust.blocked.length() > 1.0e-4f){      // 体が箱に入った分だけ、体ごとずらす
			V3 need{};
			if(blocking > 0.0f) for(int i = 0; i < 4; ++i){
				V3 most{};
				for(const auto& part : adjust.keepOut) if(part.index >= 0 && part.body)
					if(const V3 push = block.Push(world(part.index) + need, part.radius); footik::Length(push) > footik::Length(most)) most = push;
				if(footik::Length(most) < 1.0e-3f) break;
				need = need + most;
			}
			if(const float size = footik::Length(need); size > adjust.blockMost) need = need * (adjust.blockMost / size);
			adjust.blocked = Avoid(adjust.blocked, To(need * blocking), 6.0f, deltaTime);
			move(From(adjust.blocked));
		}
		if(adjust.sway.index >= 0){
			if(adjust.sway.bodyIndex >= 0) adjust.sway.at = To(Position(bones[adjust.sway.bodyIndex]));
			adjust.sway.pivot = To(Position(bones[adjust.sway.index]));
			if(const float angle = adjust.sway.turn.length(); angle > 1.0e-3f){
				const V3 at = world(adjust.sway.index);
				const aiMatrix4x4 delta = toModel * posetools::Move(Axis(From(adjust.sway.turn * (1.0f / angle)), angle * strength), at, at) * toWorld;
				below.assign(bones.size(), 0);
				for(const int bone : adjust.order){
					const int parent = adjust.parents[bone];
					below[bone] = bone == adjust.sway.index || (parent >= 0 && below[parent]);
					if(below[bone]) continue;
					bones[bone].WorldMatrix = delta * bones[bone].WorldMatrix;
					bones[bone].Matrix = delta * bones[bone].Matrix;
				}
				changed = true;
			}
		}
		for(auto& reach : adjust.reaches){
			footik::Leg part;
			if(!limb(reach, part)) continue;
			reach.start = To(Position(bones[reach.index]));
			reach.root = To(Position(bones[adjust.parents[adjust.parents[reach.index]]]));
		}
		for(auto& reach : adjust.reaches){
			if(reach.index < 0) continue;
			const float weight = strength * std::clamp(reach.weight, 0.0f, 1.0f);
			const int middle = adjust.parents[reach.index], root = middle >= 0 ? adjust.parents[middle] : -1;
			const bool avoiding = blocking > 0.0f || std::fabs(reach.swivel) > 0.1f || reach.pushed.length() > 1.0e-4f;
			if((weight > 0.0f || avoiding) && root >= 0){
				const footik::Leg limb{ world(root), world(middle), world(reach.index) };
				V3 goal = weight > 0.0f ? limb.ankle + (V3{ reach.target.x, reach.target.y, reach.target.z } - limb.ankle) * weight : limb.ankle;
				if(avoiding){        // 先を箱の外へ
					V3 push{};
					if(blocking > 0.0f){
						const bool lifting = reach.pushed.y > 0.03f;
						for(int i = 0; i < 2; ++i){
							push = push + block.Push(goal + push, reach.clear, lifting);
							if(reach.child >= 0) push = push + block.Push(goal + (world(reach.child) - limb.ankle) + push, reach.clear * 0.5f, lifting || push.y > 0.0f);
						}
						push = push * blocking;
					}
					reach.pushed = Avoid(reach.pushed, To(push), 16.0f, deltaTime);
					goal = goal + From(reach.pushed);
				}
				footik::LegResult solved = footik::SolveLeg(limb, goal, { 0, -1, 0 }, From(reach.bend), weight);
				if(avoiding){        // 膝や肘を、根元と先を結ぶ線の周りに回して避ける
					const V3 axis = footik::Unit(solved.ankle - limb.hip, { 0, -1, 0 }), arm = solved.knee - limb.hip, along = axis * footik::Dot(arm, axis), side = arm - along;
					const auto knee = [&](float degrees){ return limb.hip + along + footik::Rotate(Axis(axis, degrees), side); };
					const auto inside = [&](float degrees){
						const V3 at = knee(degrees);
						float worst = footik::Length(block.Push(at, 0.07f));
						worst = (std::max)(worst, footik::Length(block.Push((limb.hip + at * 2.0f) * (1.0f / 3.0f), 0.07f)));
						return (std::max)(worst, footik::Length(block.Push((solved.ankle + at) * 0.5f, 0.06f)));
					};
					float best = 0.0f, cost = 1.0e6f;
					if(blocking > 0.0f && footik::Length(side) > 0.01f) for(int i = -10; i <= 10; ++i){
						const float degrees = 13.0f * static_cast<float>(i), now = inside(degrees) * 1000.0f + std::fabs(degrees) * 0.2f + std::fabs(degrees - reach.swivel) * 0.1f;
						if(now < cost){ cost = now; best = degrees; }
					}
					reach.swivel += (best * blocking - reach.swivel) * footik::Follow(std::fabs(best) > std::fabs(reach.swivel) ? 70.0f : 12.0f, deltaTime);
					if(std::fabs(reach.swivel) > 0.1f && footik::Length(side) > 0.01f)
						solved = footik::SolveLeg(limb, goal, { 0, -1, 0 }, footik::Rotate(Axis(axis, reach.swivel), side), 1.0f);
				}
				// 先に根元、次に中ほど。中ほどの変換は、根元で動いた分を戻してから掛ける。
				const aiMatrix4x4 upper = toModel * posetools::Move(solved.thigh, limb.hip, limb.hip) * toWorld;
				aiMatrix4x4 back = upper;
				back.Inverse();
				apply(root, upper);
				apply(middle, toModel * posetools::Move(solved.shin, limb.knee, solved.knee) * toWorld * back);
				// 先の向き。BONE::Matrix の回転は、基本姿勢からどれだけ回ったか。
				const float turned = weight * std::clamp(reach.turnWeight, 0.0f, 1.0f);
				Q wanted;
				if(turned > 0.0f && Facing(model(From(reach.forward)), model(From(reach.up)), wanted)){
					wanted = wanted * Axis({ 0, 1, 0 }, -adjust.restYaw);
					const Q arm = RotationOf(bones[middle].Matrix), now = RotationOf(bones[reach.index].Matrix);
					if(reach.bendLimit < 180.0f || reach.twistLimit < 180.0f){
						const V3 axis = footik::Unit(footik::Rotate(Back(arm), Position(bones[reach.index]) - Position(bones[middle])), { 0, 1, 0 });
						const Q local = Back(arm) * wanted;
						const float about = footik::Dot({ local.x, local.y, local.z }, axis), size = std::sqrt(about * about + local.w * local.w);
						const Q twist = size > 1.0e-5f ? Q{ axis.x * about / size, axis.y * about / size, axis.z * about / size, local.w / size } : Q{ 0, 0, 0, 1 };
						wanted = arm * Limited(local * Back(twist), reach.bendLimit) * Limited(twist, reach.twistLimit);
					}
					const V3 at = Position(bones[reach.index]);
					apply(reach.index, posetools::Move(Limited(wanted * Back(now), 360.0f, turned), at, at));
				}
			}
			const V3 tip = Position(bones[reach.index]);
			reach.tip = Vector3(tip.x, tip.y, tip.z);
		}
		adjust.blockLeft = 0.0f;
		if(blocking > 0.0f){        // 残った重なりを測る
			const auto check = [&](int bone, float r){
				if(bone < 0) return;
				if(const float deep = footik::Length(block.Push(world(bone), r)); deep > adjust.blockLeft){ adjust.blockLeft = deep; adjust.blockWhere.clear(); for(const auto& [name, index] : renderer.model->m_BoneIndexMap) if(static_cast<int>(index) == bone) adjust.blockWhere = name; }
			};
			for(const auto& part : adjust.keepOut) if(part.body) check(part.index, part.radius);
			for(const auto& reach : adjust.reaches){ check(reach.index, reach.clear); check(reach.child, 0.0f); if(reach.index >= 0) check(adjust.parents[reach.index], 0.05f); }
		}
	}
	return changed;
}
