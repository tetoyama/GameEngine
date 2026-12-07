// =======================================================================
//
// LodProbeBakeSmokeTest.cpp
//
// ISSUE-064: LOD 選択 (LodSelection / LodRuntime の問い合わせ) と
// Bake 用の純粋計算 (L2 SH / Half 変換 / Cube 方向 / 資産ファイル往復) を確認する。
//
// =======================================================================
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

#include "Engine/Scene/System/Render/Lod/LodSelection.h"
#include "Engine/Scene/System/Render/Lod/LodRuntime.h"
#include "Engine/Scene/System/Render/Bake/SphericalHarmonics.h"
#include "Engine/Scene/System/Render/Bake/BakedProbeFormat.h"

namespace {

int g_failures = 0;

void Check(bool condition, const char* expression, int line){
	if(!condition){
		std::printf("FAILED line %d: %s\n", line, expression);
		++g_failures;
	}
}
#define CHECK(x) Check((x), #x, __LINE__)

bool Near(float a, float b, float epsilon){
	return std::fabs(a - b) <= epsilon;
}

LodGroupParams MakeGroup(){
	LodGroupParams group;
	group.center[0] = 0.0f; group.center[1] = 0.0f; group.center[2] = 10.0f;
	group.size = 2.0f;
	group.levelCount = 3;
	group.thresholds[0] = 0.5f;
	group.thresholds[1] = 0.2f;
	group.thresholds[2] = 0.05f;
	group.fadeWidth = 0.2f;
	group.crossFade = true;
	group.cullBelowLastLevel = true;
	return group;
}

// 視点を z 軸上に置いて、画面相対高さ h になる距離を返す (P11 = 2 → projectionScale = 1)。
LodViewParams ViewAtHeight(const LodGroupParams& group, float h){
	const float distance = group.size * 1.0f / h;
	return LodMath::MakeViewParams(0.0f, 0.0f, group.center[2] - distance, 2.0f, false);
}

void TestSelection(){
	const LodGroupParams group = MakeGroup();
	const LodGlobalParams global;

	LodSelection s = LodMath::Select(group, ViewAtHeight(group, 0.9f), global);
	CHECK(s.level == 0 && !s.fading);
	CHECK(Near(s.screenHeight, 0.9f, 1.0e-3f));

	// 0.5 の上 0.1 (=0.5*0.2) の帯 → Fade。
	s = LodMath::Select(group, ViewAtHeight(group, 0.55f), global);
	CHECK(s.level == 0 && s.fading && s.fadeLevel == 1);
	CHECK(Near(s.coverage, 0.5f, 1.0e-2f));

	s = LodMath::Select(group, ViewAtHeight(group, 0.3f), global);
	CHECK(s.level == 1 && !s.fading);

	// 最後の閾値の下 → 非表示。
	s = LodMath::Select(group, ViewAtHeight(group, 0.01f), global);
	CHECK(s.level == group.levelCount);

	LodGroupParams keep = group;
	keep.cullBelowLastLevel = false;
	s = LodMath::Select(keep, ViewAtHeight(keep, 0.01f), global);
	CHECK(s.level == 2 && !s.fading);

	// Forced / Off / 無効な View。
	LodGlobalParams forced;
	forced.forcedLevel = 2;
	CHECK(LodMath::Select(group, ViewAtHeight(group, 0.9f), forced).level == 2);
	LodGlobalParams off;
	off.enabled = false;
	CHECK(LodMath::Select(group, ViewAtHeight(group, 0.01f), off).level == 0);
	CHECK(LodMath::Select(group, LodViewParams{}, global).level == 0);

	// Bias 2 は h を倍にする。
	LodGlobalParams bias;
	bias.bias = 2.0f;
	CHECK(LodMath::Select(group, ViewAtHeight(group, 0.3f), bias).level == 0);

	// 平行投影は距離に依存しない。
	const LodViewParams ortho = LodMath::MakeViewParams(0.0f, 0.0f, -1000.0f, 0.2f, true);
	CHECK(Near(LodMath::ScreenRelativeHeight(ortho, group.center, group.size), 0.2f, 1.0e-5f));
}

void TestMemberDither(){
	const LodGroupParams group = MakeGroup();
	const LodSelection s = LodMath::Select(group, ViewAtHeight(group, 0.53f), LodGlobalParams{});
	CHECK(s.fading);
	const LodMath::MemberDraw lod0 = LodMath::EvaluateMember(s, group.levelCount, 1u << 0);
	const LodMath::MemberDraw lod1 = LodMath::EvaluateMember(s, group.levelCount, 1u << 1);
	const LodMath::MemberDraw lod2 = LodMath::EvaluateMember(s, group.levelCount, 1u << 2);
	CHECK(lod0.visible && lod1.visible && !lod2.visible);
	CHECK((lod0.fadeCode & LodFadeKeepBelow) != 0);
	CHECK((lod1.fadeCode & LodFadeKeepAbove) != 0);
	// 補集合: 同じ q を使う。
	CHECK((lod0.fadeCode & 0xffu) == (lod1.fadeCode & 0xffu));
	// Hard switch はちょうど片方。
	CHECK(lod0.dominant != lod1.dominant);
	// 両 Level に属する Renderer は Fade しない。
	const LodMath::MemberDraw both = LodMath::EvaluateMember(s, group.levelCount, 0x3u);
	CHECK(both.visible && both.fadeCode == 0);

	// Hard switch 範囲 (GPU 用) と Dominant の一致。
	for(float h = 0.01f; h < 1.0f; h += 0.0137f){
		const LodSelection sel = LodMath::Select(group, ViewAtHeight(group, h), LodGlobalParams{});
		for(std::uint32_t level = 0; level < group.levelCount; ++level){
			float minimum = 0.0f, maximum = 0.0f;
			LodMath::HardRange(group, level, minimum, maximum);
			const bool gpu = sel.screenHeight >= minimum && sel.screenHeight < maximum;
			const bool cpu = sel.level < group.levelCount && sel.DominantLevel() == level;
			// 浮動小数の境界一致だけは許す。
			if(gpu != cpu){
				CHECK(Near(sel.screenHeight, minimum, 1.0e-4f) || Near(sel.screenHeight, maximum, 1.0e-4f));
			}
		}
	}
}

void TestRuntime(){
	LodRuntime::Reset();
	CHECK(!LodRuntime::HasGroups());
	const std::uint64_t before = LodRuntime::Revision();
	const std::uint32_t groupIndex = LodRuntime::RegisterGroupForTest(MakeGroup(), 7);
	CHECK(LodRuntime::Revision() != before);
	const Entity lod0(10, 1), lod1(11, 1), other(12, 1);
	LodRuntime::RegisterMemberForTest(7, lod0, groupIndex, 1u << 0);
	LodRuntime::RegisterMemberForTest(7, lod1, groupIndex, 1u << 1);

	const LodGroupParams group = MakeGroup();
	const LodViewParams near = ViewAtHeight(group, 0.9f);
	const LodViewParams far = ViewAtHeight(group, 0.3f);
	CHECK(LodRuntime::IsDominantVisible(7, lod0, near));
	CHECK(!LodRuntime::IsDominantVisible(7, lod1, near));
	CHECK(!LodRuntime::IsDominantVisible(7, lod0, far));
	CHECK(LodRuntime::IsDominantVisible(7, lod1, far));
	// 非 Member と別 Scene は常に表示。
	CHECK(LodRuntime::IsDominantVisible(7, other, far));
	CHECK(LodRuntime::IsDominantVisible(8, lod0, far));
	// generation が違う Entity は別物。
	CHECK(LodRuntime::IsDominantVisible(7, Entity(10, 2), far));

	LodRuntime::GpuMemberRange range;
	CHECK(LodRuntime::ResolveGpuMember(7, lod1, range));
	CHECK(range.levelMask == 2u && range.levelCount == 3u);
	CHECK(range.minHeight > 0.2f && range.maxHeight > 0.5f);
	CHECK(!LodRuntime::ResolveGpuMember(7, other, range));

	// 投影行列から View を作る (透視 / 平行)。
	const DirectX::XMMATRIX perspective = DirectX::XMMatrixPerspectiveFovLH(DirectX::XM_PIDIV2, 1.0f, 0.1f, 100.0f);
	const LodViewParams pv = LodRuntime::MakeView(DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 1.0f), perspective);
	CHECK(pv.valid && !pv.orthographic && Near(pv.projectionScale, 0.5f, 1.0e-4f));
	const DirectX::XMMATRIX orthographic = DirectX::XMMatrixOrthographicLH(10.0f, 10.0f, 0.1f, 100.0f);
	const LodViewParams ov = LodRuntime::MakeView(DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 1.0f), orthographic);
	CHECK(ov.valid && ov.orthographic && Near(ov.projectionScale, 0.1f, 1.0e-4f));
	LodRuntime::Reset();
}

