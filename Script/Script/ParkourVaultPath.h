#pragma once
// 乗り越えのクリップが想定する、体の足元の道すじ。{縁からの前後 (m), 高さ (縁を 1 とする)}。30 コマ / 秒。
// 動きの絵はこの道すじの上に居る前提で作られているので、体をここへ合わせないと手足が壁を突き抜ける。
struct VaultPathPoint { float along, height; };
struct VaultPath { int first, frames; const VaultPathPoint* points; int count; };
// 片手で越えて下へ (vault)
inline constexpr VaultPathPoint kVaultPath0[] = {{-3.312f, 0.000f}, {-3.145f, 0.000f}, {-2.979f, 0.000f}, {-2.812f, 0.000f}, {-2.645f, 0.000f}, {-2.479f, 0.000f}, {-2.312f, 0.000f}, {-2.145f, 0.000f}, {-1.979f, 0.000f}, {-1.812f, 0.000f}, {-1.646f, 0.000f}, {-1.483f, 0.000f}, {-1.323f, 0.000f}, {-1.166f, 0.000f}, {-1.013f, 0.004f}, {-0.863f, 0.114f}, {-0.716f, 0.397f}, {-0.572f, 0.732f}, {-0.431f, 0.953f}, {-0.294f, 1.000f}, {-0.158f, 0.998f}, {-0.023f, 0.983f}, {0.112f, 0.946f}, {0.247f, 0.897f}, {0.382f, 0.836f}, {0.517f, 0.759f}, {0.650f, 0.674f}, {0.778f, 0.582f}, {0.899f, 0.480f}, {1.018f, 0.374f}, {1.136f, 0.267f}, {1.255f, 0.155f}, {1.373f, 0.044f}, {1.491f, -0.072f}, {1.610f, -0.195f}, {1.728f, -0.327f}, {1.846f, -0.467f}, {1.965f, -0.618f}, {2.083f, -0.778f}, {2.201f, -0.948f}, {2.320f, -1.129f}, {2.438f, -1.319f}};
// 越えて向こうの床へ (hurdle)
inline constexpr VaultPathPoint kVaultPath1[] = {{-2.701f, 0.000f}, {-2.518f, 0.000f}, {-2.334f, 0.000f}, {-2.151f, 0.000f}, {-1.968f, 0.000f}, {-1.785f, 0.000f}, {-1.612f, 0.000f}, {-1.453f, 0.000f}, {-1.303f, 0.000f}, {-1.151f, 0.000f}, {-0.998f, 0.000f}, {-0.841f, 0.000f}, {-0.682f, 0.061f}, {-0.521f, 0.298f}, {-0.359f, 0.637f}, {-0.197f, 0.906f}, {-0.035f, 0.998f}, {0.127f, 1.000f}, {0.290f, 1.000f}, {0.452f, 1.000f}, {0.615f, 1.000f}, {0.778f, 0.954f}, {0.940f, 0.765f}, {1.103f, 0.469f}, {1.268f, 0.186f}, {1.436f, 0.027f}, {1.611f, 0.000f}, {1.792f, 0.000f}, {1.975f, 0.000f}, {2.158f, 0.000f}, {2.341f, 0.000f}, {2.525f, 0.000f}, {2.708f, 0.000f}, {2.891f, 0.000f}, {3.075f, 0.000f}, {3.258f, 0.000f}};
// 上へ乗る (mantle)
inline constexpr VaultPathPoint kVaultPath2[] = {{-1.588f, 0.000f}, {-1.421f, 0.000f}, {-1.255f, 0.000f}, {-1.088f, 0.000f}, {-0.926f, 0.000f}, {-0.777f, 0.000f}, {-0.640f, 0.000f}, {-0.504f, 0.019f}, {-0.369f, 0.098f}, {-0.234f, 0.244f}, {-0.099f, 0.438f}, {0.036f, 0.643f}, {0.171f, 0.822f}, {0.306f, 0.942f}, {0.451f, 0.994f}, {0.611f, 1.000f}, {0.782f, 1.000f}, {0.953f, 1.000f}, {1.125f, 1.000f}, {1.296f, 1.000f}, {1.468f, 1.000f}, {1.640f, 1.000f}, {1.811f, 1.000f}, {1.983f, 1.000f}};
// 高い台へ、両手で縁に掴まって引き上げる (climb)。高さは m で、縁が kHighEdge。掴まっている間は前へ進まないので、時間で進める
inline constexpr VaultPathPoint kVaultPath3[] = {{-2.461f, 0.000f}, {-2.301f, 0.000f}, {-2.141f, 0.000f}, {-1.984f, 0.000f}, {-1.831f, 0.000f}, {-1.683f, 0.000f}, {-1.543f, 0.000f}, {-1.410f, 0.000f}, {-1.285f, 0.006f}, {-1.160f, 0.061f}, {-1.035f, 0.140f}, {-0.907f, 0.241f}, {-0.781f, 0.371f}, {-0.665f, 0.500f}, {-0.560f, 0.626f}, {-0.464f, 0.751f}, {-0.385f, 0.850f}, {-0.313f, 0.927f}, {-0.261f, 0.982f}, {-0.255f, 0.993f}, {-0.254f, 0.995f}, {-0.254f, 0.997f}, {-0.253f, 1.000f}, {-0.253f, 1.015f}, {-0.253f, 1.046f}, {-0.253f, 1.089f}, {-0.253f, 1.139f}, {-0.253f, 1.191f}, {-0.252f, 1.258f}, {-0.252f, 1.341f}, {-0.252f, 1.430f}, {-0.251f, 1.515f}, {-0.247f, 1.588f}, {-0.237f, 1.656f}, {-0.224f, 1.721f}, {-0.210f, 1.779f}, {-0.189f, 1.829f}, {-0.161f, 1.871f}, {-0.128f, 1.909f}, {-0.092f, 1.943f}, {-0.053f, 1.978f}, {-0.014f, 2.015f}, {0.025f, 2.052f}, {0.061f, 2.089f}, {0.093f, 2.126f}, {0.122f, 2.164f}, {0.151f, 2.204f}, {0.179f, 2.248f}, {0.207f, 2.292f}, {0.236f, 2.335f}, {0.266f, 2.374f}, {0.295f, 2.406f}, {0.323f, 2.438f}, {0.351f, 2.468f}, {0.377f, 2.491f}, {0.402f, 2.500f}, {0.425f, 2.500f}, {0.446f, 2.500f}, {0.465f, 2.500f}, {0.482f, 2.500f}, {0.497f, 2.500f}, {0.511f, 2.500f}, {0.523f, 2.500f}, {0.535f, 2.500f}, {0.545f, 2.500f}};
inline constexpr float kHighEdge = 2.5f, kHighGrab = 26.0f, kHighHang = 0.98f;     // 縁の高さ、掴むコマ、その時の足元の高さ
inline constexpr VaultPath kVaultPaths[] = {{8, 55, kVaultPath0, 42}, {8, 43, kVaultPath1, 36}, {8, 31, kVaultPath2, 24}, {8, 72, kVaultPath3, 65}};

