// =======================================================================
//
// AnimatorControllerYaml.cpp
//
// =======================================================================
#include "System/Animation/AnimatorControllerYaml.h"

#include <fstream>
#include <sstream>
#include <system_error>

#include <yaml-cpp/yaml.h>

namespace animator {
namespace {

void SetError(std::string* error, std::string message){
	if(error) *error = std::move(message);
}

std::string Utf8(const std::filesystem::path& path){
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

template<typename T>
void Read(const YAML::Node& node, const char* key, T& value){
	if(node && node[key] && !node[key].IsNull()) value = node[key].as<T>();
}

bool ReadPosition(const YAML::Node& node, float& x, float& y){
	if(!node || !node.IsSequence() || node.size() != 2) return false;
	x = node[0].as<float>();
	y = node[1].as<float>();
	return true;
}

bool ParseParameterType(const std::string& text, ParameterType& out){
	if(text == "Float") out = ParameterType::Float;
	else if(text == "Int") out = ParameterType::Int;
	else if(text == "Bool") out = ParameterType::Bool;
	else if(text == "Trigger") out = ParameterType::Trigger;
	else return false;
	return true;
}

bool ParseConditionMode(const std::string& text, ConditionMode& out){
	if(text == "If") out = ConditionMode::If;
	else if(text == "IfNot") out = ConditionMode::IfNot;
	else if(text == "Greater") out = ConditionMode::Greater;
	else if(text == "Less") out = ConditionMode::Less;
	else if(text == "Equals") out = ConditionMode::Equals;
	else if(text == "NotEqual") out = ConditionMode::NotEqual;
	else return false;
	return true;
}

bool ParseInterruption(const std::string& text, InterruptionSource& out){
	if(text == "None") out = InterruptionSource::None;
	else if(text == "Source") out = InterruptionSource::Source;
	else if(text == "Destination") out = InterruptionSource::Destination;
	else if(text == "SourceThenDestination") out = InterruptionSource::SourceThenDestination;
	else if(text == "DestinationThenSource") out = InterruptionSource::DestinationThenSource;
	else return false;
	return true;
}

bool ParseMotionType(const std::string& text, MotionType& out){
	if(text == "Clip") out = MotionType::Clip;
	else if(text == "BlendTree1D") out = MotionType::BlendTree1D;
	else if(text == "BlendTree2DFreeformDirectional" || text == "BlendTree2D") out = MotionType::BlendTree2DFreeformDirectional;
	else return false;
	return true;
}

bool IsAnyState(const std::string& text){
	return text.empty() || text == "AnyState" || text == "Any State" || text == "Any";
}

bool ReadMotion(const YAML::Node& node, Motion& motion, std::string& error){
	if(!node || !node.IsMap()){
		error = "Motion must be a map";
		return false;
	}
	std::string type = "Clip";
	Read(node, "Type", type);
	if(!ParseMotionType(type, motion.type)){
		error = "unknown motion type '" + type + "'";
		return false;
	}
	Read(node, "Clip", motion.clip);
	Read(node, "ParameterX", motion.parameterX);
	Read(node, "ParameterY", motion.parameterY);
	if(node["Children"] && node["Children"].IsSequence()){
		for(const YAML::Node& item : node["Children"]){
			BlendChild child;
			Read(item, "Clip", child.clip);
			Read(item, "Threshold", child.threshold);
			Read(item, "Speed", child.speed);
			ReadPosition(item["Position"], child.positionX, child.positionY);
			motion.children.push_back(std::move(child));
		}
	}
	return true;
}

bool ReadState(const YAML::Node& node, State& state, std::string& error){
	Read(node, "Name", state.name);
	if(state.name.empty()){
		error = "state without Name";
		return false;
	}
	Read(node, "Speed", state.speed);
	Read(node, "SpeedParameter", state.speedParameter);
	Read(node, "TimeParameter", state.timeParameter);
	Read(node, "Loop", state.loop);
	ReadPosition(node["Position"], state.nodeX, state.nodeY);
	if(node["Motion"]){
		if(!ReadMotion(node["Motion"], state.motion, error)){
			error = "state '" + state.name + "': " + error;
			return false;
		}
	} else {
		state.motion.type = MotionType::Clip;
		Read(node, "Clip", state.motion.clip);
	}
	if(node["Events"] && node["Events"].IsSequence()){
		for(const YAML::Node& item : node["Events"]){
			Event event;
			Read(item, "Name", event.name);
			Read(item, "Time", event.time);
			Read(item, "Float", event.floatValue);
			Read(item, "Int", event.intValue);
			Read(item, "String", event.stringValue);
			state.events.push_back(std::move(event));
		}
	}
	return true;
}

bool ReadTransition(const YAML::Node& node, Transition& transition, std::string& error){
	std::string from;
	Read(node, "From", from);
	transition.from = IsAnyState(from) ? std::string{} : from;
	Read(node, "To", transition.to);
	if(transition.to.empty()){
		error = "transition without To";
		return false;
	}
	Read(node, "HasExitTime", transition.hasExitTime);
	Read(node, "ExitTime", transition.exitTime);
	Read(node, "Duration", transition.duration);
	Read(node, "Offset", transition.offset);
	Read(node, "CanTransitionToSelf", transition.canTransitionToSelf);
	std::string interruption = "None";
	Read(node, "Interruption", interruption);
	if(!ParseInterruption(interruption, transition.interruption)){
		error = "unknown interruption source '" + interruption + "'";
		return false;
	}
	if(node["Conditions"] && node["Conditions"].IsSequence()){
		for(const YAML::Node& item : node["Conditions"]){
			Condition condition;
			Read(item, "Parameter", condition.parameter);
			std::string mode = "If";
			Read(item, "Mode", mode);
			if(!ParseConditionMode(mode, condition.mode)){
				error = "unknown condition mode '" + mode + "'";
				return false;
			}
			Read(item, "Threshold", condition.threshold);
			transition.conditions.push_back(std::move(condition));
		}
	}
	return true;
}

} // namespace

bool ParseAnimatorYaml(std::string_view text, ControllerAsset& out, std::string* error){
	try {
		const YAML::Node root = YAML::Load(std::string(text));
		if(!root || !root.IsMap()){
			SetError(error, "root must be a map");
			return false;
		}
		int version = kAnimatorFormatVersion;
		Read(root, "FormatVersion", version);
		if(version > kAnimatorFormatVersion){
			SetError(error, "unsupported FormatVersion " + std::to_string(version));
			return false;
		}
		ControllerAsset asset;
		Read(root, "Name", asset.name);
		Read(root, "ApplyRootMotion", asset.applyRootMotion);
		Read(root, "RootMotionBone", asset.rootMotionBone);
		if(root["Parameters"] && root["Parameters"].IsSequence()){
			for(const YAML::Node& item : root["Parameters"]){
				Parameter parameter;
				Read(item, "Name", parameter.name);
				std::string type = "Float";
				Read(item, "Type", type);
				if(parameter.name.empty() || !ParseParameterType(type, parameter.type)){
					SetError(error, "bad parameter '" + parameter.name + "' type '" + type + "'");
					return false;
				}
				if(item["Default"]){
					if(parameter.type == ParameterType::Bool && item["Default"].IsScalar() &&
						(item["Default"].as<std::string>() == "true" || item["Default"].as<std::string>() == "false")){
						parameter.defaultValue = item["Default"].as<bool>() ? 1.0f : 0.0f;
					} else {
						parameter.defaultValue = item["Default"].as<float>();
					}
				}
				asset.parameters.push_back(std::move(parameter));
			}
		}
		if(root["Layers"] && root["Layers"].IsSequence()){
			for(const YAML::Node& item : root["Layers"]){
				Layer layer;
				Read(item, "Name", layer.name);
				Read(item, "Weight", layer.weight);
				std::string blending = "Override";
				Read(item, "Blending", blending);
				if(blending == "Additive") layer.blending = LayerBlending::Additive;
				else if(blending == "Override") layer.blending = LayerBlending::Override;
				else {
					SetError(error, "layer '" + layer.name + "': unknown blending '" + blending + "'");
					return false;
				}
				if(item["Mask"] && item["Mask"].IsSequence()){
					for(const YAML::Node& bone : item["Mask"]) layer.mask.push_back(bone.as<std::string>());
				}
				Read(item, "DefaultState", layer.defaultState);
				ReadPosition(item["AnyStatePosition"], layer.anyStateNodeX, layer.anyStateNodeY);
				std::string message;
				if(item["States"] && item["States"].IsSequence()){
					for(const YAML::Node& stateNode : item["States"]){
						State state;
						if(!ReadState(stateNode, state, message)){
							SetError(error, "layer '" + layer.name + "': " + message);
							return false;
						}
						layer.states.push_back(std::move(state));
					}
				}
				if(item["Transitions"] && item["Transitions"].IsSequence()){
					for(const YAML::Node& transitionNode : item["Transitions"]){
						Transition transition;
						if(!ReadTransition(transitionNode, transition, message)){
							SetError(error, "layer '" + layer.name + "': " + message);
							return false;
						}
						layer.transitions.push_back(std::move(transition));
					}
				}
				asset.layers.push_back(std::move(layer));
			}
		}
		out = std::move(asset);
		return true;
	} catch(const std::exception& exception){
		SetError(error, exception.what());
		return false;
	}
}

std::string WriteAnimatorYaml(const ControllerAsset& asset){
	YAML::Emitter out;
	out << YAML::BeginMap;
	out << YAML::Key << "FormatVersion" << YAML::Value << kAnimatorFormatVersion;
	out << YAML::Key << "Name" << YAML::Value << asset.name;
	out << YAML::Key << "ApplyRootMotion" << YAML::Value << asset.applyRootMotion;
	out << YAML::Key << "RootMotionBone" << YAML::Value << asset.rootMotionBone;
	out << YAML::Key << "Parameters" << YAML::Value << YAML::BeginSeq;
	for(const Parameter& parameter : asset.parameters){
		out << YAML::Flow << YAML::BeginMap;
		out << YAML::Key << "Name" << YAML::Value << parameter.name;
		out << YAML::Key << "Type" << YAML::Value << ToString(parameter.type);
		if(parameter.type != ParameterType::Trigger){
			out << YAML::Key << "Default" << YAML::Value << parameter.defaultValue;
		}
		out << YAML::EndMap;
	}
	out << YAML::EndSeq;
	out << YAML::Key << "Layers" << YAML::Value << YAML::BeginSeq;
	for(const Layer& layer : asset.layers){
		out << YAML::BeginMap;
		out << YAML::Key << "Name" << YAML::Value << layer.name;
		out << YAML::Key << "Weight" << YAML::Value << layer.weight;
		out << YAML::Key << "Blending" << YAML::Value << ToString(layer.blending);
		out << YAML::Key << "Mask" << YAML::Value << YAML::Flow << layer.mask;
		out << YAML::Key << "DefaultState" << YAML::Value << layer.defaultState;
		out << YAML::Key << "AnyStatePosition" << YAML::Value << YAML::Flow << YAML::BeginSeq
			<< layer.anyStateNodeX << layer.anyStateNodeY << YAML::EndSeq;
		out << YAML::Key << "States" << YAML::Value << YAML::BeginSeq;
		for(const State& state : layer.states){
			out << YAML::BeginMap;
			out << YAML::Key << "Name" << YAML::Value << state.name;
			out << YAML::Key << "Position" << YAML::Value << YAML::Flow << YAML::BeginSeq
				<< state.nodeX << state.nodeY << YAML::EndSeq;
			out << YAML::Key << "Speed" << YAML::Value << state.speed;
			out << YAML::Key << "SpeedParameter" << YAML::Value << state.speedParameter;
			if(!state.timeParameter.empty()) out << YAML::Key << "TimeParameter" << YAML::Value << state.timeParameter;
			out << YAML::Key << "Loop" << YAML::Value << state.loop;
			out << YAML::Key << "Motion" << YAML::Value << YAML::BeginMap;
			out << YAML::Key << "Type" << YAML::Value << ToString(state.motion.type);
			if(state.motion.type == MotionType::Clip){
				out << YAML::Key << "Clip" << YAML::Value << state.motion.clip;
			} else {
				out << YAML::Key << "ParameterX" << YAML::Value << state.motion.parameterX;
				if(state.motion.type == MotionType::BlendTree2DFreeformDirectional){
					out << YAML::Key << "ParameterY" << YAML::Value << state.motion.parameterY;
				}
				out << YAML::Key << "Children" << YAML::Value << YAML::BeginSeq;
				for(const BlendChild& child : state.motion.children){
					out << YAML::Flow << YAML::BeginMap;
					out << YAML::Key << "Clip" << YAML::Value << child.clip;
					if(state.motion.type == MotionType::BlendTree1D){
						out << YAML::Key << "Threshold" << YAML::Value << child.threshold;
					} else {
						out << YAML::Key << "Position" << YAML::Value << YAML::Flow << YAML::BeginSeq
							<< child.positionX << child.positionY << YAML::EndSeq;
					}
					out << YAML::Key << "Speed" << YAML::Value << child.speed;
					out << YAML::EndMap;
				}
				out << YAML::EndSeq;
			}
			out << YAML::EndMap;
			out << YAML::Key << "Events" << YAML::Value << YAML::BeginSeq;
			for(const Event& event : state.events){
				out << YAML::Flow << YAML::BeginMap;
				out << YAML::Key << "Name" << YAML::Value << event.name;
				out << YAML::Key << "Time" << YAML::Value << event.time;
				out << YAML::Key << "Float" << YAML::Value << event.floatValue;
				out << YAML::Key << "Int" << YAML::Value << event.intValue;
				out << YAML::Key << "String" << YAML::Value << event.stringValue;
				out << YAML::EndMap;
			}
			out << YAML::EndSeq;
			out << YAML::EndMap;
		}
		out << YAML::EndSeq;
		out << YAML::Key << "Transitions" << YAML::Value << YAML::BeginSeq;
		for(const Transition& transition : layer.transitions){
			out << YAML::BeginMap;
			out << YAML::Key << "From" << YAML::Value << (transition.from.empty() ? std::string("AnyState") : transition.from);
			out << YAML::Key << "To" << YAML::Value << transition.to;
			out << YAML::Key << "Conditions" << YAML::Value << YAML::BeginSeq;
			for(const Condition& condition : transition.conditions){
				out << YAML::Flow << YAML::BeginMap;
				out << YAML::Key << "Parameter" << YAML::Value << condition.parameter;
				out << YAML::Key << "Mode" << YAML::Value << ToString(condition.mode);
				out << YAML::Key << "Threshold" << YAML::Value << condition.threshold;
				out << YAML::EndMap;
			}
			out << YAML::EndSeq;
			out << YAML::Key << "HasExitTime" << YAML::Value << transition.hasExitTime;
			out << YAML::Key << "ExitTime" << YAML::Value << transition.exitTime;
			out << YAML::Key << "Duration" << YAML::Value << transition.duration;
			out << YAML::Key << "Offset" << YAML::Value << transition.offset;
			out << YAML::Key << "Interruption" << YAML::Value << ToString(transition.interruption);
			out << YAML::Key << "CanTransitionToSelf" << YAML::Value << transition.canTransitionToSelf;
			out << YAML::EndMap;
		}
		out << YAML::EndSeq;
		out << YAML::EndMap;
	}
	out << YAML::EndSeq;
	out << YAML::EndMap;
	return std::string(out.c_str()) + "\n";
}

bool LoadAnimatorFile(const std::filesystem::path& path, ControllerAsset& out, std::string* error){
	std::ifstream file(path, std::ios::binary);
	if(!file){
		SetError(error, "cannot open " + Utf8(path));
		return false;
	}
	std::stringstream buffer;
	buffer << file.rdbuf();
	std::string message;
	if(!ParseAnimatorYaml(buffer.str(), out, &message)){
		SetError(error, Utf8(path) + ": " + message);
		return false;
	}
	return true;
}

bool SaveAnimatorFile(const std::filesystem::path& path, const ControllerAsset& asset, std::string* error){
	std::error_code code;
	if(path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), code);
	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	if(!file){
		SetError(error, "cannot write " + Utf8(path));
		return false;
	}
	file << WriteAnimatorYaml(asset);
	return static_cast<bool>(file);
}

std::string ValidateAnimator(const ControllerAsset& asset){
	std::string problems;
	auto add = [&](const std::string& text){ problems += text; problems += '\n'; };
	auto checkParameter = [&](const std::string& layer, const std::string& name, const char* what){
		if(!name.empty() && !asset.FindParameter(name)) add(layer + ": " + what + " uses unknown parameter '" + name + "'");
	};
	if(asset.layers.empty()) add("no layers");
	for(const Layer& layer : asset.layers){
		if(layer.states.empty()) add(layer.name + ": no states");
		if(!layer.defaultState.empty() && FindStateIndex(layer, layer.defaultState) < 0){
			add(layer.name + ": default state '" + layer.defaultState + "' not found");
		}
		for(const State& state : layer.states){
			checkParameter(layer.name, state.speedParameter, "speed");
			checkParameter(layer.name, state.timeParameter, "time");
			if(state.motion.type != MotionType::Clip){
				if(state.motion.parameterX.empty()) add(layer.name + "/" + state.name + ": blend tree without ParameterX");
				checkParameter(layer.name, state.motion.parameterX, "blend tree");
				if(state.motion.type == MotionType::BlendTree2DFreeformDirectional){
					checkParameter(layer.name, state.motion.parameterY, "blend tree");
				}
				if(state.motion.children.empty()) add(layer.name + "/" + state.name + ": blend tree without children");
			} else if(state.motion.clip.empty()){
				add(layer.name + "/" + state.name + ": no clip");
			}
		}
		for(const Transition& transition : layer.transitions){
			const std::string label = layer.name + ": " + (transition.from.empty() ? std::string("AnyState") : transition.from) +
				" -> " + transition.to;
			if(!transition.from.empty() && FindStateIndex(layer, transition.from) < 0) add(label + ": unknown source state");
			if(FindStateIndex(layer, transition.to) < 0) add(label + ": unknown destination state");
			if(transition.conditions.empty() && !transition.hasExitTime) add(label + ": no conditions and no exit time (never fires)");
			for(const Condition& condition : transition.conditions) checkParameter(label, condition.parameter, "condition");
		}
	}
	return problems;
}

} // namespace animator
