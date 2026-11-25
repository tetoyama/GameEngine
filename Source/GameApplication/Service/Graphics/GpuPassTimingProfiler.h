#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

#include "GpuFrameTiming.h"

// D3D11 Timestamp Queryを使用する非同期GPU Pass Profiler。
// MainRendererが所有し、同一Frame内のPlayer / Editor描画区間を一つの
// Frame Serialへ集約する。Query結果待機によるCPU Stallは禁止する。
class GpuPassTimingProfiler final {
public:
	void BeginFrame(
		ID3D11Device* device,
		ID3D11DeviceContext* context,
		std::uint64_t frameSerial
	){
		Resolve(context);
		if(!device || !context || !EnsureQueries(device)){
			PushStatus(frameSerial, GpuFrameTimingStatus::Dropped);
			m_activeQueryIndex = -1;
			return;
		}

		if(m_activeQueryIndex >= 0){
			EndFrame(context);
		}

		QuerySet& querySet = m_querySets[m_writeIndex];
		if(querySet.pending){
			// GPUがリング長以上遅れている場合もCPUを待機させない。
			PushStatus(frameSerial, GpuFrameTimingStatus::Dropped);
			m_activeQueryIndex = -1;
			return;
		}

		querySet.frameSerial = frameSerial;
		for(PassQuery& pass : querySet.passes){
			pass.used = false;
			pass.active = false;
		}
		querySet.namedCount = 0;

		m_activeQueryIndex = static_cast<int>(m_writeIndex);
		context->Begin(querySet.disjoint.Get());
		context->End(querySet.frameBegin.Get());
	}

	bool BeginPass(
		ID3D11DeviceContext* context,
		GpuPassTimingScope scope
	) noexcept {
		if(!context || m_activeQueryIndex < 0){
			return false;
		}

		const std::size_t scopeIndex = static_cast<std::size_t>(scope);
		if(scopeIndex >= GpuPassTimingScopeCount){
			return false;
		}

		QuerySet& querySet = m_querySets[static_cast<std::size_t>(m_activeQueryIndex)];
		PassQuery& pass = querySet.passes[scopeIndex];
		if(pass.active || !pass.begin || !pass.end){
			return false;
		}
		if(pass.used){
			// 同じ固定区間を同一Frameで複数回計測する（Frame GraphのTiming Group）。
			// 追加区間は動的Query枠を使い、Resolve時に固定区間へ合算する。
			if(querySet.namedCount >= querySet.named.size()){
				return false;
			}
			NamedPassQuery& extra = querySet.named[querySet.namedCount++];
			if(!extra.query.begin || !extra.query.end){
				return false;
			}
			extra.name.clear();
			extra.groupScope = static_cast<int>(scopeIndex);
			context->End(extra.query.begin.Get());
			extra.query.used = true;
			extra.query.active = true;
			return true;
		}

		context->End(pass.begin.Get());
		pass.used = true;
		pass.active = true;
		return true;
	}

	void EndPass(
		ID3D11DeviceContext* context,
		GpuPassTimingScope scope
	) noexcept {
		if(!context || m_activeQueryIndex < 0){
			return;
		}

		const std::size_t scopeIndex = static_cast<std::size_t>(scope);
		if(scopeIndex >= GpuPassTimingScopeCount){
			return;
		}

		QuerySet& querySet = m_querySets[static_cast<std::size_t>(m_activeQueryIndex)];
		PassQuery& pass = querySet.passes[scopeIndex];
		if(pass.active && pass.end){
			context->End(pass.end.Get());
			pass.active = false;
			return;
		}
		for(std::size_t index = querySet.namedCount; index-- > 0;){
			NamedPassQuery& extra = querySet.named[index];
			if(extra.groupScope != static_cast<int>(scopeIndex) || !extra.query.active) continue;
			context->End(extra.query.end.Get());
			extra.query.active = false;
			return;
		}
	}

