// 塊に分けた Mesh の GPU 側の形 (Scene/System/Render/Lod/MeshClusters.h と同じ並び)。
#ifndef MESH_CLUSTER_HLSLI
#define MESH_CLUSTER_HLSLI

struct MeshCluster
{
    float3 center;
    uint firstTriangle;             // Mesh の中での番号
    float3 extents;
    uint triangleCount;
    float4 lod;                     // error を測る球 (xyz, 半径)
    float4 parent;                  // parentError を測る球
    float error;
    float parentError;
    uint level;
    uint reserved;
};

struct MeshClusterPage
{
    float3 center;
    uint firstCluster;              // 全 Mesh を通した番号
    float3 extents;
    uint clusterCount;
    float4 lod;
    float minError;
    float maxParentError;
    uint2 reserved;
};

static const uint MeshClusterTriangles = 128;
static const float MeshClusterNoParent = 2.9e38f;

#endif
