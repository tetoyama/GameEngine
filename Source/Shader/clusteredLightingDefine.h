// =======================================================================
//
// clusteredLightingDefine.h
//
// Clustered (froxel) local-light culling contract shared by C++ and HLSL.
// common.hlsl must be included first (CBUFFER / REGISTER macros, float types).
//
// =======================================================================
#ifndef CLUSTERED_LIGHTING_DEFINE_H
#define CLUSTERED_LIGHTING_DEFINE_H

// Froxel grid: 16 x 9 screen tiles, 24 exponential depth slices between the
// camera near and far planes. Tiles are a fixed fraction of the viewport, so
// the grid does not depend on resolution.
#define CLUSTER_GRID_X                  (16)
#define CLUSTER_GRID_Y                  (9)
#define CLUSTER_GRID_Z                  (24)
#define CLUSTER_COUNT                   (CLUSTER_GRID_X * CLUSTER_GRID_Y * CLUSTER_GRID_Z)

// Culling compute shader thread group. One thread per cluster.
// Dispatch = (1, 1, CLUSTER_GRID_Z / CLUSTER_THREADS_Z).
#define CLUSTER_THREADS_X               (CLUSTER_GRID_X)
#define CLUSTER_THREADS_Y               (CLUSTER_GRID_Y)
#define CLUSTER_THREADS_Z               (4)
#define CLUSTER_THREAD_GROUP_SIZE       (CLUSTER_THREADS_X * CLUSTER_THREADS_Y * CLUSTER_THREADS_Z)

// Capacity limits.
//   CLUSTER_LIGHT_MAX_COUNT          : clustered local lights per view (StructuredBuffer).
//   CLUSTER_MAX_LIGHTS_PER_CLUSTER   : lights kept per cluster; the rest are dropped (overflow).
//   CLUSTER_INDEX_CAPACITY           : global light-index list (average 32 lights per cluster).
#define CLUSTER_LIGHT_MAX_COUNT         (1024)
#define CLUSTER_MAX_LIGHTS_PER_CLUSTER  (128)
#define CLUSTER_INDEX_CAPACITY          (CLUSTER_COUNT * 32)

// Shader resource slots (reserved in commonDefine.h). They sit above every
// material / GBuffer / post-effect slot (t0..t14) so deferred and forward share them.
#define ClusterSlot_Lights              (LightingInputSlot_ClusterLights)
#define ClusterSlot_Grid                (LightingInputSlot_ClusterGrid)
#define ClusterSlot_Indices             (LightingInputSlot_ClusterIndices)
#define ClusterSlot_ConstantBuffer      (LightingInputCBSlot_Cluster)

// Modes.
//   OFF         : legacy path. Every light is packed into CbPerFrame (LIGHT_MAX_COUNT entries).
//   GPU         : compute-shader culling (default).
//   CPU         : the same grid built on the CPU and uploaded (debug / reference).
//   BRUTE_FORCE : clustered light buffer without culling; every pixel loops all clustered lights.
#define CLUSTER_MODE_OFF                (0)
#define CLUSTER_MODE_GPU                (1)
#define CLUSTER_MODE_CPU                (2)
#define CLUSTER_MODE_BRUTE_FORCE        (3)

// GPU / CPU mode with this many clustered lights or fewer runs as BRUTE_FORCE
// (the grid lookup and dispatch cost more than they save), and with zero lights
// as OFF. Measured in Debug: 1 light, GPU 0.78 ms vs brute force 0.67 ms.
#define CLUSTER_BRUTE_FORCE_MAX_LIGHTS  (8)

// Stats buffer layout (uint offsets).
#define CLUSTER_STAT_MAX_LIGHTS         (0)
#define CLUSTER_STAT_OVERFLOW_CLUSTERS  (1)
#define CLUSTER_STAT_INDEX_COUNT        (2)
#define CLUSTER_STAT_DROPPED_INDICES    (3)
#define CLUSTER_STAT_COUNT              (4)

// Clustered local light (point / spot). World-space data is used for shading,
// BoundsVS (view-space bounding sphere) for culling.
struct CLUSTER_LIGHT
{
    float3 PositionWS;
    float Range;

    float3 Color;
    int LightType;          // LIGHT_TYPE_POINT / LIGHT_TYPE_SPOT

    float3 DirectionWS;     // spot axis (light shines along +DirectionWS)
    int ShadowEntry;        // first CbPerFrame.Lights entry of the shadowed light, -1 = unshadowed

    float SpotCosInner;
    float SpotCosOuter;
    int ShadowSpan;         // packed entry span (point shadow face count, 1 for spot)
    int _Pad0;

    float4 BoundsVS;        // xyz: view-space sphere center, w: radius
};

#ifdef __cplusplus
static_assert(sizeof(CLUSTER_LIGHT) == 80);
#endif

// b4: per view clustered-lighting parameters.
CBUFFER(CbClusteredLighting, 4)
{
    // Row-vector view matrix (transposed for HLSL mul(float4(worldPos, 1), ClusterView)).
    float4x4 ClusterView;

    uint ClusterMode;
    uint ClusterLightCount;
    float ClusterSliceScale;    // CLUSTER_GRID_Z / log(far / near)
    float ClusterSliceBias;     // -CLUSTER_GRID_Z * log(near) / log(far / near)

    float2 ClusterProjScale;    // (P00, P11)
    float2 ClusterProjOffset;   // (P20, P21) projection-center offset / jitter

    float ClusterNear;
    float ClusterFar;
    uint ClusterHeatmapMaxLights;   // heatmap color scale (lights at full red)
    uint _ClusterPad0;
};

#ifdef __cplusplus
static_assert(sizeof(CbClusteredLighting) % 16 == 0);
static_assert(sizeof(CbClusteredLighting) == 112);
#endif

#endif // CLUSTERED_LIGHTING_DEFINE_H
