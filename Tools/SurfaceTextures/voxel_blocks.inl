// ブロックの画像 (Asset/Voxel/Texture)。generate_surfaces.cpp の --voxel が使う。
// 1 枚が 1 ブロックの物 (原木・草花・鉱石) と、数ブロックに広げて使う物 (岩・苔・砂岩) がある。Blocks.yaml の tile で決める。

void VoxelGravel(Surface& s){
	s.Fill([](float u, float v){
		const float fine = Fbm(u, v, 64, 4, 301, 0.7f);
		Texel t;
		t.color = Mix(Hex(0x3f3a34), Hex(0x5c554b), fine);
		t.height = 0.1f + fine * 0.1f;
		t.roughness = 0.92f;
		for(const int period : { 34, 20, 12 }){
			const float w = 0.5f / period, wx = u + (Fbm(u, v, period, 2, 303) - 0.5f) * w, wy = v + (Fbm(u, v, period, 2, 305) - 0.5f) * w;
			const Cell c = Voronoi(wx, wy, period, period, 310 + period);
			if(Hash(c.x, c.y, 311) > 0.72f) continue;
			const float body = 1 - c.d1 / Mix(0.32f, 0.55f, Hash(c.x, c.y, 312));
			if(body <= 0) continue;
			const float dome = std::sqrt(Sat(body * (2 - body))), tone = Hash(c.x, c.y, 313 + period);
			t.height = 0.15f + dome * 9.0f / period + tone * 0.1f;
			t.color = Mix(Mix(Hex(0x5d5750), Hex(0xa49a8c), tone), Hex(0x8a6f58), Hash(c.x, c.y, 314) * 0.35f) * (0.72f + 0.25f * dome + 0.2f * fine);
			t.roughness = 0.8f;
		}
		return t;
	});
}
void VoxelForestFloor(Surface& s){
	s.Fill([](float u, float v){
		const float n = Fbm(u, v, 10, 6, 321, 0.6f);
		Texel t;
		t.color = Mix(Hex(0x2b2013), Hex(0x4b3a24), n);
		t.height = n * 0.3f;
		t.roughness = 0.95f;
		return t;
	});
	for(int i = 0; i < 5200; ++i){      // 落ち葉と針葉
		const auto r = [&](int k){ return Hash(i, k, 322); };
		const float x0 = r(0) * N, y0 = r(1) * N, a = r(2) * 2 * Pi;
		const bool needle = r(3) < 0.62f;
		const float length = needle ? Mix(5, 13, r(4)) : Mix(4, 8, r(4)), width = needle ? 0.7f : length * 0.42f;
		const Color base = needle ? Mix(Hex(0x6e4f2a), Hex(0x8b6a3a), r(5)) : Mix(Mix(Hex(0x7c4a20), Hex(0xa87632), r(5)), Hex(0x5c5a26), r(6) * 0.6f);
		const float level = static_cast<float>(i) / 5200;
		const int reach = static_cast<int>(length) + 1;
		for(int dy = -reach; dy <= reach; ++dy) for(int dx = -reach; dx <= reach; ++dx){
			const float along = (dx * std::cos(a) + dy * std::sin(a)) / length, across = (-dx * std::sin(a) + dy * std::cos(a)) / width;
			if(std::fabs(along) > 1 || std::fabs(across) > 1 - along * along * 0.8f) continue;
			Texel& t = s.At(static_cast<int>(x0) + dx, static_cast<int>(y0) + dy);
			t.color = base * (0.55f + 0.5f * level + 0.15f * (1 - std::fabs(across)));
			t.height = 0.3f + level * 0.5f;
			t.roughness = 0.85f;
		}
	}
}
void MossOver(Surface& s, float amount, uint32_t seed, Color dark, Color bright, float glow = 0){
	for(int y = 0; y < N; ++y) for(int x = 0; x < N; ++x){
		const float u = (x + 0.5f) / N, v = (y + 0.5f) / N;
		const float cover = amount >= 1 ? 1 : Smooth(0.44f, 0.56f, Fbm(u, v, 5, 5, seed) + (amount - 0.5f) * 0.5f);
		if(cover <= 0) continue;
		const float clump = Fbm(u, v, 18, 4, seed + 1, 0.65f), fine = Fbm(u, v, 96, 2, seed + 2, 0.8f);
		Texel& t = s.At(x, y);
		t.color = Mix(t.color, Mix(dark, bright, Sat(clump * 0.9f + fine * 0.5f - 0.2f)) * (0.65f + 0.55f * fine), cover);
		t.height = Mix(t.height, t.height * 0.4f + 0.4f + clump * 0.35f + fine * 0.2f, cover);
		t.roughness = Mix(t.roughness, 0.96f, cover);
		if(glow > 0){
			const Cell c = Voronoi(u, v, 13, 13, seed + 5);
			t.emissive = Hex(0x4fe0c0) * (Smooth(0.28f, 0.0f, c.d1) * (Hash(c.x, c.y, seed + 6) > 0.5f ? 1.0f : 0.0f) * glow);
		}
	}
}
void VoxelMoss(Surface& s){ s.Fill([](float, float){ return Texel{ Hex(0x26330f), 0.2f, 0.95f }; }); MossOver(s, 1, 331, Hex(0x2f4214), Hex(0x86993f)); }
void VoxelGlowMoss(Surface& s){ s.Fill([](float, float){ return Texel{ Hex(0x10201c), 0.2f, 0.95f }; }); MossOver(s, 1, 341, Hex(0x122a28), Hex(0x3f7468), 1.0f); }
void VoxelMossyRock(Surface& s){ Rock(s); MossOver(s, 0.52f, 351, Hex(0x2f4214), Hex(0x7a8c3b)); }
void VoxelSandstone(Surface& s){
	s.Fill([](float u, float v){
		const float bend = Fbm(u, v, 3, 4, 361) * 0.10f, band = Noise(u, v + bend, 1, 14, 362), thin = Noise(u, v + bend, 2, 56, 363), grain = Fbm(u, v, 128, 2, 364, 0.8f);
		const float pit = Smooth(0.62f, 0.72f, Fbm(u, v, 24, 3, 365));
		Texel t;
		t.color = Mix(Hex(0xb28d5d), Hex(0xdcc08d), Sat(band * 0.8f + thin * 0.35f - 0.1f)) * (0.86f + 0.2f * grain) * Mix(1.0f, 0.82f, pit);
		t.height = 0.4f + Smooth(0.35f, 0.65f, band) * 0.35f + thin * 0.10f + grain * 0.06f - pit * 0.12f;
		t.roughness = 0.9f;
		return t;
	});
}
void VoxelIce(Surface& s){
	s.Fill([](float u, float v){
		const float deep = Fbm(u, v, 4, 5, 371), warp = Fbm(u, v, 5, 4, 372);
		const float crack = std::fabs(Noise(u + warp * 0.18f, v + warp * 0.13f, 4, 4, 373) - 0.5f), fine = std::fabs(Noise(u + warp * 0.1f, v, 9, 9, 374) - 0.5f);
		const float white = std::max(1 - Smooth(0.0f, 0.022f, crack), 0.6f * (1 - Smooth(0.0f, 0.018f, fine)));
		const Cell bubble = Voronoi(u, v, 38, 38, 375);
		const float dot = Hash(bubble.x, bubble.y, 376) < 0.25f ? Smooth(0.16f, 0.06f, bubble.d1) : 0;
		Texel t;
		t.color = Mix(Mix(Hex(0x6fa6cc), Hex(0xb4d7ea), Sat(deep * 1.4f - 0.2f)), Hex(0xeaf6fc), Sat(white * 0.7f + dot * 0.6f));
		t.height = 0.5f + deep * 0.12f - white * 0.03f;
		t.roughness = Mix(0.14f, 0.4f, Sat(white + deep * 0.3f));
		return t;
	});
}
void VoxelLava(Surface& s){
	s.Fill([](float u, float v){
		const float wx = u + (Fbm(u, v, 5, 4, 381) - 0.5f) * 0.16f, wy = v + (Fbm(u, v, 5, 4, 382) - 0.5f) * 0.16f;
		const Cell c = Voronoi(wx, wy, 6, 6, 383);
		const float gap = c.d2 - c.d1, crust = Smooth(0.05f, 0.22f, gap + (Fbm(u, v, 24, 3, 384) - 0.5f) * 0.18f), rough = Fbm(u, v, 40, 3, 385);
		Texel t;
		t.color = Mix(Hex(0xffa324), Hex(0x2a1712), crust);
		t.emissive = Mix(Mix(Hex(0xffc24a), Hex(0xff5a10), Smooth(0.0f, 0.6f, crust)), Hex(0x1c0500), crust);
		t.height = 0.2f + crust * (0.45f + rough * 0.3f);
		t.roughness = 0.85f;
		return t;
	});
}
void OreOver(Surface& s, uint32_t seed, Color dark, Color bright, float metallic, float roughness, float glow = 0){
	Rock(s);
	for(int y = 0; y < N; ++y) for(int x = 0; x < N; ++x){
		const float u = (x + 0.5f) / N, v = (y + 0.5f) / N;
		const float wx = u + (Fbm(u, v, 12, 3, seed) - 0.5f) * 0.09f, wy = v + (Fbm(u, v, 12, 3, seed + 1) - 0.5f) * 0.09f;
		const Cell c = Voronoi(wx, wy, 5, 5, seed + 2);
		if(Hash(c.x, c.y, seed + 3) > 0.55f) continue;
		const float body = Smooth(0.0f, 0.07f, Mix(0.2f, 0.36f, Hash(c.x, c.y, seed + 4)) - c.d1);
		if(body <= 0) continue;
		const Cell facet = Voronoi(u, v, 26, 26, seed + 5);
		const Color color = Mix(dark, bright, Hash(facet.x, facet.y, seed + 6));
		Texel& t = s.At(x, y);
		t.color = Mix(t.color, color, body);
		t.height = Mix(t.height, 0.62f + Hash(facet.x, facet.y, seed + 7) * 0.18f - facet.d1 * 0.12f, body);
		t.metallic = metallic * body;
		t.roughness = Mix(t.roughness, roughness, body);
		t.emissive = color * (glow * body);
	}
}
void VoxelOreCoal(Surface& s){ OreOver(s, 391, Hex(0x0c0c0e), Hex(0x2c2c30), 0, 0.45f); }
void VoxelOreIron(Surface& s){ OreOver(s, 401, Hex(0x9c6a4c), Hex(0xd9a98a), 0.5f, 0.5f); }
void VoxelOreGold(Surface& s){ OreOver(s, 411, Hex(0xb07a1c), Hex(0xffd45a), 1, 0.3f); }
void VoxelOreCrystal(Surface& s){ OreOver(s, 421, Hex(0x1c7fa8), Hex(0x8ff2ff), 0, 0.12f, 0.8f); }
void VoxelCrystal(Surface& s){
	s.Fill([](float u, float v){
		const Cell c = Voronoi(u, v, 7, 4, 431), fine = Voronoi(u, v, 19, 11, 432);
		const float edge = 1 - Smooth(0.0f, 0.10f, c.d2 - c.d1), tone = Hash(c.x, c.y, 433), slope = Hash(fine.x, fine.y, 434);
		Texel t;
		t.color = Mix(Mix(Hex(0x4a1f8c), Hex(0xa866f0), tone * 0.7f + slope * 0.3f), Hex(0xf0dcff), edge * 0.7f);
		t.emissive = Mix(Hex(0x3a1080), Hex(0xb060ff), Sat(tone * 0.6f + edge)) * 0.8f;
		t.height = 0.4f + tone * 0.3f + slope * 0.08f + edge * 0.1f - c.d1 * 0.2f;
		t.roughness = 0.12f;
		return t;
	});
}
void VoxelDripstone(Surface& s){
	s.Fill([](float u, float v){
		const float flow = Noise(u + (Fbm(u, v, 3, 3, 441) - 0.5f) * 0.06f, v, 13, 2, 442), fine = Noise(u, v, 48, 6, 443), ring = Noise(u, v, 2, 22, 444);
		Texel t;
		t.color = Mix(Hex(0x7a5f47), Hex(0xc9ac86), Sat(flow * 0.8f + ring * 0.25f)) * (0.82f + 0.25f * fine);
		t.height = 0.2f + flow * 0.55f + fine * 0.12f + ring * 0.08f;
		t.roughness = Mix(0.35f, 0.75f, ring);
		return t;
	});
}
void VoxelBark(Surface& s){
	s.Fill([](float u, float v){
		const float wx = u + (Fbm(u, v, 4, 3, 451) - 0.5f) * 0.10f;
		const Cell c = Voronoi(wx, v, 12, 4, 452);
		const float plate = Smooth(0.02f, 0.30f, c.d2 - c.d1), fiber = Noise(wx, v, 72, 10, 453), rough = Fbm(u, v, 24, 4, 454);
		Texel t;
		t.color = Mix(Hex(0x241810), Mix(Hex(0x5c422c), Hex(0x86684a), Hash(c.x, c.y, 455) * 0.5f + fiber * 0.5f), plate) * (0.8f + 0.3f * rough);
		t.height = plate * (0.5f + 0.2f * Hash(c.x, c.y, 456)) + fiber * 0.16f + rough * 0.12f;
		t.roughness = 0.94f;
		return t;
	});
}
void VoxelBirchBark(Surface& s){
	s.Fill([](float u, float v){
		const float peel = Noise(u, v, 3, 40, 461), stain = Fbm(u, v, 5, 4, 462), fine = Fbm(u, v, 96, 2, 463);
		const Cell c = Voronoi(u, v, 5, 15, 464);
		const float px = u * 5 - std::floor(u * 5) - 0.5f;
		const float mark = Hash(c.x, c.y, 465) < 0.5f ? Smooth(0.42f, 0.24f, std::hypot(c.d1 * 0.9f, px * 0.3f)) * Smooth(0.35f, 0.6f, Noise(u, v, 14, 90, 466)) : 0;
		Texel t;
		t.color = Mix(Mix(Hex(0xb8b0a2), Hex(0xeae6da), Sat(peel * 0.6f + stain * 0.6f)), Hex(0x2a2622), mark) * (0.92f + 0.12f * fine);
		t.height = 0.5f + peel * 0.14f - mark * 0.25f;
		t.roughness = 0.72f;
		return t;
	});
}
void VoxelLogTop(Surface& s){
	s.Fill([](float u, float v){
		const float x = u * 2 - 1, y = v * 2 - 1, warp = Fbm(u, v, 4, 4, 471) - 0.5f;
		const float r = std::hypot(x, y) * 0.75f + std::max(std::fabs(x), std::fabs(y)) * 0.25f + warp * 0.12f;
		const float ring = std::fabs(std::fmod(r * 9, 1.0f) * 2 - 1), bark = Smooth(0.86f, 0.92f, std::max(std::fabs(x), std::fabs(y)) + warp * 0.06f), fine = Fbm(u, v, 64, 3, 472);
		const float crack = (1 - Smooth(0.0f, 0.03f, std::fabs(std::sin(std::atan2(y, x) * 2.5f + warp * 3)))) * Smooth(0.15f, 0.5f, r);
		Texel t;
		t.color = Mix(Mix(Hex(0x9a7446), Hex(0xcda56c), ring) * (0.84f + 0.24f * fine) * Mix(1.0f, 0.55f, crack * 0.7f), Hex(0x3d2c1d), bark);
		t.height = 0.5f + ring * 0.05f - crack * 0.12f + bark * (0.15f + fine * 0.2f);
		t.roughness = 0.88f;
		return t;
	});
}
void VoxelCactus(Surface& s){
	s.Fill([](float u, float v){
		constexpr int Ribs = 6;
		const float rib = std::fabs(std::fmod(u * Ribs, 1.0f) * 2 - 1), fine = Fbm(u, v, 48, 3, 481), stain = Fbm(u, v, 4, 4, 482);
		Texel t;
		t.color = Mix(Hex(0x2f5426), Hex(0x6d9548), (1 - rib) * 0.7f + stain * 0.3f) * (0.85f + 0.2f * fine);
		t.height = (1 - rib) * 0.7f;
		t.roughness = 0.6f;
		const float px = (std::fmod(u * Ribs, 1.0f) - 0.5f) / Ribs, py = (std::fmod(v * 9, 1.0f) - 0.5f) / 9;
		if(std::hypot(px, py) < 0.012f){ t.color = Hex(0xe6dcb8); t.height += 0.15f; }
		return t;
	});
}
void VoxelCoral(Surface& s){
	s.Fill([](float u, float v){
		const Cell c = Voronoi(u, v, 16, 16, 491);
		const float n = Fbm(u, v, 6, 4, 492);
		Texel t;
		t.color = Mix(Hex(0xf2ece4), Hex(0xa39a90), Smooth(0.12f, 0.5f, c.d1)) * (0.75f + 0.4f * n);
		t.height = 0.7f - Smooth(0.10f, 0.45f, c.d1) * 0.3f + n * 0.3f - Smooth(0.14f, 0.05f, c.d1) * 0.3f;
		t.roughness = 0.75f;
		return t;
	});
}
// 横から見た草つきの土。上の縁から草が垂れる。
void VoxelGrassSide(Surface& s){
	Dirt(s);
	Surface grass;
	Grass(grass);
	for(int x = 0; x < N; ++x){
		const float u = (x + 0.5f) / N;
		const float hang = 0.10f + 0.10f * Noise(u, 0.3f, 9, 1, 501) + 0.12f * std::pow(Noise(u, 0.7f, 46, 1, 502), 2.0f);
		for(int y = 0; y < N; ++y){
			const float v = (y + 0.5f) / N;
			if(v > hang) { if(v < hang + 0.03f) s.At(x, y).ao = 0.6f; continue; }
			Texel t = grass.At(x, y);
			t.height = t.height * 0.4f + 0.75f;
			t.color = t.color * Mix(1.0f, 0.72f, v / hang);
			t.alpha = 0;                  // 0 = 気候の色を掛ける所
			s.At(x, y) = t;
		}
	}
}

