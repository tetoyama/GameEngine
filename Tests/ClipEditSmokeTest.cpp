// `.clip` (ClipEdit.h) の計算と読み書き。手で作った動きを使い、Assimp の Library はリンクしない。
#include <cassert>
#include <cmath>
#include <cstdio>
#include <random>

#include "Engine/Scene/System/Animation/ClipEdit.h"
#include "Engine/Scene/System/Animation/ClipEditYaml.h"

#include "../Source/GameApplication/Engine/Scene/System/Animation/ClipEditYaml.cpp"

using namespace clipedit;

namespace {

bool Near(float a, float b, float error = 1.0e-3f){ return std::fabs(a - b) < error; }
bool Same(const aiQuaternion& a, const aiQuaternion& b){ return std::fabs(Dot(a, b)) > 0.99999f; }
aiQuaternion Turn(float x, float y, float z){ return FromDegrees({ x, y, z, 0 }); }

// arm: 1 秒で X を 0 → 60 度。位置の Key は無い。hips: 高さ 1 → 2。
struct Source {
	aiQuatKey arm[2], still[1];
	aiVectorKey hips[2];
	aiNodeAnim armChannel, hipsChannel;
	aiNodeAnim* channels[2] = { &armChannel, &hipsChannel };
	aiAnimation animation;
	Source(){
		arm[0] = aiQuatKey(0, Turn(0, 0, 0));
		arm[1] = aiQuatKey(1000, Turn(60, 0, 0));
		still[0] = aiQuatKey(0, aiQuaternion());
		hips[0] = aiVectorKey(0, aiVector3D(0, 1, 0));
		hips[1] = aiVectorKey(1000, aiVector3D(0, 2, 0));
		armChannel.mNodeName.Set("arm");
		armChannel.mNumRotationKeys = 2;
		armChannel.mRotationKeys = arm;
		hipsChannel.mNodeName.Set("hips");
		hipsChannel.mNumRotationKeys = 1;
		hipsChannel.mRotationKeys = still;
		hipsChannel.mNumPositionKeys = 2;
		hipsChannel.mPositionKeys = hips;
		animation.mName.Set("walk");
		animation.mTicksPerSecond = 1000;
		animation.mDuration = 1000;
		animation.mNumChannels = 2;
		animation.mChannels = channels;
	}
	~Source(){
		armChannel.mRotationKeys = hipsChannel.mRotationKeys = nullptr;
		hipsChannel.mPositionKeys = nullptr;
		animation.mNumChannels = 0;
		animation.mChannels = nullptr;
	}
};

aiQuaternion At(const BakedClip& clip, const char* bone, float seconds){
	const aiNodeAnim* channel = FindChannel(&clip.animation, bone);
	assert(channel);
	return SampleRotation(*channel, seconds * clip.animation.mTicksPerSecond, aiQuaternion());
}
aiVector3D PlaceAt(const BakedClip& clip, const char* bone, float seconds){
	return SamplePosition(*FindChannel(&clip.animation, bone), seconds * clip.animation.mTicksPerSecond, aiVector3D(9, 9, 9));
}

} // namespace