// 高い台の道すじの、コマに当たる足元の位置。縁より下は、掴む所までを台の高さに合わせて伸び縮みさせ、掴んだ後は縁からの距離を保つ。
inline VaultPathPoint HighRoot(float frame, float rise){
	const VaultPath& path = kVaultPaths[3];
	float at = frame - static_cast<float>(path.first);
	at = at < 0.0f ? 0.0f : at > static_cast<float>(path.count - 1) ? static_cast<float>(path.count - 1) : at;
	const int i = static_cast<int>(at), next = i + 1 < path.count ? i + 1 : i;
	const float t = at - static_cast<float>(i);
	const VaultPathPoint &a = path.points[i], &b = path.points[next];
	const float height = a.height + (b.height - a.height) * t, hang = rise - (kHighEdge - kHighHang);
	return {a.along + (b.along - a.along) * t, height < kHighHang ? height / kHighHang * hang : rise - (kHighEdge - height)};
}

// 縁からの前後 (m) に当たるコマ (小数)。道すじの外は端で止まる。
inline float VaultFrame(const VaultPath& path, float along){
	const VaultPathPoint* p = path.points;
	int i = 0;
	while(i + 2 < path.count && p[i + 1].along <= along) ++i;
	const float t = (along - p[i].along) / (p[i + 1].along - p[i].along);
	return static_cast<float>(path.first + i) + (t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t);
}
inline float VaultHeight(const VaultPath& path, float frame){
	float at = frame - static_cast<float>(path.first);
	at = at < 0.0f ? 0.0f : at > static_cast<float>(path.count - 1) ? static_cast<float>(path.count - 1) : at;
	const int i = static_cast<int>(at), next = i + 1 < path.count ? i + 1 : i;
	return path.points[i].height + (path.points[next].height - path.points[i].height) * (at - static_cast<float>(i));
}
