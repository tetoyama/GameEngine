#ifndef SSAO_COMMON_HLSLI
#define SSAO_COMMON_HLSLI

// ============================================================
// SSAO / SSAOComposite 共通: AOを適用してよい距離の判定
//
// GBufferのワールド座標はRGBA16F（半精度）で、距離dでの量子化誤差はおよそ d/1024。
// SSAOのサンプル半径（0.6前後）に対して誤差が無視できない遠距離では、平らな面が
// 段状に量子化されて自己遮蔽し、ブロック状のAOになる（Sky Sphere等）。
// その距離より先はAOを適用しない（AO = 1）。遠平面（depth >= 1）も同様。
//
// maxDistance : 0以下なら SSAO_DEFAULT_MAX_DISTANCE（ワールド単位、View Z）
// フェード      : maxDistanceの手前25%で1へ線形に戻す
// ============================================================

#define SSAO_DEFAULT_MAX_DISTANCE 200.0f
#define SSAO_DISTANCE_FADE_RATIO  0.25f

float SSAOResolveMaxDistance(float maxDistance)
{
    return maxDistance > 0.0f ? maxDistance : SSAO_DEFAULT_MAX_DISTANCE;
}

// 1 = AOを完全に適用、0 = 適用しない
float SSAODistanceWeight(float viewZ, float maxDistance)
{
    float fadeLength = maxDistance * SSAO_DISTANCE_FADE_RATIO;
    return saturate((maxDistance - viewZ) / max(fadeLength, 1e-3f));
}

// 遠平面（未書込 / Clear値）または適用距離外ならtrue
bool SSAOIsBeyondRange(float depth, float viewZ, float maxDistance)
{
    return depth >= 1.0f || viewZ >= maxDistance;
}

#endif // SSAO_COMMON_HLSLI
