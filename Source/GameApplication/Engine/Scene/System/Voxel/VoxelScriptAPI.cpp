#include "VoxelScriptAPI.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <string_view>

#include "DebugTools/debugSystem.h"
#include "Project/ProjectAssetPaths.h"
#include "Scene/Component/UIComponents.h"
#include "Scene/Component/voxelWorldComponent.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/sceneManager.h"
#include "Voxel/VoxelSave.h"
#include "Voxel/VoxelStart.h"
#include "Voxel/VoxelWeather.h"
#include "System/Render/Features/Voxel/VoxelRenderer.h"
#include "VoxelBodies.h"
#include "VoxelPlans.h"
#include "voxelSystem.h"

namespace {

VoxelWorldInstance* World(SceneContext* scene){
	VoxelSystem* system = scene && scene->manager && scene->manager->systemRegistry ? scene->manager->systemRegistry->GetSystem<VoxelSystem>() : nullptr;
	return system ? system->Find(scene) : nullptr;
}

struct Place { int x, y, z; };
Place CellOf(const VoxelWorldInstance& world, const Vector3& p){
	return {static_cast<int>(std::floor(p.x)) - world.originX, static_cast<int>(std::floor(p.y)) - world.originY, static_cast<int>(std::floor(p.z)) - world.originZ};
}

uint8_t GetBlock(SceneContext* scene, const Vector3* position, uint32_t* id){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !position || !id) return 0;
	const Place cell = CellOf(*world, *position);
	const auto block = world->streamer->GetBlock(cell.x, cell.y, cell.z);
	if(!block) return 0;
	*id = *block;
	return 1;
}

uint8_t SetBlock(SceneContext* scene, const Vector3* position, uint32_t id){
	VoxelWorldInstance* world = World(scene);
	if(!world || !position || id > 254) return 0;
	const Place cell = CellOf(*world, *position);
	return world->streamer->SetBlock(cell.x, cell.y, cell.z, static_cast<voxel::BlockId>(id)) ? 1 : 0;
}

Vector3 Centre(const std::array<int, 3>& cell){ return Vector3(static_cast<float>(cell[0]) + 0.5f, static_cast<float>(cell[1]) + 0.5f, static_cast<float>(cell[2]) + 0.5f); }

// 桁落ちしないように、Scene の座標のまま調べて、マスを読む時だけ世界の座標にする。
auto Reader(const VoxelWorldInstance& world){
	return [&world](int x, int y, int z){ return world.streamer->GetCell(x - world.originX, y - world.originY, z - world.originZ); };
}

uint8_t Raycast(SceneContext* scene, const Vector3* origin, const Vector3* direction, float maxDistance, ScriptVoxelHit* out){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !origin || !direction || !out) return 0;
	const float length = std::sqrt(direction->x * direction->x + direction->y * direction->y + direction->z * direction->z);
	if(length < 1.0e-6f) return 0;
	const auto hit = voxel::CastRay(world->streamer->GetWorld().GetRules(), {origin->x, origin->y, origin->z}, {direction->x / length, direction->y / length, direction->z / length},
		(std::min)(maxDistance, 1000.0f), Reader(*world));
	if(!hit) return 0;
	*out = {Vector3(hit->point[0], hit->point[1], hit->point[2]), Vector3(static_cast<float>(hit->normal[0]), static_cast<float>(hit->normal[1]), static_cast<float>(hit->normal[2])),
		Centre(hit->cell), Centre(hit->before), hit->distance, hit->block.block, 1};
	return 1;
}

uint8_t GetCell(SceneContext* scene, const Vector3* position, ScriptVoxelCell* out){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !position || !out) return 0;
	const Place at = CellOf(*world, *position);
	const auto cell = world->streamer->GetCell(at.x, at.y, at.z);
	if(!cell) return 0;
	*out = {Vector3(std::floor(position->x) + 0.5f, std::floor(position->y) + 0.5f, std::floor(position->z) + 0.5f), cell->block, voxel::FormOf(cell->state), world->streamer->GetWorld().GetRules().LiquidIn(*cell)};
	return 1;
}

voxel::Cell Pack(const VoxelWorldInstance& world, const ScriptVoxelCell& cell){
	return {static_cast<voxel::BlockId>(cell.id), voxel::WithLiquid(static_cast<voxel::State>(cell.form), world.streamer->GetWorld().GetRules().LiquidIndex(static_cast<voxel::BlockId>(cell.liquid)))};
}

