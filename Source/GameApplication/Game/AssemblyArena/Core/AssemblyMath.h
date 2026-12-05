#pragma once

// Assembly Arena core: integer grid cells, small float vectors and the four yaw
// orientations a part can face. Engine independent (no DirectX, no PhysX), so the
// core can be unit tested and promoted to a Construct domain module later.

#include <cmath>
#include <cstdint>

namespace AssemblyArena {

// Edge length of one grid cell in metres. Every part occupies exactly one cell.
inline constexpr float kCellSize = 0.5f;

struct Int3 {
	int x = 0;
	int y = 0;
	int z = 0;

	constexpr bool operator==(const Int3&) const noexcept = default;
	constexpr Int3 operator+(const Int3& o) const noexcept { return {x + o.x, y + o.y, z + o.z}; }
	constexpr Int3 operator-(const Int3& o) const noexcept { return {x - o.x, y - o.y, z - o.z}; }
};

struct Float3 {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;

	constexpr Float3 operator+(const Float3& o) const noexcept { return {x + o.x, y + o.y, z + o.z}; }
	constexpr Float3 operator-(const Float3& o) const noexcept { return {x - o.x, y - o.y, z - o.z}; }
	constexpr Float3 operator*(float s) const noexcept { return {x * s, y * s, z * s}; }
	constexpr float Dot(const Float3& o) const noexcept { return x * o.x + y * o.y + z * o.z; }
	float Length() const noexcept { return std::sqrt(Dot(*this)); }
};

// Six face neighbours, in a fixed order (+x, -x, +y, -y, +z, -z) so every graph
// walk visits cells in the same order on every run.
inline constexpr Int3 kFaceNeighbours[6] = {
	{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}
};

// rotation: 0 = facing +Z (vehicle forward), 1 = +X (right), 2 = -Z, 3 = -X (left).
inline constexpr uint8_t kRotationCount = 4;

constexpr Int3 FacingDirection(uint8_t rotation) noexcept {
	switch(rotation % kRotationCount){
		case 1: return {1, 0, 0};
		case 2: return {0, 0, -1};
		case 3: return {-1, 0, 0};
		default: return {0, 0, 1};
	}
}

constexpr Float3 FacingVector(uint8_t rotation) noexcept {
	const Int3 d = FacingDirection(rotation);
	return {static_cast<float>(d.x), static_cast<float>(d.y), static_cast<float>(d.z)};
}

// Yaw angle (radians, about +Y, left-handed engine convention: +Z forward, +X right).
inline float RotationYaw(uint8_t rotation) noexcept {
	return static_cast<float>(rotation % kRotationCount) * 1.57079632679f;
}

// Mirror across the x = 0 plane: +X and -X swap, +Z / -Z stay.
constexpr uint8_t MirrorRotationX(uint8_t rotation) noexcept {
	switch(rotation % kRotationCount){
		case 1: return 3;
		case 3: return 1;
		default: return static_cast<uint8_t>(rotation % kRotationCount);
	}
}

constexpr Int3 MirrorCellX(const Int3& cell) noexcept { return {-cell.x, cell.y, cell.z}; }

// Construct-local centre of a cell (the construct origin is the centre of cell 0,0,0).
constexpr Float3 CellCenter(const Int3& cell) noexcept {
	return {static_cast<float>(cell.x) * kCellSize, static_cast<float>(cell.y) * kCellSize,
		static_cast<float>(cell.z) * kCellSize};
}

constexpr uint64_t CellKey(const Int3& cell) noexcept {
	// 21 bits per axis is far beyond any build volume.
	const uint64_t x = static_cast<uint64_t>(static_cast<int64_t>(cell.x) + (1 << 20)) & 0x1FFFFFull;
	const uint64_t y = static_cast<uint64_t>(static_cast<int64_t>(cell.y) + (1 << 20)) & 0x1FFFFFull;
	const uint64_t z = static_cast<uint64_t>(static_cast<int64_t>(cell.z) + (1 << 20)) & 0x1FFFFFull;
	return (x << 42) | (y << 21) | z;
}

} // namespace AssemblyArena