// ---- 透かし ----
void Clear(Surface& s, Color color){ s.Fill([=](float, float){ Texel t; t.color = color; t.alpha = 0; t.height = 0.3f; t.roughness = 0.8f; return t; }); }
// 葉 1 枚。(x, y) から向き a へ。wrap しない描き方は At が折り返すので、縁に近い物は置かない。
void Leaf(Surface& s, float x0, float y0, float a, float length, float width, Color color, float depth, float vein = 0.75f){
	const int reach = static_cast<int>(length) + 2;
	const float c = std::cos(a), n = std::sin(a);
	for(int dy = -reach; dy <= reach; ++dy) for(int dx = -reach; dx <= reach; ++dx){
		const float along = (dx * c + dy * n) / length, across = (-dx * n + dy * c) / width;
		if(along < 0 || along > 1) continue;
		const float outline = std::sin(std::pow(along, 0.75f) * Pi);
		if(std::fabs(across) > outline) continue;
		Texel& t = s.At(static_cast<int>(x0) + dx, static_cast<int>(y0) + dy);
		const float mid = Smooth(0.0f, 0.16f, std::fabs(across));
		t.color = color * (Mix(vein, 1.0f, mid) * (0.84f + 0.22f * along));
		t.height = depth + 0.1f * std::fabs(across);
		t.alpha = 1;
		t.ao = Mix(0.55f, 1.0f, depth);
	}
}
void Foliage(Surface& s, Color dark, Color bright, bool needles, float snow){
	Clear(s, Mix(dark, bright, 0.35f));
	const int count = needles ? 520 : 560;
	const float scale = N / 512.0f;
	for(int i = 0; i < count; ++i){
		const auto r = [&](int k){ return Hash(i, k, needles ? 521u : 511u); };
		const float level = static_cast<float>(i) / count;
		const Color base = Mix(Mix(dark, bright, r(5)) * (0.5f + 0.6f * level), Hex(0xf4f8fb), snow > 0 && r(6) < snow * level * 1.5f ? 0.85f : 0.0f);
		const float x = r(0) * N, y = r(1) * N, a = r(2) * 2 * Pi;
		if(needles){
			const float length = Mix(26, 46, r(3)) * scale;
			for(int k = 0; k < 9; ++k) for(const float side : { -1.0f, 1.0f }){
				const float t = k / 9.0f;
				Leaf(s, x + std::cos(a) * length * t, y + std::sin(a) * length * t, a + side * 0.75f, length * 0.42f * (1 - t * 0.5f), 1.7f * scale, base * (0.85f + 0.3f * r(10 + k)), level);
			}
		}else Leaf(s, x, y, a, Mix(20, 36, r(3)) * scale, Mix(8, 13, r(4)) * scale, base, level);
	}
}
void VoxelLeaves(Surface& s){ Foliage(s, Hex(0x3a5a1e), Hex(0x86a544), false, 0); }
void VoxelNeedles(Surface& s){ Foliage(s, Hex(0x1f3a22), Hex(0x4d7346), true, 0); }
void VoxelNeedlesSnow(Surface& s){ Foliage(s, Hex(0x24402c), Hex(0x55785a), true, 0.8f); }

