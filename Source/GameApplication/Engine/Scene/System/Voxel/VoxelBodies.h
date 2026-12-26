// =======================================================================
//
// VoxelBodies.h
//
// 世界から切り離されて動くブロックの集まり (Voxel/VoxelBody.h) を、物理と描画へつなぐ。1 つの世界に 1 つ。
//
//   Fell    : ブロックを壊し、支えを失った木を物にする
//   Step    : 物理の 1 歩ごと。形ができるまで待つ、水に浮く、枝葉がつぶれる、着地を知らせる
//   Present : 描く前。今の姿勢を VoxelRenderer へ渡す
//
// 切り離してすぐは、世界の側の当たり判定と絵にまだ木が残っている。それが作り直されるまで、その場で待たせてから動かす。
// 物理の形を作る・消すのは Step の中だけで、スクリプトからはいつ呼んでもよい。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <vector>

#include "Backends/myVector3.h"
#include "Voxel/VoxelBody.h"
#include "Voxel/VoxelEdit.h"

class PhysicSystem;
struct VoxelWorldInstance;
namespace physx { class PxRigidDynamic; }

class VoxelBodies {
public:
	static constexpr std::size_t kMost = 32;             // これを超えたら、古い物から素材に戻す

	struct Event {
		enum class Kind : std::uint32_t { Leaf = 1, Land = 2, Dissolve = 3, Contact = 4 } kind;     // Leaf: 葉が散った、Land: ぶつかった、Dissolve: 古い物が素材に戻った (ブロックごと)、Contact: 液体が触れて変わった (block: できた物、body: 前のブロック)
		Vector3 position;
		voxel::BlockId block = voxel::kAir;
		float strength = 0.0f, mass = 0.0f;               // Land: 変わった速さ (m/s) と重さ (kg)
		std::uint32_t body = 0;
	};
	struct Hit { std::uint32_t body = 0; voxel::Place cell{}; voxel::Cell block; Vector3 point, normal, centre; float distance = 0.0f; };
	struct Touch { std::uint32_t body = 0; voxel::BlockId block = voxel::kAir; Vector3 velocity; float mass = 0.0f; voxel::Place cell{}; Vector3 centre; };
	struct Info { std::uint32_t body = 0; Vector3 position, velocity; float mass = 0.0f; int hard = 0, soft = 0; bool held = false, asleep = false; };

	explicit VoxelBodies(VoxelWorldInstance& world);
	~VoxelBodies();

	// 壊せなければ -1。壊せたら、倒れ始めた木の数。push は押す向き (水平)。
	int Fell(const voxel::Place& at, const Vector3& push);
	bool Raycast(const Vector3& origin, const Vector3& direction, float reach, Hit& out) const;
	// 物の中の 1 マスを壊す。つながりが切れたら、別々の物になる。
	bool Break(std::uint32_t body, const voxel::Place& cell, voxel::BlockId& block);
	bool Push(std::uint32_t body, const Vector3& point, const Vector3& impulse);
	bool TouchAt(const Vector3& centre, float radius, Touch& out) const;
	std::vector<Info> List() const;
	std::vector<Event> TakeEvents();
	void Met(const voxel::Place& at, voxel::BlockId before, voxel::BlockId after);      // 液体の反応を知らせる
	std::size_t EventCount() const noexcept { return m_events.size(); }
	// 1 マスを目立たせる。body 0 で消す。progress は掘った割合。
	void Mark(std::uint32_t body, const voxel::Place& cell, float progress);

	std::string Save() const;
	bool Load(std::string_view data);
	void Clear(PhysicSystem* physics);

	// 当たり判定の要る立方体。
	void Wanted(std::set<voxel::CubeKey>& wanted) const;
	// ready: 当たり判定が今の中身と合っている立方体。
	void Step(PhysicSystem& physics, float dt, const std::set<voxel::CubeKey>& ready);
	void GroundChanged(const voxel::CubeKey& cube);
	void Present();

private:
	struct Body;
	Body* Find(std::uint32_t id) const;
	Body& Add(voxel::BodyState state, bool fresh);
	void Refresh(Body& body);                            // 中身が変わった: 質量と面を作り直す
	void Remove(std::size_t index);
	void Create(PhysicSystem& physics, Body& body);
	void Read(Body& body) const;                         // 物理から姿勢を写す
	void Float(Body& body) const;
	void Crush(Body& body);
	std::set<voxel::CubeKey> Around(const Body& body, float reach) const;
	void Tell(const Event& event){ if(m_events.size() < 1024) m_events.push_back(event); }

	VoxelWorldInstance& m_world;
	std::vector<std::unique_ptr<Body>> m_bodies;         // 古い順
	std::vector<physx::PxRigidDynamic*> m_dead;
	std::vector<Event> m_events;
	std::unique_ptr<voxel::Mesher> m_mesher;
	std::uint32_t m_next = 1;
};
