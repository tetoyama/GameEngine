// =======================================================================
//
// SequenceCurveEditor.h
//
// タイムラインの Track 1 本を、値の曲線として編集する画面。SequenceInspector が開く。
//
//   左ドラッグ     : Key (Shift で縦か横だけ) と傾きの取っ手 (Alt で片側だけ) を動かす。何も無い所からは囲んで選ぶ
//   ダブルクリック : その時刻に Key を足す          Delete : 選んだ Key を消す
//   ホイール       : 拡大縮小 (Ctrl で時間だけ、Shift で値だけ)   中・右ドラッグ : 移動   F : 全体を収める
//
// =======================================================================
#pragma once

#include <vector>

#include "Scene/System/Animation/SequenceMath.h"

class SequenceCurveEditor {
public:
	struct Target {
		const char* title = "";                    // どの Track か
		const char* const* channels = nullptr;     // 値の名前 (X, Y, Z など)
		int channelCount = 1;
		std::vector<sequence::Key>* keys = nullptr;
		float length = 1.0f;
		bool canScrub = true;                      // 目盛りのドラッグで時刻を動かせる
	};

	bool open = false;

	// Key を変えたら true。selected は Inspector と共有する選択、time は赤い線の時刻。scrubbed は時刻を動かした時だけ true になる。
	bool Draw(const Target& target, int& selected, float& time, bool& scrubbed);
	void Reset();                                  // 別の Track を開いた

private:
	enum class Drag { None, Keys, Box, InHandle, OutHandle, Pan };

	void Fit(const Target& target);
	bool Toolbar(const Target& target, int& selected);
	bool Canvas(const Target& target, int& selected, float& time, bool& scrubbed);

	std::vector<unsigned char> m_chosen;           // Key ごとの、選んだ値のビット
	std::vector<sequence::Key> m_before;           // ドラッグを始めた時の Key
	unsigned char m_hidden = 0;
	Drag m_drag = Drag::None;
	int m_dragKey = -1, m_dragChannel = 0;
	bool m_joined = false;                         // 取っ手の両側が 1 本の直線
	float m_pressTime = 0.0f, m_pressValue = 0.0f;
	bool m_fit = true;
	float m_time0 = 0.0f, m_time1 = 1.0f, m_value0 = 0.0f, m_value1 = 1.0f;
};