// 茎や細い葉。下 (y = N) から伸びる。曲がりながら細くなる。
void Blade(Surface& s, float x, float base, float height, float width, float bend, Color root, Color tip, float depth, float end = 0.08f){
	const int steps = static_cast<int>(height * 1.5f);
	for(int k = 0; k <= steps; ++k){
		const float t = static_cast<float>(k) / steps, px = x + bend * t * t, py = base - height * t, half = width * Mix(1.0f, end, std::pow(t, 1.4f));
		for(float w = -half; w <= half; w += 0.5f){
			const int ix = static_cast<int>(std::floor(px + w)), iy = static_cast<int>(std::floor(py));
			if(ix < 1 || iy < 1 || ix >= N - 1 || iy >= N) continue;
			Texel& p = s.At(ix, iy);
			p.color = Mix(root, tip, t) * (0.86f + 0.2f * (1 - std::fabs(w) / (half + 0.5f)));
			p.alpha = 1;
			p.height = depth;
			p.ao = Mix(0.45f, 1.0f, Sat(t * 1.8f));
		}
	}
}
void Tuft(Surface& s, uint32_t seed, int count, float low, float high, float width, Color root, Color tip, float spread = 0.62f){
	const float scale = N / 512.0f;
	for(int i = 0; i < count; ++i){
		const auto r = [&](int k){ return Hash(i, k, seed); };
		const float side = (r(0) - 0.5f) * 2, level = static_cast<float>(i) / count;
		Blade(s, N * (0.5f + side * spread * 0.5f), static_cast<float>(N), N * Mix(low, high, r(1)) * (1 - 0.35f * side * side), Mix(0.7f, 1.2f, r(2)) * width * scale,
			(side * 0.5f + r(3) - 0.5f) * N * 0.26f, root * (0.7f + 0.4f * level), Mix(tip, Hex(0xb4a45c), r(4) * 0.25f) * (0.7f + 0.4f * level), level);
	}
}
void PlantGrass(Surface& s){ Clear(s, Hex(0x4f6b26)); Tuft(s, 541, 62, 0.28f, 0.62f, 4.2f, Hex(0x35491a), Hex(0x86a340)); }
void PlantTallGrass(Surface& s){ Clear(s, Hex(0x4f6b26)); Tuft(s, 551, 70, 0.5f, 0.97f, 4.4f, Hex(0x35491a), Hex(0x8ba545)); }
void PlantReed(Surface& s){
	Clear(s, Hex(0x5a6e34));
	Tuft(s, 561, 16, 0.98f, 1.0f, 6.0f, Hex(0x5a6e34), Hex(0x7e8f48), 0.8f);
	for(int i = 0; i < 6; ++i) Blade(s, N * (0.15f + 0.14f * i), static_cast<float>(N), static_cast<float>(N), 5.0f * N / 512, 0, Hex(0x56692f), Hex(0x6d7d3b), 0.8f, 1.0f);
}
void PlantFern(Surface& s){
	Clear(s, Hex(0x39551f));
	const float scale = N / 512.0f;
	for(int i = 0; i < 11; ++i){
		const float side = (i - 5) / 5.0f, height = N * (0.86f - 0.38f * side * side), bend = side * N * 0.46f, level = Hash(i, 0, 571);
		const Color color = Mix(Hex(0x35581f), Hex(0x73943c), level);
		for(int k = 4; k < 30; ++k){
			const float t = k / 30.0f, x = N * 0.5f + bend * t * t, y = N - height * std::sin(t * 1.75f) / std::sin(1.75f) * 0.96f, a = std::atan2(-height * std::cos(t * 1.75f) * 1.75f, 2 * bend * t);
			if(y < 6 || x < 30 * scale || x > N - 30 * scale) continue;
			for(const float d : { -1.0f, 1.0f }) Leaf(s, x, y, a + d * 1.15f, (4 + 58 * std::sin(t * Pi) * 0.62f) * scale, 6.5f * scale, color * (0.75f + 0.35f * t), level);
		}
	}
}
void PlantDeadBush(Surface& s){
	Clear(s, Hex(0x6b5033));
	const std::function<void(float, float, float, float, int)> branch = [&](float x, float y, float a, float length, int depth){
		const float x1 = x + std::cos(a) * length, y1 = y + std::sin(a) * length;
		for(int k = 0; k <= static_cast<int>(length * 1.5f); ++k){
			const float t = k / (length * 1.5f), w = (depth * 1.4f + 0.6f) * N / 512;
			for(float d = -w; d <= w; d += 0.5f){
				const int ix = static_cast<int>(Mix(x, x1, t) - std::sin(a) * d), iy = static_cast<int>(Mix(y, y1, t) + std::cos(a) * d);
				if(ix < 1 || iy < 1 || ix >= N - 1 || iy >= N) continue;
				Texel& p = s.At(ix, iy);
				p.color = Mix(Hex(0x4c3823), Hex(0x94754c), Sat(0.5f + d / (w * 2)));
				p.alpha = 1;
			}
		}
		if(depth > 0) for(int k = 0; k < 3; ++k) branch(Mix(x, x1, 0.55f + 0.2f * k), Mix(y, y1, 0.55f + 0.2f * k), a + (Hash(static_cast<int>(x1), k, 581) - 0.5f) * 1.7f, length * 0.68f, depth - 1);
	};
	for(int i = 0; i < 4; ++i) branch(N * 0.5f, static_cast<float>(N), -Pi / 2 + (i - 1.5f) * 0.42f, N * 0.26f, 3);
}
void Flower(Surface& s, uint32_t seed, int stems, float size, int petals, Color inner, Color outer, Color heart, float low, float high){
	Clear(s, Hex(0x4c6a2a));
	Tuft(s, seed, 14, 0.15f, 0.36f, 4.0f, Hex(0x31471a), Hex(0x66863a), 0.4f);
	const float scale = N / 512.0f;
	for(int i = 0; i < stems; ++i){
		const auto r = [&](int k){ return Hash(i, k, seed + 1); };
		const float x = N * (0.5f + (stems == 1 ? 0 : (i / (stems - 1.0f) - 0.5f) * 0.3f)), height = N * Mix(low, high, r(0)), bend = (stems == 1 ? 0.1f : i / (stems - 1.0f) - 0.5f) * N * 0.4f;
		Blade(s, x, static_cast<float>(N), height, 3.6f * scale, bend, Hex(0x35501d), Hex(0x5d7d33), 0.6f, 0.6f);
		const float cx = x + bend, cy = N - height;
		for(int ring = 0; ring < 2; ++ring) for(int k = 0; k < petals; ++k){
			const float a = (k + ring * 0.5f) * 2 * Pi / petals + r(1);
			Leaf(s, cx, cy, a, size * (1 - 0.28f * ring) * scale, size * 0.36f * scale * (petals < 7 ? 1.4f : 0.7f), Mix(outer, inner, ring * 0.7f) * (0.85f + 0.25f * Hash(k, i, seed + 2)), 0.8f + 0.1f * ring, 0.85f);
		}
		Leaf(s, cx - size * 0.24f * scale, cy, 0, size * 0.48f * scale, size * 0.22f * scale, heart, 1.0f, 1.0f);
	}
}
void PlantPoppy(Surface& s){ Flower(s, 601, 3, 62, 5, Hex(0xa81414), Hex(0xe4371f), Hex(0x1c1512), 0.55f, 0.82f); }
void PlantDaisy(Surface& s){ Flower(s, 611, 5, 44, 12, Hex(0xe8e6dc), Hex(0xffffff), Hex(0xf0b41c), 0.42f, 0.74f); }
void PlantBlueBell(Surface& s){ Flower(s, 621, 5, 42, 6, Hex(0x3450c0), Hex(0x7090f0), Hex(0xe8e0a0), 0.42f, 0.76f); }
void PlantLavender(Surface& s){
	Clear(s, Hex(0x5a6a48));
	Tuft(s, 631, 22, 0.2f, 0.45f, 3.4f, Hex(0x46573a), Hex(0x7f9168), 0.5f);
	const float scale = N / 512.0f;
	for(int i = 0; i < 9; ++i){
		const float side = i / 8.0f - 0.5f, height = N * Mix(0.62f, 0.92f, Hash(i, 0, 632)), bend = side * N * 0.45f;
		Blade(s, N * (0.5f + side * 0.35f), static_cast<float>(N), height, 2.4f * scale, bend, Hex(0x4c5f3a), Hex(0x70824f), 0.6f, 0.7f);
		for(int k = 0; k < 26; ++k){
			const float t = 0.62f + 0.38f * k / 25.0f, x = N * (0.5f + side * 0.35f) + bend * t * t, y = N - height * t;
			Leaf(s, x, y, -Pi / 2 + (k % 2 ? 0.9f : -0.9f), 17 * scale * (1.15f - (t - 0.62f)), 6.5f * scale, Mix(Hex(0x6a4bb0), Hex(0xb79af0), Hash(k, i, 633)), 0.9f, 0.9f);
		}
	}
}
void PlantSeaweed(Surface& s){ Clear(s, Hex(0x2f5a30)); Tuft(s, 641, 12, 0.9f, 1.0f, 13.0f, Hex(0x1d3f26), Hex(0x5c8f42), 0.7f); }
// ---- 縦につながる草 (Blocks.yaml の connect: column) ----
// 根元・途中・先の 3 枚に分ける。画像の上下の縁では、どの葉も決まった場所を決まった太さで真上へ通るので、どう重ねても切れ目が出ない。
enum class Part { Root, Middle, Tip };
struct Strand { float x, width; Color dark, bright; float depth, end, swing, foot; };     // end: 先の画像での長さ (0..1)
// t の高さでの茎の位置。画像の縁では位置も傾きも同じになる。
float StrandAt(const Strand& strand, Part part, float t){
	const float x = strand.x + strand.swing * std::pow(std::sin(Pi * t), 2.0f) * (part == Part::Middle ? 1.0f : 0.6f);
	return part == Part::Root ? Mix(strand.foot, x, Smooth(0.0f, 0.85f, t)) : x;
}
void DrawStrand(Surface& s, const Strand& strand, Part part){
	const float length = part == Part::Tip ? strand.end : 1.0f;
	const int steps = N * 2;
	for(int k = 0; k < steps; ++k){
		const float t = (k + 0.5f) / steps;                 // 下から上へ
		if(t > length) break;
		const float along = t / length;
		const float x = StrandAt(strand, part, t);
		float half = strand.width;
		if(part == Part::Root) half *= Mix(0.55f, 1.0f, Smooth(0.0f, 0.85f, t));
		if(part == Part::Tip) half *= std::pow(std::max(1 - std::pow(along, 1.8f), 0.0f), 0.75f);
		const float shade = part == Part::Root ? Smooth(0.0f, 0.9f, t) : 1.0f;
		for(float w = -half; w <= half; w += 0.5f){
			const int ix = static_cast<int>(std::floor(x * N + w)), iy = N - 1 - static_cast<int>(t * N);
			if(ix < 1 || ix >= N - 1) continue;
			Texel& p = s.At(ix, iy);
			const float across = w / (half + 0.5f), rib = Smooth(0.0f, 0.22f, std::fabs(across));
			p.color = Mix(strand.dark, strand.bright, 0.55f * (1 - std::fabs(across)) + (part == Part::Tip ? 0.45f * along * along : 0.0f)) * (Mix(0.78f, 1.0f, rib) * Mix(0.55f, 1.0f, shade));
			p.alpha = 1;
			p.height = strand.depth + 0.12f * (1 - std::fabs(across));
			p.ao = Mix(0.45f, 1.0f, shade);
		}
	}
}
// 昆布のような広い葉。茎から短い葉も出す。
void Seaweed(Surface& s, Part part){
	Clear(s, Hex(0x35602f));
	const float scale = N / 512.0f;
	constexpr int Count = 7;
	for(int i = 0; i < Count; ++i){
		const auto r = [&](int k){ return Hash(i, k, 643); };
		const float level = static_cast<float>(i) / Count, place = (((i * 3) % Count) + 0.5f) / Count;
		const Strand strand{ 0.12f + 0.76f * place, Mix(10.0f, 19.0f, r(0)) * scale, Hex(0x24481f) * (0.75f + 0.4f * level), Hex(0x7a9a3c) * (0.75f + 0.4f * level), level * 0.8f, Mix(0.42f, 0.97f, r(1)), (r(2) < 0.5f ? -1.0f : 1.0f) * Mix(0.05f, 0.1f, r(3)), 0.5f + (place - 0.5f) * 0.5f };
		for(int k = 0; k < 5; ++k){       // 脇の葉。画像の縁をまたぐ物は無い
			const float t = 0.14f + 0.16f * k;
			if((part == Part::Root && t < 0.3f) || (part == Part::Tip && t > strand.end * 0.8f)) continue;
			const float x = StrandAt(strand, part, t);
			const float side = (k + i) % 2 ? 0.55f : Pi - 0.55f;
			if(x < 0.13f || x > 0.87f) continue;
			Leaf(s, x * N, (1 - t) * N, -side, Mix(52, 80, Hash(k, i, 644)) * scale, 10.0f * scale, Mix(strand.dark, strand.bright, 0.55f), strand.depth, 0.8f);
		}
		DrawStrand(s, strand, part);
	}
}
void PlantSeaweedRoot(Surface& s){ Seaweed(s, Part::Root); }
void PlantSeaweedMiddle(Surface& s){ Seaweed(s, Part::Middle); }
void PlantSeaweedTip(Surface& s){ Seaweed(s, Part::Tip); }
// 葦。茎は節があり、根元に細い葉、先に穂が付く。
void Reeds(Surface& s, Part part){
	Clear(s, Hex(0x63763a));
	const float scale = N / 512.0f;
	constexpr int Count = 9;
	if(part == Part::Root) Tuft(s, 563, 16, 0.45f, 0.95f, 5.5f, Hex(0x4c5f2c), Hex(0x8a9a4e), 0.8f);
	for(int i = 0; i < Count; ++i){
		const auto r = [&](int k){ return Hash(i, k, 565); };
		const float level = static_cast<float>(i) / Count, x = 0.1f + 0.8f * ((((i * 4) % Count) + 0.3f + 0.4f * r(0)) / Count);
		const Strand strand{ x, Mix(4.2f, 5.8f, r(1)) * scale, Hex(0x50642c) * (0.8f + 0.3f * level), Hex(0x93a552) * (0.8f + 0.3f * level), 0.4f + 0.5f * level, Mix(0.55f, 0.95f, r(2)), (r(3) - 0.5f) * 0.02f, 0.5f + (x - 0.5f) * 0.85f };
		for(int k = 0; k < 2; ++k){       // 節から出る葉
			const float t = 0.12f + 0.4f * k + 0.1f * r(5 + k), side = (i + k) % 2 ? 1.0f : -1.0f;
			if((part == Part::Tip && t > strand.end * 0.6f) || x + side * 0.16f < 0.02f || x + side * 0.16f > 0.98f) continue;
			Leaf(s, StrandAt(strand, part, t) * N, (1 - t) * N, side > 0 ? -1.05f : -(Pi - 1.05f), Mix(120, 160, r(7 + k)) * scale, 5.0f * scale, Mix(strand.dark, strand.bright, 0.5f), strand.depth, 0.85f);
		}
		DrawStrand(s, strand, part);
		if(part == Part::Tip && i % 2 == 0) for(int k = 0; k < 34; ++k){       // 穂
			const float t = strand.end * (0.72f + 0.28f * k / 33.0f), a = -Pi / 2 + (k % 2 ? 0.5f : -0.5f);
			Leaf(s, StrandAt(strand, part, t) * N, (1 - t) * N + 14 * scale, a, Mix(30, 14, k / 33.0f) * scale, 4.0f * scale, Mix(Hex(0x7a5a34), Hex(0xc0a06c), Hash(k, i, 566)), 0.95f, 0.9f);
		}
	}
}
void PlantReedRoot(Surface& s){ Reeds(s, Part::Root); }
void PlantReedMiddle(Surface& s){ Reeds(s, Part::Middle); }
void PlantReedTip(Surface& s){ Reeds(s, Part::Tip); }

