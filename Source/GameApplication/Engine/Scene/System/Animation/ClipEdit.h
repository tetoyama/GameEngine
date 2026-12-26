// =======================================================================
//
// ClipEdit.h
//
// `.clip` Asset: 読み込んだモーションを、元のファイルを変えずに直した物。何も無い所から作ることもできる。
//
//   FormatVersion: 1
//   Source: Asset/Model/Characters/Motion/Idle.glb   # 無ければ、モデルの初期姿勢から作る
//   SourceClip: ""                # File に動きが 2 つ以上ある時の名前 (省略 = 最初の物)
//   Start: 0                      # 使う範囲 (秒)。End が 0 なら最後まで
//   End: 0
//   Speed: 1
//   Length: 1                     # Source が無い時の長さ (秒)
//   LoopBlend: 0                  # 終わりのこの秒数で、始めの姿勢へ寄せる (輪につなぐ)
//   Bones:
//     - Bone: upper_arm.L
//       Rotation:                 # 元の姿勢に足す回転 (度。骨の向きで Y → X → Z)
//         - {Time: 0.2, Value: [10, 0, 0], Ease: EaseInOut}
//       Position: []              # 元の位置に足す移動 (親の骨の向き、モデルの長さの単位)
//
// 読み込む時に 1 本の aiAnimation へ焼き込むので、混ぜ合わせ・Animator・書き出したゲームは普通の動きと同じに扱う。
// Assimp の Library は要らない (Tests/ClipEditSmokeTest.cpp)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <assimp/anim.h>

#include "SequenceMath.h"

namespace clipedit {

inline constexpr const char* kExtension = ".clip";
inline constexpr float kRate = 60.0f;                       // 焼き込む細かさ (1 秒あたり)
inline constexpr float kRadian = 0.01745329252f;

struct BoneTrack {
	std::string bone;
	std::vector<sequence::Key> rotation, position;          // time の昇順
};

struct ClipEdit {
	std::string source, sourceClip;
	float start = 0.0f, end = 0.0f, speed = 1.0f, length = 1.0f, loopBlend = 0.0f;
	std::vector<BoneTrack> bones;

