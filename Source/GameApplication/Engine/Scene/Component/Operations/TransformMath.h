// =======================================================================
//
// TransformMath.h
//
// TransformComponent定義後にincludeする実装ヘッダー。
//
// =======================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_set>

#include <DirectXMath.h>

namespace TransformMath {

inline DirectX::XMMATRIX CalculateLocalMatrix(
	const TransformComponent& transform
){
	return
		DirectX::XMMatrixScaling(
			transform.scale.x,
			transform.scale.y,
			transform.scale.z
		) *
		DirectX::XMMatrixRotationQuaternion(
			DirectX::XMLoadFloat4(&transform.GetRotation())
		) *
		DirectX::XMMatrixTranslation(
			transform.position.x,
			transform.position.y,
			transform.position.z
		);
}

inline DirectX::XMMATRIX CalculateWorldMatrix(
	const TransformComponent& transform,
	ComponentRegistry* componentRegistry
){
	DirectX::XMMATRIX world = CalculateLocalMatrix(transform);
	if(!componentRegistry){
		return world;
	}

	Entity parent = transform.parent;
	if(!parent){
		return world;
	}

	// 自己参照・複数Entityによる循環の両方を停止する。
	// 通常の浅い階層ではHeap確保なしの固定配列で訪問済みを判定する (ISSUE-030)。
	constexpr std::size_t inlineVisitedCapacity = 32;
	uint64_t inlineVisited[inlineVisitedCapacity];
	std::size_t inlineVisitedCount = 0;
	std::optional<std::unordered_set<uint64_t>> visitedParents;

	while(parent){
		const uint64_t packed = parent.GetPackedValue();
		bool seen = false;
		for(std::size_t index = 0; index < inlineVisitedCount; ++index){
			if(inlineVisited[index] == packed){
				seen = true;
				break;
			}
		}
		if(seen) break;
		if(inlineVisitedCount < inlineVisitedCapacity){
			inlineVisited[inlineVisitedCount++] = packed;
		} else{
			if(!visitedParents) visitedParents.emplace();
			if(!visitedParents->insert(packed).second) break;
		}

		const TransformComponent* parentTransform =
			componentRegistry->GetComponent<TransformComponent>(parent);
		if(!parentTransform){
			break;
		}

		world = world * CalculateLocalMatrix(*parentTransform);
		parent = parentTransform->parent;
	}

	return world;
}

inline Vector3 GetWorldPosition(
	const TransformComponent& transform,
	ComponentRegistry* componentRegistry
){
	DirectX::XMFLOAT4X4 matrix{};
	DirectX::XMStoreFloat4x4(
		&matrix,
		CalculateWorldMatrix(transform, componentRegistry)
	);
	return Vector3(matrix._41, matrix._42, matrix._43);
}

} // namespace TransformMath

// 既存コードを段階移行するための互換ラッパー。
inline DirectX::XMMATRIX TransformComponent::CalculateWorldMatrix(
	const TransformComponent* transform,
	ComponentRegistry* componentRegistry
) const {
	return TransformMath::CalculateWorldMatrix(
		transform ? *transform : *this,
		componentRegistry
	);
}

inline Vector3 TransformComponent::GetWorldPosition(
	ComponentRegistry* componentRegistry
) const {
	return TransformMath::GetWorldPosition(*this, componentRegistry);
}