// end: つるの垂れた先。4 本が別々の長さで終わる。
void PlantVine(Surface& s, bool glow, bool end = false){
	Clear(s, Hex(0x3a5a24));
	const float scale = N / 512.0f;
	for(int i = 0; i < 4; ++i){
		const float x = N * (0.2f + 0.2f * i), stop = end ? N * Mix(0.35f, 0.92f, Hash(i, 0, 656)) : static_cast<float>(N);
		// 縁の 1 画素まで描き、上下に並べた時に切れないようにする。
		for(int y = 0; y < static_cast<int>(stop); ++y) for(float w = -3.0f * scale; w <= 3.0f * scale; w += 0.5f){
			Texel& t = s.At(static_cast<int>(x + w * (end ? Mix(1.0f, 0.4f, y / stop) : 1.0f)), y);
			t.color = Hex(0x3b4a22) * (0.86f + 0.2f * (1 - std::fabs(w) / (3.0f * scale)));
			t.alpha = 1;
			t.height = 0.4f;
		}
		for(int k = 0; k < 15; ++k){
			if((k + 0.5f) * N / 15.0f > stop) break;
			const float a = (k % 2 ? 0.45f : Pi - 0.45f) + (Hash(k, i, 651) - 0.5f) * 0.6f;
			Leaf(s, x, (k + 0.5f) * N / 15.0f, a, Mix(30, 46, Hash(k, i, 652)) * scale, 13 * scale, Mix(Hex(0x35591f), Hex(0x7a9c45), Hash(k, i, 653)), 0.7f);
		}
		if(glow) for(int k = 0; k < 3; ++k){
			if(N * (0.18f + 0.3f * k + 0.1f * Hash(k, i, 655)) > stop) break;
			const float cx = x + (Hash(k, i, 654) - 0.5f) * 40 * scale, cy = N * (0.18f + 0.3f * k + 0.1f * Hash(k, i, 655)), radius = 17 * scale;
			for(int dy = -20; dy <= 20; ++dy) for(int dx = -20; dx <= 20; ++dx){
				const float d = std::hypot(static_cast<float>(dx), static_cast<float>(dy)) / radius;
				if(d > 1) continue;
				Texel& t = s.At(static_cast<int>(cx) + dx, static_cast<int>(cy) + dy);
				t.color = Mix(Hex(0xffe9a0), Hex(0xf0952a), d);
				t.emissive = t.color;
				t.alpha = 1;
			}
		}
	}
}
void PlantVinePlain(Surface& s){ PlantVine(s, false); }
void PlantGlowVine(Surface& s){ PlantVine(s, true); }
void PlantVineEnd(Surface& s){ PlantVine(s, false, true); }
void PlantGlowVineEnd(Surface& s){ PlantVine(s, true, true); }
void PlantGlowMushroom(Surface& s){
	Clear(s, Hex(0x2f6f78));
	const float scale = N / 512.0f;
	for(int i = 0; i < 4; ++i){
		const float x = N * (0.24f + 0.18f * i), height = N * Mix(0.3f, 0.72f, Hash(i, 0, 661)), wide = N * Mix(0.10f, 0.17f, Hash(i, 1, 661));
		Blade(s, x, static_cast<float>(N), height, 9 * scale, 0, Hex(0x9fb9b0), Hex(0xd6e8dc), 0.5f, 0.7f);
		for(int dy = 0; dy < static_cast<int>(wide); ++dy) for(int dx = -static_cast<int>(wide); dx <= static_cast<int>(wide); ++dx){
			const float ex = dx / wide, ey = dy / (wide * 0.8f);
			if(ex * ex + ey * ey > 1) continue;
			const int px = static_cast<int>(x) + dx, py = static_cast<int>(N - height) - dy + static_cast<int>(wide * 0.2f);
			if(px < 1 || px >= N - 1 || py < 1) continue;
			Texel& t = s.At(px, py);
			const Cell spot = Voronoi(px / static_cast<float>(N), py / static_cast<float>(N), 22, 22, 662);
			t.color = Mix(Mix(Hex(0x1c8f9c), Hex(0x49e0d8), ey), Hex(0xe0fff8), spot.d1 < 0.25f ? 0.8f : 0.0f);
			t.emissive = t.color * (0.55f + 0.45f * (1 - ey));
			t.alpha = 1;
		}
	}
}
void PlantCrystal(Surface& s){
	Clear(s, Hex(0x8a50e0));
	for(int i = 0; i < 9; ++i){
		const float a = -Pi / 2 + (i - 4) * 0.27f, length = N * Mix(0.4f, 0.92f, Hash(i, 0, 671)) * (1 - std::fabs(i - 4.0f) * 0.09f), width = N * Mix(0.035f, 0.065f, Hash(i, 1, 671));
		const float c = std::cos(a), n = std::sin(a);
		for(int y = 0; y < N; ++y) for(int x = 0; x < N; ++x){
			const float dx = x - N * 0.5f, dy = y - static_cast<float>(N), along = dx * c + dy * n, across = -dx * n + dy * c;
			const float w = along > length - width * 2 ? (length - along) * 0.5f : width;
			if(along < 0 || along > length || std::fabs(across) > w) continue;
			Texel& t = s.At(x, y);
			const float facet = across < -w * 0.3f ? 0.55f : across < w * 0.35f ? 1.0f : 0.78f;
			t.color = Mix(Hex(0x6a2fd0), Hex(0xdcb8ff), along / length) * facet;
			t.emissive = Mix(Hex(0x5018c0), Hex(0xc080ff), along / length) * facet;
			t.roughness = 0.12f;
			t.alpha = 1;
		}
	}
}