	const BoneTrack* Find(const std::string& bone) const {
		for(const BoneTrack& track : bones) if(track.bone == bone) return &track;
		return nullptr;
	}
	BoneTrack& Track(const std::string& bone){
		for(BoneTrack& track : bones) if(track.bone == bone) return track;
		bones.push_back({ bone, {}, {} });
		return bones.back();
	}
};

struct Pose {
	aiQuaternion rotation;
	aiVector3D position;
};
// 骨の初期姿勢 (親に対する)。無い骨なら false。
using RestPose = std::function<bool(const std::string& bone, Pose& out)>;

// ---- 回転 ----

inline aiQuaternion Multiply(const aiQuaternion& a, const aiQuaternion& b){ return a * b; }
inline aiQuaternion Inverse(aiQuaternion q){ q.Conjugate(); return q; }
inline float Dot(const aiQuaternion& a, const aiQuaternion& b){ return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
inline aiQuaternion Blend(const aiQuaternion& a, aiQuaternion b, float weight){
	if(Dot(a, b) < 0.0f) b = aiQuaternion(-b.w, -b.x, -b.y, -b.z);
	aiQuaternion out(a.w + (b.w - a.w) * weight, a.x + (b.x - a.x) * weight, a.y + (b.y - a.y) * weight, a.z + (b.z - a.z) * weight);
	out.Normalize();
	return out;
}
// 度 (X, Y, Z) → 回転。Z、X、Y の順に回す。
inline aiQuaternion FromDegrees(const sequence::Value& degrees){
	const float x = degrees[0] * kRadian * 0.5f, y = degrees[1] * kRadian * 0.5f, z = degrees[2] * kRadian * 0.5f;
	const aiQuaternion qx(std::cos(x), std::sin(x), 0, 0), qy(std::cos(y), 0, std::sin(y), 0), qz(std::cos(z), 0, 0, std::sin(z));
	return qy * qx * qz;
}
// 回転 → 度。同じ回転を表す書き方のうち、nearTo に近い物 (曲線が 360 度飛ばないように)。
inline sequence::Value ToDegrees(aiQuaternion q, const sequence::Value& nearTo = {}){
	q.Normalize();
	const float sinX = std::clamp(2.0f * (q.w * q.x - q.y * q.z), -1.0f, 1.0f);
	float x = std::asin(sinX), y, z;
	if(std::fabs(sinX) < 0.99999f){
		y = std::atan2(2.0f * (q.x * q.z + q.w * q.y), 1.0f - 2.0f * (q.x * q.x + q.y * q.y));
		z = std::atan2(2.0f * (q.x * q.y + q.w * q.z), 1.0f - 2.0f * (q.x * q.x + q.z * q.z));
	} else{
		// 真上 / 真下では Y と Z が同じ軸になるので、Z は今の値を保つ。
		z = nearTo[2] * kRadian;
		const float together = 2.0f * std::atan2(q.y, q.w);
		y = sinX > 0.0f ? together + z : together - z;
	}
	const auto close = [](float value, float target){ return target + std::remainder(value - target, 360.0f); };
	sequence::Value best{}, other{};
	const float first[3] = { x / kRadian, y / kRadian, z / kRadian };
	const float second[3] = { 180.0f - first[0], first[1] + 180.0f, first[2] + 180.0f };
	float bestError = 0.0f, otherError = 0.0f;
	for(size_t i = 0; i < 3; ++i){
		best[i] = close(first[i], nearTo[i]);
		other[i] = close(second[i], nearTo[i]);
		bestError += (best[i] - nearTo[i]) * (best[i] - nearTo[i]);
		otherError += (other[i] - nearTo[i]) * (other[i] - nearTo[i]);
	}
	return otherError < bestError - 0.01f ? other : best;
}

// ---- 元の動き ----

template<typename Key, typename Mix>
inline auto SampleKeys(const Key* keys, unsigned int count, double time, Mix&& mix){
	const unsigned int next = static_cast<unsigned int>(std::upper_bound(keys, keys + count, time, [](double t, const Key& key){ return t < key.mTime; }) - keys);
	if(next == 0) return keys[0].mValue;
	if(next >= count) return keys[count - 1].mValue;
	const double span = keys[next].mTime - keys[next - 1].mTime;
	return mix(keys[next - 1].mValue, keys[next].mValue, span > 0.0 ? static_cast<float>((time - keys[next - 1].mTime) / span) : 0.0f);
}
inline aiQuaternion SampleRotation(const aiNodeAnim& channel, double ticks, const aiQuaternion& fallback){
	return channel.mNumRotationKeys ? SampleKeys(channel.mRotationKeys, channel.mNumRotationKeys, ticks, [](const aiQuaternion& a, const aiQuaternion& b, float t){
		aiQuaternion out;
		aiQuaternion::Interpolate(out, a, b, t);
		out.Normalize();
		return out;
	}) : fallback;
}
inline aiVector3D SamplePosition(const aiNodeAnim& channel, double ticks, const aiVector3D& fallback){
	return channel.mNumPositionKeys ? SampleKeys(channel.mPositionKeys, channel.mNumPositionKeys, ticks,
		[](const aiVector3D& a, const aiVector3D& b, float t){ return a * (1.0f - t) + b * t; }) : fallback;
}
inline const aiNodeAnim* FindChannel(const aiAnimation* animation, const std::string& bone){
	for(unsigned int c = 0; animation && c < animation->mNumChannels; ++c)
		if(animation->mChannels[c] && bone == animation->mChannels[c]->mNodeName.C_Str()) return animation->mChannels[c];
	return nullptr;
}
inline double TicksPerSecond(const aiAnimation* source){ return source && source->mTicksPerSecond > 0.0 ? source->mTicksPerSecond : 60.0; }

// 元の動きの使う範囲と、できる動きの長さ (秒)。
struct Range { float start = 0.0f, end = 0.0f, speed = 1.0f, length = 0.0f; };
inline Range UsedRange(const ClipEdit& edit, const aiAnimation* source){
	Range range;
	range.speed = std::clamp(edit.speed, 0.05f, 20.0f);
	if(!source){
		range.length = (std::max)(edit.length, 1.0f / kRate);
		range.end = range.length * range.speed;
		return range;
	}
	const float whole = static_cast<float>(source->mDuration / TicksPerSecond(source));
	range.start = std::clamp(edit.start, 0.0f, (std::max)(whole - 1.0f / kRate, 0.0f));
	range.end = edit.end > range.start ? (std::min)(edit.end, whole) : whole;
	range.length = (std::max)((range.end - range.start) / range.speed, 1.0f / kRate);
	return range;
}
// できる動きの time 秒での、直す前の姿勢。
inline Pose BasePose(const ClipEdit& edit, const aiAnimation* source, const std::string& bone, float time, const RestPose& rest){
	Pose pose;
	if(rest) rest(bone, pose);
	if(const aiNodeAnim* channel = FindChannel(source, bone)){
		const Range range = UsedRange(edit, source);
		const double ticks = (range.start + time * range.speed) * TicksPerSecond(source);
		pose.rotation = SampleRotation(*channel, ticks, pose.rotation);
		pose.position = SamplePosition(*channel, ticks, pose.position);
	}
	return pose;
}

// ---- 焼き込み ----

// 自分の配列を持つ aiAnimation。Bake し直しても animation の住所は変わらない。
class BakedClip {
public:
	BakedClip() = default;
	~BakedClip(){ Detach(); }
	BakedClip(const BakedClip&) = delete;
	BakedClip& operator=(const BakedClip&) = delete;

	aiAnimation animation;

	void Bake(const ClipEdit& edit, const aiAnimation* source, const RestPose& rest){
		Detach();
		m_channels.clear();
		const double rate = TicksPerSecond(source);
		const Range range = UsedRange(edit, source);
		const float blend = std::clamp(edit.loopBlend, 0.0f, range.length);
		const bool whole = source && range.start <= 0.0f && range.end >= static_cast<float>(source->mDuration / rate) - 1.0e-4f;
		const size_t frames = static_cast<size_t>(std::ceil(range.length * kRate - 1.0e-3f)) + 1;

		const auto add = [&](const std::string& bone, const aiNodeAnim* channel){
			const BoneTrack* track = edit.Find(bone);
			const bool turned = track && !track->rotation.empty(), moved = track && !track->position.empty();
			if(!channel && !turned && !moved) return;
			auto out = std::make_unique<Channel>();
			out->name = bone;
			if(channel && whole && blend <= 0.0f && !turned && !moved){
				// 直していない骨は、元の Key をそのまま使う。
				for(unsigned int i = 0; i < channel->mNumRotationKeys; ++i) out->rotations.emplace_back(channel->mRotationKeys[i].mTime / range.speed, channel->mRotationKeys[i].mValue);
				for(unsigned int i = 0; i < channel->mNumPositionKeys; ++i) out->positions.emplace_back(channel->mPositionKeys[i].mTime / range.speed, channel->mPositionKeys[i].mValue);
				m_channels.push_back(std::move(out));
				return;
			}
			Pose fallback;
			if(rest) rest(bone, fallback);
			// 位置の Key が無い骨は、モデル自身の骨の長さを使う (AnimationPoseEvaluator)。動かした時だけ足す。
			const bool place = moved || (channel && channel->mNumPositionKeys > 0);
			for(size_t f = 0; f < frames; ++f){
				const float time = (std::min)(static_cast<float>(f) / kRate, range.length);
				const double ticks = (range.start + time * range.speed) * rate;
				aiQuaternion rotation = channel ? SampleRotation(*channel, ticks, fallback.rotation) : fallback.rotation;
				if(turned) rotation = rotation * FromDegrees(sequence::Evaluate(track->rotation, time));
				rotation.Normalize();
				out->rotations.emplace_back(time * rate, rotation);
				if(!place) continue;
				aiVector3D position = channel ? SamplePosition(*channel, ticks, fallback.position) : fallback.position;
				if(moved){
					const sequence::Value offset = sequence::Evaluate(track->position, time);
					position += aiVector3D(offset[0], offset[1], offset[2]);
				}
				out->positions.emplace_back(time * rate, position);
			}
			if(blend > 0.0f){
				const aiQuaternion first = out->rotations.front().mValue;
				const aiVector3D begin = place ? out->positions.front().mValue : aiVector3D();
				for(size_t f = 0; f < frames; ++f){
					const float time = static_cast<float>(out->rotations[f].mTime / rate), t = std::clamp((time - (range.length - blend)) / blend, 0.0f, 1.0f);
					const float weight = t * t * (3.0f - 2.0f * t);
					if(weight <= 0.0f) continue;
					out->rotations[f].mValue = Blend(out->rotations[f].mValue, first, weight);
					if(place) out->positions[f].mValue = out->positions[f].mValue * (1.0f - weight) + begin * weight;
				}
			}
			m_channels.push_back(std::move(out));
		};
		for(unsigned int c = 0; source && c < source->mNumChannels; ++c) if(source->mChannels[c]) add(source->mChannels[c]->mNodeName.C_Str(), source->mChannels[c]);
		for(const BoneTrack& track : edit.bones) if(!FindChannel(source, track.bone)) add(track.bone, nullptr);

		if(source) animation.mName = source->mName;
		animation.mTicksPerSecond = rate;
		animation.mDuration = range.length * rate;
		for(const std::unique_ptr<Channel>& channel : m_channels){
			aiNodeAnim& node = channel->node;
			node.mNodeName.Set(channel->name);
			node.mNumRotationKeys = static_cast<unsigned int>(channel->rotations.size());
			node.mRotationKeys = channel->rotations.empty() ? nullptr : channel->rotations.data();
			node.mNumPositionKeys = static_cast<unsigned int>(channel->positions.size());
			node.mPositionKeys = channel->positions.empty() ? nullptr : channel->positions.data();
			m_pointers.push_back(&node);
		}
		animation.mNumChannels = static_cast<unsigned int>(m_pointers.size());
		animation.mChannels = m_pointers.empty() ? nullptr : m_pointers.data();
	}

private:
	struct Channel {
		std::string name;
		std::vector<aiQuatKey> rotations;
		std::vector<aiVectorKey> positions;
		aiNodeAnim node;
	};
	// Assimp の型は、消える時に配列を delete する。配列はこちらの物なので、先に外す。
	void Detach(){
		for(const std::unique_ptr<Channel>& channel : m_channels){
			channel->node.mRotationKeys = nullptr;
			channel->node.mPositionKeys = nullptr;
			channel->node.mNumRotationKeys = channel->node.mNumPositionKeys = 0;
		}
		animation.mChannels = nullptr;
		animation.mNumChannels = 0;
		m_pointers.clear();
	}
	std::vector<std::unique_ptr<Channel>> m_channels;
	std::vector<aiNodeAnim*> m_pointers;
};

// time に、値 value の Key を置く。既にあれば書き換える。番号を返す。
inline size_t SetKey(std::vector<sequence::Key>& keys, float time, const sequence::Value& value){
	const size_t index = sequence::InsertKey(keys, time);
	keys[index].value = value;
	return index;
}

} // namespace clipedit