uint8_t SetCell(SceneContext* scene, const ScriptVoxelCell* cell){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !cell || cell->id > 253 || cell->form >= voxel::kStates || cell->liquid > 253) return 0;
	const Place at = CellOf(*world, cell->position);
	return world->streamer->SetCell(at.x, at.y, at.z, Pack(*world, *cell)) ? 1 : 0;
}

uint8_t Aim(SceneContext* scene, const ScriptVoxelHit* hit, const Vector3* look, uint32_t id, uint32_t build, ScriptVoxelCell* out){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !hit || !hit->hit || !look || !out || id > 253 || build > 2) return 0;
	const auto cell = [](const Vector3& p){ return std::array<int, 3>{static_cast<int>(std::floor(p.x)), static_cast<int>(std::floor(p.y)), static_cast<int>(std::floor(p.z))}; };
	const auto read = Reader(*world);
	voxel::RayHit ray;
	ray.cell = cell(hit->block);
	ray.before = cell(hit->before);
	ray.normal = {static_cast<int>(hit->normal.x), static_cast<int>(hit->normal.y), static_cast<int>(hit->normal.z)};
	ray.point = {hit->point.x, hit->point.y, hit->point.z};
	ray.block = read(ray.cell[0], ray.cell[1], ray.cell[2]).value_or(voxel::Cell{});
	const voxel::Rules& rules = world->streamer->GetWorld().GetRules();
	const auto placing = voxel::Aim(rules, ray, static_cast<voxel::BlockId>(id), static_cast<voxel::Build>(build), look->x, look->z, read);
	if(!placing) return 0;
	*out = {Centre(placing->cell), placing->block.block, voxel::FormOf(placing->block.state), rules.LiquidIn(placing->block)};
	return 1;
}

uint8_t Break(SceneContext* scene, const Vector3* position){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !position) return 0;
	const Place at = CellOf(*world, *position);
	return world->streamer->Break(at.x, at.y, at.z) ? 1 : 0;
}

uint32_t Liquid(SceneContext* scene, const Vector3* position){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !position) return 0;
	const Place at = CellOf(*world, *position);
	return world->streamer->LiquidAt({at.x, at.y, at.z}, position->x - std::floor(position->x), position->y - std::floor(position->y), position->z - std::floor(position->z));
}

// 返り値は要る大きさ。buffer が足りなければ何も書かない。
size_t Save(SceneContext* scene, char* buffer, size_t capacity){
	const VoxelWorldInstance* world = World(scene);
	if(!world) return 0;
	const std::string data = voxel::EncodeChanges(world->streamer->GetWorld().GetRules(), world->streamer->GetWorld().AllChanges(), world->streamer->GetWorld().AllGrown()) + world->loose->Save();
	if(buffer && capacity >= data.size()) std::copy(data.begin(), data.end(), buffer);
	return data.size();
}

uint8_t Load(SceneContext* scene, const char* data, size_t size){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !data) return 0;
	voxel::SavedChanges saved = voxel::DecodeChanges(world->streamer->GetWorld().GetRules(), {data, size});
	DebugLogService* debug = scene->manager->debug;
	if(debug && !saved.error.empty()) debug->LOG_ERROR("[Voxel] saved changes: " + saved.error);
	if(debug) for(const std::string& name : saved.missing) debug->LOG_WARNING("[Voxel] saved changes: no block named '" + name + "'");
	if(!saved.error.empty()) return 0;
	world->streamer->SetChanges(std::move(saved.changes));
	world->streamer->SetGrown(std::move(saved.grown));
	if(!world->loose->Load(saved.rest) && debug) debug->LOG_WARNING("[Voxel] saved bodies are damaged and were left out");
	return 1;
}

uint8_t Surface(SceneContext* scene, float x, float z, float* height){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !height) return 0;
	*height = world->streamer->SurfaceHeight(static_cast<int>(std::floor(x)) - world->originX, static_cast<int>(std::floor(z)) - world->originZ) + static_cast<float>(world->originY);
	return 1;
}

uint32_t Find(SceneContext* scene, const char* name){
	const VoxelWorldInstance* world = World(scene);
	return world && name ? world->streamer->GetWorld().GetRules().Find(name) : 0;
}