void TestSphericalHarmonics(){
	// 一様な放射輝度 L → 拡散面の放射輝度 L (アルベド 1)。
	const SphericalHarmonics::L2 uniform = SphericalHarmonics::ProjectCubemap(8,
		[](std::size_t, std::size_t, std::size_t){ return SphericalHarmonics::Rgb{0.5f, 1.0f, 2.0f}; });
	const SphericalHarmonics::Rgb up = SphericalHarmonics::Evaluate(uniform, 0.0f, 1.0f, 0.0f);
	CHECK(Near(up.r, 0.5f, 1.0e-3f) && Near(up.g, 1.0f, 1.0e-3f) && Near(up.b, 2.0f, 1.0e-3f));

	// 上半球だけ明るい → 上向き面は明るく、下向き面は暗い (+Y = 面 2)。
	const SphericalHarmonics::L2 sky = SphericalHarmonics::ProjectCubemap(16,
		[](std::size_t face, std::size_t x, std::size_t y){
			float dx = 0.0f, dy = 0.0f, dz = 0.0f;
			SphericalHarmonics::CubeTexelDirection(face, x, y, 16, dx, dy, dz);
			const float v = dy > 0.0f ? 1.0f : 0.0f;
			return SphericalHarmonics::Rgb{v, v, v};
		});
	const float top = SphericalHarmonics::Evaluate(sky, 0.0f, 1.0f, 0.0f).r;
	const float bottom = SphericalHarmonics::Evaluate(sky, 0.0f, -1.0f, 0.0f).r;
	const float side = SphericalHarmonics::Evaluate(sky, 1.0f, 0.0f, 0.0f).r;
	// 解析解: 上 1、横 0.5、下 0 (L2 打ち切りで多少ずれる)。
	CHECK(Near(top, 1.0f, 0.1f));
	CHECK(Near(side, 0.5f, 0.05f));
	CHECK(bottom < 0.1f);

	// Cube 面の方向と DirectionToFace の往復。
	for(std::uint32_t face = 0; face < 6; ++face){
		float dx = 0.0f, dy = 0.0f, dz = 0.0f;
		SphericalHarmonics::CubeTexelDirection(face, 3, 5, 8, dx, dy, dz);
		std::uint32_t back = 99;
		float u = 0.0f, v = 0.0f;
		BakedProbe::DirectionToFace(dx, dy, dz, back, u, v);
		CHECK(back == face);
		CHECK(Near(u, 3.5f / 8.0f, 1.0e-4f) && Near(v, 5.5f / 8.0f, 1.0e-4f));
	}
}

