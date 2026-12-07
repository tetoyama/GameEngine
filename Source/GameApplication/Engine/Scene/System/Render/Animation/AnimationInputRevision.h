#pragma once

#include <bit>
#include <cstdint>
#include <span>
#include <string_view>

#include "Resources/Data/modelData.h"

namespace AnimationInputRevision {

inline void HashByte(std::uint64_t& hash, std::uint8_t value) noexcept {
	hash ^= value;
	hash *= 1099511628211ull;
}

inline void HashUint32(std::uint64_t& hash, std::uint32_t value) noexcept {
	for(unsigned shift = 0; shift < 32; shift += 8){
		HashByte(hash, static_cast<std::uint8_t>(value >> shift));
	}
}

inline void HashString(
	std::uint64_t& hash,
	std::string_view value
) noexcept {
	HashUint32(hash, static_cast<std::uint32_t>(value.size()));
	for(const unsigned char character : value){
		HashByte(hash, character);
	}
}

inline std::uint64_t Compute(
	std::span<const AnimationBlend> animations,
	float animationTime
) noexcept {
	std::uint64_t hash = 14695981039346656037ull;
	HashUint32(hash, static_cast<std::uint32_t>(animations.size()));
	for(const AnimationBlend& animation : animations){
		HashString(hash, animation.name);
		HashUint32(hash, std::bit_cast<std::uint32_t>(animation.weight));
		HashUint32(
			hash,
			std::bit_cast<std::uint32_t>(animation.animationStartTime)
		);
		HashByte(hash, animation.isLoop ? 1u : 0u);
	}
	HashUint32(hash, std::bit_cast<std::uint32_t>(animationTime));
	return hash == 0 ? 1 : hash;
}

// Animator (ISSUE-060) の追加 Layer と Root Motion 固定 Bone も含めた Signature。
// 追加 Layer が無く lockBone < 0 なら上の Compute と同じ値になる (既存の Pose 判定を変えない)。
inline std::uint64_t Compute(
	std::span<const AnimationBlend> animations,
	float animationTime,
	std::span<const AnimationLayerBlend> layers,
	std::int32_t rootMotionLockBone
) noexcept {
	std::uint64_t hash = Compute(animations, animationTime);
	if(layers.empty() && rootMotionLockBone < 0) return hash;
	HashUint32(hash, static_cast<std::uint32_t>(layers.size()));
	for(const AnimationLayerBlend& layer : layers){
		HashUint32(hash, std::bit_cast<std::uint32_t>(layer.weight));
		HashByte(hash, layer.additive ? 1u : 0u);
		HashUint32(hash, static_cast<std::uint32_t>(layer.boneMask.size()));
		for(const float mask : layer.boneMask) HashUint32(hash, std::bit_cast<std::uint32_t>(mask));
		const std::uint64_t blends = Compute(layer.blends, 0.0f);
		HashUint32(hash, static_cast<std::uint32_t>(blends));
		HashUint32(hash, static_cast<std::uint32_t>(blends >> 32));
	}
	HashUint32(hash, static_cast<std::uint32_t>(rootMotionLockBone));
	return hash == 0 ? 1 : hash;
}

template<typename Component>
std::uint64_t ComputeFor(const Component& component) noexcept {
	return Compute(
		component.blendedAnimations,
		component.animationTime,
		component.animatorLayers,
		component.rootMotionLockBone
	);
}

} // namespace AnimationInputRevision
