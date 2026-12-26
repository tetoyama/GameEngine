// =======================================================================
//
// VoxelScriptAPI.h
//
// Script DLL からブロックの世界 (VoxelWorldComponent) を使う API Table ("engine.voxel")。Script からは下の VoxelAPI を使う:
//
//   #include "Scene/System/Voxel/VoxelScriptAPI.h"
//   const VoxelAPI voxel(GetModuleTable<ScriptVoxelAPI>(), ref);
//   const auto hit = voxel.Raycast(eye, forward, 5.0f);
//   if(hit) voxel.Break(hit.block);                                                                 // 見ているブロックを壊す。中の水は残る
//   if(const auto cell = voxel.Aim(hit, forward, voxel.Find("stone"), VoxelBuild::Stairs)) voxel.SetCell(*cell);   // その手前に階段を置く
//
// 位置はどれも Scene の座標で、その点を含むブロックを指す。ブロックの番号 0 は空気。
// 拡張は末尾への追加だけ。追加したら kTableVersion を上げる。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Backends/myVector3.h"
#include "Scene/Entity/Entity.h"
#include "Scene/Reference/EntityRef.h"
#include "Scene/scene.h"
#include "Voxel/VoxelForm.h"

struct ScriptVoxelHit {
	Vector3 point, normal;
	Vector3 block;                  // 当たったブロックの中心
	Vector3 before;                 // その手前の、空いているブロックの中心
	float distance = 0.0f;
	uint32_t id = 0;
	uint8_t hit = 0;
	explicit operator bool() const { return hit != 0; }
};

// 1 マスの中身。form は voxel::FormOf の番号 (0 = 丸ごと。voxel::kSlab、voxel::MakeStairs など)、liquid は同じマスに入っている液体のブロックの番号。
struct ScriptVoxelCell {
	Vector3 position;               // マスの中心 (SetCell では、中の点ならどこでもよい)
	uint32_t id = 0, form = 0, liquid = 0;
};
// 1 Frame だけ描く箱か札。落ちている物、手に持った物、落ちる砂、ひび、動く生き物など。
struct ScriptVoxelProp {
	Vector3 position;               // 中心
	float yaw = 0.0f;
	Vector3 size{1.0f, 1.0f, 1.0f};
	float pitch = 0.0f;
	uint32_t picture = 0;           // ブロックの番号。kImage を付けた時は ImageOf の番号
	uint32_t flags = 0;
	float light = 1.0f;             // 空の明るさ (0..1)
	float cut = 0.0f;               // 画像の不透明度がこれより低い所を抜く。0 = 抜かない
	float color[4]{1.0f, 1.0f, 1.0f, 0.0f};     // 掛ける色と、光る強さ
	static constexpr uint32_t kCard = 1, kImage = 2, kNoShadow = 4;     // kCard: 厚みの無い札
	static constexpr uint32_t Piece(int piece){ return piece < 0 ? 0u : 8u | static_cast<uint32_t>(piece & 15) << 8; }     // 絵の 1/16 (4 x 4 に分けた 1 つ) だけを貼る。上から照らされた粒として描く
};
// ある場所の、今の天気。季節・荒れ具合・雲の位置 (VoxelWorldComponent) と、その土地の気候で決まる。
struct ScriptVoxelWeather {
	float climate = 0.0f, humidity = 0.0f;  // 土地の気温 (-1 = 氷 .. 1 = 砂漠) と湿り気 (0..1)
	float temperature = 0.0f;               // 季節を入れた、今の気温
	float rain = 0.0f;                      // 雨か雪の強さ (0..1)
	float cloud = 0.0f;                     // 頭の上の雲の厚さ (0..1)
	uint8_t snowing = 0;                    // rain が雪か
};
// ---- 切り離されて動くブロックの集まり (倒れた木など) ----
struct ScriptVoxelBody {
	uint32_t body = 0;              // 番号。0 = 無し
	uint32_t blocks = 0, leaves = 0;
	Vector3 position, velocity;     // 重心
	float mass = 0.0f;              // kg
	uint8_t held = 0, asleep = 0;   // held: 周りの地形を待って止まっている
};
struct ScriptVoxelBodyHit {
	uint32_t body = 0, id = 0;      // 物とブロックの番号
	int32_t cell[3]{};              // 物の中のマス
	float distance = 0.0f;
	Vector3 point, normal, centre;  // 今の Scene での位置
	explicit operator bool() const { return body != 0; }
};
struct ScriptVoxelTouch { uint32_t body = 0, id = 0; Vector3 velocity; float mass = 0.0f; int32_t cell[3]{}; Vector3 centre; explicit operator bool() const { return body != 0; } };
struct ScriptVoxelEvent {
	enum : uint32_t { kLeaf = 1, kLand = 2, kDissolve = 3, kContact = 4 };      // 葉が散った / ぶつかった / 物が多すぎて素材に戻った (1 ブロックずつ) / 液体が触れて変わった (id: できた物、body: 前のブロック)
	uint32_t kind = 0, id = 0, body = 0;
	Vector3 position;
	float strength = 0.0f, mass = 0.0f;                            // kLand: 変わった速さ (m/s) と重さ (kg)
};
// マスに入っている液体。
struct ScriptVoxelFlow {
	Vector3 velocity;               // 流れ (m/s)。落ちている水は下向き
	float height = 0.0f;            // マスの底から水面まで
	uint32_t id = 0;
	uint8_t source = 0;             // 減らない水源か (0 = 水源から流れて来た水)
};
// ---- 設計図 (構造物) ----
struct ScriptVoxelPlan {
	char name[48]{}, category[32]{};
	int32_t size[3]{};              // 幅 (x)、高さ、奥行き (z)
	uint32_t blocks = 0;
};
enum class VoxelBuild : uint32_t { Block, Slab, Stairs };

