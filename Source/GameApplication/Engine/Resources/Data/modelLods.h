// =======================================================================
//
// modelLods.h
//
// モデルの Mesh ごとに、三角形を減らした段を作る (Scene/System/Render/Lod/MeshLod.h)。
// 結果は <ProjectRoot>/Library/ImportCache/MeshLods/ に、形の中身を鍵にして保存し、次からはそれを読む。
//
// =======================================================================
#pragma once

#include <vector>

struct ModelMeshGeometryCpuData;

void BuildModelLods(std::vector<ModelMeshGeometryCpuData>& meshes);