const char* Name(SceneContext* scene, uint32_t id){
	const VoxelWorldInstance* world = World(scene);
	return world && id < 255 ? world->streamer->GetWorld().GetRules().Of(static_cast<voxel::BlockId>(id)).name.c_str() : "";
}

const char* Biome(SceneContext* scene, float x, float z){
	const VoxelWorldInstance* world = World(scene);
	if(!world) return "";
	const int bx = static_cast<int>(std::floor(x)) - world->originX, bz = static_cast<int>(std::floor(z)) - world->originZ;
	const voxel::World& land = world->streamer->GetWorld();
	const int biome = land.ColumnsAt(voxel::FloorDiv(bx, voxel::kChunk), voxel::FloorDiv(bz, voxel::kChunk))->BiomeAt(voxel::FloorMod(bx, voxel::kChunk), voxel::FloorMod(bz, voxel::kChunk));
	return land.GetRules().biomes[static_cast<std::size_t>(biome)].name.c_str();
}

uint8_t Open(SceneContext* scene, int32_t seed, const Vector3* origin){
	VoxelSystem* system = scene && scene->manager && scene->manager->systemRegistry ? scene->manager->systemRegistry->GetSystem<VoxelSystem>() : nullptr;
	return system && origin && system->Open(scene, seed, *origin) ? 1 : 0;
}

uint8_t Current(SceneContext* scene, uint64_t* seed, Vector3* origin){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !seed || !origin) return 0;
	*seed = world->streamer->GetWorld().GetRules().terrain.seed;
	*origin = Vector3(static_cast<float>(world->originX), static_cast<float>(world->originY), static_cast<float>(world->originZ));
	return 1;
}

uint8_t FindStart(SceneContext* scene, float x, float z, Vector3* place){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !place) return 0;
	const voxel::StartPlace found = voxel::FindStart(world->streamer->GetWorld(), static_cast<int>(std::floor(x)) - world->originX, static_cast<int>(std::floor(z)) - world->originZ);
	*place = Vector3(static_cast<float>(found.x + world->originX) + 0.5f, found.y + static_cast<float>(world->originY), static_cast<float>(found.z + world->originZ) + 0.5f);
	return found.land ? 1 : 0;
}

int32_t SeedOf(const char* text, size_t size){ return text ? voxel::SeedOf({text, size}) : 1; }

void Draw(SceneContext* scene, const ScriptVoxelProp* props, uint32_t count){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !world->renderer) return;
	auto& out = world->renderer->props;
	out.clear();
	for(uint32_t n = 0; n < count; ++n){
		const ScriptVoxelProp& from = props[n];
		const bool image = (from.flags & ScriptVoxelProp::kImage) != 0;
		out.push_back({{from.position.x, from.position.y, from.position.z}, from.yaw, {from.size.x, from.size.y, from.size.z}, from.pitch,
			image ? from.picture : (std::min)(from.picture, 255u) * 6u, from.flags, from.light, from.cut, {from.color[0], from.color[1], from.color[2], from.color[3]}});
	}
}
int32_t ImageNumber(SceneContext* scene, const char* name){ const VoxelWorldInstance* world = World(scene); return world && world->renderer && name ? world->renderer->LayerOf(name) : -1; }
uint32_t ShapeNumber(SceneContext* scene, uint32_t id){
	const VoxelWorldInstance* world = World(scene);
	return world && id < 256 ? static_cast<uint32_t>(world->streamer->GetWorld().GetRules().Of(static_cast<voxel::BlockId>(id)).shape) : 0u;
}
uint8_t Light(SceneContext* scene, const Vector3* position, float* sky){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !position || !sky) return 0;
	const float top = world->streamer->SurfaceHeight(static_cast<int>(std::floor(position->x)) - world->originX, static_cast<int>(std::floor(position->z)) - world->originZ) + static_cast<float>(world->originY);
	*sky = std::clamp(1.0f - (top - position->y - 0.6f) * 0.12f, 0.12f, 1.0f);
	return 1;
}

float Glow(SceneContext* scene, uint32_t id){
	const VoxelWorldInstance* world = World(scene);
	return world && id < 256 ? world->streamer->GetWorld().GetRules().Of(static_cast<voxel::BlockId>(id)).light : 0.0f;
}
size_t ReadRules(SceneContext*, const char* path, char* buffer, size_t capacity){
	if(!path || std::string_view(path).rfind("Asset/", 0) != 0 || std::string_view(path).find("..") != std::string_view::npos) return 0;
	std::ifstream file(project::ResolveAssetFsPath(path), std::ios::binary);
	if(!file) return 0;
	const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	if(buffer) std::copy_n(text.data(), (std::min)(capacity, text.size()), buffer);
	return text.size();
}

