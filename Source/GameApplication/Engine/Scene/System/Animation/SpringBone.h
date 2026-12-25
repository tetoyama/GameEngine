// =======================================================================
//
// SpringBone.h
//
// SpringBoneComponent: 髪や服の骨を揺らす。FootIKSystem が、姿勢を決め終えた後に呼ぶ。
//
// =======================================================================
#pragma once

#include <string>

#include <DirectXMath.h>

struct SpringBoneComponent;
struct ModelRendererComponent;
class DebugLogService;

// 骨を動かしたら true (呼び出し側が CPU Skinning をやり直す)。
bool ApplySpringBone(const DirectX::XMMATRIX& entityMatrix, const std::string& label, float deltaTime, DebugLogService* debug,
	SpringBoneComponent& spring, ModelRendererComponent& renderer);
