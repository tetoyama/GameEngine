// =======================================================================
//
// CameraComponentSerialization.h
//
// CameraComponent定義後にincludeする実装ヘッダー。
//
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"

#include <algorithm>

#include "Resources/resourceService.h"
#include "Resources/Data/textureData.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"

namespace CameraComponentSerialization {

inline YAML::Node EncodeValues(const PostNodeType& type, const PostNodeValues& values){
	YAML::Node node;
	for(const PostParam& param : type.params){
		if(param.type == PostParamType::Color){
			YAML::Node color;
			color.SetStyle(YAML::EmitterStyle::Flow);
			for(int index = 0; index < 3; ++index) color.push_back(values[param.slot + index]);
			node[param.key] = color;
		}
		else if(param.type == PostParamType::Toggle) node[param.key] = values[param.slot] > 0.5f;
		else if(param.type == PostParamType::Choice) node[param.key] = static_cast<int>(values[param.slot]);
		else node[param.key] = values[param.slot];
	}
	return node;
}

inline void DecodeValues(const PostNodeType& type, PostNodeValues& values, const YAML::Node& node){
	values = DefaultPostNodeValues(type.kind);
	if(!node || !node.IsMap()) return;
	for(const PostParam& param : type.params){
		const YAML::Node value = node[param.key];
		if(!value) continue;
		if(param.type == PostParamType::Color){
			for(int index = 0; index < 3 && value.IsSequence() && index < static_cast<int>(value.size()); ++index){
				values[param.slot + index] = std::clamp(value[index].as<float>(0.0f), param.low, param.high);
			}
		}
		else if(param.type == PostParamType::Toggle) values[param.slot] = value.as<bool>(false) ? 1.0f : 0.0f;
		else values[param.slot] = std::clamp(value.as<float>(param.value[0]), param.low, param.high);
	}
}

inline YAML::Node Encode(const CameraComponent& camera){
	YAML::Node node;
	node["isLock"] = camera.isLock;
	node["Target"] = camera.Target;
	node["NearClip"] = camera.NearClip;
	node["FarClip"] = camera.FarClip;
	node["FOV"] = camera.FOV;
	node["Orthographic"] = camera.Orthographic;
	node["OrthographicSize"] = camera.OrthographicSize;
	node["viewMatrix"] = camera.viewMatrix;
	node["nextLinkId"] = camera.nextLinkId;
	node["nextPinId"] = camera.nextPinId;
	node["PostEffectEditorZoom"] = camera.postEffectEditorZoom;
	node["Look"] = CameraLookOperations::Encode(camera.look);
	node["GraphVersion"] = CameraPostEffectNodes::kVersion;

	for(const CameraPostEffect& effect : camera.postEffects){
		YAML::Node effectNode;
		effectNode["Name"] = effect.name;
		effectNode["Enabled"] = effect.enabled;
		const PostNodeType& type = PostNodeInfo(effect.kind);
		effectNode["Type"] = type.name;
		if(effect.vs) effectNode["VS"] = effect.vs->FilePath;
		if(effect.ps) effectNode["PS"] = effect.ps->FilePath;
		effectNode["NodePos"] = effect.nodePos;
		effectNode["InputPins"] = effect.inputPins;
		effectNode["OutputPin"] = effect.outputPin;
		if(!effect.moreOutputPins.empty()) effectNode["MoreOutputPins"] = effect.moreOutputPins;
		if(effect.kind == PostNodeKind::Shader){
			effectNode["Param"] = effect.Param;
			effectNode["ResolutionScale"] = effect.resolutionScale;
			effectNode["MipLevels"] = effect.mipLevels;
			for(const auto& [name, value] : effect.variables){
				if(value.size() == 1) effectNode["Variables"][name] = value[0];
				else{
					effectNode["Variables"][name] = value;
					effectNode["Variables"][name].SetStyle(YAML::EmitterStyle::Flow);
				}
			}
		}
		if(!type.params.empty()) effectNode["Values"] = EncodeValues(type, effect.values);
		if(type.image) effectNode["Image"] = effect.imagePath;
		node["PostEffects"].push_back(effectNode);
	}

	for(const CameraPostEffectLink& link : camera.postEffectLinks){
		YAML::Node linkNode;
		linkNode["ID"] = link.id;
		linkNode["StartNode"] = link.startNode;
		linkNode["EndNode"] = link.endNode;
		linkNode["StartAttr"] = link.startAttr;
		linkNode["EndAttr"] = link.endAttr;
		node["PostEffectLinks"].push_back(linkNode);
	}

	YAML::Node inputNode;
	inputNode["Name"] = camera.screenInputNode.name;
	inputNode["NodePos"] = camera.screenInputNode.nodePos;
	inputNode["OutputPin"] = camera.screenInputNode.outputPin;
	node["ScreenInput"] = inputNode;

	YAML::Node outputNode;
	outputNode["Name"] = camera.screenOutputNode.name;
	outputNode["NodePos"] = camera.screenOutputNode.nodePos;
	outputNode["InputPins"] = camera.screenOutputNode.inputPins;
	node["ScreenOutput"] = outputNode;

	return node;
}

inline bool Decode(
	CameraComponent& camera,
	SceneContext* context,
	const YAML::Node& node
){
	if(!node.IsMap()){
		return false;
	}

	camera.context = context;
	camera.postEffects.clear();
	camera.postEffectLinks.clear();
	camera.cachedSortedPostEffectIndices.clear();
	camera.cachedResolvedPostEffectInputs.clear();

	if(node["isLock"]) camera.isLock = node["isLock"].as<bool>();
	if(node["Target"]) camera.Target = node["Target"].as<Vector3>();
	if(node["NearClip"]) camera.NearClip = node["NearClip"].as<float>();
	if(node["FarClip"]) camera.FarClip = node["FarClip"].as<float>();
	if(node["FOV"]) camera.FOV = node["FOV"].as<float>();
	if(node["Orthographic"]) camera.Orthographic = node["Orthographic"].as<bool>();
	if(node["OrthographicSize"]) camera.OrthographicSize = (std::max)(node["OrthographicSize"].as<float>(), 0.01f);
	if(node["viewMatrix"]){
		camera.viewMatrix = node["viewMatrix"].as<DirectX::XMMATRIX>();
	}
	if(node["nextLinkId"]) camera.nextLinkId = node["nextLinkId"].as<int>();
	if(node["nextPinId"]) camera.nextPinId = node["nextPinId"].as<int>();
	if(node["PostEffectEditorZoom"]){
		camera.postEffectEditorZoom = std::clamp(
			node["PostEffectEditorZoom"].as<float>(),
			0.35f,
			2.0f
		);
	}

	CameraLookOperations::Decode(camera.look, node["Look"]);

	ResourceService* resources =
		context && context->manager ? context->manager->resource : nullptr;

	if(node["PostEffects"]){
		for(const YAML::Node& effectNode : node["PostEffects"]){
			CameraPostEffect effect;
			if(effectNode["Name"]) effect.name = effectNode["Name"].as<std::string>();
			if(effectNode["Enabled"]) effect.enabled = effectNode["Enabled"].as<bool>();
			if(const YAML::Node kindName = effectNode["Type"]){
				if(const PostNodeType* type = FindPostNode(kindName.as<std::string>(""))) effect.kind = type->kind;
			}
			DecodeValues(PostNodeInfo(effect.kind), effect.values, effectNode["Values"]);
			if(effectNode["Image"]) effect.imagePath = effectNode["Image"].as<std::string>("");
			if(resources && !effect.imagePath.empty()) effect.image = resources->Load<TextureData>(effect.imagePath);
			if(effectNode["NodePos"]) effect.nodePos = effectNode["NodePos"].as<Vector2>();
			if(effectNode["InputPins"]){
				effect.inputPins = effectNode["InputPins"].as<std::vector<int>>();
			}
			if(effect.inputPins.empty() && effect.kind == PostNodeKind::Shader) effect.inputPins.push_back(camera.nextPinId++);
			if(effectNode["OutputPin"]) effect.outputPin = effectNode["OutputPin"].as<int>();
			if(effect.outputPin <= 0) effect.outputPin = camera.nextPinId++;
			if(effectNode["MoreOutputPins"]) effect.moreOutputPins = effectNode["MoreOutputPins"].as<std::vector<int>>();
			if(const YAML::Node variables = effectNode["Variables"]; variables && variables.IsMap()){
				for(const auto& item : variables){
					std::vector<float> value;
					if(item.second.IsSequence()) for(const YAML::Node& component : item.second) value.push_back(component.as<float>(0.0f));
					else{
						bool on = false;
						value.push_back(YAML::convert<bool>::decode(item.second, on) ? (on ? 1.0f : 0.0f) : item.second.as<float>(0.0f));
					}
					if(!value.empty() && value.size() <= 4) effect.variables[item.first.as<std::string>()] = std::move(value);
				}
			}
			if(effectNode["Param"]) effect.Param = effectNode["Param"].as<DirectX::XMFLOAT4>();
			if(effectNode["ResolutionScale"]){
				effect.resolutionScale = effectNode["ResolutionScale"].as<float>();
			}
			if(effectNode["MipLevels"]) effect.mipLevels = effectNode["MipLevels"].as<int>();

			if(resources && effectNode["VS"]){
				effect.vs = resources->Load<VertexShaderData>(
					effectNode["VS"].as<std::string>()
				);
			}
			if(resources && effectNode["PS"]){
				effect.ps = resources->Load<PixelShaderData>(
					effectNode["PS"].as<std::string>()
				);
			}

			effect.initialized = false;
			camera.postEffects.push_back(std::move(effect));
		}
	}

	if(node["PostEffectLinks"]){
		for(const YAML::Node& linkNode : node["PostEffectLinks"]){
			CameraPostEffectLink link;
			if(linkNode["ID"]) link.id = linkNode["ID"].as<int>();
			if(linkNode["StartNode"]) link.startNode = linkNode["StartNode"].as<int>();
			if(linkNode["EndNode"]) link.endNode = linkNode["EndNode"].as<int>();
			if(linkNode["StartAttr"]) link.startAttr = linkNode["StartAttr"].as<int>();
			if(linkNode["EndAttr"]) link.endAttr = linkNode["EndAttr"].as<int>();
			camera.postEffectLinks.push_back(link);
			if(link.id >= camera.nextLinkId){
				camera.nextLinkId = link.id + 1;
			}
		}
	}

	if(node["ScreenInput"]){
		const YAML::Node inputNode = node["ScreenInput"];
		if(inputNode["Name"]) camera.screenInputNode.name = inputNode["Name"].as<std::string>();
		if(inputNode["NodePos"]){
			camera.screenInputNode.nodePos = inputNode["NodePos"].as<Vector2>();
		}
		if(inputNode["OutputPin"]){
			camera.screenInputNode.outputPin = inputNode["OutputPin"].as<int>();
		}
	} else {
		camera.screenInputNode.name.clear();
		camera.screenInputNode.outputPin = camera.nextPinId++;
		camera.screenInputNode.nodePos = Vector2(50.0f, 50.0f);
	}
	camera.screenInputNode.initialized = false;

	if(node["ScreenOutput"]){
		const YAML::Node outputNode = node["ScreenOutput"];
		if(outputNode["Name"]) camera.screenOutputNode.name = outputNode["Name"].as<std::string>();
		if(outputNode["NodePos"]){
			camera.screenOutputNode.nodePos = outputNode["NodePos"].as<Vector2>();
		}
		if(outputNode["InputPins"]){
			camera.screenOutputNode.inputPins =
				outputNode["InputPins"].as<std::vector<int>>();
		}
	} else {
		camera.screenOutputNode.name.clear();
		camera.screenOutputNode.nodePos = Vector2(500.0f, 50.0f);
	}
	if(camera.screenOutputNode.inputPins.empty()){
		camera.screenOutputNode.inputPins.push_back(camera.nextPinId++);
	}
	camera.screenOutputNode.initialized = false;

	camera.InvalidatePostEffectGraphCache();
	if(!node["GraphVersion"] || node["GraphVersion"].as<int>(1) < CameraPostEffectNodes::kVersion){
		// 画作りがグラフの外にあった形式。同じ絵になるノードを足す。
		CameraPostEffectNodes::InsertLook(camera);
	}
	else{
		CameraPostEffectNodes::NormalizePins(camera);
		// Look に画作りの値が書かれていれば、対応するノードへ反映する (Automation や手書きの Scene 用)。
		const YAML::Node look = node["Look"];
		CameraPostEffectNodes::ApplyLook(camera, camera.look, [&](const char* key){ return look && look.IsMap() && look[key]; });
	}
	camera.initialized = true;
	return true;
}

} // namespace CameraComponentSerialization

