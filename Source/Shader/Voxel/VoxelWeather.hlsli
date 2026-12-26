// 場所ごとの天気と季節。式は Engine/Voxel/VoxelWeather.h と同じ。
#ifndef VOXEL_WEATHER_HLSLI
#define VOXEL_WEATHER_HLSLI

float WeatherSmooth(float low, float high, float x) { x = saturate((x - low) / (high - low)); return x * x * (3.0f - 2.0f * x); }

float WeatherField(float2 at)
{
    at -= VoxelDrift.zw;
    return saturate((VoxelNoise(at / 640.0f) * 0.62f + VoxelNoise(at / 230.0f + float2(31.7f, 11.3f)) * 0.38f - 0.5f) * 1.7f + 0.5f);
}
// moisture: VoxelHere.x (季節を含む湿り気)
float WeatherRain(float field, float moisture)
{
    float from = 1.02f - saturate(VoxelSeason.y) * (0.84f + 0.7f * (moisture - 0.5f));
    return WeatherSmooth(from, from + 0.14f, field) * WeatherSmooth(0.1f, 0.24f, moisture);
}
float WeatherSeasonal(float temperature) { return WeatherSmooth(0.72f, 0.42f, temperature); }
float WeatherTemperature(float temperature) { return temperature + 0.55f * sin((VoxelSeason.x - 0.125f) * 6.2831853f) * (0.25f + 0.75f * WeatherSeasonal(temperature)); }
float WeatherSnow(float now) { return WeatherSmooth(-0.1f, -0.32f, now); }
float WeatherAutumn() { return WeatherSmooth(0.47f, 0.6f, VoxelSeason.x) * (1.0f - WeatherSmooth(0.74f, 0.8f, VoxelSeason.x)); }
float WeatherBare() { return WeatherSmooth(0.66f, 0.77f, VoxelSeason.x) * (1.0f - WeatherSmooth(0.95f, 1.0f, VoxelSeason.x)); }

// 季節で変わる草 (1, 3) と葉 (2) の色の倍率。木は 1 本ごとに、早く赤くなる物と遅い物がある。
float3 SeasonTint(uint tint, float2 at, float temperature)
{
    if (tint == 0) return 1.0f;
    float amount = WeatherSeasonal(temperature), year = VoxelSeason.x;
    if (amount <= 0.0f) return 1.0f;
    float3 color = 1.0f;
    float spring = saturate(1.0f - WeatherSmooth(0.1f, 0.24f, year) + WeatherSmooth(0.95f, 1.0f, year));
    float autumn = WeatherAutumn(), winter = WeatherBare();
    if (tint == 2)
    {
        float own = VoxelNoise(at / 9.0f + 40.0f), early = saturate(autumn * 1.7f - own * 0.7f);
        color = lerp(color, float3(1.18f, 1.16f, 0.85f), spring * 0.7f);
        color = lerp(color, own < 0.33f ? float3(2.9f, 0.85f, 0.4f) : own < 0.66f ? float3(2.5f, 1.25f, 0.4f) : float3(2.1f, 1.5f, 0.45f), early);
        color = lerp(color, float3(1.5f, 0.8f, 0.6f), winter);
    }
    else
    {
        color = lerp(color, float3(0.98f, 1.12f, 0.88f), spring * 0.6f);
        color = lerp(color, float3(1.6f, 1.05f, 0.7f), autumn * 0.7f);
        color = lerp(color, float3(1.5f, 1.0f, 0.95f), winter * 0.7f);
    }
    return lerp(1.0f, color, amount);
}

// 冬に葉の落ちた所。葉のブロックを 1/4 m ごとに抜く。影も同じ所を抜く。
bool LeafGone(float3 at, float3 normal, float temperature)
{
    float bare = WeatherBare() * WeatherSeasonal(temperature);
    if (bare <= 0.0f) return false;
    float3 cell = floor((at - normal * 0.02f) * 4.0f);
    return VoxelHash(cell.xz + cell.y * 7.7f) < bare * 0.8f;
}

#endif
