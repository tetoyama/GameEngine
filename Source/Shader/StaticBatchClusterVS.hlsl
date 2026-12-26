#include "common.hlsl"
#include "MeshCluster.hlsli"

// 塊を 1 Instance として描く。頂点は自分で読む。出力は StaticBatchVS と同じなので、Pixel Shader は共通。
ByteAddressBuffer Vertices : register(t100);        // MeshClusterVertex (32 Byte)
ByteAddressBuffer Indices : register(t101);
ByteAddressBuffer SourceInstances : register(t102); // StaticBatchInstanceData (80 Byte)
StructuredBuffer<MeshCluster> Clusters : register(t103);

struct StaticBatchVSOutput
{
    float4 Position : SV_POSITION;
    float4 Normal : NORMAL0;
    float4 Tangent : TANGENT0;
    float4 Bitangent : BINORMAL0;
    float4 Diffuse : COLOR0;
    float2 TexCoord : TEXCOORD0;
    float4 WorldPosition : TEXCOORD1;
    nointerpolation uint4 InstanceObject : TEXCOORD2;
};

float3 UnpackDirection(uint value)
{
    if (value == 0x80000000u)
    {
        return 0.0f;
    }
    float2 e = float2(int2(value << 16, value) >> 16) / 32767.0f;
    float3 v = float3(e, 1.0f - abs(e.x) - abs(e.y));
    if (v.z < 0.0f)
    {
        v.xy = (1.0f - abs(v.yx)) * (v.xy >= 0.0f ? 1.0f : -1.0f);
    }
    return normalize(v);
}

void main(uint vertexId : SV_VertexID, uint2 item : MESHCLUSTER0, out StaticBatchVSOutput output)
{
    output = (StaticBatchVSOutput)0;
    MeshCluster cluster = Clusters[item.y];
    uint corner = cluster.firstTriangle * 3 + vertexId;
    if (vertexId >= cluster.triangleCount * 3)
    {
        output.Position = float4(2.0f, 2.0f, 2.0f, 1.0f);       // 塊が 128 三角形に足りない分は画面の外へ
        return;
    }
    uint vertexAddress = Indices.Load(corner * 4) * 32;
    float4 a = asfloat(Vertices.Load4(vertexAddress));
    uint4 b = Vertices.Load4(vertexAddress + 16);

    uint instance = item.x * 80;
    float4x4 world = float4x4(
        asfloat(SourceInstances.Load4(instance)),
        asfloat(SourceInstances.Load4(instance + 16)),
        asfloat(SourceInstances.Load4(instance + 32)),
        asfloat(SourceInstances.Load4(instance + 48))
    );

    float4 worldPosition = mul(float4(a.xyz, 1.0f), world);
    output.WorldPosition = worldPosition;
    output.Position = mul(mul(worldPosition, View), Projection);

    float4 worldNormal = normalize(mul(float4(UnpackDirection(asuint(a.w)), 0.0f), world));
    float4 worldTangent = normalize(mul(float4(UnpackDirection(b.x), 0.0f), world));
    output.Normal = worldNormal;
    output.Tangent = worldTangent;
    output.Bitangent = float4(cross(worldNormal.xyz, worldTangent.xyz), 0.0f);

    output.Diffuse = float4((b.y >> uint4(0, 8, 16, 24)) & 0xff) / 255.0f;
    output.TexCoord = TransformUV(asfloat(b.zw), UVStart, UVEnd);
    output.InstanceObject = SourceInstances.Load4(instance + 64);
}
