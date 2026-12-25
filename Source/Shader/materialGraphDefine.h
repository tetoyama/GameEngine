// 材質グラフの割り当て (C++ と HLSL の両方で使う)。
#ifndef MATERIAL_GRAPH_DEFINE_H
#define MATERIAL_GRAPH_DEFINE_H

#define MATERIAL_GRAPH_VALUE_MAX    128   // 値の数。b11 の MG_Values
#define MATERIAL_GRAPH_TEXTURE_MAX  12    // 画像の数。t32 から
#define TextureSlot_MaterialGraph   32
#define TextureSlot_SceneColorCopy  44    // Scene Color のノードが読む、後ろの画面の写し

#endif
