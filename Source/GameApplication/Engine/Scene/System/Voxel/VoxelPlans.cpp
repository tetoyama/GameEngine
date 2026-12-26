#include "VoxelPlans.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>

#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "VoxelBodies.h"
#include "System/Render/Features/Voxel/VoxelRenderer.h"
#include "voxelSystem.h"

std::filesystem::path VoxelPlans::Folder(){
	const auto& options = project::LaunchOptions();
	if(options.gameMode) return (options.userDataPath.empty() ? project::DefaultUserDataDirectory() : options.userDataPath) / "Structures";
	return project::ProjectRoot() / "Asset" / "Voxel" / "Structures";
}

voxel::Captured VoxelPlans::Capture(const Place& a, const Place& b, const voxel::CaptureOptions& options) const {
	const voxel::World& land = m_world.streamer->GetWorld();
	return voxel::Capture(land.GetRules(), a, b, options, [&](int x, int y, int z){ return m_world.streamer->GetCell(x, y, z); }, [&](int x, int y, int z){ return land.Natural(x, y, z); });
}

bool VoxelPlans::Keep(const voxel::Pattern& pattern, std::string& error){
	const voxel::Rules& rules = m_world.streamer->GetWorld().GetRules();
	if(!voxel::IsStructureName(pattern.name)){ error = "the name may only have a-z, 0-9 and _"; return false; }
	// 規則の中で、自分のファイル以外に同じ名前の物があれば、それを置き換える。
	const std::filesystem::path path = Folder() / (pattern.name + ".yaml");
	const std::string text = voxel::WriteStructure(rules, pattern, true);
	std::vector<std::string> errors;
	std::optional<voxel::Pattern> again = voxel::RulesLoader::ReadStructure(rules, text, &errors);
	if(!again){ error = errors.empty() ? "cannot be read back" : errors.front(); return false; }
	// 途中で止まっても、前の物が壊れないようにする。
	std::error_code failed;
	std::filesystem::create_directories(path.parent_path(), failed);
	std::filesystem::path fresh = path;
	fresh += ".new";
	{
		std::ofstream file(fresh, std::ios::binary | std::ios::trunc);
		file << text;
		if(!file.flush()){ error = "cannot write the file"; return false; }
	}
	std::filesystem::rename(fresh, path, failed);
	if(failed){ error = "cannot write the file"; std::filesystem::remove(fresh, failed); return false; }
	ReadKept();
	std::erase_if(m_kept, [&](const voxel::Pattern& one){ return one.name == again->name; });
	m_kept.push_back(std::move(*again));
	return true;
}

bool VoxelPlans::Drop(const std::string& name){
	std::error_code failed;
	if(!voxel::IsStructureName(name) || !std::filesystem::remove(Folder() / (name + ".yaml"), failed)) return false;
	ReadKept();
	std::erase_if(m_kept, [&](const voxel::Pattern& one){ return one.name == name; });
	return true;
}

// 書き出したゲームで、前に書いた物。
void VoxelPlans::ReadKept(){
	if(std::exchange(m_read, true)) return;
	const voxel::Rules& rules = m_world.streamer->GetWorld().GetRules();
	std::error_code failed;
	std::vector<std::filesystem::path> files;
	for(std::filesystem::directory_iterator it(Folder(), failed), end; !failed && it != end; it.increment(failed)) if(it->path().extension() == ".yaml") files.push_back(it->path());
	std::sort(files.begin(), files.end());
	for(const std::filesystem::path& path : files){
		std::ifstream file(path, std::ios::binary);
		const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		if(std::optional<voxel::Pattern> pattern = voxel::RulesLoader::ReadStructure(rules, text)) m_kept.push_back(std::move(*pattern));
	}
}

std::vector<const voxel::Pattern*> VoxelPlans::All(){
	ReadKept();
	std::vector<const voxel::Pattern*> all;
	for(const voxel::Pattern& pattern : m_kept) all.push_back(&pattern);
	const std::size_t kept = all.size();
	for(const voxel::Pattern& pattern : m_world.streamer->GetWorld().GetRules().patterns)
		if(std::none_of(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(kept), [&](const voxel::Pattern* one){ return one->name == pattern.name; })) all.push_back(&pattern);
	std::sort(all.begin(), all.end(), [](const voxel::Pattern* a, const voxel::Pattern* b){ return a->name < b->name; });
	return all;
}

const voxel::Pattern* VoxelPlans::Find(const std::string& name){
	for(const voxel::Pattern* pattern : All()) if(pattern->name == name) return pattern;
	return nullptr;
}