inline YAML::Node CameraComponent::encode(){
	CameraPostEffectNodes::EnsureInitialized(*this);
	return CameraComponentSerialization::Encode(*this);
}

inline bool CameraComponent::decode(
	SceneContext* context,
	const YAML::Node& node
){
	return CameraComponentSerialization::Decode(*this, context, node);
}

inline schema::FieldDesc NodeTypeSchema(){
	std::vector<std::string> names;
	std::string about = "What the node does.";
	for(const PostNodeType& type : postnode::kTypes){
		names.push_back(type.name);
		about += std::string(" ") + type.name + ": " + type.tip;
		if(!type.params.empty()) about += " (";
		for(std::size_t index = 0; index < type.params.size(); ++index) about += (index ? ", " : "") + std::string(type.params[index].key);
		about += type.params.empty() ? "." : ").";
	}
	return schema::NameEnum("Type", std::move(names), std::move(about));
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<CameraComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Camera";
	desc.description = "Scene camera and its post-effect graph.";
	desc.Add({
		sc::Bool("isLock", "Look at Target."),
		sc::Vec3("Target", "Look-at target position."),
		sc::Float("NearClip").Min(0),
		sc::Float("FarClip").Min(0),
		sc::Float("FOV", "Vertical field of view. Unused when Orthographic.").Units("rad"),
		sc::Bool("Orthographic", "Parallel projection for 2D and top-down games: size does not change with distance."),
		sc::Float("OrthographicSize", "Orthographic: height from the middle of the screen to its top edge.").Min(0.01).Units("m"),
		sc::Matrix4x4("viewMatrix", "View matrix (recomputed from the Transform).").RuntimeState(),
		sc::Int("nextLinkId", "Next post-effect graph link ID.").EditorOnly(),
		sc::Int("nextPinId", "Next post-effect graph pin ID.").EditorOnly(),
		sc::Float("PostEffectEditorZoom", "Post-effect graph editor zoom.").Range(0.35, 2.0).EditorOnly(),
		CameraLookOperations::Schema(),
		sc::Int("GraphVersion", "2 = every picture setting is a node. Without it the Look values are turned into nodes on load.").Range(1, 2),
		sc::Array("PostEffects", sc::ItemObject({
			sc::String("Name"),
			sc::Bool("Enabled"),
			NodeTypeSchema(),
			sc::Map("Values", sc::Item(sc::FieldType::Any), "Settings of a built-in node, by name. Defaults apply when omitted.").Conditional(),
			sc::AssetRef("Image", "texture", "Picture of Image and LUT nodes.").Conditional(),
			sc::AssetRef("VS", "shader", "Vertex shader (.cso).").Conditional(),
			sc::AssetRef("PS", "shader", "Pixel shader (.cso).").Conditional(),
			sc::Vec2("NodePos", "Node position in the graph editor.").EditorOnly(),
			sc::Array("InputPins", sc::Item(sc::FieldType::Int)),
			sc::Int("OutputPin"),
			sc::Array("MoreOutputPins", sc::Item(sc::FieldType::Int), "GBuffer node: pins after Albedo, in the order Normal, Position, Material, Emissive, Param, Depth.").Conditional(),
			sc::Map("Variables", sc::Item(sc::FieldType::Any), "Shader node: variables of the cbuffer at b10, by name. Only those changed from the values in the shader.").Conditional(),
			sc::Vec4("Param", "Shader node: shader parameters.").Conditional(),
			sc::Float("ResolutionScale", "Shader node: output size, 0.1 to 1.").Conditional(),
			sc::Int("MipLevels").Conditional(),
		}), "Post-effect nodes. Omitted when there are none.").Conditional(),
		sc::Array("PostEffectLinks", sc::ItemObject({
			sc::Int("ID"),
			sc::Int("StartNode"),
			sc::Int("EndNode"),
			sc::Int("StartAttr", "Output pin ID."),
			sc::Int("EndAttr", "Input pin ID."),
		}), "Post-effect graph links. Omitted when there are none.").Conditional(),
		sc::Object("ScreenInput", {
			sc::String("Name"),
			sc::Vec2("NodePos").EditorOnly(),
			sc::Int("OutputPin"),
		}, "Graph node that provides the rendered screen."),
		sc::Object("ScreenOutput", {
			sc::String("Name"),
			sc::Vec2("NodePos").EditorOnly(),
			sc::Array("InputPins", sc::Item(sc::FieldType::Int)),
		}, "Graph node that receives the final image."),
	});
}