struct VoxelEntry { const wchar_t* name; void (*make)(Surface&); float strength; bool cutout = false; };
const VoxelEntry kVoxelBlocks[] = {
	{ L"Gravel", VoxelGravel, 26 }, { L"ForestFloor", VoxelForestFloor, 10 }, { L"Moss", VoxelMoss, 12 }, { L"GlowMoss", VoxelGlowMoss, 12 }, { L"MossyRock", VoxelMossyRock, 22 },
	{ L"Sandstone", VoxelSandstone, 16 }, { L"Ice", VoxelIce, 8 }, { L"Lava", VoxelLava, 16 }, { L"OreCoal", VoxelOreCoal, 20 }, { L"OreIron", VoxelOreIron, 20 }, { L"OreGold", VoxelOreGold, 20 },
	{ L"OreCrystal", VoxelOreCrystal, 20 }, { L"Crystal", VoxelCrystal, 14 }, { L"Dripstone", VoxelDripstone, 16 }, { L"Bark", VoxelBark, 14 }, { L"BirchBark", VoxelBirchBark, 6 }, { L"LogTop", VoxelLogTop, 10 },
	{ L"Cactus", VoxelCactus, 14 }, { L"Coral", VoxelCoral, 14 }, { L"GrassSide", VoxelGrassSide, 14 },
	{ L"Leaves", VoxelLeaves, 5, true }, { L"Needles", VoxelNeedles, 5, true }, { L"NeedlesSnow", VoxelNeedlesSnow, 5, true },
	{ L"PlantGrass", PlantGrass, 2, true }, { L"PlantTallGrass", PlantTallGrass, 2, true }, { L"PlantFern", PlantFern, 3, true }, { L"PlantDeadBush", PlantDeadBush, 3, true }, { L"PlantReed", PlantReed, 2, true },
	{ L"PlantPoppy", PlantPoppy, 3, true }, { L"PlantDaisy", PlantDaisy, 3, true }, { L"PlantBlueBell", PlantBlueBell, 3, true }, { L"PlantLavender", PlantLavender, 3, true }, { L"PlantSeaweed", PlantSeaweed, 2, true },
	{ L"PlantVine", PlantVinePlain, 3, true }, { L"PlantGlowVine", PlantGlowVine, 3, true }, { L"PlantGlowMushroom", PlantGlowMushroom, 3, true }, { L"PlantCrystal", PlantCrystal, 3, true },
	{ L"PlantSeaweedRoot", PlantSeaweedRoot, 3, true }, { L"PlantSeaweedMiddle", PlantSeaweedMiddle, 3, true }, { L"PlantSeaweedTip", PlantSeaweedTip, 3, true },
	{ L"PlantReedRoot", PlantReedRoot, 3, true }, { L"PlantReedMiddle", PlantReedMiddle, 3, true }, { L"PlantReedTip", PlantReedTip, 3, true },
	{ L"PlantVineEnd", PlantVineEnd, 3, true }, { L"PlantGlowVineEnd", PlantGlowVineEnd, 3, true },
};
