// =======================================================================
//
// AutomationSchema.cpp
//
// JSON Schema の部分集合による検証と $ref 展開 (AutomationSchema.h)。
//
// =======================================================================
#include "Automation/AutomationSchema.h"

#include <algorithm>
#include <cmath>

namespace automation::schema {
namespace {

const char* TypeOf(const Json& value){
	switch(value.type()){
	case Json::value_t::object: return "object";
	case Json::value_t::array: return "array";
	case Json::value_t::string: return "string";
	case Json::value_t::boolean: return "boolean";
	case Json::value_t::null: return "null";
	case Json::value_t::number_integer:
	case Json::value_t::number_unsigned: return "integer";
	case Json::value_t::number_float: return "number";
	default: return "unknown";
	}
}

bool MatchesType(const std::string& type, const Json& value){
	if(type == "object") return value.is_object();
	if(type == "array") return value.is_array();
	if(type == "string") return value.is_string();
	if(type == "boolean") return value.is_boolean();
	if(type == "null") return value.is_null();
	// Entity id などは整数でないと Handler 側の is_number_integer に落ちるので、1.0 は integer として扱わない。
	if(type == "integer") return value.is_number_integer();
	if(type == "number") return value.is_number();
	return true; // 未知の型名は制約なし
}

std::string Join(const Json& list, const char* separator){
	std::string text;
	for(const Json& item : list){
		if(!text.empty()) text += separator;
		text += item.is_string() ? item.get<std::string>() : item.dump();
	}
	return text;
}

std::string Child(const std::string& path, const std::string& key){ return path + "." + key; }
std::string Index(const std::string& path, size_t index){ return path + "[" + std::to_string(index) + "]"; }

std::string NumberText(double value){
	if(std::floor(value) == value && std::fabs(value) < 1e15) return std::to_string(static_cast<long long>(value));
	return Json(value).dump();
}

} // namespace

std::string Validate(const Json& schema, const Json& value, const std::string& path){
	if(schema.is_boolean()) return schema.get<bool>() ? std::string{} : path + ": not allowed";
	if(!schema.is_object()) return {};

	if(const auto type = schema.find("type"); type != schema.end()){
		bool ok = false;
		if(type->is_string()) ok = MatchesType(type->get<std::string>(), value);
		else if(type->is_array()){
			for(const Json& candidate : *type) if(candidate.is_string() && MatchesType(candidate.get<std::string>(), value)) ok = true;
		} else ok = true;
		if(!ok){
			return path + ": expected " + (type->is_array() ? Join(*type, " | ") : type->get<std::string>()) +
				", got " + TypeOf(value);
		}
	}

	if(const auto values = schema.find("enum"); values != schema.end() && values->is_array()){
		bool found = false;
		for(const Json& candidate : *values) if(candidate == value) found = true;
		if(!found) return path + ": must be one of " + Join(*values, " | ");
	}
	if(const auto constant = schema.find("const"); constant != schema.end() && *constant != value){
		return path + ": must be " + constant->dump();
	}

	if(value.is_number()){
		const double number = value.get<double>();
		if(const auto limit = schema.find("minimum"); limit != schema.end() && limit->is_number() && number < limit->get<double>()){
			return path + ": must be >= " + NumberText(limit->get<double>());
		}
		if(const auto limit = schema.find("maximum"); limit != schema.end() && limit->is_number() && number > limit->get<double>()){
			return path + ": must be <= " + NumberText(limit->get<double>());
		}
		if(const auto limit = schema.find("exclusiveMinimum"); limit != schema.end() && limit->is_number() && !(number > limit->get<double>())){
			return path + ": must be > " + NumberText(limit->get<double>());
		}
		if(const auto limit = schema.find("exclusiveMaximum"); limit != schema.end() && limit->is_number() && !(number < limit->get<double>())){
			return path + ": must be < " + NumberText(limit->get<double>());
		}
	}

	if(value.is_string()){
		if(const auto limit = schema.find("minLength"); limit != schema.end() && limit->is_number_integer() &&
			value.get_ref<const std::string&>().size() < limit->get<size_t>()){
			return path + ": must not be empty";
		}
	}

	if(value.is_array()){
		if(const auto limit = schema.find("minItems"); limit != schema.end() && limit->is_number_integer() && value.size() < limit->get<size_t>()){
			return path + ": needs at least " + std::to_string(limit->get<size_t>()) + " items";
		}
		if(const auto limit = schema.find("maxItems"); limit != schema.end() && limit->is_number_integer() && value.size() > limit->get<size_t>()){
			return path + ": allows at most " + std::to_string(limit->get<size_t>()) + " items";
		}
		if(const auto items = schema.find("items"); items != schema.end() && (items->is_object() || items->is_boolean())){
			for(size_t i = 0; i < value.size(); ++i){
				std::string error = Validate(*items, value[i], Index(path, i));
				if(!error.empty()) return error;
			}
		}
	}

	if(value.is_object()){
		const auto properties = schema.find("properties");
		if(const auto required = schema.find("required"); required != schema.end() && required->is_array()){
			for(const Json& key : *required){
				if(key.is_string() && !value.contains(key.get<std::string>())){
					return path + ": missing required property '" + key.get<std::string>() + "'";
				}
			}
		}
		const auto additional = schema.find("additionalProperties");
		for(auto item = value.begin(); item != value.end(); ++item){
			if(properties != schema.end() && properties->is_object()){
				if(const auto property = properties->find(item.key()); property != properties->end()){
					std::string error = Validate(*property, item.value(), Child(path, item.key()));
					if(!error.empty()) return error;
					continue;
				}
			}
			if(additional == schema.end()) continue;
			if(additional->is_boolean() && !additional->get<bool>()){
				std::string allowed;
				if(properties != schema.end() && properties->is_object()){
					for(auto property = properties->begin(); property != properties->end(); ++property){
						if(!allowed.empty()) allowed += ", ";
						allowed += property.key();
					}
				}
				return path + ": unknown property '" + item.key() + "'" +
					(allowed.empty() ? std::string(" (this method takes no parameters)") : " (allowed: " + allowed + ")");
			}
			if(additional->is_object()){
				std::string error = Validate(*additional, item.value(), Child(path, item.key()));
				if(!error.empty()) return error;
			}
		}
	}

	if(const auto anyOf = schema.find("anyOf"); anyOf != schema.end() && anyOf->is_array()){
		std::string first;
		bool matched = false;
		for(const Json& option : *anyOf){
			std::string error = Validate(option, value, path);
			if(error.empty()){ matched = true; break; }
			if(first.empty()) first = error;
		}
		if(!matched) return path + ": does not match any allowed form (first mismatch: " + first + ")";
	}
	if(const auto oneOf = schema.find("oneOf"); oneOf != schema.end() && oneOf->is_array()){
		int matches = 0;
		std::string first;
		for(const Json& option : *oneOf){
			std::string error = Validate(option, value, path);
			if(error.empty()) ++matches;
			else if(first.empty()) first = error;
		}
		if(matches == 0) return path + ": does not match any allowed form (first mismatch: " + first + ")";
		if(matches > 1) return path + ": matches more than one form";
	}
	return {};
}

namespace {

Json ExpandRefsImpl(const Json& schema, const Json& defs, std::vector<std::string>* problems, std::vector<std::string>& stack){
	if(schema.is_array()){
		Json result = Json::array();
		for(const Json& item : schema) result.push_back(ExpandRefsImpl(item, defs, problems, stack));
		return result;
	}
	if(!schema.is_object()) return schema;

	if(const auto reference = schema.find("$ref"); reference != schema.end() && reference->is_string()){
		static const std::string kPrefix = "#/$defs/";
		const std::string text = reference->get<std::string>();
		const std::string name = text.rfind(kPrefix, 0) == 0 ? text.substr(kPrefix.size()) : std::string{};
		Json expanded = Json::object();
		if(name.empty() || !defs.contains(name)){
			if(problems) problems->push_back("unresolved $ref '" + text + "'");
		} else if(std::find(stack.begin(), stack.end(), name) != stack.end()){
			if(problems) problems->push_back("recursive $ref '" + text + "'");
		} else{
			stack.push_back(name);
			expanded = ExpandRefsImpl(defs[name], defs, problems, stack);
			stack.pop_back();
		}
		// $ref の隣のキーは展開結果へ上書きする。properties / required だけは足し合わせる
		// (共有定義の object に項目を足す: {"$ref": "#/$defs/selection", "properties": {"deleted": ...}})。
		for(auto item = schema.begin(); item != schema.end(); ++item){
			if(item.key() == "$ref" || !expanded.is_object()) continue;
			Json value = ExpandRefsImpl(item.value(), defs, problems, stack);
			Json& target = expanded[item.key()];
			if(item.key() == "properties" && target.is_object() && value.is_object()){
				for(auto property = value.begin(); property != value.end(); ++property) target[property.key()] = property.value();
			} else if(item.key() == "required" && target.is_array() && value.is_array()){
				for(const Json& key : value) if(std::find(target.begin(), target.end(), key) == target.end()) target.push_back(key);
			} else{
				target = std::move(value);
			}
		}
		return expanded;
	}

	Json result = Json::object();
	for(auto item = schema.begin(); item != schema.end(); ++item){
		result[item.key()] = ExpandRefsImpl(item.value(), defs, problems, stack);
	}
	return result;
}

} // namespace

Json ExpandRefs(const Json& schema, const Json& defs, std::vector<std::string>* problems){
	std::vector<std::string> stack;
	return ExpandRefsImpl(schema, defs, problems, stack);
}

Json NormalizeParamsSchema(Json schema){
	if(!schema.is_object()) schema = Json::object();
	if(!schema.contains("type")) schema["type"] = "object";
	if(schema["type"] == "object"){
		if(!schema.contains("properties")) schema["properties"] = Json::object();
		if(!schema.contains("additionalProperties")) schema["additionalProperties"] = false;
	}
	return schema;
}

} // namespace automation::schema