uint8_t Picture(SceneContext* scene, const Entity* entity, const char* path){
	auto* image = scene && scene->component && entity && path ? scene->component->GetComponent<UIImageComponent>(*entity) : nullptr;
	if(!image) return 0;
	image->image = path;
	return 1;
}

uint8_t WeatherAt(SceneContext* scene, float x, float z, ScriptVoxelWeather* out){
	const VoxelWorldInstance* world = World(scene);
	const VoxelWorldComponent* settings = world ? scene->component->GetComponent<VoxelWorldComponent>(world->entity) : nullptr;
	if(!settings || !out) return 0;
	const int bx = static_cast<int>(std::floor(x)) - world->originX, bz = static_cast<int>(std::floor(z)) - world->originZ;
	const voxel::TerrainColumn land = world->streamer->GetWorld().ColumnsAt(voxel::FloorDiv(bx, voxel::kChunk), voxel::FloorDiv(bz, voxel::kChunk))->At(voxel::FloorMod(bx, voxel::kChunk), voxel::FloorMod(bz, voxel::kChunk));
	const float field = voxel::weather::Field(x, z, {settings->cloudDrift[0], settings->cloudDrift[1], settings->rain});
	out->climate = land.temperature;
	out->humidity = land.humidity;
	out->temperature = voxel::weather::Temperature(land.temperature, settings->season);
	out->rain = voxel::weather::RainAt(field, settings->rain, voxel::weather::Moisture(land.humidity, land.temperature, settings->season));
	out->cloud = voxel::weather::CloudAt(field, settings->rain);
	out->snowing = out->temperature < voxel::weather::kSnowBelow;
	return 1;
}

float Aspect(SceneContext* scene){
	const VoxelWorldInstance* world = World(scene);
	return world && world->renderer ? world->renderer->Aspect() : 16.0f / 9.0f;
}

VoxelBodies* Loose(SceneContext* scene){ const VoxelWorldInstance* world = World(scene); return world ? world->loose.get() : nullptr; }

int32_t Fell(SceneContext* scene, const Vector3* position, const Vector3* push){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !position || !push) return -1;
	const Place at = CellOf(*world, *position);
	return world->loose->Fell({at.x, at.y, at.z}, *push);
}
uint8_t Grow(SceneContext* scene, const Vector3* position, uint32_t id){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !position || id > 254) return 0;
	const Place at = CellOf(*world, *position);
	voxel::Cell cell{static_cast<voxel::BlockId>(id)};
	if(world->streamer->GetWorld().GetRules().Of(cell.block).trunk) cell.state = voxel::MakeLog({1, false, false});
	if(!world->streamer->SetCell(at.x, at.y, at.z, cell)) return 0;
	world->streamer->MarkGrown(at.x, at.y, at.z);
	return 1;
}
uint32_t Bodies(SceneContext* scene, ScriptVoxelBody* out, uint32_t capacity){
	const VoxelBodies* loose = Loose(scene);
	if(!loose) return 0;
	const auto all = loose->List();
	if(out) for(uint32_t n = 0; n < (std::min)(capacity, static_cast<uint32_t>(all.size())); ++n){
		const auto& from = all[n];
		out[n] = {from.body, static_cast<uint32_t>(from.hard), static_cast<uint32_t>(from.soft), from.position, from.velocity, from.mass, from.held, from.asleep};
	}
	return static_cast<uint32_t>(all.size());
}
uint8_t CastBody(SceneContext* scene, const Vector3* origin, const Vector3* direction, float maxDistance, ScriptVoxelBodyHit* out){
	const VoxelBodies* loose = Loose(scene);
	if(!loose || !origin || !direction || !out) return 0;
	const float length = std::sqrt(direction->x * direction->x + direction->y * direction->y + direction->z * direction->z);
	VoxelBodies::Hit hit;
	if(length < 1.0e-6f || !loose->Raycast(*origin, Vector3(direction->x / length, direction->y / length, direction->z / length), (std::min)(maxDistance, 200.0f), hit)) return 0;
	*out = {hit.body, hit.block.block, {hit.cell[0], hit.cell[1], hit.cell[2]}, hit.distance, hit.point, hit.normal, hit.centre};
	return 1;
}
uint8_t BreakBody(SceneContext* scene, uint32_t body, const int32_t* cell){
	VoxelBodies* loose = Loose(scene);
	voxel::BlockId block = voxel::kAir;
	return loose && cell && loose->Break(body, {cell[0], cell[1], cell[2]}, block) ? 1 : 0;
}
uint8_t PushBody(SceneContext* scene, uint32_t body, const Vector3* point, const Vector3* impulse){
	VoxelBodies* loose = Loose(scene);
	return loose && point && impulse && loose->Push(body, *point, *impulse) ? 1 : 0;
}
uint8_t TouchBody(SceneContext* scene, const Vector3* centre, float radius, ScriptVoxelTouch* out){
	const VoxelBodies* loose = Loose(scene);
	VoxelBodies::Touch touch;
	if(!loose || !centre || !out || !loose->TouchAt(*centre, std::clamp(radius, 0.0f, 4.0f), touch)) return 0;
	*out = {touch.body, touch.block, touch.velocity, touch.mass, {touch.cell[0], touch.cell[1], touch.cell[2]}, touch.centre};
	return 1;
}
void MarkBody(SceneContext* scene, uint32_t body, const int32_t* cell, float progress){
	if(VoxelBodies* loose = Loose(scene); loose && cell) loose->Mark(body, {cell[0], cell[1], cell[2]}, progress);
}
uint32_t Events(SceneContext* scene, ScriptVoxelEvent* out, uint32_t capacity){
	VoxelBodies* loose = Loose(scene);
	if(!loose) return 0;
	if(!out) return static_cast<uint32_t>(loose->EventCount());
	const auto all = loose->TakeEvents();
	const uint32_t count = (std::min)(capacity, static_cast<uint32_t>(all.size()));
	for(uint32_t n = 0; n < count; ++n) out[n] = {static_cast<uint32_t>(all[n].kind), all[n].block, all[n].body, all[n].position, all[n].strength, all[n].mass};
	return count;
}

