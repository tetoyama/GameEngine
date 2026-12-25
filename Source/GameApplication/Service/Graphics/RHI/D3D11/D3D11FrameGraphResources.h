// =======================================================================
// D3D11FrameGraphResources.h
//
// Frame GraphのD3D11 Backend部分:
//   - FrameResourceDesc → 物理D3D11資源とView生成
//   - 宣言から導出したHazard（SRV / RTV / DSV / UAV Binding競合）の精密解除
//   - PIX / RenderDoc用 Pass Marker
// Frame Graph本体（Engine側）はここ以外でD3D11の資源生成・Binding解除を行わない。
// =======================================================================
#pragma once

#include <array>
#include <d3d11.h>
#include <d3d11_1.h>
#include <memory>
#include <span>
#include <string>
#include <wrl/client.h>

#include "Service/Graphics/RHI/RHIFrameGraphTypes.h"
#include "D3D11RHIConversions.h"

namespace RHI {

// Frame Graph資源のNative View一式（非所有）。
struct D3D11FrameViews {
	ID3D11Resource* resource = nullptr;
	ID3D11ShaderResourceView* srv = nullptr;
	ID3D11RenderTargetView* rtv = nullptr;
	ID3D11DepthStencilView* dsv = nullptr;
	ID3D11UnorderedAccessView* uav = nullptr;
	uint32_t width = 0;
	uint32_t height = 0;
};

// Pool / Persistentが所有する物理資源。
struct D3D11FramePhysicalResource {
	Microsoft::WRL::ComPtr<ID3D11Resource> resource;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
	Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilView> dsv;
	Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> uav;
	FrameResourceDesc desc;

