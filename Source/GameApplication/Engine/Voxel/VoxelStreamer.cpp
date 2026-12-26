#include "VoxelStreamer.h"

#include <cfloat>
#include <chrono>

namespace voxel {

namespace {

int CellOf(double value){ return static_cast<int>(std::floor(value / kChunk)); }
double Middle(int cell){ return (cell + 0.5) * kChunk; }

} // namespace

Streamer::Streamer(Rules rules, int threads, std::unique_ptr<TerrainCache> cache) : m_world(std::move(rules)), m_cache(std::move(cache)){
	if(threads <= 0) threads = (std::max)(2, static_cast<int>(std::thread::hardware_concurrency()) - 3);
	for(int n = 0; n < threads; ++n) m_threads.emplace_back([this]{ Work(); });
}

Streamer::~Streamer(){
	{
		std::scoped_lock lock(m_mutex);
		m_stop = true;
		m_queue.clear();
	}
	m_wake.notify_all();
	for(std::thread& thread : m_threads) thread.join();
}

// ---- 要る物を決める ----

void Streamer::SetView(int id, const StreamView& view){
	std::scoped_lock lock(m_mutex);
	const auto found = m_views.find(id);
	// 立方体 1 つ分動くまでは、要る物はほぼ変わらない。
	if(found != m_views.end() && found->second.radius == view.radius && found->second.farDistance == view.farDistance &&
		CellOf(found->second.x) == CellOf(view.x) && CellOf(found->second.y) == CellOf(view.y) && CellOf(found->second.z) == CellOf(view.z)) return;
	m_views[id] = view;
	Refresh();
}

void Streamer::RemoveView(int id){
	std::scoped_lock lock(m_mutex);
	if(m_views.erase(id)) Refresh();
}

void Streamer::SetCook(Cook cook){
	std::scoped_lock lock(m_mutex);
	m_cook = std::move(cook);
}

void Streamer::RequestBodies(const std::set<CubeKey>& bodies){
	std::scoped_lock lock(m_mutex);
	std::erase_if(m_bodies, [&](const auto& item){ return !bodies.contains(item.first); });
	bool added = false;
	for(const CubeKey& key : bodies) if(m_bodies.try_emplace(key).second){
		Enqueue(-1.0, {Job::Kind::Body, key.x, key.y, key.z});
		added = true;
	}
	if(added) m_wake.notify_all();
}

float Streamer::FarDistance(const FarKey& key, double x, double z){
	const double size = static_cast<double>(key.step) * kFarCells, x0 = key.x * size, z0 = key.z * size;
	const double dx = (std::max)({x0 - x, 0.0, x - x0 - size}), dz = (std::max)({z0 - z, 0.0, z - z0 - size});
	return static_cast<float>(std::sqrt(dx * dx + dz * dz));
}

void Streamer::AddFar(const StreamView& view, const FarKey& key, std::set<FarKey>& wanted) const {
	const float distance = FarDistance(key, view.x, view.z);
	if(distance > view.farDistance) return;
	// 近くの立方体に全部隠れる物は要らない。
	const double size = static_cast<double>(key.step) * kFarCells, hidden = (view.radius - 2) * kChunk;
	const double dx = (std::max)(std::abs(key.x * size - view.x), std::abs((key.x + 1) * size - view.x)), dz = (std::max)(std::abs(key.z * size - view.z), std::abs((key.z + 1) * size - view.z));
	if(dx * dx + dz * dz < hidden * hidden) return;
	wanted.insert(key);
	if(key.step <= kFarLeaf || distance > size * kFarSplit) return;
	for(int n = 0; n < 4; ++n) AddFar(view, {key.step / 2, key.x * 2 + (n & 1), key.z * 2 + (n >> 1)}, wanted);
}

std::set<FarKey> Streamer::WantedFar() const {
	std::scoped_lock lock(m_mutex);
	std::set<FarKey> keys;
	for(const auto& [key, state] : m_far) keys.insert(key);
	return keys;
}

double Streamer::Distance(const ColumnKey& key) const {
	double nearest = 1.0e12;
	for(const auto& [id, view] : m_views) nearest = (std::min)(nearest, (Middle(key.x) - view.x) * (Middle(key.x) - view.x) + (Middle(key.z) - view.z) * (Middle(key.z) - view.z));
	return nearest;
}

double Streamer::CubePriority(const CubeKey& key, const Build& state) const {
	double tall = 1.0e12;
	for(const auto& [id, view] : m_views) tall = (std::min)(tall, (Middle(key.y) - view.y) * (Middle(key.y) - view.y));
	// 直した所 (built > 0) は、新しく読む所より先。
	return (Distance({key.x, key.z}) + 0.25 * tall) * (state.built ? 0.01 : 1.0);
}

bool Streamer::Near(const CubeKey& key, int slack) const {
	return std::any_of(m_views.begin(), m_views.end(), [&](const auto& item){
		const StreamView& view = item.second;
		const int dx = key.x - CellOf(view.x), dz = key.z - CellOf(view.z), wide = (std::min)(kNearWide, view.radius) + slack;
		return dx * dx + dz * dz <= wide * wide && std::abs(key.y - CellOf(view.y)) <= kNearTall + slack;
	});
}

void Streamer::Enqueue(double priority, const Job& job){
	const std::pair<float, Job> item{static_cast<float>(priority), job};
	m_queue.insert(std::upper_bound(m_queue.begin(), m_queue.end(), item, [](const auto& a, const auto& b){ return a.first > b.first; }), item);
}

void Streamer::AddCube(const CubeKey& key){
	const auto [at, added] = m_cubes.try_emplace(key);
	if(added) Enqueue(CubePriority(key, at->second), {Job::Kind::Cube, key.x, key.y, key.z});
}

void Streamer::Touch(const CubeKey& key){
	const auto at = m_cubes.find(key);
	if(at == m_cubes.end()) return;
	++at->second.wanted;
	Enqueue(CubePriority(key, at->second), {Job::Kind::Cube, key.x, key.y, key.z});
}

// 調べ終えた列の、要る立方体を足す。
void Streamer::AddCubes(const ColumnKey& key, ColumnState& column){
	for(int cy = column.low; cy <= column.high; ++cy) AddCube({key.x, cy, key.z});
	const int floor = CubeOf(m_world.BottomLevel());
	for(const auto& [id, view] : m_views){
		const int dx = key.x - CellOf(view.x), dz = key.z - CellOf(view.z), wide = (std::min)(kNearWide, view.radius), middle = CellOf(view.y);
		if(dx * dx + dz * dz > wide * wide) continue;
		for(int cy = (std::max)(middle - kNearTall, floor); cy <= (std::min)(middle + kNearTall, column.high); ++cy) AddCube({key.x, cy, key.z});
	}
}

void Streamer::AddWarm(const ColumnKey& key, const ColumnState& column){
	if(!m_cache || !column.built || column.warm) return;
	const bool close = std::any_of(m_views.begin(), m_views.end(), [&](const auto& item){ return std::abs(key.x - CellOf(item.second.x)) <= kWarmWide && std::abs(key.z - CellOf(item.second.z)) <= kWarmWide; });
	// 見える物より後、遠景より先。
	if(close) Enqueue(5000.0 + Distance(key), {Job::Kind::Warm, key.x, 0, key.z});
}

void Streamer::Refresh(){
	// 要らなくなった物。行き来でちらつかないように 2 つ分の余裕を持つ。
	for(auto it = m_columns.begin(); it != m_columns.end();){
		const bool keep = std::any_of(m_views.begin(), m_views.end(), [&](const auto& item){
			const double dx = Middle(it->first.x) - item.second.x, dz = Middle(it->first.z) - item.second.z, limit = (item.second.radius + 2) * kChunk;
			return dx * dx + dz * dz < limit * limit;
		});
		if(keep){ ++it; continue; }
		m_results.removedColumns.push_back(it->first);
		it = m_columns.erase(it);
		m_forget = true;
	}
	for(auto it = m_cubes.begin(); it != m_cubes.end();){
		const auto column = m_columns.find({it->first.x, it->first.z});
		if(column != m_columns.end() && ((it->first.y >= column->second.low && it->first.y <= column->second.high) || Near(it->first, 2))){ ++it; continue; }
		m_results.removed.push_back(it->first);
		it = m_cubes.erase(it);
		m_forget = true;
	}
	std::set<FarKey> tiles;
	for(const auto& [id, view] : m_views){
		const int cx = CellOf(view.x), cz = CellOf(view.z);
		for(int z = -view.radius; z <= view.radius; ++z) for(int x = -view.radius; x <= view.radius; ++x) if(x * x + z * z <= view.radius * view.radius) m_columns.try_emplace({cx + x, cz + z});
		if(view.farDistance <= 0.0f) continue;
		const double root = kFarRoot * kFarCells;
		for(int z = static_cast<int>(std::floor((view.z - view.farDistance) / root)); z <= static_cast<int>(std::floor((view.z + view.farDistance) / root)); ++z){
			for(int x = static_cast<int>(std::floor((view.x - view.farDistance) / root)); x <= static_cast<int>(std::floor((view.x + view.farDistance) / root)); ++x) AddFar(view, {kFarRoot, x, z}, tiles);
		}
	}
	std::erase_if(m_far, [&](const auto& item){ return !tiles.contains(item.first); });
	for(const FarKey& key : tiles) m_far.try_emplace(key, 0);

	// 順番を付け直す。
	m_queue.clear();
	for(auto& [key, column] : m_columns) if(column.built) AddCubes(key, column);
	m_queue.clear();
	for(const auto& [key, state] : m_bodies) if(state.Waiting() && !state.running) m_queue.push_back({-1.0f, {Job::Kind::Body, key.x, key.y, key.z}});
	for(const auto& [key, column] : m_columns) if(!column.built && !column.running) m_queue.push_back({static_cast<float>(Distance(key) * 0.5), {Job::Kind::Column, key.x, 0, key.z}});
	for(const auto& [key, state] : m_cubes) if(state.Waiting() && !state.running) m_queue.push_back({static_cast<float>(CubePriority(key, state)), {Job::Kind::Cube, key.x, key.y, key.z}});
	for(const auto& [key, state] : m_far) if(state == 0){
		// 粗い物から先に作り、景色の無い時間を短くする。
		double nearest = DBL_MAX;
		for(const auto& [id, view] : m_views) nearest = (std::min)(nearest, static_cast<double>(FarDistance(key, view.x, view.z)));
		m_queue.push_back({static_cast<float>(10000.0 + nearest * nearest * 0.02 + 100000.0 / key.step), {Job::Kind::Far, key.x, key.step, key.z}});
	}
	std::sort(m_queue.begin(), m_queue.end(), [](const auto& a, const auto& b){ return a.first > b.first; });
	if(m_cache) for(const auto& [key, column] : m_columns) AddWarm(key, column);
	m_wake.notify_all();
	m_done.notify_all();
}

// ---- 作る ----

bool Streamer::Next(Job& job){
	std::unique_lock lock(m_mutex);
	const auto start = [](auto& table, const auto& key){
		const auto at = table.find(key);
		if(at == table.end() || at->second.running || !at->second.Waiting()) return false;
		return at->second.running = true;
	};
	while(true){
		m_wake.wait(lock, [&]{ return m_stop || !m_queue.empty(); });
		if(m_stop) return false;
		job = m_queue.back().second;
		m_queue.pop_back();
		bool useful = false;
		if(job.kind == Job::Kind::Cube) useful = start(m_cubes, CubeKey{job.x, job.y, job.z});
		else if(job.kind == Job::Kind::Body) useful = start(m_bodies, CubeKey{job.x, job.y, job.z});
		else if(job.kind == Job::Kind::Column){
			const auto at = m_columns.find({job.x, job.z});
			useful = at != m_columns.end() && !at->second.built && !at->second.running;
			if(useful) at->second.running = true;
		}
		else if(job.kind == Job::Kind::Warm){
			const auto at = m_columns.find({job.x, job.z});
			useful = at != m_columns.end() && at->second.built && !at->second.warm;
			if(useful) at->second.warm = true;
		}
		else if(const auto at = m_far.find({job.y, job.x, job.z}); at != m_far.end() && at->second == 0){ at->second = 1; useful = true; }
		if(!useful){
			if(m_queue.empty()) m_done.notify_all();
			continue;
		}
		++m_running;
		return true;
	}
}

void Streamer::Work(){
	Mesher mesher(m_world.GetRules());
	Job job{};
	while(Next(job)) Run(job, mesher);
}

std::shared_ptr<const Cube> Streamer::CubeAt(const CubeKey& key) const {
	std::shared_ptr<Slot<Cube>> slot;
	{
		std::scoped_lock lock(m_blockMutex);
		std::shared_ptr<Slot<Cube>>& at = m_blocks[key];
		if(!at) at = std::make_shared<Slot<Cube>>();
		slot = at;
	}
	std::call_once(slot->once, [&]{ slot->value = m_world.MakeCube(key.x, key.y, key.z); slot->ready = true; });
	return slot->value;
}

std::shared_ptr<const SkyColumn> Streamer::SkyAt(int cx, int cz) const {
	std::shared_ptr<Slot<SkyColumn>> slot;
	{
		std::scoped_lock lock(m_blockMutex);
		std::shared_ptr<Slot<SkyColumn>>& at = m_skies[{cx, cz}];
		if(!at) at = std::make_shared<Slot<SkyColumn>>();
		slot = at;
	}
	std::call_once(slot->once, [&]{
		slot->value = std::make_shared<SkyColumn>(MakeSkyColumn(m_world.GetRules(), m_world.Highest(cx, cz), [&](int cy){ return CubeAt({cx, cy, cz}); }));
		slot->ready = true;
	});
	return slot->value;
}

// 外から見える高さの範囲を調べる。
void Streamer::RunColumn(int cx, int cz){
	std::uint32_t epoch = 0;
	{
		std::scoped_lock lock(m_mutex);
		epoch = m_epoch;
	}
	int low = 0, high = 0;
	const std::optional<std::uint64_t> untouched = m_cache ? m_world.Untouched(cx, cz, 0) : std::nullopt;
	const CubeKey place{cx, 0, cz};
	std::string data;
	TerrainCache::Reader reader;
	if(untouched && m_cache->Read(TerrainCache::Kind::Column, place, data)){
		reader.data = data;
		reader.Get(low);
		reader.Get(high);
	}
	if(data.empty() || !reader.Done()){
		const std::shared_ptr<const SkyColumn> sky = SkyAt(cx, cz);
		// 自分の地面と、低い隣に向いた崖と、空の光が届く穴の底まで。
		low = (std::min)(CubeOf(m_world.ColumnsAt(cx, cz)->lowest - 1), sky->Bottom());
		for(int n = 0; n < 9; ++n) low = (std::min)(low, CubeOf(m_world.ColumnsAt(cx + n % 3 - 1, cz + n / 3 - 1)->lowest));
		high = sky->top - 1;
		if(untouched && m_world.Untouched(cx, cz, 0) == untouched){
			TerrainCache::Writer writer;
			writer.Put(low);
			writer.Put(high);
			m_cache->Write(TerrainCache::Kind::Column, place, writer.data);
		}
	}
	std::scoped_lock lock(m_mutex);
	--m_running;
	if(const auto at = m_columns.find({cx, cz}); at != m_columns.end() && !at->second.built){
		ColumnState& column = at->second;
		column.running = false;
		if(epoch != m_epoch){      // 調べている間に、変更が入れ替わった
			Enqueue(Distance(at->first) * 0.5, {Job::Kind::Column, cx, 0, cz});
			m_wake.notify_one();
			return;
		}
		column.built = true;
		column.replaced = false;
		column.low = low;
		column.high = high;
		column.left = 0;
		AddCubes(at->first, column);
		AddWarm(at->first, column);
		for(int cy = column.low; cy <= column.high; ++cy) column.left += m_cubes.at({cx, cy, cz}).built == 0;
		if(column.left == 0) m_results.cubes.push_back({{cx, 0, cz}, nullptr});
		m_wake.notify_all();
	}
	m_done.notify_all();
}

void Streamer::RunWarm(int cx, int cz){
	std::vector<CubeKey> keys;
	{
		std::scoped_lock lock(m_mutex);
		for(auto at = m_cubes.lower_bound({cx, INT_MIN, INT_MIN}); at != m_cubes.end() && at->first.x == cx; ++at){
			if(at->first.z == cz && std::any_of(m_views.begin(), m_views.end(), [&](const auto& item){ return std::abs(at->first.y - CellOf(item.second.y)) <= kNearTall; })) keys.push_back(at->first);
		}
	}
	SkyAt(cx, cz);
	for(const CubeKey& key : keys) CubeAt(key);
	std::scoped_lock lock(m_mutex);
	--m_running;
	m_done.notify_all();
}

// 遠景は、プレイヤーの変更によらない。
FarResult Streamer::MakeFar(const FarKey& key){
	const CubeKey place{key.x, key.step, key.z};
	FarResult result;
	std::string data;
	if(m_cache && m_cache->Read(TerrainCache::Kind::Far, place, data)){
		TerrainCache::Reader reader{data};
		reader.Get(result.points);
		reader.Get(result.trees);
		if(!reader.Done()) result = {};
	}
	if(result.points.empty()){
		FarTile built = BuildFarTile(m_world, key.x * key.step * kFarCells, key.z * key.step * kFarCells, key.step);
		result.points = std::move(built.points);
		result.trees = std::move(built.trees);
		if(m_cache){
			TerrainCache::Writer writer;
			writer.Put(result.points);
			writer.Put(result.trees);
			m_cache->Write(TerrainCache::Kind::Far, place, writer.data);
		}
	}
	result.key = key;
	result.low = FLT_MAX;
	result.high = -FLT_MAX;
	for(const FarVertex& point : result.points){
		result.low = (std::min)(result.low, point.height);
		result.high = (std::max)(result.high, (std::max)(point.height, point.water));
		result.water |= point.water > point.height;
	}
	return result;
}

void Streamer::Tint(const CubeKey& batch, CubeResult& result) const {
	for(int n = 0; n < 4; ++n){
		const std::shared_ptr<const Columns> columns = m_world.ColumnsAt((batch.x + (n & 1)) * kBatchWide, (batch.z + (n >> 1)) * kBatchWide);
		const TerrainColumn& land = columns->At(0, 0);
		result.grass[static_cast<std::size_t>(n)] = GrassTint(land.temperature, land.humidity, false);
		result.foliage[static_cast<std::size_t>(n)] = GrassTint(land.temperature, land.humidity, true);
		result.climate[static_cast<std::size_t>(n)] = {land.temperature, land.humidity};
	}
}

std::set<CubeKey> Streamer::BodiesReady() const {
	std::scoped_lock lock(m_mutex);
	std::set<CubeKey> ready;
	for(const auto& [key, state] : m_bodies) if(!state.Waiting()) ready.insert(key);
	return ready;
}

bool Streamer::MeshesReady(const std::set<CubeKey>& cubes) const {
	std::scoped_lock lock(m_mutex);
	return std::none_of(cubes.begin(), cubes.end(), [&](const CubeKey& key){ const auto found = m_cubes.find(key); return found != m_cubes.end() && found->second.Waiting(); });
}

CubeResult Streamer::MakeMesh(const CubeKey& key, Mesher& mesher){
	CubeResult result;
	result.key = key;
	// 光は隣の列まで届くので、周り 1 列に変更が無い時だけ、ディスクの物を使える。
	const std::optional<std::uint64_t> untouched = m_cache ? m_world.Untouched(key.x, key.z, 1) : std::nullopt;
	std::string data;
	if(untouched && m_cache->Read(TerrainCache::Kind::Mesh, key, data)){
		auto mesh = std::make_shared<ChunkMesh>();
		TerrainCache::Reader reader{data};
		if(!data.empty()){
			for(std::vector<Quad>* list : {&mesh->opaque, &mesh->dark, &mesh->leaves, &mesh->cards, &mesh->water}) reader.Get(*list);
			reader.Get(mesh->low);
			reader.Get(mesh->high);
			reader.Get(result.grass);
			reader.Get(result.foliage);
			reader.Get(result.climate);
		}
		if(reader.Done()){
			result.mesh = std::move(mesh);
			return result;
		}
	}
	Mesher::Neighbours cubes;
	const auto load = [&](std::size_t n){ if(!cubes[n]) cubes[n] = CubeAt({key.x + static_cast<int>(n % 3) - 1, key.y + static_cast<int>(n / 9) - 1, key.z + static_cast<int>(n / 3 % 3) - 1}); };
	load(Mesher::kCentre);
	const bool air = cubes[Mesher::kCentre]->Uniform() && cubes[Mesher::kCentre]->Get(0, 0, 0) == kAir;
	if(!air) for(const std::size_t n : Mesher::kFacing) load(n);
	const bool empty = air || mesher.Hidden(cubes);
	if(empty) result.mesh = std::make_shared<ChunkMesh>();
	else{
		for(std::size_t n = 0; n < cubes.size(); ++n) load(n);
		Mesher::Skies skies;
		for(int n = 0; n < 9; ++n) skies[static_cast<std::size_t>(n)] = SkyAt(key.x + n % 3 - 1, key.z + n / 3 - 1);
		result.mesh = std::make_shared<ChunkMesh>(mesher.Build(cubes, skies, key.y));
		Tint({FloorDiv(key.x, kBatchWide), 0, FloorDiv(key.z, kBatchWide)}, result);
	}
	if(untouched && m_world.Untouched(key.x, key.z, 1) == untouched){
		TerrainCache::Writer writer;                                 // 何も無い立方体は、空のまま入れる
		if(!empty){
			for(const std::vector<Quad>* list : {&result.mesh->opaque, &result.mesh->dark, &result.mesh->leaves, &result.mesh->cards, &result.mesh->water}) writer.Put(*list);
			writer.Put(result.mesh->low);
			writer.Put(result.mesh->high);
			writer.Put(result.grass);
			writer.Put(result.foliage);
			writer.Put(result.climate);
		}
		m_cache->Write(TerrainCache::Kind::Mesh, key, writer.data);
	}
	return result;
}

void Streamer::Run(const Job& job, Mesher& mesher){
	if(job.kind == Job::Kind::Column) return RunColumn(job.x, job.z);
	if(job.kind == Job::Kind::Warm) return RunWarm(job.x, job.z);
	if(job.kind == Job::Kind::Far){
		const FarKey key{job.y, job.x, job.z};
		FarResult result = MakeFar(key);
		std::scoped_lock lock(m_mutex);
		--m_running;
		if(const auto at = m_far.find(key); at != m_far.end()){ at->second = 2; m_results.tiles.push_back(std::move(result)); }
		m_done.notify_all();
		return;
	}

	const CubeKey key{job.x, job.y, job.z};
	const bool body = job.kind == Job::Kind::Body;
	std::map<CubeKey, Build>& table = body ? m_bodies : m_cubes;
	std::uint32_t revision = 0;
	Cook cook;
	{
		std::scoped_lock lock(m_mutex);
		if(const auto at = table.find(key); at != table.end()) revision = at->second.wanted;
		cook = m_cook;
	}
	// 結果を入れる。作っている間に中身が変わっていたら、もう 1 度作る。
	const auto finish = [&](auto&& publish){
		std::scoped_lock lock(m_mutex);
		--m_running;
		if(const auto at = table.find(key); at != table.end()){
			Build& state = at->second;
			const bool first = state.built == 0;
			state.running = false;
			state.built = revision;
			publish(first);
			if(state.Waiting()){
				Enqueue(body ? -1.0 : CubePriority(key, state), job);
				m_wake.notify_one();
			}
		}
		m_done.notify_all();
	};

	if(body){
		Mesher::Neighbours cubes;
		const auto load = [&](std::size_t n){ cubes[n] = CubeAt({key.x + static_cast<int>(n % 3) - 1, key.y + static_cast<int>(n / 9) - 1, key.z + static_cast<int>(n / 3 % 3) - 1}); };
		load(Mesher::kCentre);
		const bool air = cubes[Mesher::kCentre]->Uniform() && cubes[Mesher::kCentre]->Get(0, 0, 0) == kAir;
		if(!air) for(const std::size_t n : Mesher::kFacing) load(n);
		std::vector<float> vertices;
		std::vector<std::uint32_t> indices;
		if(!air) Mesher::Collision(m_world.GetRules(), cubes, vertices, indices);
		BodyResult result{key, indices.empty() || !cook ? nullptr : cook(vertices, indices)};
		finish([&](bool){ m_bodyResults.push_back(std::move(result)); });
		return;
	}
	CubeResult result = MakeMesh(key, mesher);
	finish([&](bool first){
		m_results.cubes.push_back(std::move(result));
		if(!first) return;
		if(const auto at = m_columns.find({key.x, key.z}); at != m_columns.end() && at->second.built && key.y >= at->second.low && key.y <= at->second.high && --at->second.left == 0) m_results.cubes.push_back({{key.x, 0, key.z}, nullptr});
	});
}

// ---- 受け取る ----

StreamResults Streamer::Take(){
	StreamResults results;
	std::map<ColumnKey, ColumnState> columns;
	std::map<int, StreamView> views;
	std::set<CubeKey> bodies;
	{
		std::scoped_lock lock(m_mutex);
		results = std::exchange(m_results, {});
		// 戻って来た物は残す。
		std::erase_if(results.removed, [&](const CubeKey& key){ return m_cubes.contains(key); });
		std::erase_if(results.removedColumns, [&](const ColumnKey& key){ return m_columns.contains(key); });
		if(!m_forget) return results;
		m_forget = false;
		columns = m_columns;
		views = m_views;
		for(const auto& [key, state] : m_bodies) bodies.insert(key);
	}
	Forget(columns, views, bodies);
	return results;
}

// 使わないブロックを捨てる。要る時はまた作れる (変更は World が持っている)。
void Streamer::Forget(const std::map<ColumnKey, ColumnState>& columns, const std::map<int, StreamView>& views, const std::set<CubeKey>& bodies){
	const auto close = [&](int cx, int cz){
		return std::any_of(views.begin(), views.end(), [&](const auto& item){
			const int dx = cx - CellOf(item.second.x), dz = cz - CellOf(item.second.z), wide = item.second.radius + 5;
			return dx * dx + dz * dz <= wide * wide;
		});
	};
	std::scoped_lock lock(m_blockMutex);
	std::erase_if(m_skies, [&](const auto& item){ return item.second->ready && !close(item.first.x, item.first.z); });
	std::erase_if(m_blocks, [&](const auto& item){
		const CubeKey& key = item.first;
		if(!item.second->ready) return false;
		for(int n = 0; !bodies.empty() && n < 27; ++n) if(bodies.contains({key.x + n % 3 - 1, key.y + n / 3 % 3 - 1, key.z + n / 9 - 1})) return false;
		if(!close(key.x, key.z)) return true;
		for(int n = 0; n < 9; ++n) if(const auto at = columns.find({key.x + n % 3 - 1, key.z + n / 3 - 1}); at != columns.end() && (!at->second.built || (key.y >= at->second.low - 1 && key.y <= at->second.high + 1))) return false;
		return std::none_of(views.begin(), views.end(), [&](const auto& view){ return std::abs(key.y - CellOf(view.second.y)) <= kNearTall + 4; });
	});
}

std::vector<BodyResult> Streamer::TakeBodies(){ std::scoped_lock lock(m_mutex); return std::exchange(m_bodyResults, {}); }

void Streamer::Wait(bool bodiesOnly, double seconds){
	std::unique_lock lock(m_mutex);
	const auto done = [&]{
		if(m_stop) return true;
		if(bodiesOnly) return std::none_of(m_bodies.begin(), m_bodies.end(), [](const auto& item){ return item.second.Waiting(); });
		return m_queue.empty() && m_running == 0;
	};
	if(seconds > 0.0) m_done.wait_for(lock, std::chrono::duration<double>(seconds), done);
	else m_done.wait(lock, done);
}

bool Streamer::Busy() const {
	std::scoped_lock lock(m_mutex);
	return !m_queue.empty() || m_running > 0;
}

// ---- 読む・変える ----

std::optional<Cell> Streamer::GetCell(int x, int y, int z) const {
	const CubeKey key{CubeOf(x), CubeOf(y), CubeOf(z)};
	{
		std::scoped_lock lock(m_blockMutex);
		if(const auto found = m_blocks.find(key); found != m_blocks.end() && found->second->ready) return found->second->value->CellAt(x & 15, y & 15, z & 15);
	}
	{
		std::scoped_lock lock(m_mutex);
		const auto column = m_columns.find({key.x, key.z});
		if(column == m_columns.end() || (!column->second.built && !column->second.replaced)) return std::nullopt;
		if(column->second.built){
			// 何も無い高い空は、立方体を作っていない。
			if(key.y > column->second.high) return Cell{};
			if(!m_cache) return std::nullopt;
		}
	}
	// メッシュだけをディスクから読んだ所は、中身を今作る。
	return CubeAt(key)->CellAt(x & 15, y & 15, z & 15);
}

bool Streamer::SetCell(int x, int y, int z, const Cell& cell, bool cut){
	const std::optional<Cell> old = GetCell(x, y, z);
	if(cell.block >= m_world.GetRules().blocks.size() || !Write(x, y, z, m_world.GetRules().Fix(cell))) return false;
	const Rules& rules = m_world.GetRules();
	if(cut && old && rules.Of(old->block).trunk && !rules.Of(cell.block).trunk) CutLogs(rules, {x, y, z}, [this](const std::array<int, 3>& at){ return GetCell(at[0], at[1], at[2]); }, [this](const std::array<int, 3>& at, const Cell& log){
		const bool natural = m_world.Natural(at[0], at[1], at[2]);
		if(Write(at[0], at[1], at[2], log) && natural) m_world.MarkGrown(at[0], at[1], at[2]);      // 切り口が見えただけで、自然の木のまま
	});
	if(!rules.Steps(cell) && !(old && rules.Steps(*old))) return true;
	for(const auto& [dx, dz] : {std::pair{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}}){
		const std::optional<Cell> stairs = GetCell(x + dx, y, z + dz);
		if(!stairs || !rules.Steps(*stairs)) continue;
		const State state = SettleStairs(stairs->state, [&](int sx, int sz){ const Cell other = GetCell(x + dx + sx, y, z + dz + sz).value_or(Cell{}); return rules.Steps(other) ? other : Cell{}; });
		if(state != stairs->state) Write(x + dx, y, z + dz, {stairs->block, state});
	}
	return true;
}

bool Streamer::Break(int x, int y, int z){
	const Rules& rules = m_world.GetRules();
	const std::optional<Cell> old = GetCell(x, y, z);
	if(!old || !SetCell(x, y, z, rules.Drained(*old))) return false;
	if(!rules.Of(old->block).Solid()) return true;
	for(int up = y + 1;; ++up){
		const std::optional<Cell> plant = GetCell(x, up, z);
		if(!plant || rules.Of(plant->block).shape != BlockShape::Cross) return true;
		// 上から下がっているつるは残す。
		int top = up;
		std::optional<Cell> above = plant;
		while(above && rules.Of(above->block).shape == BlockShape::Cross) above = GetCell(x, ++top, z);
		if(above && rules.Of(above->block).Solid()) return true;
		if(!SetCell(x, up, z, rules.Drained(*plant))) return true;
	}
}

bool Streamer::Write(int x, int y, int z, const Cell& block){
	if(y <= m_world.BottomLevel()) return false;
	const CubeKey key{CubeOf(x), CubeOf(y), CubeOf(z)};
	const ColumnKey columnKey{key.x, key.z};
	{
		std::scoped_lock lock(m_mutex);
		const auto column = m_columns.find(columnKey);
		if(column == m_columns.end() || !column->second.built) return false;
	}
	auto changed = std::make_shared<Cube>(*CubeAt(key));
	const Cell old = changed->CellAt(x & 15, y & 15, z & 15);
	if(old.Same(block)) return true;
	if(m_written.size() < 65536) m_written.push_back({x, y, z});
	const bool solid = m_world.GetRules().Of(old.block).Solid() || m_world.GetRules().Of(block.block).Solid();       // 水だけが変わったなら、当たり判定は同じ
	changed->Set(x & 15, y & 15, z & 15, block);
	changed->Compact();
	std::shared_ptr<const SkyColumn> before;
	{
		std::scoped_lock lock(m_blockMutex);
		m_world.Change(x, y, z, block);
		auto slot = std::make_shared<Slot<Cube>>();
		std::call_once(slot->once, [&]{ slot->value = std::move(changed); slot->ready = true; });
		m_blocks[key] = std::move(slot);
		const auto sky = m_skies.find(columnKey);
		if(sky != m_skies.end()){
			if(sky->second->ready) before = sky->second->value;
			m_skies.erase(sky);
		}
	}
	const std::shared_ptr<const SkyColumn> after = SkyAt(key.x, key.z);

	std::scoped_lock lock(m_mutex);
	if(const auto at = m_columns.find(columnKey); at != m_columns.end() && at->second.built){
		// 見える範囲が広がった分。作り終えた知らせは、もう済んでいるので数え直さない。
		ColumnState& column = at->second;
		const int low = (std::min)(column.low, after->Bottom()), high = (std::max)(column.high, after->top - 1);
		for(int cy = low; cy <= high; ++cy) if((cy < column.low || cy > column.high) && !m_cubes.contains({key.x, cy, key.z}) && column.left > 0) ++column.left;
		column.low = low;
		column.high = high;
		AddCubes(columnKey, column);
	}
	// 新しく掘った穴の壁は、まだ読んでいない立方体の面かもしれない。
	for(const auto& [dx, dy, dz] : {std::array{0, 0, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}){
		const CubeKey next{CubeOf(x + dx), CubeOf(y + dy), CubeOf(z + dz)};
		if(const auto at = m_columns.find({next.x, next.z}); at != m_columns.end() && at->second.built && next.y >= CubeOf(m_world.BottomLevel()) && !m_cubes.contains(next)) AddCube(next);
	}
	// 光は 14 ブロック先まで届く。真上の光が変わった時は、その下の立方体も。
	const auto differs = [&](int cy){
		if(!before) return true;
		const SkyLevels* a = before->Below(cy);
		const SkyLevels* b = after->Below(cy);
		return a != b && (!a || !b || *a != *b);
	};
	const int bottom = (std::min)(after->Bottom(), before ? before->Bottom() : after->Bottom()) - 2;
	std::set<int> heights;
	for(int cy = CubeOf(y - 14); cy <= CubeOf(y + 14); ++cy) heights.insert(cy);
	for(int cy = key.y; cy >= bottom; --cy) if(differs(cy)) for(int n = -2; n <= 1; ++n) heights.insert(cy + n);
	for(int cx = CubeOf(x - 14); cx <= CubeOf(x + 14); ++cx) for(int cz = CubeOf(z - 14); cz <= CubeOf(z + 14); ++cz) for(const int cy : heights) Touch({cx, cy, cz});
	if(solid) for(auto& [body, state] : m_bodies){
		const int dx = x - body.x * kChunk, dy = y - body.y * kChunk, dz = z - body.z * kChunk;
		if(dx < -1 || dy < -1 || dz < -1 || dx > kChunk || dy > kChunk || dz > kChunk) continue;
		++state.wanted;
		Enqueue(-1.0, {Job::Kind::Body, body.x, body.y, body.z});
	}
	m_wake.notify_all();
	return true;
}

void Streamer::SetChanges(World::Changes next){
	World::Changes changes = m_world.AllChanges();
	if(changes.empty() && next.empty()) return;
	m_world.SetChanges(next);
	m_written.clear();
	for(const auto& [key, cells] : next) for(const auto& [index, cell] : cells) if(m_world.GetRules().Of(cell.block).shape == BlockShape::Liquid && IsFlowing(cell.state))
		m_written.push_back({key.x * kChunk + (index & 15), key.y * kChunk + (index >> 8), key.z * kChunk + (index >> 4 & 15)});
	changes.merge(next);                 // 前と後のどちらかで変わる立方体
	std::set<ColumnKey> own, around;
	for(const auto& [key, cells] : changes) own.insert({key.x, key.z});
	for(const ColumnKey& key : own) for(int n = 0; n < 9; ++n) around.insert({key.x + n % 3 - 1, key.z + n / 3 - 1});
	{
		std::scoped_lock lock(m_blockMutex);
		for(const auto& [key, cells] : changes) m_blocks.erase(key);
		for(const ColumnKey& key : own) m_skies.erase(key);
	}
	std::scoped_lock lock(m_mutex);
	++m_epoch;
	for(const ColumnKey& key : own) if(const auto at = m_columns.find(key); at != m_columns.end()){      // 見える高さの範囲を調べ直す
		at->second.replaced |= at->second.built;
		at->second.built = at->second.warm = false;
	}
	for(auto& [key, state] : m_cubes) if(around.contains({key.x, key.z})) ++state.wanted;
	for(auto& [key, state] : m_bodies) ++state.wanted;
	Refresh();
}

float Streamer::SurfaceHeight(int x, int z) const {
	const std::shared_ptr<const Columns> columns = m_world.ColumnsAt(CubeOf(x), CubeOf(z));
	const float land = static_cast<float>(columns->Top(x & 15, z & 15)) + (columns->SlabAt(x & 15, z & 15) == Columns::Slab::None ? 0.0f : 0.5f);
	int top = 0;
	{
		std::scoped_lock lock(m_mutex);
		const auto column = m_columns.find({CubeOf(x), CubeOf(z)});
		if(column == m_columns.end() || (!column->second.built && !column->second.replaced)) return land;
		top = (column->second.high + 1) * kChunk - 1;
	}
	const Rules& rules = m_world.GetRules();
	for(int y = top; y > m_world.BottomLevel(); --y){
		const std::optional<Cell> cell = GetCell(x, y, z);
		if(!cell) break;
		if(rules.Of(cell->block).Solid()) return static_cast<float>(y) + (Octants(cell->state) >> 4 ? 1.0f : 0.5f);
	}
	return land;
}

BlockId Streamer::LiquidAt(const std::array<int, 3>& cell, float x, float y, float z) const {
	const std::optional<Cell> here = GetCell(cell[0], cell[1], cell[2]);
	return here ? voxel::LiquidAt(m_world.GetRules(), *here, GetCell(cell[0], cell[1] + 1, cell[2]).value_or(Cell{}), x, y, z) : kAir;
}

} // namespace voxel
