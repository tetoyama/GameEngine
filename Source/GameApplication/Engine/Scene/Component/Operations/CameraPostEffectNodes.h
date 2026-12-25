// =======================================================================
//
// CameraPostEffectNodes.h
//
// ポストエフェクトグラフの編集・変換。CameraComponent 定義後に include する実装ヘッダー。
//
//   ノード番号: 0 以上 = postEffects の添字、ScreenInput は -1、ScreenOutput は -2 (保存形式)。
//   カメラの露出・Bloom・色調整・トーンマップ・AA もすべてここのノードで、グラフが絵作りの唯一の元になる。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "Scene/PostGraph/PostGraphCompiler.h"

namespace CameraPostEffectNodes {

inline constexpr int kVersion = 2;       // 1: 画作り (Look) がグラフの外にあった形式
inline constexpr int kInputNode = -1;
inline constexpr int kOutputNode = -2;

inline int InputPin(CameraComponent& camera, int node, int slot){
	std::vector<int>* pins = node == kOutputNode ? &camera.screenOutputNode.inputPins
		: node >= 0 && node < static_cast<int>(camera.postEffects.size()) ? &camera.postEffects[node].inputPins : nullptr;
	if(!pins || slot < 0) return -1;
	while(static_cast<int>(pins->size()) <= slot) pins->push_back(camera.nextPinId++);
	return (*pins)[slot];
}

inline int OutputPin(CameraComponent& camera, int node, int output = 0){
	int* pin = node == kInputNode ? &camera.screenInputNode.outputPin
		: node >= 0 && node < static_cast<int>(camera.postEffects.size()) ? &camera.postEffects[node].outputPin : nullptr;
	if(!pin) return -1;
	if(output > 0){
		if(node < 0) return -1;
		std::vector<int>& more = camera.postEffects[node].moreOutputPins;
		while(static_cast<int>(more.size()) < output) more.push_back(camera.nextPinId++);
		return more[output - 1];
	}
	if(*pin <= 0) *pin = camera.nextPinId++;
	return *pin;
}

// 線が出ている出力の番号。
inline int OutputIndex(const CameraComponent& camera, const CameraPostEffectLink& link){
	if(link.startNode < 0 || link.startNode >= static_cast<int>(camera.postEffects.size())) return 0;
	const std::vector<int>& more = camera.postEffects[link.startNode].moreOutputPins;
	const auto found = std::find(more.begin(), more.end(), link.startAttr);
	return found == more.end() ? 0 : static_cast<int>(found - more.begin()) + 1;
}

// from から to へたどれるか (つなぐと輪になるかの判定)。
inline bool Reaches(const CameraComponent& camera, int from, int to){
	std::vector<int> open{from};
	std::vector<char> seen(camera.postEffects.size(), 0);
	while(!open.empty()){
		const int node = open.back();
		open.pop_back();
		if(node == to) return true;
		if(node < 0 || seen[node]) continue;
		seen[node] = 1;
		for(const CameraPostEffectLink& link : camera.postEffectLinks){
			if(link.startNode == node && link.endNode < static_cast<int>(seen.size())) open.push_back(link.endNode);
		}
	}
	return false;
}

// 入力 1 つにつながる線は 1 本だけ。前の線は置き換える。
inline bool Connect(CameraComponent& camera, int from, int to, int slot, int output = 0){
	const int start = OutputPin(camera, from, output);
	const int end = InputPin(camera, to, slot);
	if(start < 0 || end < 0 || (to >= 0 && from >= 0 && Reaches(camera, to, from))) return false;
	std::erase_if(camera.postEffectLinks, [end](const CameraPostEffectLink& link){ return link.endAttr == end; });
	camera.postEffectLinks.push_back({camera.nextLinkId++, from, to, start, end});
	camera.InvalidatePostEffectGraphCache();
	return true;
}

inline int AddNode(CameraComponent& camera, PostNodeKind kind, const Vector2& position){
	const PostNodeType& type = PostNodeInfo(kind);
	CameraPostEffect effect;
	effect.kind = kind;
	effect.name = type.label;
	effect.values = DefaultPostNodeValues(kind);
	effect.nodePos = position;
	for(std::size_t index = 0; index < type.inputs.size(); ++index) effect.inputPins.push_back(camera.nextPinId++);
	effect.outputPin = camera.nextPinId++;
	for(std::size_t index = 1; index < type.outputs.size(); ++index) effect.moreOutputPins.push_back(camera.nextPinId++);
	camera.postEffects.push_back(std::move(effect));
	camera.InvalidatePostEffectGraphCache();
	return static_cast<int>(camera.postEffects.size()) - 1;
}

// Shader が読むテクスチャの数だけ入力を用意する。ピンの並びがテクスチャスロット (t0..) になる。
// 番号がずれると線の意味が変わるため、既にある入力は減らさない (Inspector が使わない物を隠す)。
inline void MatchShaderInputs(CameraComponent& camera, int index){
	const CameraPostEffect& effect = camera.postEffects[index];
	if(effect.kind != PostNodeKind::Shader) return;
	const int count = effect.ps && effect.ps->m_Interface ? (std::max)(effect.ps->m_Interface->InputCount(), 1) : 1;
	InputPin(camera, index, count - 1);
}

// 保存されていた Pin の番号のずれを直す (線は StartNode / EndNode を正とする)。
inline void NormalizePins(CameraComponent& camera){
	int highest = 0;
	const auto note = [&](int pin){ highest = (std::max)(highest, pin); };
	note(camera.screenInputNode.outputPin);
	for(int pin : camera.screenOutputNode.inputPins) note(pin);
	for(const CameraPostEffect& effect : camera.postEffects){
		note(effect.outputPin);
		for(int pin : effect.moreOutputPins) note(pin);
		for(int pin : effect.inputPins) note(pin);
	}
	camera.nextPinId = (std::max)(camera.nextPinId, highest + 1);
	for(CameraPostEffect& effect : camera.postEffects){
		const std::size_t count = PostNodeInfo(effect.kind).inputs.size();
		if(effect.kind != PostNodeKind::Shader){
			while(effect.inputPins.size() < count) effect.inputPins.push_back(camera.nextPinId++);
			effect.inputPins.resize(count);
		}
		const std::size_t outputs = PostNodeInfo(effect.kind).outputs.size();
		while(effect.moreOutputPins.size() + 1 < outputs) effect.moreOutputPins.push_back(camera.nextPinId++);
		effect.moreOutputPins.resize(outputs > 0 ? outputs - 1 : 0);
	}
	for(int index = 0; index < static_cast<int>(camera.postEffects.size()); ++index) MatchShaderInputs(camera, index);
	InputPin(camera, kOutputNode, 0);
	std::erase_if(camera.postEffectLinks, [&](const CameraPostEffectLink& link){
		const int count = static_cast<int>(camera.postEffects.size());
		return link.startNode < kInputNode || link.startNode >= count || link.endNode == kInputNode || link.endNode < kOutputNode || link.endNode >= count;
	});
	for(CameraPostEffectLink& link : camera.postEffectLinks){
		link.startAttr = OutputPin(camera, link.startNode, OutputIndex(camera, link));
		if(link.endNode == kOutputNode) link.endAttr = camera.screenOutputNode.inputPins.front();
	}
}

inline const CameraPostEffectLink* InputLink(const CameraComponent& camera, int pin){
	for(const CameraPostEffectLink& link : camera.postEffectLinks) if(link.endAttr == pin) return &link;
	return nullptr;
}

inline CameraPostEffect* FindFirst(CameraComponent& camera, PostNodeKind kind){
	for(CameraPostEffect& effect : camera.postEffects) if(effect.kind == kind) return &effect;
	return nullptr;
}

// 画作りの値をノードへ写す。has(key) が真の項目だけを変える。
template<class Has>
void ApplyLook(CameraComponent& camera, const CameraLook& look, Has&& has){
	const auto set = [&](PostNodeKind kind, int slot, const char* key, float value){
		if(!has(key)) return;
		if(CameraPostEffect* node = FindFirst(camera, kind)) node->values[slot] = value;
	};
	set(PostNodeKind::Exposure, 0, "Exposure", look.exposure);
	set(PostNodeKind::Bloom, 0, "BloomIntensity", look.bloomIntensity);
	set(PostNodeKind::Bloom, 1, "BloomThreshold", look.bloomThreshold);
	set(PostNodeKind::Bloom, 2, "BloomScatter", look.bloomScatter);
	set(PostNodeKind::ColorAdjust, 0, "Contrast", look.contrast);
	set(PostNodeKind::ColorAdjust, 1, "Saturation", look.saturation);
	set(PostNodeKind::ColorAdjust, 2, "Temperature", look.temperature);
	set(PostNodeKind::Vignette, 0, "Vignette", look.vignette);
	set(PostNodeKind::ToneMap, 0, "ToneMap", static_cast<float>(look.toneMap));
	set(PostNodeKind::FilmGrain, 0, "FilmGrain", look.filmGrain);
	set(PostNodeKind::AntiAliasing, 0, "AntiAliasing", look.antiAliasing ? 1.0f : 0.0f);
	set(PostNodeKind::AntiAliasing, 1, "Sharpness", look.sharpness);
}

// 画作りをグラフの先頭へノードとして入れる。前の形式の Scene と、新しいカメラで使う。
inline void InsertLook(CameraComponent& camera){
	const int oldCount = static_cast<int>(camera.postEffects.size());
	const std::vector<int> oldOrder = camera.TopologicalSortPostEffects();
	NormalizePins(camera);

	int last = kInputNode;
	if(camera.look.enabled){
		std::vector<PostNodeKind> kinds{PostNodeKind::Exposure, PostNodeKind::Bloom, PostNodeKind::ColorAdjust,
			PostNodeKind::Vignette, PostNodeKind::ToneMap};
		if(camera.look.filmGrain > 0.0f) kinds.push_back(PostNodeKind::FilmGrain);
		kinds.push_back(PostNodeKind::AntiAliasing);

		constexpr float kStep = 210.0f;
		const float width = kStep * static_cast<float>(kinds.size() + 1);
		Vector2& input = camera.screenInputNode.nodePos;
		if(oldCount > 0) input.x -= width;   // 既存のノードの左へ並べる
		else camera.screenOutputNode.nodePos = Vector2(input.x + width, input.y);

		std::vector<int> added;
		for(const PostNodeKind kind : kinds){
			added.push_back(AddNode(camera, kind, Vector2(input.x + kStep * static_cast<float>(added.size() + 1), input.y)));
		}
		// 元の画面入力につながっていた先を、画作りの後ろへ付け替える。
		for(CameraPostEffectLink& link : camera.postEffectLinks){
			if(link.startNode != kInputNode) continue;
			link.startNode = added.back();
			link.startAttr = OutputPin(camera, added.back());
		}
		for(const int node : added){
			Connect(camera, last, node, 0);
			last = node;
		}
		ApplyLook(camera, camera.look, [](const char*){ return true; });
		// 自前の Bloom を組んでいる Scene では、内蔵の側を止めて二重に掛けない。
		for(int index = 0; index < oldCount; ++index){
			const CameraPostEffect& effect = camera.postEffects[index];
			if(effect.enabled && effect.ps && effect.ps->FilePath.find("CompositeBloom") != std::string::npos){
				FindFirst(camera, PostNodeKind::Bloom)->enabled = false;
			}
		}
	}

	// 前の形式では、入力が空のノードは画面を読み、出力につながない時は最後のノードが見えていた。
	for(int index = 0; index < oldCount; ++index){
		const int pin = InputPin(camera, index, 0);
		if(!InputLink(camera, pin)) Connect(camera, last, index, 0);
	}
	if(!InputLink(camera, camera.screenOutputNode.inputPins.front())){
		int shown = last;
		for(const int index : oldOrder) if(index >= 0 && index < oldCount && camera.postEffects[index].enabled) shown = index;
		Connect(camera, shown, kOutputNode, 0);
	}
	camera.InvalidatePostEffectGraphCache();
}

inline void EnsureInitialized(CameraComponent& camera){
	if(camera.initialized) return;
	InsertLook(camera);
	camera.initialized = true;
	camera.lastAppliedPostEffectEditorZoom = -1.0f;
}

struct CompilerInput {
	std::vector<postgraph::Node> nodes;
	int output = postgraph::kScreen;
	int outputPin = 0;
};

inline CompilerInput MakeCompilerInput(const CameraComponent& camera){
	CompilerInput input;
	const auto source = [&](int pin){
		const CameraPostEffectLink* link = InputLink(camera, pin);
		return !link ? postgraph::kNone : link->startNode < 0 ? postgraph::kScreen : link->startNode;
	};
	const auto output = [&](int pin){
		const CameraPostEffectLink* link = InputLink(camera, pin);
		return link ? OutputIndex(camera, *link) : 0;
	};
	input.nodes.reserve(camera.postEffects.size());
	for(const CameraPostEffect& effect : camera.postEffects){
		postgraph::Node node;
		node.kind = effect.kind;
		node.enabled = effect.enabled;
		node.values = effect.values;
		node.scale = effect.resolutionScale;
		node.ready = effect.kind == PostNodeKind::Shader ? effect.ps && effect.vs : !PostNodeInfo(effect.kind).image || effect.image;
		if(effect.kind == PostNodeKind::Shader && effect.ps && effect.ps->m_Interface){
			const PixelShaderInterface& shader = *effect.ps->m_Interface;
			const std::string path = std::filesystem::path(effect.ps->FilePath).generic_string();
			const std::size_t start = path.rfind('/') + 1;
			node.shader = path.substr(start, path.rfind('.') - start);
			// Source/Shader から作られた物だけ。共通の Parameter は 1 つしか無いので、使うノードはまとめない。
			node.pixel = shader.pixelNode && !shader.usesParameter && !shader.tooLarge && effect.mipLevels <= 1 && path.find("Asset/Shader/") != std::string::npos;
		}
		for(const int pin : effect.inputPins){
			node.inputs.push_back(source(pin));
			node.outputs.push_back(output(pin));
		}
		if(effect.kind == PostNodeKind::Shader && node.inputs.size() > 8){   // t8 からは GBuffer
			node.inputs.resize(8);
			node.outputs.resize(8);
		}
		input.nodes.push_back(std::move(node));
	}
	if(!camera.screenOutputNode.inputPins.empty()){
		input.output = source(camera.screenOutputNode.inputPins.front());
		input.outputPin = output(camera.screenOutputNode.inputPins.front());
	}
	return input;
}

} // namespace CameraPostEffectNodes
