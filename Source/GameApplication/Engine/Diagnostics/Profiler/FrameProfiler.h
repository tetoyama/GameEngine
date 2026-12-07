// =======================================================================
//
// FrameProfiler.h
//
// Frame 単位の記録制御 (ISSUE-073)。Engine::Run が毎 Frame 次の順に呼ぶ:
//
//   BeginFrame(serial)                         Frame 先頭 (Marker の時刻基準)
//   SubmitGpuResults(results, arrivalSerial)   GpuPassTimingProfiler::ConsumeResolved の結果
//   EndFrame(cpuTiming)                        TimeService::EndDraw の後 (CPU 内訳が確定した後)
//
// 記録していない時は BeginFrame / SubmitGpuResults / EndFrame とも bool を1つ見て戻る。
// Marker 側 (ProfilerMarkers.h) も MarkerCollector::IsCapturing() が false なら何も積まない。
//
// Main Thread 専用 (Editor UI / Automation も Main Thread の Frame 境界で触る)。
// Header only: Smoke Test から Engine 無しで駆動できる。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "Diagnostics/Profiler/ProfilerMarkers.h"
#include "Diagnostics/Profiler/ProfilerRecording.h"
#include "Graphics/GpuFrameTiming.h"

namespace profiler {

// 分類別メモリの取得 (Engine が Resource / Scene を見て埋める)。
struct ProfilerMemorySample {
	std::uint64_t processPrivateBytes = 0;
	std::uint64_t processWorkingSetBytes = 0;
	std::vector<ProfilerMemoryCategory> categories;
};

class FrameProfiler {
public:
	using MemorySampler = std::function<void(ProfilerMemorySample& sample, bool includeCategories)>;

	FrameProfiler() = default;
	FrameProfiler(const FrameProfiler&) = delete;
	FrameProfiler& operator=(const FrameProfiler&) = delete;

	// ---- 記録制御 ----
	bool IsRecording() const noexcept { return m_recording; }

	// clear = true なら既存の記録を消してから始める。false なら続きに追記する (Pause からの再開)。
	void StartRecording(bool clear = true) {
		if(clear){
			m_live.Clear();
			m_hasEpoch = false;
		}
		m_gpuGraceFrames = 0;
		m_pendingGpu.clear();
		m_framesUntilStop = 0;
		m_framesSinceMemorySample = m_memoryIntervalFrames; // 最初の Frame で分類別メモリを取る
		MarkerCollector::Instance().DiscardPending();
		MarkerCollector::Instance().SetCapturing(true);
		m_recording = true;
		m_frameOpen = false;
	}

	// 記録を止める (Ring Buffer の内容は残る = Pause)。
	void StopRecording() {
		MarkerCollector::Instance().SetCapturing(false);
		MarkerCollector::Instance().DiscardPending();
		if(m_recording) m_gpuGraceFrames = kGpuGraceFrames;
		m_recording = false;
		m_frameOpen = false;
		m_framesUntilStop = 0;
		if(!m_autoSavePath.empty()){
			const std::filesystem::path path = std::move(m_autoSavePath);
			m_autoSavePath.clear();
			std::string error;
			m_lastAutoSaveOk = SaveRecordingFile(m_live, path, &error);
			if(m_onAutoSave) m_onAutoSave(path, m_lastAutoSaveOk, error);
		}
	}

	// count Frame 記録したら自動で止め、savePath が空でなければ保存する (--profile-record / Automation 用)。
	void RecordFrames(std::uint64_t count, std::filesystem::path savePath = {}, bool clear = true) {
		StartRecording(clear);
		m_framesUntilStop = (std::max<std::uint64_t>)(count, 1);
		m_autoSavePath = std::move(savePath);
	}

	std::uint64_t FramesUntilAutoStop() const noexcept { return m_framesUntilStop; }

	void SetCapacity(std::size_t capacity) { m_live.SetCapacity(capacity); }
	std::size_t Capacity() const noexcept { return m_live.Capacity(); }

	void Clear() {
		m_live.Clear();
		m_hasEpoch = false;
	}