	// Frame Graph Pass用の動的Scope。戻り値は EndNamedPass へ渡すToken（-1 = 計測なし）。
	// 同一Frame内でGpuNamedPassTimingCapacityを超えたPassは計測しない（描画は継続）。
	int BeginNamedPass(
		ID3D11DeviceContext* context,
		std::string_view name
	){
		if(!context || m_activeQueryIndex < 0){
			return -1;
		}
		QuerySet& querySet =
			m_querySets[static_cast<std::size_t>(m_activeQueryIndex)];
		if(querySet.namedCount >= querySet.named.size()){
			return -1;
		}
		const std::size_t index = querySet.namedCount++;
		NamedPassQuery& pass = querySet.named[index];
		if(!pass.query.begin || !pass.query.end){
			return -1;
		}
		pass.name.assign(name.data(), name.size());
		pass.groupScope = -1;
		context->End(pass.query.begin.Get());
		pass.query.used = true;
		pass.query.active = true;
		return static_cast<int>(index);
	}

	void EndNamedPass(ID3D11DeviceContext* context, int token) noexcept {
		if(!context || m_activeQueryIndex < 0 || token < 0){
			return;
		}
		QuerySet& querySet =
			m_querySets[static_cast<std::size_t>(m_activeQueryIndex)];
		if(static_cast<std::size_t>(token) >= querySet.namedCount){
			return;
		}
		PassQuery& pass = querySet.named[static_cast<std::size_t>(token)].query;
		if(!pass.active || !pass.end){
			return;
		}
		context->End(pass.end.Get());
		pass.active = false;
	}

	void EndFrame(ID3D11DeviceContext* context) noexcept {
		if(!context || m_activeQueryIndex < 0){
			return;
		}

		QuerySet& querySet =
			m_querySets[static_cast<std::size_t>(m_activeQueryIndex)];
		for(PassQuery& pass : querySet.passes){
			if(!pass.active){
				continue;
			}
			context->End(pass.end.Get());
			pass.active = false;
		}
		for(std::size_t index = 0; index < querySet.namedCount; ++index){
			PassQuery& pass = querySet.named[index].query;
			if(!pass.active){
				continue;
			}
			context->End(pass.end.Get());
			pass.active = false;
		}

		context->End(querySet.frameEnd.Get());
		context->End(querySet.disjoint.Get());
		querySet.pending = true;

		m_writeIndex = (m_writeIndex + 1) % kBufferedFrames;
		m_activeQueryIndex = -1;
	}

	std::vector<GpuFrameTimingResult> ConsumeResolved(
		ID3D11DeviceContext* context
	){
		Resolve(context);
		std::stable_sort(
			m_resolved.begin(),
			m_resolved.end(),
			[](const GpuFrameTimingResult& lhs, const GpuFrameTimingResult& rhs){
				return lhs.frameSerial < rhs.frameSerial;
			}
		);

		std::vector<GpuFrameTimingResult> results;
		results.swap(m_resolved);
		return results;
	}

	// 集計（Render Graph perf report用）。Resolve済みFrameだけを数える。
	struct TimingAccumulator {
		double sum = 0.0;
		double min = 0.0;
		double max = 0.0;
		std::uint64_t count = 0;
		void Add(double value) noexcept {
			if(count == 0){ min = value; max = value; }
			else{ min = (std::min)(min, value); max = (std::max)(max, value); }
			sum += value;
			++count;
		}
		double Average() const noexcept { return count ? sum / static_cast<double>(count) : 0.0; }
	};
	struct Statistics {
		TimingAccumulator frame;
		std::array<TimingAccumulator, GpuPassTimingScopeCount> scopes{};
		std::map<std::string, TimingAccumulator> named;
		std::uint64_t droppedOrInvalid = 0;
	};

	const Statistics& GetStatistics() const noexcept { return m_statistics; }
	void ResetStatistics() { m_statistics = Statistics{}; }
	const std::vector<GpuNamedPassTiming>& LastResolvedNamedPasses() const noexcept { return m_lastNamed; }
	double LastResolvedFrameSeconds() const noexcept { return m_lastFrameSeconds; }

