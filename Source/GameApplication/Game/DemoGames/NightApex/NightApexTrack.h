#pragma once

// NIGHT APEX: centre line of the circuit (closed loop, nearly equal spacing) and queries on it.
// The generator samples an original Catmull-Rom loop and passes the points as `TrackPoints`.

#include "Game/DemoGames/Common/DemoGameKit.h"

#include <vector>

namespace DemoGames::NightApex {

struct TrackSample {
	Vector3 position;
	Vector3 tangent;   // unit, XZ plane
	Vector3 right;     // unit, XZ plane (LH: right of +z is +x)
	float curvature = 0.0f;
};

class Track {
public:
	void Build(const std::vector<Vector3>& points) {
		m_points = points;
		const size_t n = m_points.size();
		m_cumulative.assign(n + 1, 0.0f);
		for(size_t i = 0; i < n; ++i) {
			const Vector3 d = m_points[(i + 1) % n] - m_points[i];
			m_cumulative[i + 1] = m_cumulative[i] + LengthXZ(d);
		}
		m_length = n ? m_cumulative[n] : 0.0f;
		m_tangent.assign(n, Vector3(0, 0, 1));
		m_curvature.assign(n, 0.0f);
		for(size_t i = 0; i < n && n > 2; ++i) {
			const Vector3 a = m_points[(i + n - 1) % n];
			const Vector3 b = m_points[(i + 1) % n];
			Vector3 t = Flat(b - a);
			if(t.length() > 1e-4f) m_tangent[i] = t.normalize();
		}
		const int span = 3;
		for(size_t i = 0; i < n && n > 2 * span; ++i) {
			const Vector3& a = m_points[(i + n - span) % n];
			const Vector3& b = m_points[i];
			const Vector3& c = m_points[(i + span) % n];
			const float h1 = std::atan2(b.x - a.x, b.z - a.z);
			const float h2 = std::atan2(c.x - b.x, c.z - b.z);
			const float ds = LengthXZ(b - a) + LengthXZ(c - b);
			m_curvature[i] = ds > 1e-3f ? WrapAngle(h2 - h1) / (ds * 0.5f) : 0.0f;
		}
		m_minX = m_minZ = 1e9f;
		m_maxX = m_maxZ = -1e9f;
		for(const Vector3& p : m_points) {
			m_minX = (std::min)(m_minX, p.x); m_maxX = (std::max)(m_maxX, p.x);
			m_minZ = (std::min)(m_minZ, p.z); m_maxZ = (std::max)(m_maxZ, p.z);
		}
	}

	bool Valid() const { return m_points.size() >= 8 && m_length > 1.0f; }
	size_t Count() const { return m_points.size(); }
	float Length() const { return m_length; }
	const Vector3& Point(size_t i) const { return m_points[i % m_points.size()]; }
	float Curvature(size_t i) const { return m_curvature[i % m_curvature.size()]; }
	float DistanceAt(size_t i) const { return m_cumulative[i % m_points.size()]; }
	float MinX() const { return m_minX; }
	float MaxX() const { return m_maxX; }
	float MinZ() const { return m_minZ; }
	float MaxZ() const { return m_maxZ; }

	float Wrap(float s) const {
		if(m_length <= 0.0f) return 0.0f;
		s = std::fmod(s, m_length);
		return s < 0.0f ? s + m_length : s;
	}

	size_t IndexAt(float s) const {
		s = Wrap(s);
		// points are close to evenly spaced: start from the estimate, then walk
		const size_t n = m_points.size();
		size_t i = static_cast<size_t>(s / m_length * static_cast<float>(n)) % n;
		for(int guard = 0; guard < 8 && m_cumulative[i] > s; ++guard) i = (i + n - 1) % n;
		for(int guard = 0; guard < 8 && m_cumulative[i + 1] < s; ++guard) i = (i + 1) % n;
		return i;
	}