	D3D11FrameViews Views() const noexcept {
		D3D11FrameViews views;
		views.resource = resource.Get();
		views.srv = srv.Get();
		views.rtv = rtv.Get();
		views.dsv = dsv.Get();
		views.uav = uav.Get();
		views.width = desc.width;
		views.height = desc.height;
		return views;
	}
};

namespace D3D11FrameGraphDetail {

struct DepthFormats {
	DXGI_FORMAT resource;
	DXGI_FORMAT dsv;
	DXGI_FORMAT srv;
};

inline bool IsDepthFormat(Format format) noexcept {
	return format == Format::D32_Float || format == Format::D24_UNorm_S8_UInt ||
		format == Format::D32_Float_S8X24_UInt;
}

inline DepthFormats ToDepthFormats(Format format) noexcept {
	switch(format){
		case Format::D24_UNorm_S8_UInt:
			return {DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_R24_UNORM_X8_TYPELESS};
		case Format::D32_Float_S8X24_UInt:
			return {DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS};
		default:
			return {DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_FLOAT};
	}
}

} // namespace D3D11FrameGraphDetail

inline std::unique_ptr<D3D11FramePhysicalResource> CreateD3D11FrameResource(
	ID3D11Device* device,
	const FrameResourceDesc& desc,
	const char* debugName = nullptr
){
	using namespace D3D11FrameGraphDetail;
	if(!device) return nullptr;
	auto physical = std::make_unique<D3D11FramePhysicalResource>();
	physical->desc = desc;

	if(desc.kind == FrameResourceKind::Buffer){
		if(desc.elementCount == 0) return nullptr;
		const UINT stride = desc.structuredStride == 0 ? 4u : desc.structuredStride;
		D3D11_BUFFER_DESC bufferDesc{};
		bufferDesc.ByteWidth = stride * desc.elementCount;
		bufferDesc.Usage = D3D11_USAGE_DEFAULT;
		if(HasUsage(desc.usage, FrameResourceUsage::ShaderResource)) bufferDesc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
		if(HasUsage(desc.usage, FrameResourceUsage::UnorderedAccess)) bufferDesc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
		if(desc.structuredStride != 0){
			bufferDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
			bufferDesc.StructureByteStride = desc.structuredStride;
		}
		if(HasUsage(desc.usage, FrameResourceUsage::IndirectArgs)){
			bufferDesc.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
			bufferDesc.StructureByteStride = 0;
		}
		Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
		if(FAILED(device->CreateBuffer(&bufferDesc, nullptr, buffer.GetAddressOf()))) return nullptr;
		physical->resource = buffer;
		const bool structured = desc.structuredStride != 0 &&
			!HasUsage(desc.usage, FrameResourceUsage::IndirectArgs);
		if(HasUsage(desc.usage, FrameResourceUsage::ShaderResource)){
			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
			srvDesc.Format = structured ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_R32_UINT;
			srvDesc.Buffer.NumElements = structured ? desc.elementCount : bufferDesc.ByteWidth / 4;
			if(FAILED(device->CreateShaderResourceView(buffer.Get(), &srvDesc, physical->srv.GetAddressOf()))) return nullptr;
		}
		if(HasUsage(desc.usage, FrameResourceUsage::UnorderedAccess)){
			D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
			uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
			uavDesc.Format = structured ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_R32_UINT;
			uavDesc.Buffer.NumElements = structured ? desc.elementCount : bufferDesc.ByteWidth / 4;
			if(FAILED(device->CreateUnorderedAccessView(buffer.Get(), &uavDesc, physical->uav.GetAddressOf()))) return nullptr;
		}
	}
	else{
		if(desc.width == 0 || desc.height == 0 || desc.format == Format::Unknown) return nullptr;
		const bool depth = IsDepthFormat(desc.format);
		const DepthFormats depthFormats = ToDepthFormats(desc.format);
		D3D11_TEXTURE2D_DESC textureDesc{};
		textureDesc.Width = desc.width;
		textureDesc.Height = desc.height;
		textureDesc.MipLevels = desc.mipLevels;
		textureDesc.ArraySize = 1;
		textureDesc.Format = depth ? depthFormats.resource : D3D11Detail::ToDXGIFormat(desc.format);
		textureDesc.SampleDesc.Count = 1;
		textureDesc.Usage = D3D11_USAGE_DEFAULT;
		if(HasUsage(desc.usage, FrameResourceUsage::ShaderResource)) textureDesc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
		if(HasUsage(desc.usage, FrameResourceUsage::RenderTarget)) textureDesc.BindFlags |= D3D11_BIND_RENDER_TARGET;
		if(HasUsage(desc.usage, FrameResourceUsage::DepthStencil)) textureDesc.BindFlags |= D3D11_BIND_DEPTH_STENCIL;
		if(HasUsage(desc.usage, FrameResourceUsage::UnorderedAccess)) textureDesc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
		if(desc.mipLevels > 1 && !depth && HasUsage(desc.usage, FrameResourceUsage::ShaderResource) && HasUsage(desc.usage, FrameResourceUsage::RenderTarget)){
			textureDesc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
		}
		Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
		if(FAILED(device->CreateTexture2D(&textureDesc, nullptr, texture.GetAddressOf()))) return nullptr;
		physical->resource = texture;
		if(HasUsage(desc.usage, FrameResourceUsage::ShaderResource)){
			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			srvDesc.Format = depth ? depthFormats.srv : textureDesc.Format;
			srvDesc.Texture2D.MipLevels = desc.mipLevels;
			if(FAILED(device->CreateShaderResourceView(texture.Get(), &srvDesc, physical->srv.GetAddressOf()))) return nullptr;
		}
		if(HasUsage(desc.usage, FrameResourceUsage::RenderTarget)){
			if(FAILED(device->CreateRenderTargetView(texture.Get(), nullptr, physical->rtv.GetAddressOf()))) return nullptr;
		}
		if(HasUsage(desc.usage, FrameResourceUsage::DepthStencil)){
			D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
			dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
			dsvDesc.Format = depthFormats.dsv;
			if(FAILED(device->CreateDepthStencilView(texture.Get(), &dsvDesc, physical->dsv.GetAddressOf()))) return nullptr;
		}
		if(HasUsage(desc.usage, FrameResourceUsage::UnorderedAccess)){
			if(FAILED(device->CreateUnorderedAccessView(texture.Get(), nullptr, physical->uav.GetAddressOf()))) return nullptr;
		}
	}

	if(debugName && physical->resource){
		physical->resource->SetPrivateData(
			WKPDID_D3DDebugObjectName,
			static_cast<UINT>(std::char_traits<char>::length(debugName)),
			debugName
		);
	}
	return physical;
}

// ---------------------------------------------------------------------
// Hazard解除（D3D11）
// D3D11 RuntimeはSRVとRTV/DSV/UAVの同時Bindを黙って片側解除するため、
// Graphは宣言から競合を導出し、該当資源を参照するBindingだけを明示的に外す。
// 関係ないSlotのBindingは変更しない（既存Passが暗黙に依存する状態を壊さない）。
// ---------------------------------------------------------------------
namespace D3D11FrameGraphDetail {

inline bool ViewTargetsAny(ID3D11View* view, std::span<ID3D11Resource* const> resources){
	if(!view || resources.empty()) return false;
	Microsoft::WRL::ComPtr<ID3D11Resource> viewResource;
	view->GetResource(viewResource.GetAddressOf());
	for(ID3D11Resource* resource : resources){
		if(resource && viewResource.Get() == resource) return true;
	}
	return false;
}

template<typename GetFn, typename SetFn>
inline uint32_t UnbindStageSrvs(std::span<ID3D11Resource* const> resources, GetFn get, SetFn set){
	constexpr UINT kSlots = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
	std::array<ID3D11ShaderResourceView*, kSlots> views{};
	get(0, kSlots, views.data());
	uint32_t count = 0;
	for(UINT slot = 0; slot < kSlots; ++slot){
		ID3D11ShaderResourceView* view = views[slot];
		if(!view) continue;
		if(ViewTargetsAny(view, resources)){
			ID3D11ShaderResourceView* nullView = nullptr;
			set(slot, 1, &nullView);
			++count;
		}
		view->Release();
	}
	return count;
}

} // namespace D3D11FrameGraphDetail

// resources のいずれかをSRVとして参照している全Stageの全Slotを解除する（Stage毎に1回だけ問い合わせる）。
inline uint32_t D3D11UnbindShaderResources(ID3D11DeviceContext* context, std::span<ID3D11Resource* const> resources){
	using namespace D3D11FrameGraphDetail;
	if(!context || resources.empty()) return 0;
	uint32_t count = 0;
	count += UnbindStageSrvs(resources,
		[&](UINT s, UINT n, ID3D11ShaderResourceView** v){ context->VSGetShaderResources(s, n, v); },
		[&](UINT s, UINT n, ID3D11ShaderResourceView* const* v){ context->VSSetShaderResources(s, n, v); });
	count += UnbindStageSrvs(resources,
		[&](UINT s, UINT n, ID3D11ShaderResourceView** v){ context->PSGetShaderResources(s, n, v); },
		[&](UINT s, UINT n, ID3D11ShaderResourceView* const* v){ context->PSSetShaderResources(s, n, v); });
	count += UnbindStageSrvs(resources,
		[&](UINT s, UINT n, ID3D11ShaderResourceView** v){ context->CSGetShaderResources(s, n, v); },
		[&](UINT s, UINT n, ID3D11ShaderResourceView* const* v){ context->CSSetShaderResources(s, n, v); });
	count += UnbindStageSrvs(resources,
		[&](UINT s, UINT n, ID3D11ShaderResourceView** v){ context->GSGetShaderResources(s, n, v); },
		[&](UINT s, UINT n, ID3D11ShaderResourceView* const* v){ context->GSSetShaderResources(s, n, v); });
	return count;
}

// resources のいずれかを参照するRTV / DSVだけをOMから外す（他のRTVはそのまま残す）。
inline uint32_t D3D11UnbindOutputs(ID3D11DeviceContext* context, std::span<ID3D11Resource* const> resources){
	using namespace D3D11FrameGraphDetail;
	if(!context || resources.empty()) return 0;
	std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> rtvs{};
	ID3D11DepthStencilView* dsv = nullptr;
	context->OMGetRenderTargets(static_cast<UINT>(rtvs.size()), rtvs.data(), &dsv);
	uint32_t count = 0;
	UINT used = 0;
	for(UINT index = 0; index < rtvs.size(); ++index){
		if(rtvs[index]) used = index + 1;
		if(ViewTargetsAny(rtvs[index], resources)){
			rtvs[index]->Release();
			rtvs[index] = nullptr;
			++count;
		}
	}
	if(ViewTargetsAny(dsv, resources)){
		dsv->Release();
		dsv = nullptr;
		++count;
	}
	if(count != 0){
		context->OMSetRenderTargets(used, rtvs.data(), dsv);
	}
	for(ID3D11RenderTargetView* rtv : rtvs) if(rtv) rtv->Release();
	if(dsv) dsv->Release();
	return count;
}

// CS UAV（D3D11.0の8 Slot）から resources を外す。
inline uint32_t D3D11UnbindUnorderedAccess(ID3D11DeviceContext* context, std::span<ID3D11Resource* const> resources){
	using namespace D3D11FrameGraphDetail;
	if(!context || resources.empty()) return 0;
	constexpr UINT kSlots = D3D11_PS_CS_UAV_REGISTER_COUNT;
	std::array<ID3D11UnorderedAccessView*, kSlots> uavs{};
	context->CSGetUnorderedAccessViews(0, kSlots, uavs.data());
	uint32_t count = 0;
	for(UINT slot = 0; slot < kSlots; ++slot){
		if(!uavs[slot]) continue;
		if(ViewTargetsAny(uavs[slot], resources)){
			ID3D11UnorderedAccessView* nullView = nullptr;
			context->CSSetUnorderedAccessViews(slot, 1, &nullView, nullptr);
			++count;
		}
		uavs[slot]->Release();
	}
	return count;
}

// PIX / RenderDoc / Nsight 用のPass Marker。
class D3D11PassMarker final {
public:
	D3D11PassMarker(ID3D11DeviceContext* context, const std::wstring& name){
		if(context){
			context->QueryInterface(__uuidof(ID3DUserDefinedAnnotation),
				reinterpret_cast<void**>(m_annotation.GetAddressOf()));
		}
		if(m_annotation) m_annotation->BeginEvent(name.c_str());
	}
	~D3D11PassMarker(){
		if(m_annotation) m_annotation->EndEvent();
	}
	D3D11PassMarker(const D3D11PassMarker&) = delete;
	D3D11PassMarker& operator=(const D3D11PassMarker&) = delete;
private:
	Microsoft::WRL::ComPtr<ID3DUserDefinedAnnotation> m_annotation;
};

} // namespace RHI