	void Reset() noexcept {
		for(QuerySet& querySet : m_querySets){
			querySet.disjoint.Reset();
			querySet.frameBegin.Reset();
			querySet.frameEnd.Reset();
			querySet.frameSerial = 0;
			querySet.pending = false;
			for(PassQuery& pass : querySet.passes){
				pass.begin.Reset();
				pass.end.Reset();
				pass.used = false;
				pass.active = false;
			}
			for(NamedPassQuery& named : querySet.named){
				named.query.begin.Reset();
				named.query.end.Reset();
				named.query.used = false;
				named.query.active = false;
				named.name.clear();
			}
			querySet.namedCount = 0;
		}
		m_device = nullptr;
		m_writeIndex = 0;
		m_activeQueryIndex = -1;
		m_available = false;
		m_resolved.clear();
	}

private:
	struct PassQuery {
		Microsoft::WRL::ComPtr<ID3D11Query> begin;
		Microsoft::WRL::ComPtr<ID3D11Query> end;
		bool used = false;
		bool active = false;
	};

	struct NamedPassQuery {
		PassQuery query;
		std::string name;
		int groupScope = -1;   // >=0: 固定区間の追加Segment（passSecondsへ合算）
	};

	struct QuerySet {
		Microsoft::WRL::ComPtr<ID3D11Query> disjoint;
		Microsoft::WRL::ComPtr<ID3D11Query> frameBegin;
		Microsoft::WRL::ComPtr<ID3D11Query> frameEnd;
		std::array<PassQuery, GpuPassTimingScopeCount> passes{};
		std::array<NamedPassQuery, GpuNamedPassTimingCapacity> named{};
		std::size_t namedCount = 0;
		std::uint64_t frameSerial = 0;
		bool pending = false;
	};

	enum class QueryReadState : std::uint8_t {
		Ready,
		Pending,
		Failed
	};

	static constexpr std::size_t kBufferedFrames = 4;

	static QueryReadState ReadTimestamp(
		ID3D11DeviceContext* context,
		ID3D11Query* query,
		UINT64& value
	) noexcept {
		if(!context || !query){
			return QueryReadState::Failed;
		}
		const HRESULT result = context->GetData(
			query,
			&value,
			sizeof(value),
			D3D11_ASYNC_GETDATA_DONOTFLUSH
		);
		if(result == S_FALSE){
			return QueryReadState::Pending;
		}
		return SUCCEEDED(result)
			? QueryReadState::Ready
			: QueryReadState::Failed;
	}

	bool EnsureQueries(ID3D11Device* device){
		if(m_available && m_device == device){
			return true;
		}
		Reset();
		if(!device){
			return false;
		}

		D3D11_QUERY_DESC desc{};
		for(QuerySet& querySet : m_querySets){
			desc.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
			if(FAILED(device->CreateQuery(
				&desc,
				querySet.disjoint.ReleaseAndGetAddressOf()
			))){
				Reset();
				return false;
			}

			desc.Query = D3D11_QUERY_TIMESTAMP;
			if(FAILED(device->CreateQuery(
				&desc,
				querySet.frameBegin.ReleaseAndGetAddressOf()
			)) || FAILED(device->CreateQuery(
				&desc,
				querySet.frameEnd.ReleaseAndGetAddressOf()
			))){
				Reset();
				return false;
			}

			for(PassQuery& pass : querySet.passes){
				if(FAILED(device->CreateQuery(
					&desc,
					pass.begin.ReleaseAndGetAddressOf()
				)) || FAILED(device->CreateQuery(
					&desc,
					pass.end.ReleaseAndGetAddressOf()
				))){
					Reset();
					return false;
				}
			}
			for(NamedPassQuery& named : querySet.named){
				if(FAILED(device->CreateQuery(
					&desc,
					named.query.begin.ReleaseAndGetAddressOf()
				)) || FAILED(device->CreateQuery(
					&desc,
					named.query.end.ReleaseAndGetAddressOf()
				))){
					Reset();
					return false;
				}
			}
		}

		m_device = device;
		m_available = true;
		return true;
	}

	void PushStatus(
		std::uint64_t frameSerial,
		GpuFrameTimingStatus status
	){
		GpuFrameTimingResult result;
		result.frameSerial = frameSerial;
		result.status = status;
		m_resolved.push_back(result);
	}

