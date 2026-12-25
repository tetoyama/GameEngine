// =======================================================================
//
// PoseAdjust.h
//
// PoseAdjustComponent: アニメーションの姿勢に、骨の回転と手足の伸ばしを足す。FootIKSystem が足を合わせる前に呼ぶ。
//
// =======================================================================
#pragma once

#include <string>

#include <DirectXMath.h>

struct PoseAdjustComponent;
struct ModelRendererComponent;
class DebugLogService;

// 骨を動かしたら true (呼び出し側が CPU Skinning をやり直す)。
bool ApplyPoseAdjust(const DirectX::XMMATRIX& entityMatrix, const std::string& label, float deltaTime, DebugLogService* debug,
	PoseAdjustComponent& adjust, ModelRendererComponent& renderer);