struct ScriptVoxelAPI {
	uint32_t structSize;
	// 読み込み済みの所なら 1。
	uint8_t (*getBlock)(SceneContext* scene, const Vector3* position, uint32_t* id);
	uint8_t (*setBlock)(SceneContext* scene, const Vector3* position, uint32_t id);
	uint8_t (*raycast)(SceneContext* scene, const Vector3* origin, const Vector3* direction, float maxDistance, ScriptVoxelHit* out);
	// 立てる一番上のブロックの上面の高さ。
	uint8_t (*surface)(SceneContext* scene, float x, float z, float* height);
	uint32_t (*find)(SceneContext* scene, const char* name);
	const char* (*name)(SceneContext* scene, uint32_t id);
	const char* (*biome)(SceneContext* scene, float x, float z);
	// ---- 版 2 ----
	uint8_t (*getCell)(SceneContext* scene, const Vector3* position, ScriptVoxelCell* cell);
	uint8_t (*setCell)(SceneContext* scene, const ScriptVoxelCell* cell);
	uint8_t (*aim)(SceneContext* scene, const ScriptVoxelHit* hit, const Vector3* look, uint32_t id, uint32_t build, ScriptVoxelCell* cell);
	uint8_t (*breakBlock)(SceneContext* scene, const Vector3* position);
	uint32_t (*liquid)(SceneContext* scene, const Vector3* position);
	size_t (*save)(SceneContext* scene, char* buffer, size_t capacity);
	uint8_t (*load)(SceneContext* scene, const char* data, size_t size);
	// ---- 版 3 ----
	uint8_t (*open)(SceneContext* scene, int32_t seed, const Vector3* origin);
	uint8_t (*world)(SceneContext* scene, uint64_t* seed, Vector3* origin);
	uint8_t (*findStart)(SceneContext* scene, float x, float z, Vector3* place);
	int32_t (*seedOf)(const char* text, size_t size);

	// ---- 版 4 ----
	void (*draw)(SceneContext* scene, const ScriptVoxelProp* props, uint32_t count);
	int32_t (*image)(SceneContext* scene, const char* name);
	uint32_t (*shape)(SceneContext* scene, uint32_t id);
	uint8_t (*light)(SceneContext* scene, const Vector3* position, float* sky);
	float (*glow)(SceneContext* scene, uint32_t id);
	size_t (*text)(SceneContext* scene, const char* path, char* buffer, size_t capacity);
	uint8_t (*picture)(SceneContext* scene, const Entity* entity, const char* path); // UIImageComponent の画像。文字列の置き場所は Engine の側に取る (DLL とは heap が別)

	// ---- 版 5 ----
	uint8_t (*weather)(SceneContext* scene, float x, float z, ScriptVoxelWeather* out);
	float (*aspect)(SceneContext* scene);                 // Player View の幅 ÷ 高さ