	void Complete(
		QuerySet& querySet,
		GpuFrameTimingResult result
	){
		Accumulate(result);
		m_resolved.push_back(std::move(result));
		querySet.frameSerial = 0;
		querySet.pending = false;
		for(PassQuery& pass : querySet.passes){
			pass.used = false;
			pass.active = false;
		}
		for(std::size_t index = 0; index < querySet.namedCount; ++index){
			querySet.named[index].query.used = false;
			querySet.named[index].query.active = false;
		}
		querySet.namedCount = 0;
	}

	void Accumulate(const GpuFrameTimingResult& result){
		if(result.status != GpuFrameTimingStatus::Resolved){
			++m_statistics.droppedOrInvalid;
			return;
		}
		m_statistics.frame.Add(result.seconds);
		for(std::size_t index = 0; index < GpuPassTimingScopeCount; ++index){
			if(result.resolvedPassMask & (1ull << index)){
				m_statistics.scopes[index].Add(result.passSeconds[index]);
			}
		}
		for(const GpuNamedPassTiming& named : result.namedPasses){
			if(named.valid) m_statistics.named[named.name].Add(named.seconds);
		}
		m_lastNamed = result.namedPasses;
		m_lastFrameSeconds = result.seconds;
	}

	void Resolve(ID3D11DeviceContext* context){
		if(!m_available || !context){
			return;
		}

		for(QuerySet& querySet : m_querySets){
			if(!querySet.pending){
				continue;
			}

			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
			const HRESULT disjointResult = context->GetData(
				querySet.disjoint.Get(),
				&disjoint,
				sizeof(disjoint),
				D3D11_ASYNC_GETDATA_DONOTFLUSH
			);
			if(disjointResult == S_FALSE){
				continue;
			}

			GpuFrameTimingResult result;
			result.frameSerial = querySet.frameSerial;
			if(FAILED(disjointResult) || disjoint.Disjoint ||
				disjoint.Frequency == 0){
				result.status = GpuFrameTimingStatus::Invalid;
				Complete(querySet, std::move(result));
				continue;
			}

			UINT64 frameBegin = 0;
			UINT64 frameEnd = 0;
			const QueryReadState frameBeginState = ReadTimestamp(
				context,
				querySet.frameBegin.Get(),
				frameBegin
			);
			const QueryReadState frameEndState = ReadTimestamp(
				context,
				querySet.frameEnd.Get(),
				frameEnd
			);
			if(frameBeginState == QueryReadState::Pending ||
				frameEndState == QueryReadState::Pending){
				continue;
			}
			if(frameBeginState == QueryReadState::Failed ||
				frameEndState == QueryReadState::Failed ||
				frameEnd < frameBegin){
				result.status = GpuFrameTimingStatus::Invalid;
				Complete(querySet, std::move(result));
				continue;
			}

			bool passPending = false;
			for(std::size_t index = 0; index < querySet.passes.size(); ++index){
				PassQuery& pass = querySet.passes[index];
				if(!pass.used){
					continue;
				}

				UINT64 passBegin = 0;
				UINT64 passEnd = 0;
				const QueryReadState passBeginState = ReadTimestamp(
					context,
					pass.begin.Get(),
					passBegin
				);
				const QueryReadState passEndState = ReadTimestamp(
					context,
					pass.end.Get(),
					passEnd
				);
				if(passBeginState == QueryReadState::Pending ||
					passEndState == QueryReadState::Pending){
					passPending = true;
					break;
				}

				const std::uint64_t bit = 1ull << index;
				if(passBeginState == QueryReadState::Failed ||
					passEndState == QueryReadState::Failed ||
					passEnd < passBegin){
					result.invalidPassMask |= bit;
					continue;
				}

				result.passSeconds[index] =
					static_cast<double>(passEnd - passBegin) /
					static_cast<double>(disjoint.Frequency);
				result.resolvedPassMask |= bit;
			}
			if(passPending){
				continue;
			}

			result.namedPasses.reserve(querySet.namedCount);
			for(std::size_t index = 0; index < querySet.namedCount; ++index){
				NamedPassQuery& named = querySet.named[index];
				UINT64 passBegin = 0;
				UINT64 passEnd = 0;
				const QueryReadState beginState = ReadTimestamp(
					context, named.query.begin.Get(), passBegin);
				const QueryReadState endState = ReadTimestamp(
					context, named.query.end.Get(), passEnd);
				if(beginState == QueryReadState::Pending ||
					endState == QueryReadState::Pending){
					passPending = true;
					break;
				}
				if(named.groupScope >= 0){
					const std::uint64_t bit = 1ull << named.groupScope;
					if(beginState == QueryReadState::Ready && endState == QueryReadState::Ready &&
						passEnd >= passBegin && (result.resolvedPassMask & bit)){
						result.passSeconds[static_cast<std::size_t>(named.groupScope)] +=
							static_cast<double>(passEnd - passBegin) /
							static_cast<double>(disjoint.Frequency);
					}
					else{
						// 一部Segmentが無効なら合計値は信用できない。
						result.invalidPassMask |= bit;
						result.resolvedPassMask &= ~bit;
					}
					continue;
				}
				GpuNamedPassTiming timing;
				timing.name = named.name;
				timing.valid = beginState == QueryReadState::Ready &&
					endState == QueryReadState::Ready && passEnd >= passBegin;
				if(timing.valid){
					timing.seconds = static_cast<double>(passEnd - passBegin) /
						static_cast<double>(disjoint.Frequency);
				}
				result.namedPasses.push_back(std::move(timing));
			}
			if(passPending){
				continue;
			}

			result.seconds =
				static_cast<double>(frameEnd - frameBegin) /
				static_cast<double>(disjoint.Frequency);
			result.status = GpuFrameTimingStatus::Resolved;
			Complete(querySet, std::move(result));
		}
	}

