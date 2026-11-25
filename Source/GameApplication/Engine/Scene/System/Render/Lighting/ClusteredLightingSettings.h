#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "Shader/common.hlsl"
#include "Shader/clusteredLightingDefine.h"

// Clustered lighting settings. Persisted in EngineConfig.yaml under
// Systems.RenderSystem.ClusteredLighting and editable from the Lighting
// diagnostics window. Shared by the Player and Editor views.
struct ClusteredLightingSettings {
	std::uint32_t mode = CLUSTER_MODE_GPU;
	bool showHeatmap = false;
	// Heatmap color scale: this many lights in a cluster is drawn red.
	std::uint32_t heatmapMaxLights = 32;
	// GPU mode only: every 60 frames, read the GPU grid back and compare it with
	// the CPU reference builder (stalls the GPU for that frame).
	bool validate = false;
	// Print the counters to stderr every 120 frames (headless checks).
	bool logStats = false;

	void Normalize() noexcept {
		if(mode > CLUSTER_MODE_BRUTE_FORCE){
			mode = CLUSTER_MODE_GPU;
		}
		heatmapMaxLights = (std::clamp)(
			heatmapMaxLights,
			1u,
			static_cast<std::uint32_t>(CLUSTER_MAX_LIGHTS_PER_CLUSTER)
		);
	}
};

// Counters of one view's last clustered build (shown in the Lighting diagnostics window).
struct ClusteredLightingStats {
	std::uint32_t requestedMode = CLUSTER_MODE_GPU;
	std::uint32_t activeMode = CLUSTER_MODE_OFF;
	std::uint32_t lightCount = 0;
	std::uint32_t droppedLights = 0;        // over CLUSTER_LIGHT_MAX_COUNT
	std::uint32_t maxLightsPerCluster = 0;  // before the per-cluster cap
	std::uint32_t overflowClusters = 0;     // clusters over CLUSTER_MAX_LIGHTS_PER_CLUSTER
	std::uint32_t indexCount = 0;
	std::uint32_t droppedIndices = 0;
	bool countersValid = false;             // GPU counters lag a few frames
	std::uint64_t frame = 0;
	bool validated = false;
	std::uint64_t validatedFrame = 0;
	std::uint32_t validationMismatchClusters = 0;
	std::uint32_t validationCpuIndexCount = 0;
};

// Per-view handoff between the ClusteredLighting render feature and ShadowMapPass
// (owned by RenderSystem, one per view kind).
//   1. The feature sets `requested` while the frame graph is built (before Shadow runs).
//   2. ShadowMapPass consumes it: only then are local lights moved out of CbPerFrame
//      into `lights`. Without the feature (--legacy-frame, feature disabled, mode Off)
//      every light stays in the legacy CbPerFrame loop.
//   3. The feature's passes upload `lights`, build the grid and write `stats`.
struct ClusteredLightViewFrame {
	bool requested = false;
	bool active = false;                    // lights were moved this frame
	std::vector<CLUSTER_LIGHT> lights;      // world space
	std::uint32_t droppedLights = 0;
	ClusteredLightingStats stats;
};

namespace ClusteredLightingModeName {

inline const char* ToString(std::uint32_t mode) noexcept {
	switch(mode){
		case CLUSTER_MODE_OFF: return "Off";
		case CLUSTER_MODE_GPU: return "GPU";
		case CLUSTER_MODE_CPU: return "CPU";
		case CLUSTER_MODE_BRUTE_FORCE: return "BruteForce";
	}
	return "GPU";
}

inline std::uint32_t Parse(std::string_view name) noexcept {
	if(name == "Off" || name == "off" || name == "Legacy") return CLUSTER_MODE_OFF;
	if(name == "CPU" || name == "Cpu" || name == "cpu") return CLUSTER_MODE_CPU;
	if(name == "BruteForce" || name == "bruteforce") return CLUSTER_MODE_BRUTE_FORCE;
	return CLUSTER_MODE_GPU;
}

} // namespace ClusteredLightingModeName

// Launch overrides for verification runs (not written back to EngineConfig.yaml):
//   --clustered-lighting <Off|GPU|CPU|BruteForce>
//   --clustered-heatmap  --clustered-validate  --clustered-log-stats
// Returns true when any override was applied. args are UTF-8 / ASCII argv entries.
template <typename StringList>
inline bool ApplyClusteredLightingLaunchOverrides(
	ClusteredLightingSettings& settings,
	const StringList& args
){
	bool applied = false;
	for(std::size_t i = 0; i < args.size(); ++i){
		const std::string_view arg(args[i]);
		if(arg == "--clustered-lighting" && i + 1 < args.size()){
			settings.mode = ClusteredLightingModeName::Parse(std::string_view(args[++i]));
			applied = true;
		}else if(arg == "--clustered-heatmap"){
			settings.showHeatmap = true;
			applied = true;
		}else if(arg == "--clustered-validate"){
			settings.validate = true;
			applied = true;
		}else if(arg == "--clustered-log-stats"){
			settings.logStats = true;
			applied = true;
		}
	}
	settings.Normalize();
	return applied;
}
