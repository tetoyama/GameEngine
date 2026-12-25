// 横に並んだ表 (高さ = 段の数) で色を引く。
float3 LookUp(int slot, float3 color)
{
    uint width = 1;
    uint height = 1;
    [branch] switch (slot)
    {
    case 0: Inputs[0].GetDimensions(width, height); break;
    case 1: Inputs[1].GetDimensions(width, height); break;
    case 2: Inputs[2].GetDimensions(width, height); break;
    case 3: Inputs[3].GetDimensions(width, height); break;
    case 4: Inputs[4].GetDimensions(width, height); break;
    default: Inputs[5].GetDimensions(width, height); break;
    }
    float size = max((float) height, 2.0f);
    color = saturate(color);
    float slice = color.b * (size - 1.0f);
    float low = floor(slice);
    float high = min(low + 1.0f, size - 1.0f);
    float2 uv = float2((color.r * (size - 1.0f) + 0.5f) / (size * size), (color.g * (size - 1.0f) + 0.5f) / size);
    float3 a = LoadInput(slot, uv + float2(low / size, 0)).rgb;
    float3 b = LoadInput(slot, uv + float2(high / size, 0)).rgb;
    return lerp(a, b, slice - low);
}

float3 NodeLut(float3 color, PostOp op, int slot)
{
    return lerp(color, LookUp(slot, color), op.A.x);
}