	// 分類別メモリは intervalFrames ごと (走査が重いので毎 Frame はしない)。プロセス全体は毎 Frame。
	void SetMemorySampler(MemorySampler sampler, std::uint32_t intervalFrames = 30) {
		m_memorySampler = std::move(sampler);
		m_memoryIntervalFrames = (std::max<std::uint32_t>)(intervalFrames, 1);
	}

	void SetAutoSaveCallback(std::function<void(const std::filesystem::path&, bool, const std::string&)> callback) {
		m_onAutoSave = std::move(callback);
	}

	// ---- Frame Hook ----
	void BeginFrame(std::uint64_t serial) {
		if(!m_recording) return;
		m_frameSerial = serial;
		m_frameBeginNs = NowNanoseconds();
		if(!m_hasEpoch){
			m_epochNs = m_frameBeginNs;
			m_hasEpoch = true;
		}
		m_frameOpen = true;
	}

	// GPU 結果は数 Frame 遅れて届く。記録中の Ring にある Frame へだけ書き込む。
	// 記録を止めた後も数 Frame は、記録済み Frame の分だけ受け付ける (Pause 直前の Frame の GPU を埋める)。
	void SubmitGpuResults(const std::vector<GpuFrameTimingResult>& results, std::uint64_t arrivalSerial) {
		if(!m_recording){
			if(m_gpuGraceFrames == 0) return;
			--m_gpuGraceFrames;
			for(const GpuFrameTimingResult& result : results){
				if(ProfilerFrame* frame = m_live.FindFrame(result.frameSerial)) ApplyGpuResult(*frame, result, arrivalSerial);
			}
			return;
		}
		for(const GpuFrameTimingResult& result : results){
			ProfilerFrame* frame = m_live.FindFrame(result.frameSerial);
			if(frame){
				ApplyGpuResult(*frame, result, arrivalSerial);
			} else if(result.frameSerial >= m_frameSerial){
				// まだ EndFrame していない Frame (通常は無い) の分は保留する。
				m_pendingGpu.push_back({ result, arrivalSerial });
			}
		}
	}

	void EndFrame(const ProfilerCpuTiming& cpu) {
		if(!m_recording || !m_frameOpen) return;
		m_frameOpen = false;
		const std::int64_t endNs = NowNanoseconds();

		ProfilerFrame frame;
		frame.serial = m_frameSerial;
		frame.startMs = NsToMs(m_frameBeginNs - m_epochNs);
		frame.wallMs = NsToMs(endNs - m_frameBeginNs);
		frame.cpu = cpu;

		// Marker: 全 Thread の完了 Event を Frame 開始基準の ms にする。
		std::vector<RawThreadEvents> threads = MarkerCollector::Instance().Drain();
		std::sort(threads.begin(), threads.end(), [](const RawThreadEvents& a, const RawThreadEvents& b){
			return a.threadId < b.threadId;
		});
		for(RawThreadEvents& raw : threads){
			ProfilerThreadTrack track;
			track.threadId = raw.threadId;
			track.name = std::move(raw.name);
			track.events.reserve(raw.events.size());
			for(const RawMarkerEvent& event : raw.events){
				ProfilerEvent converted;
				converted.name = m_live.InternName(event.name ? event.name : "(null)");
				converted.depth = event.depth;
				converted.startMs = NsToMs(event.beginNs - m_frameBeginNs);
				converted.endMs = NsToMs(event.endNs - m_frameBeginNs);
				track.events.push_back(converted);
			}
			SortEvents(track.events);
			frame.threads.push_back(std::move(track));
		}

		if(m_memorySampler){
			++m_framesSinceMemorySample;
			const bool categories = m_framesSinceMemorySample >= m_memoryIntervalFrames;
			if(categories) m_framesSinceMemorySample = 0;
			ProfilerMemorySample sample;
			m_memorySampler(sample, categories);
			frame.processPrivateBytes = sample.processPrivateBytes;
			frame.processWorkingSetBytes = sample.processWorkingSetBytes;
			if(categories) frame.memory = std::move(sample.categories);
		}

		ProfilerFrame& stored = m_live.PushFrame(std::move(frame));
		for(auto it = m_pendingGpu.begin(); it != m_pendingGpu.end();){
			if(it->first.frameSerial == stored.serial){
				ApplyGpuResult(stored, it->first, it->second);
				it = m_pendingGpu.erase(it);
			} else if(it->first.frameSerial < stored.serial){
				it = m_pendingGpu.erase(it);
			} else{
				++it;
			}
		}

		if(m_framesUntilStop > 0 && --m_framesUntilStop == 0){
			StopRecording();
		}
	}