	// ---- 版 6 ----
	int32_t (*fell)(SceneContext* scene, const Vector3* position, const Vector3* push);
	uint8_t (*grow)(SceneContext* scene, const Vector3* position, uint32_t id);
	uint32_t (*bodies)(SceneContext* scene, ScriptVoxelBody* out, uint32_t capacity);
	uint8_t (*castBody)(SceneContext* scene, const Vector3* origin, const Vector3* direction, float maxDistance, ScriptVoxelBodyHit* out);
	uint8_t (*breakBody)(SceneContext* scene, uint32_t body, const int32_t* cell);
	uint8_t (*pushBody)(SceneContext* scene, uint32_t body, const Vector3* point, const Vector3* impulse);
	uint8_t (*touchBody)(SceneContext* scene, const Vector3* centre, float radius, ScriptVoxelTouch* out);
	void (*markBody)(SceneContext* scene, uint32_t body, const int32_t* cell, float progress);
	uint32_t (*events)(SceneContext* scene, ScriptVoxelEvent* out, uint32_t capacity);
	uint8_t (*flow)(SceneContext* scene, const Vector3* position, ScriptVoxelFlow* out);

	// ---- 版 7 ----
	uint32_t (*keepPlan)(SceneContext* scene, const Vector3* a, const Vector3* b, const char* name, char* text, size_t capacity);
	uint32_t (*plans)(SceneContext* scene, ScriptVoxelPlan* out, uint32_t capacity);
	uint32_t (*planCells)(SceneContext* scene, const char* name, const Vector3* at, int32_t turn, ScriptVoxelCell* out, uint32_t capacity);
	uint32_t (*putPlan)(SceneContext* scene, const char* name, const Vector3* at, int32_t turn);
	uint8_t (*undoPlan)(SceneContext* scene);
	uint8_t (*dropPlan)(SceneContext* scene, const char* name);
	uint32_t (*extend)(SceneContext* scene, const Vector3* block, const Vector3* normal, int32_t count);

	static constexpr const char* kTableId = "engine.voxel";
	static constexpr uint32_t kTableVersion = 7;

	static const ScriptVoxelAPI* Table(); // Engine 側だけ
};

class VoxelAPI {
public:
	VoxelAPI(const ScriptVoxelAPI* table, const EntityRef& self) : m(table), m_scene(self.GetScene()) {}
	explicit operator bool() const { return m != nullptr; }

	uint32_t GetBlock(const Vector3& position) const { uint32_t id = 0; if(m) m->getBlock(m_scene, &position, &id); return id; }
	bool IsLoaded(const Vector3& position) const { uint32_t id = 0; return m && m->getBlock(m_scene, &position, &id); }
	bool SetBlock(const Vector3& position, uint32_t id) const { return m && m->setBlock(m_scene, &position, id); }
	// 形と液体まで読む / 決める。階段の角は、周りの階段に合わせて直る。
	std::optional<ScriptVoxelCell> GetCell(const Vector3& position) const { ScriptVoxelCell cell; return m && m->getCell(m_scene, &position, &cell) ? std::optional(cell) : std::nullopt; }
	bool SetCell(const ScriptVoxelCell& cell) const { return m && m->setCell(m_scene, &cell); }
	// 見ている面へ置くと、どのマスが何になるか。まだ置かない。スラブは当たった高さ、階段は見ている向き (look) で決まり、水の中なら水に浸かる。
	std::optional<ScriptVoxelCell> Aim(const ScriptVoxelHit& hit, const Vector3& look, uint32_t id, VoxelBuild build = VoxelBuild::Block) const {
		ScriptVoxelCell cell;
		return m && m->aim(m_scene, &hit, &look, id, static_cast<uint32_t>(build), &cell) ? std::optional(cell) : std::nullopt;
	}
	bool Break(const Vector3& position) const { return m && m->breakBlock(m_scene, &position); }
	// その点を包む液体のブロックの番号。0 = 水の中ではない。泳ぎの判定に使う。
	uint32_t LiquidAt(const Vector3& position) const { return m ? m->liquid(m_scene, &position) : 0; }
	// 点のあるマスの液体の、流れと水源かどうか。液体が無ければ nullopt。
	std::optional<ScriptVoxelFlow> FlowAt(const Vector3& position) const { ScriptVoxelFlow flow; return m && m->flow(m_scene, &position, &flow) ? std::optional(flow) : std::nullopt; }
	// 掘ったり置いたりした所の全部。GameAPI::Save へそのまま渡せる。Load は今の変更と入れ替える。
	std::string Save() const {
		std::string data(m ? m->save(m_scene, nullptr, 0) : 0, '\0');
		if(!data.empty()) m->save(m_scene, data.data(), data.size());
		return data;
	}
	bool Load(std::string_view data) const { return m && m->load(m_scene, data.data(), data.size()); }
	// ---- 種と世界 ----
	// この種の、手つかずの世界に替える。origin は世界の座標 0 の、Scene での位置 (x と z は 16 m 単位に丸める)。種 0 は World の YAML の種。
	// 埋まったキャラクターは上げないので、続けて居場所を決める。変更は、続けて Load すれば戻る。
	bool Open(int32_t seed, const Vector3& origin) const { return m && m->open(m_scene, seed, &origin); }
	struct World { uint64_t seed = 0; Vector3 origin; };
	std::optional<World> Current() const { World world; return m && m->world(m_scene, &world.seed, &world.origin) ? std::optional(world) : std::nullopt; }
	// 歩き始められる場所の足元。(x, z) に近い陸を、遠くまで探す (0.1 〜 1 秒ほど)。陸が無ければ nullopt。
	std::optional<Vector3> FindStart(float x, float z) const { Vector3 place; return m && m->findStart(m_scene, x, z, &place) ? std::optional(place) : std::nullopt; }
	// 人が打った文字 → 種。整数はその数、それ以外は文字から決まる数。
	int32_t SeedOf(std::string_view text) const { return m ? m->seedOf(text.data(), text.size()) : 1; }