	ID3D11Device* m_device = nullptr;
	std::array<QuerySet, kBufferedFrames> m_querySets{};
	std::size_t m_writeIndex = 0;
	int m_activeQueryIndex = -1;
	bool m_available = false;
	std::vector<GpuFrameTimingResult> m_resolved;
	Statistics m_statistics;
	std::vector<GpuNamedPassTiming> m_lastNamed;
	double m_lastFrameSeconds = 0.0;
};

class ScopedGpuPassTiming final {
public:
	ScopedGpuPassTiming(
		GpuPassTimingProfiler& profiler,
		ID3D11DeviceContext* context,
		GpuPassTimingScope scope
	) noexcept
		: m_profiler(&profiler),
		  m_context(context),
		  m_scope(scope),
		  m_active(profiler.BeginPass(context, scope)) {
	}

	~ScopedGpuPassTiming(){
		if(m_active && m_profiler){
			m_profiler->EndPass(m_context, m_scope);
		}
	}

	ScopedGpuPassTiming(const ScopedGpuPassTiming&) = delete;
	ScopedGpuPassTiming& operator=(const ScopedGpuPassTiming&) = delete;

private:
	GpuPassTimingProfiler* m_profiler = nullptr;
	ID3D11DeviceContext* m_context = nullptr;
	GpuPassTimingScope m_scope = GpuPassTimingScope::PlayerGBuffer;
	bool m_active = false;
};

class ScopedGpuNamedPassTiming final {
public:
	ScopedGpuNamedPassTiming(
		GpuPassTimingProfiler& profiler,
		ID3D11DeviceContext* context,
		std::string_view name
	)
		: m_profiler(&profiler),
		  m_context(context),
		  m_token(profiler.BeginNamedPass(context, name)) {
	}

	~ScopedGpuNamedPassTiming(){
		if(m_profiler) m_profiler->EndNamedPass(m_context, m_token);
	}

	ScopedGpuNamedPassTiming(const ScopedGpuNamedPassTiming&) = delete;
	ScopedGpuNamedPassTiming& operator=(const ScopedGpuNamedPassTiming&) = delete;

private:
	GpuPassTimingProfiler* m_profiler = nullptr;
	ID3D11DeviceContext* m_context = nullptr;
	int m_token = -1;
};
