// =======================================================================
//
// NetBytes.h
//
// 通信で送るバイト列の読み書き (リトルエンディアン)。Engine にも OS にも依存しない。
// 相手から来た物は信用しない。Reader は足りなくなったら Ok() が false になり、以後は 0 を返す。
//
// =======================================================================
#pragma once

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace net {

using Bytes = std::vector<uint8_t>;

class Writer {
public:
	Bytes data;

	void U8(uint8_t v){ data.push_back(v); }
	void U16(uint16_t v){ Number(v); }
	void U32(uint32_t v){ Number(v); }
	void U64(uint64_t v){ Number(v); }
	void F32(float v){ Number(std::bit_cast<uint32_t>(v)); }
	void F64(double v){ Number(std::bit_cast<uint64_t>(v)); }
	// 小さい数ほど短い (127 以下なら 1 バイト)。
	void Var(uint32_t v){
		for(; v >= 0x80; v >>= 7) U8(static_cast<uint8_t>(v | 0x80));
		U8(static_cast<uint8_t>(v));
	}
	void Raw(std::span<const uint8_t> bytes){ data.insert(data.end(), bytes.begin(), bytes.end()); }
	void Block(std::span<const uint8_t> bytes){ Var(static_cast<uint32_t>(bytes.size())); Raw(bytes); }
	void Text(std::string_view text){ Block({ reinterpret_cast<const uint8_t*>(text.data()), text.size() }); }

private:
	template<typename T> void Number(T v){ for(size_t i = 0; i < sizeof(T); ++i) data.push_back(static_cast<uint8_t>(v >> (i * 8))); }
};

class Reader {
public:
	explicit Reader(std::span<const uint8_t> bytes) : m_bytes(bytes) {}
	bool Ok() const { return m_ok; }
	size_t Left() const { return m_bytes.size() - m_at; }
	bool Done() const { return Left() == 0; }

	uint8_t U8(){ return Number<uint8_t>(); }
	uint16_t U16(){ return Number<uint16_t>(); }
	uint32_t U32(){ return Number<uint32_t>(); }
	uint64_t U64(){ return Number<uint64_t>(); }
	// NaN や無限大は受け取らない (位置に入ると Physics まで壊れる)。
	float F32(){ return Finite(std::bit_cast<float>(U32())); }
	double F64(){ return Finite(std::bit_cast<double>(U64())); }
	uint32_t Var(){
		uint32_t value = 0;
		for(int shift = 0; shift < 35; shift += 7){
			const uint8_t byte = U8();
			value |= static_cast<uint32_t>(byte & 0x7F) << shift;
			if(!(byte & 0x80)) return value;
		}
		m_ok = false;
		return 0;
	}
	std::span<const uint8_t> Raw(size_t size){
		if(!m_ok || size > Left()){ m_ok = false; return {}; }
		const auto part = m_bytes.subspan(m_at, size);
		m_at += size;
		return part;
	}
	std::span<const uint8_t> Block(size_t limit = SIZE_MAX){
		const uint32_t size = Var();
		if(size > limit){ m_ok = false; return {}; }
		return Raw(size);
	}
	std::string Text(size_t limit){
		const auto part = Block(limit);
		return std::string(reinterpret_cast<const char*>(part.data()), part.size());
	}

private:
	template<typename T> T Number(){
		if(!m_ok || Left() < sizeof(T)){ m_ok = false; return 0; }
		T value = 0;
		for(size_t i = 0; i < sizeof(T); ++i) value = static_cast<T>(value | static_cast<T>(static_cast<T>(m_bytes[m_at + i]) << (i * 8)));
		m_at += sizeof(T);
		return value;
	}
	template<typename T> T Finite(T value){
		if(std::isfinite(value)) return value;
		m_ok = false;
		return 0;
	}
	std::span<const uint8_t> m_bytes;
	size_t m_at = 0;
	bool m_ok = true;
};

// SipHash-2-4。鍵を知らない人には当てられない印を作る (接続の確認と合言葉)。暗号化ではない。
inline uint64_t KeyedHash(uint64_t key0, uint64_t key1, std::span<const uint8_t> bytes){
	uint64_t v0 = key0 ^ 0x736f6d6570736575ull, v1 = key1 ^ 0x646f72616e646f6dull, v2 = key0 ^ 0x6c7967656e657261ull, v3 = key1 ^ 0x7465646279746573ull;
	const auto round = [&]{
		v0 += v1; v1 = std::rotl(v1, 13) ^ v0; v0 = std::rotl(v0, 32);
		v2 += v3; v3 = std::rotl(v3, 16) ^ v2;
		v0 += v3; v3 = std::rotl(v3, 21) ^ v0;
		v2 += v1; v1 = std::rotl(v1, 17) ^ v2; v2 = std::rotl(v2, 32);
	};
	const auto mix = [&](uint64_t word){ v3 ^= word; round(); round(); v0 ^= word; };
	size_t at = 0;
	for(; at + 8 <= bytes.size(); at += 8){
		uint64_t word = 0;
		for(size_t i = 0; i < 8; ++i) word |= static_cast<uint64_t>(bytes[at + i]) << (i * 8);
		mix(word);
	}
	uint64_t last = static_cast<uint64_t>(bytes.size() & 0xFF) << 56;
	for(size_t i = 0; at + i < bytes.size(); ++i) last |= static_cast<uint64_t>(bytes[at + i]) << (i * 8);
	mix(last);
	v2 ^= 0xFF;
	round(); round(); round(); round();
	return v0 ^ v1 ^ v2 ^ v3;
}

} // namespace net
