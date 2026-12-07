// =======================================================================
//
// AudioMixerPanel.h
//
// Mixer Group (.audiomixer) の小さな Editor Panel (ISSUE-061)。
// Group ごとの音量 (dB)・Mute・Solo、実効音量、Ducking の状態、再生中の Voice 数を表示し、
// Group / Ducking の追加・削除と .audiomixer の保存・再読み込みを行う。
//
// =======================================================================
#pragma once

#include <string>

#include "Editor/InterFace/IEditorUI.h"

class AudioSystem;

class AudioMixerPanel final : public IEditorUI {
public:
	void Initialize(EditorService* editor) override;
	void Draw(const EditorDrawContext ctx) override;
	void Finalize() override {}

private:
	AudioSystem* FindSystem() const;

	EditorService* m_editor = nullptr;
	char m_newGroup[64] = "";
	int m_newParent = 0;
	std::string m_status;
	bool m_statusIsError = false;
};
