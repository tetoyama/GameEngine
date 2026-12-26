// 雲の地図: マスごとの雲の厚さ (0 = 無い)。カメラの周り CLOUD_MAP マス四方を 1 Frame に 1 回だけ計算し、VoxelCloudPS が何度も読む。
#include "Voxel.hlsli"
#include "VoxelWeather.hlsli"
#include "VoxelCloud.hlsli"

float main(float4 position : SV_Position) : SV_Target
{
    float2 cell = CloudMapCorner() + floor(position.xy), at = (cell + 0.5f) * VoxelCloud.z + VoxelDrift.zw;
    float field = WeatherField(at), lump = VoxelNoise(cell * 0.23f + 7.0f) * 0.6f + VoxelNoise(cell * 0.61f + 19.0f) * 0.4f;
    float value = field * 0.62f + lump * 0.62f - lerp(0.70f, 0.24f, saturate(VoxelSeason.y)) - (0.5f - VoxelCloud.w) * 0.5f;
    return value <= 0.0f ? 0.0f : saturate(0.42f + value * 2.0f);
}
