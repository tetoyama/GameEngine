// =======================================================================
//
// postGraphDefine.h
//
// カメラのポストエフェクトグラフの C++ / HLSL 共通契約。common.hlsl を先に include すること。
//
//   PostStackPS  : 1 画素で完結するノードを命令列として続けて実行する。
//                  命令はスタックの一番上の色 (cur) を書き換える。LOAD / SRC_* は新しい色を積み、
//                  BLEND / BLOOM_ADD / DOF_MIX / SCALE_BY は 2 つ (BLEND の Mask は 3 つ) を 1 つにまとめる。
//   PostFilterPS : 周りの画素を読むノード。PostInfo.x が種類。
//
// =======================================================================
#ifndef POST_GRAPH_DEFINE_H
#define POST_GRAPH_DEFINE_H

#define POST_MAX_OPS        (24)
#define POST_MAX_TEXTURES   (6)     // t0..t5
#define POST_MAX_DEPTH      (4)     // 同時に積める色の数

// ---- 命令 ----
#define POST_OP_LOAD            (1)   // Head.y: テクスチャ番号
#define POST_OP_SRC_DEPTH       (2)
#define POST_OP_SRC_NORMAL      (3)
#define POST_OP_SRC_ALBEDO      (4)
#define POST_OP_SRC_COLOR       (5)
#define POST_OP_SRC_GRADIENT    (6)
#define POST_OP_SRC_NOISE       (7)
#define POST_OP_SRC_IMAGE       (8)   // Head.y: テクスチャ番号
#define POST_OP_SRC_GBUFFER     (9)   // Head.y: PostEffectGBufferSlot_Start からの番号。加工しない値

#define POST_OP_EXPOSURE        (20)  // A.x: 倍率
#define POST_OP_COLOR_ADJUST    (21)
#define POST_OP_LIFT_GAMMA_GAIN (22)
#define POST_OP_COLOR_FILTER    (23)
#define POST_OP_TONE_MAP        (24)
#define POST_OP_INVERT          (25)
#define POST_OP_POSTERIZE       (26)
#define POST_OP_GRADIENT_MAP    (27)
#define POST_OP_THRESHOLD       (28)
#define POST_OP_LUT             (29)  // Head.y: テクスチャ番号
#define POST_OP_VIGNETTE        (30)
#define POST_OP_FILM_GRAIN      (31)
#define POST_OP_OUTLINE         (32)
#define POST_OP_SCANLINES       (33)
#define POST_OP_DITHER          (34)
#define POST_OP_FOG             (35)
#define POST_OP_CUSTOM          (40)  // 自作ノード。Head.y: ノード番号、Head.w: 入力の数。グラフから作る Shader だけで動く

#define POST_OP_BLEND           (50)  // Head.y: 1 なら Mask も積まれている
#define POST_OP_BLOOM_ADD       (51)  // A.x: 強さ
#define POST_OP_DOF_MIX         (52)
#define POST_OP_SCALE_BY        (53)  // 自動露出。上の色の R を倍率にする

// Head.z: 色の扱い
#define POST_WORK_AS_IS         (0)
#define POST_WORK_FROM_DISPLAY  (1)   // 表示色をリニアへ戻して計算し、表示色で返す

// Blend で B の色空間を A に合わせる (Head.w)
#define POST_CONVERT_NONE       (0)
#define POST_CONVERT_TO_LINEAR  (1)
#define POST_CONVERT_TO_DISPLAY (2)

// ---- Filter の種類 ----
#define POST_FILTER_BLUR            (1)
#define POST_FILTER_RADIAL_BLUR     (2)
#define POST_FILTER_CHROMATIC       (3)
#define POST_FILTER_LENS_DISTORTION (4)
#define POST_FILTER_SHARPEN         (5)
#define POST_FILTER_PIXELATE        (6)
#define POST_FILTER_DEPTH_OF_FIELD  (7)
#define POST_FILTER_LUMINANCE       (8)
#define POST_FILTER_REDUCE          (9)
#define POST_FILTER_ADAPT           (10)
#define POST_FILTER_MOTION_TILE     (11)  // 速度 → 四角ごとの一番速い動き
#define POST_FILTER_MOTION_SPREAD   (12)  // 隣の四角の速い動きも受け取る
#define POST_FILTER_MOTION_BLUR     (13)  // t0 色、t1 上の結果、t2 速度

struct PostOp
{
    float4 Head;   // x: 命令、y: 命令ごと、z: 色の扱い、w: 変換
    float4 A;
    float4 B;
    float4 C;
};

CBUFFER(CbPostGraph, 9)
{
    float4 PostInfo;     // Stack: x 命令の数、y 1 = SceneColor がリニア、z 1 = Preview (最後に表示色へ) / Filter: x 種類
    float4 PostScreen;   // 出力の解像度、1 / 解像度
    float4 PostSource;   // t0 の解像度、1 / 解像度
    float4 PostTime;     // x: 秒、y: Frame 番号、z: 縦横比、w: 高さ / 1080
    PostOp PostOps[POST_MAX_OPS];   // Filter は [0].A / B を使う
};

#ifdef __cplusplus
static_assert(sizeof(CbPostGraph) == 16 * (4 + 4 * POST_MAX_OPS));
#endif

#endif // POST_GRAPH_DEFINE_H
