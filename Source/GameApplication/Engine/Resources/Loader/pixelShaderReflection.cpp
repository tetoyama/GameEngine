// =======================================================================
//
// pixelShaderReflection.cpp
//
// =======================================================================
#include "Resources/Data/pixelShaderInterface.h"

#include <algorithm>
#include <cstring>

#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

std::shared_ptr<const PixelShaderInterface> ReflectPixelShader(const void* bytecode, std::size_t size){
	Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
	if(FAILED(D3DReflect(bytecode, size, IID_PPV_ARGS(reflection.GetAddressOf())))) return nullptr;
	D3D11_SHADER_DESC desc{};
	if(FAILED(reflection->GetDesc(&desc))) return nullptr;

	auto result = std::make_shared<PixelShaderInterface>();
	for(UINT index = 0; index < desc.BoundResources; ++index){
		D3D11_SHADER_INPUT_BIND_DESC bind{};
		if(FAILED(reflection->GetResourceBindingDesc(index, &bind))) continue;
		if(bind.Type == D3D_SIT_SAMPLER && std::strcmp(bind.Name, "PixelNodeSampler") == 0) result->pixelNode = true;
		if(bind.Type == D3D_SIT_TEXTURE && bind.BindPoint < PixelShaderInterface::kInputCount){
			for(UINT offset = 0; offset < bind.BindCount && bind.BindPoint + offset < PixelShaderInterface::kInputCount; ++offset){
				result->textures.push_back({static_cast<int>(bind.BindPoint + offset),
					bind.BindCount > 1 ? std::string(bind.Name) + std::to_string(offset) : std::string(bind.Name)});
			}
		}
		if(bind.Type != D3D_SIT_CBUFFER) continue;

		ID3D11ShaderReflectionConstantBuffer* buffer = reflection->GetConstantBufferByName(bind.Name);
		D3D11_SHADER_BUFFER_DESC bufferDesc{};
		if(!buffer || FAILED(buffer->GetDesc(&bufferDesc))) continue;
		for(UINT variableIndex = 0; variableIndex < bufferDesc.Variables; ++variableIndex){
			ID3D11ShaderReflectionVariable* source = buffer->GetVariableByIndex(variableIndex);
			D3D11_SHADER_VARIABLE_DESC variableDesc{};
			D3D11_SHADER_TYPE_DESC type{};
			if(FAILED(source->GetDesc(&variableDesc)) || FAILED(source->GetType()->GetDesc(&type))) continue;
			if(bind.BindPoint != PixelShaderInterface::kVariableSlot){
				if(std::strcmp(variableDesc.Name, "Parameter") == 0 && (variableDesc.uFlags & D3D_SVF_USED) != 0u) result->usesParameter = true;
				continue;
			}

			PixelShaderInterface::Variable variable;
			if((type.Class != D3D_SVC_SCALAR && type.Class != D3D_SVC_VECTOR) || type.Elements != 0) continue;   // 行列・配列・構造体は欄にしない
			switch(type.Type){
			case D3D_SVT_FLOAT: variable.type = PixelShaderInterface::Type::Float; break;
			case D3D_SVT_INT: variable.type = PixelShaderInterface::Type::Int; break;
			case D3D_SVT_UINT: variable.type = PixelShaderInterface::Type::Uint; break;
			case D3D_SVT_BOOL: variable.type = PixelShaderInterface::Type::Bool; break;
			default: continue;
			}
			variable.name = variableDesc.Name;
			variable.components = static_cast<int>(type.Columns);
			variable.offset = variableDesc.StartOffset;
			if(variable.offset + 4u * type.Columns > PixelShaderInterface::kVariableBytes){
				result->tooLarge = true;
				continue;
			}
			for(int component = 0; component < variable.components; ++component){
				float value = 0.0f;
				if(variableDesc.DefaultValue){
					const char* bytes = static_cast<const char*>(variableDesc.DefaultValue) + 4 * component;
					std::int32_t integer = 0;
					std::memcpy(&integer, bytes, 4);
					if(variable.type == PixelShaderInterface::Type::Float) std::memcpy(&value, bytes, 4);
					else if(variable.type == PixelShaderInterface::Type::Uint) value = static_cast<float>(static_cast<std::uint32_t>(integer));
					else if(variable.type == PixelShaderInterface::Type::Bool) value = integer != 0 ? 1.0f : 0.0f;
					else value = static_cast<float>(integer);
				}
				variable.value.push_back(value);
			}
			result->variables.push_back(std::move(variable));
		}
	}
	std::sort(result->textures.begin(), result->textures.end(), [](const auto& a, const auto& b){ return a.slot < b.slot; });
	return result;
}