	// 固体のブロックだけに当たる (草花と水、スラブの上の空いた所は通り抜ける)。
	ScriptVoxelHit Raycast(const Vector3& origin, const Vector3& direction, float maxDistance) const {
		ScriptVoxelHit hit;
		if(m) m->raycast(m_scene, &origin, &direction, maxDistance, &hit);
		return hit;
	}
	float SurfaceHeight(float x, float z, float fallback = 0.0f) const { if(m) m->surface(m_scene, x, z, &fallback); return fallback; }
	uint32_t Find(const char* name) const { return m ? m->find(m_scene, name) : 0; }
	const char* Name(uint32_t id) const { return m ? m->name(m_scene, id) : ""; }
	// 次に呼ぶまで描き続ける。空なら消す。
	void Draw(const std::vector<ScriptVoxelProp>& props) const { if(m) m->draw(m_scene, props.data(), static_cast<uint32_t>(props.size())); }
	// 規則の textures の名前 → 画像の番号。無ければ -1。ブロックが使わない画像は、名前が "Item" で始まる物だけを読む。
	int ImageOf(const char* name) const { return m ? m->image(m_scene, name) : -1; }
	enum class Shape : uint32_t { Air, Cube, Leaves, Cross, Liquid };
	Shape ShapeOf(uint32_t id) const { return m ? static_cast<Shape>(m->shape(m_scene, id)) : Shape::Air; }
	// 真上の空までに物があるか、で決めるおおよその明るさ。
	float SkyAt(const Vector3& position) const { float sky = 1.0f; if(m) m->light(m_scene, &position, &sky); return sky; }
	// ブロックの明かりの強さ (Blocks.yaml の light)。
	bool SetPicture(Entity entity, const char* path) const { return m && m->picture(m_scene, &entity, path) != 0; }
	float GlowOf(uint32_t id) const { return m ? m->glow(m_scene, id) : 0.0f; }
	// 規則の文章 (Asset/... の YAML) を読む。無ければ空。
	std::string ReadText(const char* path) const {
		std::string text(m ? m->text(m_scene, path, nullptr, 0) : 0, '\0');
		if(!text.empty()) m->text(m_scene, path, text.data(), text.size());
		return text;
	}
	std::optional<ScriptVoxelWeather> WeatherAt(float x, float z) const { ScriptVoxelWeather weather; return m && m->weather(m_scene, x, z, &weather) ? std::optional(weather) : std::nullopt; }
	float ViewAspect() const { return m ? m->aspect(m_scene) : 16.0f / 9.0f; }

