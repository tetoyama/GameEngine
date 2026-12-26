// =======================================================================
//
// LightingBaker.h
//
// ISSUE-064: Light Probe / Reflection Probe の Bake。
//
//   1. Probe 位置ごとに 6 面の Cube を描く (SceneCapture: PlayerPass::RenderCapture、Legacy 経路、
//      90° FOV の仮 Camera)。静的 / 動的の区別はせず、その時点の Scene (Mesh・Light・Sky) を写す。
//   2. Light Probe   : Cube → L2 SH (SphericalHarmonics::ProjectCubemap) → .lprobe
//      Reflection    : Cube → GGX Prefilter mip (BakedProbe::PrefilterMips) → .rprobe
//   3. Asset/Baked/<Scene>/ に書き、AssetDatabase.Refresh で .meta / GUID を作り、Component の BakedData に設定。
//
//   ISSUE-071 (Lightmap) / ISSUE-076 (Terrain LOD) の拡張点:
//     ・CaptureCube        : 任意位置の HDR Cube を返す (Lightmap の Final Gather / Sky Occlusion に使える)
//     ・WriteBakedAsset    : 資産パスの決定 → 書き込み → Refresh → GUID 化、の共通手順
//     ・LightingBakeRequest: Bake 要求の窓口 (Scope に Lightmap を足す)
//
// =======================================================================
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include <DirectXMath.h>

#include "BakedProbeFormat.h"
#include "LightingBakeRequest.h"

class PlayerPass;
struct SceneManagerContext;

namespace LightingBaker {

struct CaptureSettings {
	std::uint32_t faceSize = 32;
	float nearClip = 0.05f;
	float farClip = 1000.0f;
};

struct Result {
	std::uint32_t lightProbeGroups = 0;
	std::uint32_t lightProbes = 0;
	std::uint32_t reflectionProbes = 0;
	std::uint32_t failures = 0;
	double milliseconds = 0.0;
	std::string message;
};

// 任意位置の HDR Cube (mip 0 だけ) を描いて CPU へ読み戻す。
bool CaptureCube(
	PlayerPass& pass,
	SceneManagerContext& context,
	const bool* renderLayers,
	const DirectX::XMFLOAT3& position,
	const CaptureSettings& settings,
	BakedProbe::Cubemap& cube
);

// 論理パス ("Asset/Baked/...") へ書き、AssetDatabase を Refresh する。write は絶対パスを受け取る。
bool WriteBakedAsset(
	const std::string& logicalPath,
	const std::function<bool(const std::string& absolutePath, std::string* error)>& write,
	std::string* error
);

// 要求を処理する (RenderSystem::Draw の先頭)。要求が無ければ何もしない。
void ProcessPending(PlayerPass* pass, SceneManagerContext& context, const bool* renderLayers);

// --bake-lighting / --lod / --lod-bias / --mesh-lod / --probes の起動引数を 1 回だけ読む。
void ApplyCommandLineOnce();

} // namespace LightingBaker