	// ---- 記録の参照 / 保存 ----
	const ProfilerRecording& Live() const noexcept { return m_live; }
	ProfilerRecording& Live() noexcept { return m_live; }

	bool Save(const std::filesystem::path& path, std::string* error) const {
		return SaveRecordingFile(m_live, path, error);
	}

	// 読み込んだ記録は Live とは別に保持する (Editor の "File" 表示)。
	bool Load(const std::filesystem::path& path, std::string* error) {
		ProfilerRecording loaded;
		if(!LoadRecordingFile(path, loaded, error)) return false;
		m_loaded = std::move(loaded);
		m_hasLoaded = true;
		m_loadedPath = path;
		return true;
	}

	bool HasLoaded() const noexcept { return m_hasLoaded; }
	const ProfilerRecording& Loaded() const noexcept { return m_loaded; }
	const std::filesystem::path& LoadedPath() const noexcept { return m_loadedPath; }
	void UnloadFile() {
		m_loaded.Clear();
		m_hasLoaded = false;
		m_loadedPath.clear();
	}

	bool LastAutoSaveOk() const noexcept { return m_lastAutoSaveOk; }

	static void ApplyGpuResult(ProfilerFrame& frame, const GpuFrameTimingResult& result, std::uint64_t arrivalSerial,
		ProfilerRecording* names) {
		frame.gpuArrivalSerial = arrivalSerial;
		frame.gpuResolved = result.status == GpuFrameTimingStatus::Resolved;
		frame.gpuFrameMs = frame.gpuResolved ? result.seconds * 1000.0 : 0.0;
		frame.gpuPasses.clear();
		if(!frame.gpuResolved || !names) return;
		for(std::size_t index = 0; index < GpuPassTimingScopeCount; ++index){
			const GpuPassTimingScope scope = static_cast<GpuPassTimingScope>(index);
			if(!result.IsPassResolved(scope)) continue;
			frame.gpuPasses.push_back({ names->InternName(GpuPassTimingScopeName(scope)), result.passSeconds[index] * 1000.0 });
		}
		for(const GpuNamedPassTiming& named : result.namedPasses){
			if(!named.valid) continue;
			frame.gpuPasses.push_back({ names->InternName(named.name), named.seconds * 1000.0 });
		}
	}

private:
	static double NsToMs(std::int64_t ns) noexcept { return static_cast<double>(ns) / 1.0e6; }

	void ApplyGpuResult(ProfilerFrame& frame, const GpuFrameTimingResult& result, std::uint64_t arrivalSerial) {
		ApplyGpuResult(frame, result, arrivalSerial, &m_live);
	}

	ProfilerRecording m_live;
	ProfilerRecording m_loaded;
	bool m_hasLoaded = false;
	std::filesystem::path m_loadedPath;

	bool m_recording = false;
	bool m_frameOpen = false;
	std::uint64_t m_frameSerial = 0;
	std::int64_t m_frameBeginNs = 0;
	std::int64_t m_epochNs = 0;
	bool m_hasEpoch = false;

	std::uint64_t m_framesUntilStop = 0;
	std::filesystem::path m_autoSavePath;
	bool m_lastAutoSaveOk = false;
	std::function<void(const std::filesystem::path&, bool, const std::string&)> m_onAutoSave;

	MemorySampler m_memorySampler;
	std::uint32_t m_memoryIntervalFrames = 30;
	std::uint32_t m_framesSinceMemorySample = 0;

	std::vector<std::pair<GpuFrameTimingResult, std::uint64_t>> m_pendingGpu;
	static constexpr std::uint32_t kGpuGraceFrames = 8;
	std::uint32_t m_gpuGraceFrames = 0;
};

} // namespace profiler
