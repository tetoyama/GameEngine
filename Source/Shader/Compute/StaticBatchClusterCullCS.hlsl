// =======================================================================
//
// StaticBatchClusterCullCS.hlsl
//
// 塊に分けた Mesh (MeshClusters.h) から、今の View で描く塊を選ぶ。
// 1 本の Shader を Stage で使い分ける (StaticBatchClusters.cpp の順):
//
//   Instances : 1 組 = 1 Instance。画面の外と LOD Group を外し、残ったページを並べる
//   Prepare   : 並んだ数から、次の DispatchIndirect の引数を作る
//   Pages     : 1 組 = 1 ページ (64 個の塊)。塊ごとに、画面の外・細かさ・遮蔽を見る
//   Clusters  : 1 回目に隠れていた塊を、今の深度でもう一度見る
//   Offsets   : Group ごとの数を足し合わせ、描画の引数を作る
//   Scatter   : 選ばれた塊を Group ごとに詰めて並べる (Instance 用の頂点 Buffer になる)
//
// 遮蔽は 2 回に分ける。1 回目は前の Frame の深度 (HZB) と視点で見て、隠れていた物は控えておく。
// 1 回目の描画で今の HZB ができたら、控えを見直して、本当は見えている物だけを足す。
//
// =======================================================================

#include "StaticBatchCulling.hlsli"
#include "../MeshCluster.hlsli"

cbuffer ClusterConstants : register(b1)
{
    uint Stage;
    uint Occlusion;                 // HZB を使える (b0 の ViewProjectionRow はその HZB を作った時の物)
    uint SecondPhase;
    uint GroupCount;
    uint PageCapacity;
    uint ClusterCapacity;
    uint DrawRegion;                // 描画の引数と出力の 0 / 1
    uint GroupCapacity;
};

StructuredBuffer<InstanceCullData> CullData : register(t0);
ByteAddressBuffer SourceInstances : register(t1);
StructuredBuffer<uint4> Groups : register(t3);              // 最初のページ, ページの数
StructuredBuffer<MeshClusterPage> Pages : register(t4);
StructuredBuffer<MeshCluster> Clusters : register(t5);

RWByteAddressBuffer PageList : register(u0);                // (Instance, ページ)。前半 = 見る物、後半 = 隠れていた物
RWByteAddressBuffer ClusterList : register(u1);             // (Instance, 塊)。前半 = 描く物、後半 = 隠れていた物
RWByteAddressBuffer State : register(u2);
RWByteAddressBuffer DispatchArgs : register(u3);
RWByteAddressBuffer DrawArgs : register(u4);
RWByteAddressBuffer Output : register(u5);

static const uint StageInstances = 0;
static const uint StagePrepare = 1;
static const uint StagePages = 2;
static const uint StageClusters = 3;
static const uint StageOffsets = 4;
static const uint StageScatter = 5;

static const uint StatePages = 0;
static const uint StateHiddenPages = 4;
static const uint StateClusters = 8;
static const uint StateHiddenClusters = 12;
static const uint StateScatter = 16;                        // Scatter が読む数
static const uint StateTriangles = 20;                      // 表示用
static const uint StateDrawn = 24;
static const uint StateGroups = 32;                         // Group ごとの [数, 並べる位置]

static const uint InstanceStride = 80;
static const uint FlagAlwaysVisible = 1;
static const uint DispatchRow = 1024;

struct Place
{
    float4 row0, row1, row2, row3;
    float scale;
};

Place LoadPlace(uint instance)
{
    Place place;
    uint address = instance * InstanceStride;
    place.row0 = asfloat(SourceInstances.Load4(address));
    place.row1 = asfloat(SourceInstances.Load4(address + 16));
    place.row2 = asfloat(SourceInstances.Load4(address + 32));
    place.row3 = asfloat(SourceInstances.Load4(address + 48));
    place.scale = sqrt(max(dot(place.row0.xyz, place.row0.xyz), max(dot(place.row1.xyz, place.row1.xyz), dot(place.row2.xyz, place.row2.xyz))));
    return place;
}

float3 ToWorld(Place place, float3 p)
{
    return p.x * place.row0.xyz + p.y * place.row1.xyz + p.z * place.row2.xyz + place.row3.xyz;
}

void WorldBox(Place place, float3 center, float3 extents, out float3 low, out float3 high)
{
    float3 middle = ToWorld(place, center);
    float3 size = extents.x * abs(place.row0.xyz) + extents.y * abs(place.row1.xyz) + extents.z * abs(place.row2.xyz);
    low = middle - size;
    high = middle + size;
}

// 視点から distance の所で許せるずれ。
float Allowed(float distance)
{
    if (MeshLod.x <= 0.0f)
    {
        return 0.0f;
    }
    return max(MeshLod.x * (LodParams.y > 0.5f ? 1.0f : max(distance, 0.0f)) / (LodCamera.w * LodParams.x), MeshLod.y);
}

bool Within(Place place, float4 sphere, float error)
{
    float distance = length(ToWorld(place, sphere.xyz) - LodCamera.xyz) - sphere.w * place.scale;
    return error * place.scale <= Allowed(distance);
}

void AppendPage(uint2 item, bool hidden)
{
    uint slot;
    State.InterlockedAdd(hidden ? StateHiddenPages : StatePages, 1, slot);
    if (slot < PageCapacity)
    {
        PageList.Store2((slot + (hidden ? PageCapacity : 0)) * 8, item);
    }
}