std::string VoxelPlans::FreeName(const std::string& head){
	for(int n = 1;; ++n) if(const std::string name = head + "_" + std::to_string(n); !Find(name)) return name;
}

bool VoxelPlans::Write(const Place& at, const voxel::Cell& cell, bool natural, std::vector<Old>& old){
	const std::optional<voxel::Cell> before = m_world.streamer->GetCell(at[0], at[1], at[2]);
	if(!before || before->Same(cell)) return false;
	const bool was = m_world.streamer->GetWorld().Natural(at[0], at[1], at[2]);
	if(!m_world.streamer->SetCell(at[0], at[1], at[2], cell, false)) return false;
	if(natural) m_world.streamer->MarkGrown(at[0], at[1], at[2]);      // もとの地形や、地形として作った所は、人が置いた物と数えない
	old.push_back({at, *before, was});
	return true;
}

std::vector<voxel::CellEdit> VoxelPlans::PutEdits(const voxel::Pattern& pattern, const Place& at, int turn, const voxel::PasteOptions& options) const {
	const voxel::Rules& rules = m_world.streamer->GetWorld().GetRules();
	std::vector<voxel::CellEdit> edits;
	bool loaded = true;
	voxel::ForEachPlaced(pattern, at, turn, [&](const Place& place, const voxel::Cell& cell){
		const auto now = m_world.streamer->GetCell(place[0], place[1], place[2]);
		if(!now){ loaded = false; return; }
		if((cell.block == voxel::kAir && !options.air) || (options.keep && rules.Of(now->block).Solid())) return;
		// 葉と草花は、空いた所にだけ。
		const voxel::BlockShape shape = rules.Of(cell.block).shape;
		if((shape == voxel::BlockShape::Leaves || shape == voxel::BlockShape::Cross) && now->block != voxel::kAir) return;
		edits.push_back({place, cell, false});
	});
	if(!loaded) edits.clear();
	return edits;
}

int VoxelPlans::Put(const voxel::Pattern& pattern, const Place& at, int turn, const voxel::PasteOptions& options){ return Apply(PutEdits(pattern, at, turn, options), pattern.name); }

int VoxelPlans::Apply(const std::vector<voxel::CellEdit>& edits, const std::string& what, bool join){
	const voxel::Rules& rules = m_world.streamer->GetWorld().GetRules();
	std::vector<Old> fresh;
	std::vector<Old>& old = join && !m_undo.empty() ? m_undo.back().cells : fresh;
	const std::size_t before = old.size();
	// 固い物を先に。水と、支えの要る草花は後。
	for(const bool late : {false, true}) for(const voxel::CellEdit& edit : edits){
		const voxel::BlockShape shape = rules.Of(edit.cell.block).shape;
		if((shape == voxel::BlockShape::Cross || shape == voxel::BlockShape::Liquid) == late) Write(edit.at, edit.cell, edit.land, old);
	}
	const int count = static_cast<int>(old.size() - before);
	if(!count) return 0;
	++m_revision;
	m_redo.clear();
	if(!fresh.empty()) m_undo.push_back({what, std::move(fresh)});
	// 64 回、合わせて 200 万マスまで。
	std::size_t total = 0, kept = 0;
	while(kept < m_undo.size() && kept < 64 && (kept == 0 || total + m_undo[m_undo.size() - 1 - kept].cells.size() <= 2000000)) total += m_undo[m_undo.size() - 1 - kept++].cells.size();
	m_undo.erase(m_undo.begin(), m_undo.end() - static_cast<std::ptrdiff_t>(kept));
	return count;
}

// from の一番新しい 1 回を戻し、その逆を to へ積む。
bool VoxelPlans::Swap(std::vector<Change>& from, std::vector<Change>& to){
	if(from.empty()) return false;
	const Change change = std::move(from.back());
	from.pop_back();
	Change back{change.what, {}};
	for(auto it = change.cells.rbegin(); it != change.cells.rend(); ++it) Write(it->at, it->cell, it->natural, back.cells);
	to.push_back(std::move(back));
	++m_revision;
	return true;
}
bool VoxelPlans::Undo(){ return Swap(m_undo, m_redo); }
bool VoxelPlans::Redo(){ return Swap(m_redo, m_undo); }
void VoxelPlans::Forget(){ m_undo.clear(); m_redo.clear(); }

std::vector<VoxelPlans::Step> VoxelPlans::History() const {
	std::vector<Step> steps;
	for(const Change& change : m_undo) steps.push_back({change.what, static_cast<int>(change.cells.size())});
	return steps;
}
