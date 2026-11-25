// =======================================================================
// RHIFrameGraphTypes.h
//
// Frame Graph資源のBackend非依存Desc。
// =======================================================================
#pragma once

#include <cstdint>
#include <string>

#include "RHIDescriptors.h"

namespace RHI {

enum class FrameResourceUsage : uint8_t {
	None = 0,
	ShaderResource = 1u << 0,
	RenderTarget = 1u << 1,
	DepthStencil = 1u << 2,
	UnorderedAccess = 1u << 3,
	IndirectArgs = 1u << 4
};

constexpr FrameResourceUsage operator|(FrameResourceUsage lhs, FrameResourceUsage rhs) noexcept {
	return static_cast<FrameResourceUsage>(static_cast<uint8_t>(lhs) | static_cast<uint8_t>(rhs));
}

constexpr bool HasUsage(FrameResourceUsage value, FrameResourceUsage flag) noexcept {
	return (static_cast<uint8_t>(value) & static_cast<uint8_t>(flag)) != 0;
}

enum class FrameResourceKind : uint8_t { Texture2D, Buffer };

struct FrameResourceDesc {
	FrameResourceKind kind = FrameResourceKind::Texture2D;
	FrameResourceUsage usage = FrameResourceUsage::ShaderResource;
	// Texture2D
	uint32_t width = 0;
	uint32_t height = 0;
	uint16_t mipLevels = 1;
	Format format = Format::Unknown;
	// Buffer（structuredStride == 0 ならRaw / Typed扱いしない単純Buffer）
	uint32_t structuredStride = 0;
	uint32_t elementCount = 0;

	static FrameResourceDesc Texture(
		uint32_t width,
		uint32_t height,
		Format format,
		FrameResourceUsage usage = FrameResourceUsage::ShaderResource | FrameResourceUsage::RenderTarget,
		uint16_t mipLevels = 1
	) noexcept {
		FrameResourceDesc desc;
		desc.kind = FrameResourceKind::Texture2D;
		desc.width = width;
		desc.height = height;
		desc.format = format;
		desc.usage = usage;
		desc.mipLevels = mipLevels == 0 ? 1 : mipLevels;
		return desc;
	}

	static FrameResourceDesc Depth(uint32_t width, uint32_t height, Format format = Format::D32_Float) noexcept {
		return Texture(width, height, format,
			FrameResourceUsage::ShaderResource | FrameResourceUsage::DepthStencil);
	}

	static FrameResourceDesc StructuredBuffer(
		uint32_t stride,
		uint32_t count,
		FrameResourceUsage usage = FrameResourceUsage::ShaderResource | FrameResourceUsage::UnorderedAccess
	) noexcept {
		FrameResourceDesc desc;
		desc.kind = FrameResourceKind::Buffer;
		desc.structuredStride = stride;
		desc.elementCount = count;
		desc.usage = usage;
		return desc;
	}

	friend bool operator==(const FrameResourceDesc&, const FrameResourceDesc&) noexcept = default;

	uint64_t ByteSizeEstimate() const noexcept;
	std::string ToString() const;
};

inline uint32_t FormatBytesPerPixel(Format format) noexcept {
	switch(format){
		case Format::R8_UNorm: return 1;
		case Format::RG8_UNorm: case Format::R16_UInt: case Format::R16_Float: return 2;
		case Format::RGBA8_UNorm: case Format::BGRA8_UNorm: case Format::R32_UInt:
		case Format::R32_Float: case Format::RG16_Float: case Format::D24_UNorm_S8_UInt:
		case Format::D32_Float: return 4;
		case Format::RG32_Float: case Format::RGBA16_Float: case Format::D32_Float_S8X24_UInt: return 8;
		case Format::RGB32_Float: return 12;
		case Format::RGBA32_Float: case Format::RGBA32_UInt: return 16;
		case Format::Unknown: break;
	}
	return 0;
}

inline const char* FormatName(Format format) noexcept {
	switch(format){
		case Format::Unknown: return "Unknown";
		case Format::R8_UNorm: return "R8";
		case Format::RG8_UNorm: return "RG8";
		case Format::RGBA8_UNorm: return "RGBA8";
		case Format::BGRA8_UNorm: return "BGRA8";
		case Format::R16_UInt: return "R16U";
		case Format::R32_UInt: return "R32U";
		case Format::R16_Float: return "R16F";
		case Format::R32_Float: return "R32F";
		case Format::RG16_Float: return "RG16F";
		case Format::RG32_Float: return "RG32F";
		case Format::RGB32_Float: return "RGB32F";
		case Format::RGBA16_Float: return "RGBA16F";
		case Format::RGBA32_Float: return "RGBA32F";
		case Format::RGBA32_UInt: return "RGBA32U";
		case Format::D24_UNorm_S8_UInt: return "D24S8";
		case Format::D32_Float: return "D32F";
		case Format::D32_Float_S8X24_UInt: return "D32FS8";
	}
	return "?";
}

inline uint64_t FrameResourceDesc::ByteSizeEstimate() const noexcept {
	if(kind == FrameResourceKind::Buffer){
		return static_cast<uint64_t>(structuredStride == 0 ? 4 : structuredStride) * elementCount;
	}
	uint64_t total = 0;
	uint64_t w = width, h = height;
	for(uint16_t mip = 0; mip < mipLevels; ++mip){
		total += w * h * FormatBytesPerPixel(format);
		w = w > 1 ? w / 2 : 1;
		h = h > 1 ? h / 2 : 1;
	}
	return total;
}

inline std::string FrameResourceDesc::ToString() const {
	if(kind == FrameResourceKind::Buffer){
		return "Buffer " + std::to_string(elementCount) + "x" + std::to_string(structuredStride) + "B";
	}
	std::string text = std::to_string(width) + "x" + std::to_string(height) + " " + FormatName(format);
	if(mipLevels > 1) text += " mips=" + std::to_string(mipLevels);
	return text;
}

} // namespace RHI
