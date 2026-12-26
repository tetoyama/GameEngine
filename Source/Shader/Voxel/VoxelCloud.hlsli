#ifndef VOXEL_CLOUD_HLSLI
#define VOXEL_CLOUD_HLSLI
#define CLOUD_MAP 512
// 雲の地図の角のマス。雲と一緒に流れるマス目で数える。
float2 CloudMapCorner() { return floor((VoxelCamera.xz - VoxelDrift.zw) / VoxelCloud.z) - CLOUD_MAP / 2; }
#endif