	// ---- 切り離されて動く物 ----
	// Break と同じように壊し、それで支えを失った自然の木 (Blocks.yaml の trunk) を、動く物にする。push は倒す向き。
	// 壊せなければ -1、壊せたら倒れ始めた木の数。初めから浮いていた木と、人が置いた幹は倒れない。
	int Fell(const Vector3& position, const Vector3& push) const { return m ? m->fell(m_scene, &position, &push) : -1; }
	// SetBlock と同じ。ただし人が置いたのではなく、自然に生えた物として扱う (苗木から育った木)。
	bool Grow(const Vector3& position, uint32_t id) const { return m && m->grow(m_scene, &position, id); }
	std::vector<ScriptVoxelBody> Bodies() const {
		std::vector<ScriptVoxelBody> all(m ? m->bodies(m_scene, nullptr, 0) : 0);
		if(!all.empty()) all.resize((std::min)(all.size(), static_cast<size_t>(m->bodies(m_scene, all.data(), static_cast<uint32_t>(all.size())))));
		return all;
	}
	ScriptVoxelBodyHit RaycastBody(const Vector3& origin, const Vector3& direction, float maxDistance) const { ScriptVoxelBodyHit hit; if(m) m->castBody(m_scene, &origin, &direction, maxDistance, &hit); return hit; }
	bool BreakBody(const ScriptVoxelBodyHit& hit) const { return m && m->breakBody(m_scene, hit.body, hit.cell); }
	bool PushBody(uint32_t body, const Vector3& point, const Vector3& impulse) const { return m && m->pushBody(m_scene, body, &point, &impulse); }
	// centre から radius 以内にある、動く物の固い所。velocity はその点の速さ。
	ScriptVoxelTouch TouchBody(const Vector3& centre, float radius) const { ScriptVoxelTouch touch; if(m) m->touchBody(m_scene, &centre, radius, &touch); return touch; }
	// 物の中の 1 マスに、枠とひびを出す。渡さなければ消す。
	void MarkBody(const ScriptVoxelBodyHit& hit = {}, float progress = 0.0f) const { if(m) m->markBody(m_scene, hit.body, hit.cell, progress); }
	// 前に呼んでから起きた事。
	std::vector<ScriptVoxelEvent> Events() const {
		std::vector<ScriptVoxelEvent> all(m ? m->events(m_scene, nullptr, 0) : 0);
		if(!all.empty()) all.resize(m->events(m_scene, all.data(), static_cast<uint32_t>(all.size())));
		return all;
	}

	// ---- 設計図 ----
	// a と b を角とする箱の中の、人が置いた物を、構造物として書く (docs: Docs/Voxel_World.md)。name が空なら空いた名前。
	// 書けたらマスの数 (text は名前)、書けなければ 0 (text は訳)。
	uint32_t KeepPlan(const Vector3& a, const Vector3& b, const std::string& name, std::string& text) const {
		char buffer[256]{};
		const uint32_t blocks = m ? m->keepPlan(m_scene, &a, &b, name.c_str(), buffer, sizeof(buffer)) : 0;
		text = buffer;
		return blocks;
	}
	std::vector<ScriptVoxelPlan> Plans() const {        // 置ける物の全部。木も入る
		std::vector<ScriptVoxelPlan> all(m ? m->plans(m_scene, nullptr, 0) : 0);
		if(!all.empty()) all.resize(m->plans(m_scene, all.data(), static_cast<uint32_t>(all.size())));
		return all;
	}
	// at (地面のすぐ上のマス) に置いた時の、マスごとの中身。turn は 90 度ごと。まだ置かない。
	std::vector<ScriptVoxelCell> PlanCells(const std::string& name, const Vector3& at, int turn) const {
		std::vector<ScriptVoxelCell> all(m ? m->planCells(m_scene, name.c_str(), &at, turn, nullptr, 0) : 0);
		if(!all.empty()) all.resize(m->planCells(m_scene, name.c_str(), &at, turn, all.data(), static_cast<uint32_t>(all.size())));
		return all;
	}
	uint32_t PutPlan(const std::string& name, const Vector3& at, int turn) const { return m ? m->putPlan(m_scene, name.c_str(), &at, turn) : 0; }      // 置いたマスの数
	bool DropPlan(const std::string& name) const { return m && m->dropPlan(m_scene, name.c_str()); }      // KeepPlan で書いたファイルを消す
	// ねらった面を、同じブロックがつながっている分だけ (1024 マスまで) まとめて count マス伸ばす。負なら引っ込める。変えたマスの数を返す。
	uint32_t Extend(const Vector3& block, const Vector3& normal, int count) const { return m ? m->extend(m_scene, &block, &normal, count) : 0; }
	bool UndoPlan() const { return m && m->undoPlan(m_scene); }      // 前の PutPlan か Extend を戻す
	const char* Biome(float x, float z) const { return m ? m->biome(m_scene, x, z) : ""; }

private:
	const ScriptVoxelAPI* m;
	SceneContext* m_scene;
};