void TestHalfAndFiles(){
	const float values[] = {0.0f, 1.0f, -2.5f, 0.333f, 1024.0f, 6.0e-5f, 70000.0f};
	for(float value : values){
		const float back = BakedProbe::HalfToFloat(BakedProbe::FloatToHalf(value));
		if(std::fabs(value) > 65504.0f){
			CHECK(Near(back, value > 0.0f ? 65504.0f : -65504.0f, 1.0f));
		}else{
			CHECK(Near(back, value, (std::max)(std::fabs(value) * 1.0e-3f, 1.0e-6f)));
		}
	}

	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "LodProbeBakeSmokeTest";
	std::filesystem::remove_all(folder);

	BakedProbe::LightProbeData light;
	light.dims[0] = 2; light.dims[1] = 2; light.dims[2] = 3;
	light.boundsMin[0] = -1.0f; light.boundsMax[0] = 1.0f;
	light.boundsMax[1] = 2.0f; light.boundsMax[2] = 3.0f;
	light.probes.resize(light.ExpectedCount());
	light.probes[5].c[4].g = 0.25f;
	CHECK(BakedProbe::WriteLightProbes(folder / "a.lprobe", light));
	BakedProbe::LightProbeData lightBack;
	CHECK(BakedProbe::ReadLightProbes(folder / "a.lprobe", lightBack));
	CHECK(lightBack.dims[2] == 3 && lightBack.probes.size() == 12);
	CHECK(Near(lightBack.probes[5].c[4].g, 0.25f, 0.0f) && Near(lightBack.boundsMax[2], 3.0f, 0.0f));
	BakedProbe::LightProbeData wrongCount = light;
	wrongCount.probes.pop_back();
	CHECK(!BakedProbe::WriteLightProbes(folder / "b.lprobe", wrongCount));

	BakedProbe::Cubemap cube;
	cube.faceSize = 8;
	for(std::uint32_t face = 0; face < 6; ++face){
		cube.faces[face].resize(1);
		cube.faces[face][0].size = 8;
		cube.faces[face][0].rgba.assign(8 * 8 * 4, static_cast<float>(face) * 0.1f);
	}
	BakedProbe::PrefilterMips(cube, BakedProbe::MipCountFor(8), 16);
	CHECK(cube.mipCount == 4);
	CHECK(cube.faces[0][3].size == 1);
	const float capture[3] = {1.0f, 2.0f, 3.0f};
	const BakedProbe::ReflectionProbeData encoded = BakedProbe::EncodeReflectionProbe(cube, capture);
	CHECK(encoded.subresources.size() == 24);
	CHECK(BakedProbe::WriteReflectionProbe(folder / "c.rprobe", encoded));
	BakedProbe::ReflectionProbeData reflectionBack;
	CHECK(BakedProbe::ReadReflectionProbe(folder / "c.rprobe", reflectionBack));
	CHECK(reflectionBack.faceSize == 8 && reflectionBack.mipCount == 4);
	CHECK(Near(reflectionBack.capturePosition[2], 3.0f, 0.0f));
	CHECK(reflectionBack.subresources[6 * 0 + 0] == encoded.subresources[0]);
	// 面 2 (+Y) mip 0 の値。
	CHECK(Near(BakedProbe::HalfToFloat(reflectionBack.subresources[2 * 4][0]), 0.2f, 1.0e-3f));
	CHECK(!BakedProbe::ReadLightProbes(folder / "c.rprobe", lightBack));

	std::filesystem::remove_all(folder);
}

} // namespace

int main(){
	TestSelection();
	TestMemberDither();
	TestRuntime();
	TestSphericalHarmonics();
	TestHalfAndFiles();
	if(g_failures != 0){
		std::printf("LodProbeBakeSmokeTest: %d failure(s)\n", g_failures);
		return EXIT_FAILURE;
	}
	std::printf("LodProbeBakeSmokeTest: OK\n");
	return EXIT_SUCCESS;
}
