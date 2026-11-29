// =======================================================================
//
// PlayerMath.h
//
// Portable Player 用の最小限の行列演算。D3D11 版 (DirectXMath) と同じ
// Row-vector / Left-handed / Clip Z 0..1 の規約で、Shader へそのまま送る。
// DirectXMath を Web / macOS / Linux へ持ち込まないために自前で持つ。
//
// =======================================================================
#pragma once

#include <array>
#include <cmath>

namespace player {

struct Float3 {
	float x = 0, y = 0, z = 0;
	Float3 operator+(const Float3& o) const { return { x + o.x, y + o.y, z + o.z }; }
	Float3 operator-(const Float3& o) const { return { x - o.x, y - o.y, z - o.z }; }
	Float3 operator*(float s) const { return { x * s, y * s, z * s }; }
};
inline float Dot(const Float3& a, const Float3& b){ return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Float3 Cross(const Float3& a, const Float3& b){ return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
inline float Length(const Float3& v){ return std::sqrt(Dot(v, v)); }
inline Float3 Normalize(const Float3& v){ const float l = Length(v); return l > 1e-20f ? v * (1.0f / l) : Float3{ 0, 0, 1 }; }

struct Float4 { float x = 0, y = 0, z = 0, w = 0; };

// m[row][col]。v' = v * M (Row-vector)。
struct Matrix {
	std::array<float, 16> m{ 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
	float& at(int r, int c){ return m[static_cast<size_t>(r * 4 + c)]; }
	float at(int r, int c) const { return m[static_cast<size_t>(r * 4 + c)]; }
};

inline Matrix Multiply(const Matrix& a, const Matrix& b){
	Matrix r;
	for(int i = 0; i < 4; ++i)
		for(int j = 0; j < 4; ++j){
			float s = 0;
			for(int k = 0; k < 4; ++k) s += a.at(i, k) * b.at(k, j);
			r.at(i, j) = s;
		}
	return r;
}

inline Float4 Transform(const Float4& v, const Matrix& m){
	return {
		v.x * m.at(0,0) + v.y * m.at(1,0) + v.z * m.at(2,0) + v.w * m.at(3,0),
		v.x * m.at(0,1) + v.y * m.at(1,1) + v.z * m.at(2,1) + v.w * m.at(3,1),
		v.x * m.at(0,2) + v.y * m.at(1,2) + v.z * m.at(2,2) + v.w * m.at(3,2),
		v.x * m.at(0,3) + v.y * m.at(1,3) + v.z * m.at(2,3) + v.w * m.at(3,3) };
}

inline Float3 TransformPoint(const Float3& p, const Matrix& m){
	const Float4 r = Transform({ p.x, p.y, p.z, 1 }, m);
	return { r.x, r.y, r.z };
}

inline Matrix Scaling(const Float3& s){ Matrix r; r.at(0,0) = s.x; r.at(1,1) = s.y; r.at(2,2) = s.z; return r; }
inline Matrix Translation(const Float3& t){ Matrix r; r.at(3,0) = t.x; r.at(3,1) = t.y; r.at(3,2) = t.z; return r; }

// XMMatrixRotationQuaternion と同じ (quaternion = x, y, z, w)。
inline Matrix RotationQuaternion(float x, float y, float z, float w){
	Matrix r;
	const float xx = x * x, yy = y * y, zz = z * z, xy = x * y, xz = x * z, yz = y * z, wx = w * x, wy = w * y, wz = w * z;
	r.at(0,0) = 1 - 2 * (yy + zz); r.at(0,1) = 2 * (xy + wz);     r.at(0,2) = 2 * (xz - wy);
	r.at(1,0) = 2 * (xy - wz);     r.at(1,1) = 1 - 2 * (xx + zz); r.at(1,2) = 2 * (yz + wx);
	r.at(2,0) = 2 * (xz + wy);     r.at(2,1) = 2 * (yz - wx);     r.at(2,2) = 1 - 2 * (xx + yy);
	return r;
}

// 一般逆行列 (余因子展開)。特異なら単位行列。
inline Matrix Inverse(const Matrix& a){
	const auto& m = a.m;
	std::array<float, 16> inv{};
	inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
	inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
	inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
	inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
	inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
	inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
	inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
	inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
	inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
	inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
	inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
	inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
	inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
	inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
	inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
	inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];
	const float det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
	Matrix r;
	if(std::fabs(det) < 1e-30f) return r;
	for(size_t i = 0; i < 16; ++i) r.m[i] = inv[i] / det;
	return r;
}

// XMMatrixLookAtLH
inline Matrix LookAtLH(const Float3& eye, const Float3& target, const Float3& up){
	const Float3 zAxis = Normalize(target - eye);
	const Float3 xAxis = Normalize(Cross(up, zAxis));
	const Float3 yAxis = Cross(zAxis, xAxis);
	Matrix r;
	r.at(0,0) = xAxis.x; r.at(0,1) = yAxis.x; r.at(0,2) = zAxis.x; r.at(0,3) = 0;
	r.at(1,0) = xAxis.y; r.at(1,1) = yAxis.y; r.at(1,2) = zAxis.y; r.at(1,3) = 0;
	r.at(2,0) = xAxis.z; r.at(2,1) = yAxis.z; r.at(2,2) = zAxis.z; r.at(2,3) = 0;
	r.at(3,0) = -Dot(xAxis, eye); r.at(3,1) = -Dot(yAxis, eye); r.at(3,2) = -Dot(zAxis, eye); r.at(3,3) = 1;
	return r;
}

// XMMatrixPerspectiveFovLH
inline Matrix PerspectiveFovLH(float fovY, float aspect, float nearZ, float farZ){
	const float yScale = 1.0f / std::tan(fovY * 0.5f);
	const float xScale = yScale / aspect;
	const float range = farZ / (farZ - nearZ);
	Matrix r;
	r.m.fill(0);
	r.at(0,0) = xScale; r.at(1,1) = yScale; r.at(2,2) = range; r.at(2,3) = 1; r.at(3,2) = -range * nearZ;
	return r;
}

// XMMatrixOrthographicOffCenterLH
inline Matrix OrthographicOffCenterLH(float left, float right, float bottom, float top, float nearZ, float farZ){
	Matrix r;
	r.m.fill(0);
	r.at(0,0) = 2.0f / (right - left);
	r.at(1,1) = 2.0f / (top - bottom);
	r.at(2,2) = 1.0f / (farZ - nearZ);
	r.at(3,0) = (left + right) / (left - right);
	r.at(3,1) = (top + bottom) / (bottom - top);
	r.at(3,2) = nearZ / (nearZ - farZ);
	r.at(3,3) = 1;
	return r;
}

} // namespace player