	TrackSample Sample(float s) const {
		TrackSample out;
		if(!Valid()) return out;
		s = Wrap(s);
		const size_t i = IndexAt(s);
		const size_t j = (i + 1) % m_points.size();
		const float segment = (std::max)(1e-4f, m_cumulative[i + 1] - m_cumulative[i]);
		const float f = Clamp01((s - m_cumulative[i]) / segment);
		out.position = Vec3Lerp(m_points[i], m_points[j], f);
		Vector3 t = Vec3Lerp(m_tangent[i], m_tangent[j], f);
		out.tangent = t.length() > 1e-4f ? t.normalize() : Vector3(0, 0, 1);
		out.right = Vector3(out.tangent.z, 0.0f, -out.tangent.x);
		out.curvature = Lerp(m_curvature[i], m_curvature[j], f);
		return out;
	}

	// Distance along the loop of the closest point to p. hint < 0 searches every segment.
	float Project(const Vector3& p, int hint, int* outIndex = nullptr, float* outLateral = nullptr) const {
		const int n = static_cast<int>(m_points.size());
		if(n < 2) return 0.0f;
		int begin = 0, count = n;
		if(hint >= 0) { begin = hint - 14; count = 29; }
		float best = 1e30f, bestS = 0.0f, bestLateral = 0.0f;
		int bestIndex = 0;
		for(int k = 0; k < count; ++k) {
			const int i = ((begin + k) % n + n) % n;
			const Vector3& a = m_points[static_cast<size_t>(i)];
			const Vector3& b = m_points[static_cast<size_t>((i + 1) % n)];
			const Vector3 ab = Flat(b - a);
			const Vector3 ap = Flat(p - a);
			const float len2 = (std::max)(1e-6f, ab.dot(ab));
			const float f = Clamp01(ap.dot(ab) / len2);
			const Vector3 closest = a + ab * f;
			const Vector3 d = Flat(p - closest);
			const float dist2 = d.dot(d);
			if(dist2 < best) {
				best = dist2;
				bestIndex = i;
				bestS = m_cumulative[static_cast<size_t>(i)] + std::sqrt(len2) * f;
				const Vector3 tangent = ab * (1.0f / std::sqrt(len2));
				bestLateral = d.x * tangent.z - d.z * tangent.x; // + = right of the line
			}
		}
		if(outIndex) *outIndex = bestIndex;
		if(outLateral) *outLateral = bestLateral;
		return Wrap(bestS);
	}

	// Signed shortest difference b - a along the loop, in [-L/2, L/2].
	float Delta(float a, float b) const {
		float d = b - a;
		const float half = m_length * 0.5f;
		while(d > half) d -= m_length;
		while(d < -half) d += m_length;
		return d;
	}

	// Speed profile for an AI: corner speed from curvature, then braking zones (two passes around the loop).
	std::vector<float> SpeedProfile(float lateralAccel, float brakeAccel, float topSpeed) const {
		const size_t n = m_points.size();
		std::vector<float> v(n, topSpeed);
		for(size_t i = 0; i < n; ++i) {
			const float k = std::fabs(m_curvature[i]);
			v[i] = (std::min)(topSpeed, std::sqrt(lateralAccel / (std::max)(k, 1e-4f)));
		}
		for(int pass = 0; pass < 2; ++pass) {
			for(size_t step = 0; step < n; ++step) {
				const size_t i = (n - 1 - step + n) % n;
				const size_t j = (i + 1) % n;
				const float ds = m_cumulative[i + 1] - m_cumulative[i];
				v[i] = (std::min)(v[i], std::sqrt(v[j] * v[j] + 2.0f * brakeAccel * ds));
			}
		}
		return v;
	}

private:
	std::vector<Vector3> m_points;
	std::vector<Vector3> m_tangent;
	std::vector<float> m_curvature;
	std::vector<float> m_cumulative;
	float m_length = 0.0f;
	float m_minX = 0.0f, m_maxX = 0.0f, m_minZ = 0.0f, m_maxZ = 0.0f;
};

} // namespace DemoGames::NightApex