int main(){
	// 度と回転の行き来。どんな向きでも、同じ回転に戻り、近い書き方を選ぶ。
	std::mt19937 random(3);
	std::uniform_real_distribution<float> angle(-180.0f, 180.0f);
	for(int i = 0; i < 5000; ++i){
		const sequence::Value degrees{ angle(random), angle(random), angle(random), 0 };
		const aiQuaternion turn = FromDegrees(degrees);
		assert(Same(turn, FromDegrees(ToDegrees(turn))));
		const sequence::Value back = ToDegrees(turn, degrees);
		if(std::fabs(std::fabs(degrees[0]) - 90.0f) > 1.0f) for(int k = 0; k < 3; ++k) assert(Near(back[k], degrees[k], 0.1f));
	}
	for(const float x : { 90.0f, -90.0f }) assert(Same(FromDegrees({ x, 30, 20, 0 }), FromDegrees(ToDegrees(FromDegrees({ x, 30, 20, 0 }), { 0, 0, 5, 0 }))));
	{
		const sequence::Value next = ToDegrees(Turn(0, -170, 0), { 0, 175, 0, 0 });
		assert(Near(next[1], 190.0f, 0.05f));
	}

	Source source;
	const RestPose rest = [](const std::string& bone, Pose& out){
		if(bone != "arm" && bone != "hand") return false;
		out.rotation = bone == "hand" ? Turn(0, 0, 45) : aiQuaternion();
		out.position = aiVector3D(0.3f, 0, 0);
		return true;
	};
	BakedClip clip;
	const aiAnimation* address = &clip.animation;

	// 何も直さなければ、元の Key のまま。
	ClipEdit edit;
	edit.source = "walk.glb";
	clip.Bake(edit, &source.animation, rest);
	assert(clip.animation.mNumChannels == 2 && clip.animation.mDuration == 1000 && clip.animation.mTicksPerSecond == 1000);
	assert(FindChannel(&clip.animation, "arm")->mNumRotationKeys == 2 && FindChannel(&clip.animation, "arm")->mNumPositionKeys == 0);

	// Key が 1 つなら、全体に同じだけ足す。元の動きは残る。
	SetKey(edit.Track("arm").rotation, 0.5f, { 10, 0, 0, 0 });
	clip.Bake(edit, &source.animation, rest);
	assert(address == &clip.animation);
	assert(Same(At(clip, "arm", 0.0f), Turn(10, 0, 0)) && Same(At(clip, "arm", 0.5f), Turn(40, 0, 0)) && Same(At(clip, "arm", 1.0f), Turn(70, 0, 0)));
	assert(FindChannel(&clip.animation, "arm")->mNumPositionKeys == 0 && FindChannel(&clip.animation, "hips")->mNumPositionKeys == 2);

	// 動きに無い骨は初期姿勢から。位置を動かすと、骨の長さの分も入る。
	SetKey(edit.Track("hand").position, 0.0f, { 0, 0.1f, 0, 0 });
	clip.Bake(edit, &source.animation, rest);
	assert(clip.animation.mNumChannels == 3 && Same(At(clip, "hand", 0.3f), Turn(0, 0, 45)));
	assert(Near(PlaceAt(clip, "hand", 0.3f).x, 0.3f) && Near(PlaceAt(clip, "hand", 0.3f).y, 0.1f));

	// 切り取りと速さ。0.25 〜 0.75 秒を 2 倍速 = 0.25 秒。
	edit = {};
	edit.source = "walk.glb";
	edit.start = 0.25f;
	edit.end = 0.75f;
	edit.speed = 2.0f;
	clip.Bake(edit, &source.animation, rest);
	assert(Near(static_cast<float>(clip.animation.mDuration), 250.0f, 0.5f));
	assert(Same(At(clip, "arm", 0.0f), Turn(15, 0, 0)) && Same(At(clip, "arm", 0.25f), Turn(45, 0, 0)));
	assert(Near(PlaceAt(clip, "hips", 0.125f).y, 1.5f, 0.01f));
	assert(Same(BasePose(edit, &source.animation, "arm", 0.125f, rest).rotation, Turn(30, 0, 0)));

	// 輪につなぐ: 最後の姿勢が最初と同じになり、途中は変わらない。
	edit = {};
	edit.source = "walk.glb";
	edit.loopBlend = 0.4f;
	clip.Bake(edit, &source.animation, rest);
	assert(Same(At(clip, "arm", 0.0f), At(clip, "arm", 1.0f)) && Near(PlaceAt(clip, "hips", 1.0f).y, 1.0f));
	assert(Same(At(clip, "arm", 0.5f), Turn(30, 0, 0)));

	// 元の動きなしで作る。
	edit = {};
	edit.length = 0.5f;
	SetKey(edit.Track("arm").rotation, 0.0f, { 0, 0, 0, 0 });
	SetKey(edit.Track("arm").rotation, 0.5f, { 0, 90, 0, 0 });
	clip.Bake(edit, nullptr, rest);
	assert(clip.animation.mNumChannels == 1 && Near(static_cast<float>(clip.animation.mDuration / clip.animation.mTicksPerSecond), 0.5f));
	assert(Same(At(clip, "arm", 0.25f), Turn(0, 45, 0)) && Same(At(clip, "arm", 0.5f), Turn(0, 90, 0)));

	// 書いて読むと同じ。壊れた文字や範囲外の値で落ちない。
	edit.source = "Asset/歩き.glb";
	edit.start = 0.1f;
	sequence::MakeCurve(edit.Track("arm").rotation, 0);
	ClipEdit read;
	assert(FromYaml(ToYaml(edit), read));
	assert(read.source == edit.source && Near(read.start, 0.1f) && read.bones.size() == 1 && read.bones[0].rotation.size() == 2);
	assert(read.bones[0].rotation[0].ease == sequence::Ease::Curve && ToYaml(read) == ToYaml(edit));
	std::string error;
	assert(!FromYaml("[1, 2]", read, &error) && !FromYaml("{a: [", read, &error) && !FromYaml("FormatVersion: 99", read, &error) && !error.empty());
	assert(FromYaml("Speed: -3\nEnd: .nan\nBones: [{Bone: a, Rotation: [{Time: -1, Value: [x]}, 5]}, {}, 3]", read));
	clip.Bake(read, &source.animation, rest);
	assert(clip.animation.mNumChannels == 3);
	assert(IsClipFile("a/b.CLIP") && !IsClipFile("a/clip.glb"));

	std::puts("ClipEditSmokeTest passed");
	return 0;
}