void AppendCluster(uint2 item, bool hidden, uint triangles)
{
    uint slot;
    State.InterlockedAdd(hidden ? StateHiddenClusters : StateClusters, 1, slot);
    if (slot >= ClusterCapacity)
    {
        return;
    }
    ClusterList.Store2((slot + (hidden ? ClusterCapacity : 0)) * 8, item);
    if (!hidden)
    {
        uint unused;
        State.InterlockedAdd(StateGroups + CullData[item.x].groupIndex * 8, 1, unused);
        State.InterlockedAdd(StateTriangles, triangles, unused);
        State.InterlockedAdd(StateDrawn, 1, unused);
    }
}

void Instances(uint instance, uint thread)
{
    if (instance >= InstanceCount)
    {
        return;
    }
    InstanceCullData data = CullData[instance];
    uint4 group = Groups[data.groupIndex];
    if (group.y == 0 || !IsLodVisible(data) ||
        ((data.flags & FlagAlwaysVisible) == 0 && !IntersectsFrustum(data.boundsMin, data.boundsMax)))
    {
        return;
    }
    Place place = LoadPlace(instance);
    [loop]
    for (uint index = thread; index < group.y; index += 64)
    {
        MeshClusterPage page = Pages[group.x + index];
        float away = length(ToWorld(place, page.lod.xyz) - LodCamera.xyz), radius = page.lod.w * place.scale;
        // 中の塊がどれも細かすぎる / どれも粗すぎる。
        if (page.maxParentError * place.scale <= Allowed(away - radius) || (page.minError > 0.0f && page.minError * place.scale > Allowed(away + radius)))
        {
            continue;
        }
        float3 low, high;
        WorldBox(place, page.center, page.extents, low, high);
        if (!IntersectsFrustum(low, high))
        {
            continue;
        }
        AppendPage(uint2(instance, group.x + index), Occlusion != 0 && IsOccludedByHzb(low, high));
    }
}

void Prepare()
{
    uint pages = min(State.Load(SecondPhase ? StateHiddenPages : StatePages), PageCapacity);
    DispatchArgs.Store3(0, uint3(min(pages, DispatchRow), (pages + DispatchRow - 1) / DispatchRow, 1));
    uint clusters = SecondPhase ? min(State.Load(StateHiddenClusters), ClusterCapacity) : 0;
    DispatchArgs.Store3(12, uint3((clusters + 63) / 64, 1, 1));
}

void TestPage(uint slot, uint thread)
{
    if (slot >= min(State.Load(SecondPhase ? StateHiddenPages : StatePages), PageCapacity))
    {
        return;
    }
    uint2 item = PageList.Load2((slot + (SecondPhase ? PageCapacity : 0)) * 8);
    MeshClusterPage page = Pages[item.y];
    if (thread >= page.clusterCount)
    {
        return;
    }
    Place place = LoadPlace(item.x);
    float3 low, high;
    MeshCluster cluster = Clusters[page.firstCluster + thread];
    if (cluster.error > 0.0f && !Within(place, cluster.lod, cluster.error))
    {
        return;
    }
    if (cluster.parentError < MeshClusterNoParent && Within(place, cluster.parent, cluster.parentError))
    {
        return;
    }
    WorldBox(place, cluster.center, cluster.extents, low, high);
    if (!IntersectsFrustum(low, high))
    {
        return;
    }
    bool hidden = Occlusion != 0 && IsOccludedByHzb(low, high);
    if (hidden && SecondPhase)
    {
        return;
    }
    AppendCluster(uint2(item.x, page.firstCluster + thread), hidden, cluster.triangleCount);
}

void TestHiddenCluster(uint slot)
{
    if (slot >= min(State.Load(StateHiddenClusters), ClusterCapacity))
    {
        return;
    }
    uint2 item = ClusterList.Load2((slot + ClusterCapacity) * 8);
    MeshCluster cluster = Clusters[item.y];
    float3 low, high;
    WorldBox(LoadPlace(item.x), cluster.center, cluster.extents, low, high);
    if (!IsOccludedByHzb(low, high))
    {
        AppendCluster(item, false, cluster.triangleCount);
    }
}

void Offsets()
{
    uint total = 0;
    [loop]
    for (uint group = 0; group < GroupCount; ++group)
    {
        uint address = StateGroups + group * 8;
        uint count = State.Load(address);
        DrawArgs.Store4((DrawRegion * GroupCapacity + group) * 16, uint4(MeshClusterTriangles * 3, count, 0, DrawRegion * ClusterCapacity + total));
        State.Store2(address, uint2(0, total));
        total += count;
    }
    State.Store(StateScatter, total);
    State.Store(StateClusters, 0);
    DispatchArgs.Store3(24, uint3((total + 63) / 64, 1, 1));
}

void Scatter(uint slot)
{
    if (slot >= State.Load(StateScatter))
    {
        return;
    }
    uint2 item = ClusterList.Load2(slot * 8);
    uint at;
    State.InterlockedAdd(StateGroups + CullData[item.x].groupIndex * 8 + 4, 1, at);
    Output.Store2((DrawRegion * ClusterCapacity + at) * 8, item);
}

[numthreads(64, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint thread : SV_GroupIndex)
{
    uint item = groupId.x + groupId.y * DispatchRow;
    if (Stage == StageInstances)
    {
        Instances(item, thread);
    }
    else if (Stage == StagePages)
    {
        TestPage(item, thread);
    }
    else if (Stage == StageClusters)
    {
        TestHiddenCluster(groupId.x * 64 + thread);
    }
    else if (Stage == StageScatter)
    {
        Scatter(groupId.x * 64 + thread);
    }
    else if (thread == 0)
    {
        if (Stage == StagePrepare)
        {
            Prepare();
        }
        else
        {
            Offsets();
        }
    }
}
