// =======================================================================
//
// WebGPUBackend.h
//
// RHI の WebGPU 実装 (webgpu.h / Emscripten の emdawnwebgpu port)。
// Browser の WebGPU は Adapter / Device の取得も Map も非同期で、Main Thread を止めて待てない。
// そのため:
//   - Device 取得は PollInitialization() を Frame ごとに呼び、Ready になってから CreateDevice() する。
//   - IRHIFence::Wait / WaitIdle / ReadTexture はブロックしない
//     (DeviceCapabilities::supportsBlockingHostWait == false)。Readback は RequestReadTexture を使う。
//
// Binding 規約 (Asset/Shader/Portable/PortableCommon.hlsli の GE_WEBGPU 分岐と同じ):
//   Graphics: group 0 = Vertex の Texture (binding 2n) / Sampler (2n+1) / 読み取り Storage Buffer (32+n)
//             group 1 = Vertex の Uniform (binding n, Dynamic Offset)
//             group 2 = Fragment の Texture / Sampler / Storage (group 0 と同じ並び)
//             group 3 = Fragment の Uniform
//   Compute : group 0 = Texture (2n) / Sampler (2n+1) / SRV Buffer (32+n) / UAV Buffer (64+n) / UAV Texture (96+n)
//             group 1 = Uniform
// Bind Group Layout は「実際に Bind された資源」(Format → Sample Type, Sampler の Filter) から作り、
// Pipeline はその Layout の組み合わせごとに遅延生成して Cache する (D3D11 風の Slot Binding を保つため)。
//
// =======================================================================
#pragma once

#include <memory>
#include <string>

#include "Service/Graphics/RHI/RHIBackend.h"

namespace RHI {

enum class WebGPUInitStatus : uint8_t { NotStarted, Pending, Ready, Failed };

class WebGPUBackend final : public IRHIBackend {
public:
	WebGPUBackend();
	~WebGPUBackend() override;
	BackendType GetType() const noexcept override { return BackendType::WebGPU; }
	std::string_view GetName() const noexcept override { return "webgpu"; }
	bool IsSupported() const override;
	std::vector<AdapterInfo> EnumerateAdapters() const override;
	// PollInitialization() が Ready を返した後だけ成功する。Surface は nativeWindow.kind == HtmlCanvas のとき作る。
	std::unique_ptr<IRHIDevice> CreateDevice(const DeviceCreateDesc& desc) override;

	// 初回呼び出しで Adapter / Device の要求を始め、以後は状態を返すだけ (非同期の完了は Browser の Event Loop が進める)。
	WebGPUInitStatus PollInitialization(bool enableDebugLayer = false);
	const std::string& InitializationError() const;
	// Adapter の説明 (vendor / architecture / description)。Ready 後に有効。
	const std::string& AdapterDescription() const;

	struct State;
private:
	std::shared_ptr<State> m_state;
};

bool RegisterWebGPUBackend(BackendRegistry& registry);

} // namespace RHI