uint8_t FlowAt(SceneContext* scene, const Vector3* position, ScriptVoxelFlow* out){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !position || !out) return 0;
	const voxel::Rules& rules = world->streamer->GetWorld().GetRules();
	const Place at = CellOf(*world, *position);
	const auto read = [&](int x, int y, int z){ return world->streamer->GetCell(x, y, z); };
	const voxel::Cell cell = read(at.x, at.y, at.z).value_or(voxel::Cell{});
	const voxel::BlockId liquid = rules.LiquidIn(cell);
	if(!liquid) return 0;
	const auto speed = voxel::CurrentAt(rules, {at.x, at.y, at.z}, read);
	*out = {Vector3(speed[0], speed[1], speed[2]), voxel::Flow::IsLiquid(rules, cell) ? voxel::LiquidHeight(cell.state) : voxel::kLiquidLevel, liquid, static_cast<uint8_t>(!(voxel::Flow::IsLiquid(rules, cell) && voxel::IsFlowing(cell.state)))};
	return 1;
}

std::array<int, 3> PlaceOf(const VoxelWorldInstance& world, const Vector3& position){ const Place at = CellOf(world, position); return {at.x, at.y, at.z}; }

uint32_t KeepPlan(SceneContext* scene, const Vector3* a, const Vector3* b, const char* name, char* text, size_t capacity){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !a || !b) return 0;
	voxel::Captured made = world->plans->Capture(PlaceOf(*world, *a), PlaceOf(*world, *b), {});
	std::string say = made.error;
	bool kept = false;
	if(made){
		made.pattern.name = name && *name ? name : world->plans->FreeName("build");
		made.pattern.ground.fit = voxel::Ground::Fit::Blend;       // 後で世界に出す時の、おすすめの合わせ方
		kept = world->plans->Keep(made.pattern, say);
		if(kept) say = made.pattern.name;
	}
	if(text && capacity){ const size_t length = (std::min)(say.size(), capacity - 1); std::copy_n(say.data(), length, text); text[length] = 0; }
	return kept ? static_cast<uint32_t>(made.blocks) : 0;
}
uint32_t Plans(SceneContext* scene, ScriptVoxelPlan* out, uint32_t capacity){
	const VoxelWorldInstance* world = World(scene);
	if(!world) return 0;
	const auto all = world->plans->All();
	if(!out) return static_cast<uint32_t>(all.size());
	const uint32_t count = (std::min)(capacity, static_cast<uint32_t>(all.size()));
	for(uint32_t n = 0; n < count; ++n){
		const voxel::Pattern& from = *all[n];
		out[n] = {};
		std::copy_n(from.name.data(), (std::min)(from.name.size(), sizeof(out[n].name) - 1), out[n].name);
		std::copy_n(from.category.data(), (std::min)(from.category.size(), sizeof(out[n].category) - 1), out[n].category);
		out[n].size[0] = from.width; out[n].size[1] = from.height; out[n].size[2] = from.depth;
		out[n].blocks = static_cast<uint32_t>(std::count_if(from.cells.begin(), from.cells.end(), [](const voxel::Cell& cell){ return cell.block != voxel::kKeep && cell.block != voxel::kAir; }));
	}
	return count;
}
uint32_t PlanCells(SceneContext* scene, const char* name, const Vector3* at, int32_t turn, ScriptVoxelCell* out, uint32_t capacity){
	const VoxelWorldInstance* world = World(scene);
	const voxel::Pattern* pattern = world && name && at ? world->plans->Find(name) : nullptr;
	if(!pattern) return 0;
	const voxel::Rules& rules = world->streamer->GetWorld().GetRules();
	uint32_t count = 0;
	voxel::ForEachPlaced(*pattern, PlaceOf(*world, *at), turn, [&](const std::array<int, 3>& place, const voxel::Cell& cell){
		if(out && count < capacity) out[count] = {Centre({place[0] + world->originX, place[1] + world->originY, place[2] + world->originZ}), cell.block, voxel::FormOf(cell.state), rules.LiquidIn(cell)};
		++count;
	});
	return out ? (std::min)(count, capacity) : count;
}
uint32_t PutPlan(SceneContext* scene, const char* name, const Vector3* at, int32_t turn){
	const VoxelWorldInstance* world = World(scene);
	const voxel::Pattern* pattern = world && name && at ? world->plans->Find(name) : nullptr;
	return pattern ? static_cast<uint32_t>(world->plans->Put(*pattern, PlaceOf(*world, *at), turn)) : 0;
}
uint8_t UndoPlan(SceneContext* scene){
	const VoxelWorldInstance* world = World(scene);
	return world && world->plans->Undo() ? 1 : 0;
}
uint8_t DropPlan(SceneContext* scene, const char* name){
	const VoxelWorldInstance* world = World(scene);
	return world && name && world->plans->Drop(name) ? 1 : 0;
}
uint32_t Extend(SceneContext* scene, const Vector3* block, const Vector3* normal, int32_t count){
	const VoxelWorldInstance* world = World(scene);
	if(!world || !block || !normal || !count) return 0;
	const voxel::World& land = world->streamer->GetWorld();
	const auto read = [&](int x, int y, int z){ return world->streamer->GetCell(x, y, z); };
	const std::array<int, 3> out{static_cast<int>(std::lround(normal->x)), static_cast<int>(std::lround(normal->y)), static_cast<int>(std::lround(normal->z))};
	const auto face = voxel::FaceOf(land.GetRules(), PlaceOf(*world, *block), out, true, {}, 1024, read, [&](int x, int y, int z){ return land.Natural(x, y, z); });
	return static_cast<uint32_t>(world->plans->Apply(voxel::Extrude(land.GetRules(), face, out, std::clamp(count, -64, 64), read), "Extend"));
}

} // namespace

const ScriptVoxelAPI* ScriptVoxelAPI::Table(){
	static const ScriptVoxelAPI table{sizeof(ScriptVoxelAPI), &GetBlock, &SetBlock, &Raycast, &Surface, &Find, &Name, &Biome,
		&GetCell, &SetCell, &Aim, &Break, &Liquid, &Save, &Load,
		&Open, &Current, &FindStart, &SeedOf,
		&Draw, &ImageNumber, &ShapeNumber, &Light, &Glow, &ReadRules, &Picture,
		&WeatherAt, &Aspect,
		&Fell, &Grow, &Bodies, &CastBody, &BreakBody, &PushBody, &TouchBody, &MarkBody, &Events, &FlowAt,
		&KeepPlan, &Plans, &PlanCells, &PutPlan, &UndoPlan, &DropPlan, &Extend};
	return &table;
}
