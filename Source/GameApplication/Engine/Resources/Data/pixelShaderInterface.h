// =======================================================================
//
// pixelShaderInterface.h
//
// ポストエフェクトのノードから見た Pixel Shader の入口 (std のみ)。
// コンパイル済み Shader のリフレクションから作り、ノードの入力ピンと変数の欄がここから決まる。
//
//   t0..t7 : ノードの入力ピン (番号 = ピンの並び)
//   b10    : ノードの変数。cbuffer の宣言と初期値がそのまま欄と既定値になる
//
// =======================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct PixelShaderInterface {
	static constexpr int kInputCount = 8;
	static constexpr int kVariableSlot = 10;
	static constexpr std::size_t kVariableBytes = 1024;

	enum class Type { Float, Int, Uint, Bool };
	struct Variable {
		std::string name;
		Type type = Type::Float;
		int components = 1;              // 1..4
		std::size_t offset = 0;
		std::vector<float> value;        // Shader に書かれた初期値
	};
	struct Texture {
		int slot = 0;
		std::string name;
	};

	std::vector<Variable> variables;
	std::vector<Texture> textures;       // slot の順
	bool usesParameter = false;          // 共通の Parameter (float4) を読む
	bool pixelNode = false;              // 自分の画素だけを使う書き方 (Shader/PostGraph/PostNode.hlsli)
	bool tooLarge = false;               // kVariableBytes に入らない変数があった

	const Texture* FindTexture(int slot) const {
		for(const Texture& texture : textures) if(texture.slot == slot) return &texture;
		return nullptr;
	}
	int InputCount() const { return textures.empty() ? 0 : textures.back().slot + 1; }
};

// 読めなければ nullptr。
std::shared_ptr<const PixelShaderInterface> ReflectPixelShader(const void* bytecode, std::size_t size);
