// 画像を PNG で書く (圧縮なし、std のみ)。
#pragma once
#include <array>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

struct Image {
	int width = 0, height = 0;
	std::vector<std::uint8_t> rgb;
	Image(int w, int h) : width(w), height(h), rgb(static_cast<std::size_t>(w) * h * 3){}
	void Set(int x, int y, float r, float g, float b){
		std::uint8_t* at = &rgb[(static_cast<std::size_t>(y) * width + x) * 3];
		const auto byte = [](float value){ return static_cast<std::uint8_t>(value <= 0.0f ? 0.0f : value >= 1.0f ? 255.0f : value * 255.0f + 0.5f); };
		at[0] = byte(r); at[1] = byte(g); at[2] = byte(b);
	}
	bool Save(const std::string& path) const {
		std::array<std::uint32_t, 256> table{};
		for(std::uint32_t n = 0; n < 256; ++n){ std::uint32_t c = n; for(int k = 0; k < 8; ++k) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1; table[n] = c; }
		std::ofstream file(path, std::ios::binary);
		const auto chunk = [&](const char* type, const std::vector<std::uint8_t>& data){
			std::vector<std::uint8_t> body(type, type + 4);
			body.insert(body.end(), data.begin(), data.end());
			std::uint32_t crc = 0xffffffffu;
			for(const std::uint8_t byte : body) crc = table[(crc ^ byte) & 255] ^ (crc >> 8);
			const auto big = [&](std::uint32_t v){ const char b[4] = {static_cast<char>(v >> 24), static_cast<char>(v >> 16), static_cast<char>(v >> 8), static_cast<char>(v)}; file.write(b, 4); };
			big(static_cast<std::uint32_t>(data.size()));
			file.write(reinterpret_cast<const char*>(body.data()), static_cast<std::streamsize>(body.size()));
			big(crc ^ 0xffffffffu);
		};
		file.write("\x89PNG\r\n\x1a\n", 8);
		const auto push = [](std::vector<std::uint8_t>& out, std::uint32_t v){ for(int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::uint8_t>(v >> shift)); };
		std::vector<std::uint8_t> head;
		push(head, static_cast<std::uint32_t>(width)); push(head, static_cast<std::uint32_t>(height));
		for(const int v : {8, 2, 0, 0, 0}) head.push_back(static_cast<std::uint8_t>(v));
		chunk("IHDR", head);
		std::vector<std::uint8_t> raw;
		for(int y = 0; y < height; ++y){ raw.push_back(0); raw.insert(raw.end(), rgb.begin() + static_cast<std::ptrdiff_t>(y) * width * 3, rgb.begin() + static_cast<std::ptrdiff_t>(y + 1) * width * 3); }
		std::vector<std::uint8_t> data{0x78, 0x01};
		std::uint32_t a = 1, b = 0;
		for(const std::uint8_t v : raw){ a = (a + v) % 65521; b = (b + a) % 65521; }
		for(std::size_t at = 0; at < raw.size(); at += 65535){
			const std::size_t size = (std::min)(raw.size() - at, std::size_t{65535});
			data.push_back(at + size == raw.size());
			for(const std::size_t v : {size, ~size}){ data.push_back(static_cast<std::uint8_t>(v)); data.push_back(static_cast<std::uint8_t>(v >> 8)); }
			data.insert(data.end(), raw.begin() + static_cast<std::ptrdiff_t>(at), raw.begin() + static_cast<std::ptrdiff_t>(at + size));
		}
		push(data, (b << 16) | a);
		chunk("IDAT", data);
		chunk("IEND", {});
		return static_cast<bool>(file);
	}
};
