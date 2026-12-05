// =======================================================================
//
// PngWriter.cpp
//
// =======================================================================
#include "Player/PngWriter.h"

#include "Assets/AssetPack.h"   // assets::Crc32

#include <algorithm>
#include <cstring>

namespace player {
namespace {

void PutBE32(std::vector<std::byte>& out, uint32_t value){
	for(int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
}

void Chunk(std::vector<std::byte>& out, const char type[4], const std::vector<std::byte>& data){
	PutBE32(out, static_cast<uint32_t>(data.size()));
	const size_t start = out.size();
	for(int i = 0; i < 4; ++i) out.push_back(static_cast<std::byte>(type[i]));
	out.insert(out.end(), data.begin(), data.end());
	PutBE32(out, assets::Crc32(std::span<const std::byte>(out).subspan(start)));
}

} // namespace

std::vector<std::byte> EncodePngRgb(std::span<const std::byte> rgba, uint32_t width, uint32_t height){
	// 生の Scanline (Filter Type 0 + RGB)。
	std::vector<std::byte> raw;
	raw.reserve((static_cast<size_t>(width) * 3 + 1) * height);
	for(uint32_t y = 0; y < height; ++y){
		raw.push_back(std::byte{ 0 });
		const std::byte* row = rgba.data() + static_cast<size_t>(y) * width * 4;
		for(uint32_t x = 0; x < width; ++x){
			raw.push_back(row[x * 4 + 0]);
			raw.push_back(row[x * 4 + 1]);
			raw.push_back(row[x * 4 + 2]);
		}
	}
	// zlib stream: Header + Stored Block (最大 65535 byte ずつ) + Adler-32。
	std::vector<std::byte> zlib{ std::byte{ 0x78 }, std::byte{ 0x01 } };
	size_t offset = 0;
	do {
		const size_t length = std::min<size_t>(65535, raw.size() - offset);
		const bool last = offset + length == raw.size();
		zlib.push_back(std::byte{ static_cast<uint8_t>(last ? 1 : 0) });
		zlib.push_back(static_cast<std::byte>(length & 0xFF));
		zlib.push_back(static_cast<std::byte>((length >> 8) & 0xFF));
		zlib.push_back(static_cast<std::byte>(~length & 0xFF));
		zlib.push_back(static_cast<std::byte>((~length >> 8) & 0xFF));
		zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset), raw.begin() + static_cast<std::ptrdiff_t>(offset + length));
		offset += length;
	} while(offset < raw.size());
	uint32_t a = 1, b = 0;
	for(std::byte value : raw){ a = (a + static_cast<uint32_t>(value)) % 65521u; b = (b + a) % 65521u; }
	PutBE32(zlib, (b << 16) | a);

	std::vector<std::byte> png{ std::byte{ 0x89 }, std::byte{ 'P' }, std::byte{ 'N' }, std::byte{ 'G' },
		std::byte{ '\r' }, std::byte{ '\n' }, std::byte{ 0x1A }, std::byte{ '\n' } };
	std::vector<std::byte> header;
	PutBE32(header, width);
	PutBE32(header, height);
	for(std::byte value : { std::byte{ 8 }, std::byte{ 2 }, std::byte{ 0 }, std::byte{ 0 }, std::byte{ 0 } }) header.push_back(value);   // 8bit RGB, deflate, no filter, no interlace
	Chunk(png, "IHDR", header);
	Chunk(png, "IDAT", zlib);
	Chunk(png, "IEND", {});
	return png;
}

} // namespace player
