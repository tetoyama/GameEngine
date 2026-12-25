// =======================================================================
//
// MaterialGraph.h
//
// 材質グラフ → HLSL (std のみ、GPU 非依存)。
//
//   ・Output から逆にたどり、絵に出ないノードは書かない
//   ・1 ノード = 1 つの式か関数。全部を 1 本の関数 ApplyMaterialGraph に並べ、ノードをまたぐ最適化は HLSL のコンパイラに任せる
//   ・値は cbuffer (MG_Values) に置く。値や画像を変えても作り直さない。作り直すのは、つなぎ方が変わった時だけ
//   ・作った関数は GBufferPS / StaticBatchGBufferPS / Forward の材質 Shader に差し込む (MATERIAL_GRAPH)
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <vector>

#include "MaterialNodeTypes.h"
#include "Shader/materialGraphDefine.h"

namespace matgraph {

struct Link {
	int node = -1;                       // 相手のノードの id。-1 = つないでいない
	int output = 0;                      // 相手の何番目の出力か
	friend bool operator==(const Link&, const Link&) = default;
};

struct Node {
	int id = 0;
	const NodeType* type = nullptr;
	float x = 0.0f, y = 0.0f;
	std::vector<Link> inputs;            // type->inputs と同じ並び
	std::vector<std::array<float, 4>> values;
	int mode = 0;
	std::string name;                    // 材質ごとに変えられる値の名前
	std::string image;
	std::string code;
	friend bool operator==(const Node&, const Node&) = default;
};

struct Graph {
	std::vector<Node> nodes;             // [0] は必ず Output
	friend bool operator==(const Graph&, const Graph&) = default;

	const Node* Find(int id) const {
		for(const Node& node : nodes) if(node.id == id) return &node;
		return nullptr;
	}
	Node* Find(int id){ return const_cast<Node*>(static_cast<const Graph*>(this)->Find(id)); }
	int NextId() const {
		int id = 0;
		for(const Node& node : nodes) id = (std::max)(id, node.id);
		return id + 1;
	}
	Node& Add(const NodeType& type, float x = 0.0f, float y = 0.0f){
		Node node;
		node.id = nodes.empty() ? 0 : NextId();
		node.type = &type;
		node.x = x;
		node.y = y;
		node.inputs.resize(type.inputs.size());
		for(const Pin& pin : type.inputs) node.values.push_back(pin.value);
		if(type.text) node.code = "return A * B;";
		nodes.push_back(std::move(node));
		return nodes.back();
	}
	void Remove(int id){
		if(id == 0) return;
		std::erase_if(nodes, [id](const Node& node){ return node.id == id; });
		for(Node& node : nodes) for(Link& link : node.inputs) if(link.node == id) link = {};
	}
	// from の出力が to の計算に含まれているか (つなぐと輪になるか)。
	bool DependsOn(int node, int target) const {
		if(node == target) return true;
		std::vector<int> stack{node};
		std::vector<int> seen;
		while(!stack.empty()){
			const int id = stack.back();
			stack.pop_back();
			if(id == target) return true;
			if(std::find(seen.begin(), seen.end(), id) != seen.end()) continue;
			seen.push_back(id);
			if(const Node* at = Find(id)) for(const Link& link : at->inputs) if(link.node >= 0) stack.push_back(link.node);
		}
		return false;
	}
	bool Connect(int from, int output, int to, int input){
		const Node* source = Find(from);
		Node* target = Find(to);
		if(!source || !target || output < 0 || output >= static_cast<int>(source->type->outputs.size()) ||
			input < 0 || input >= static_cast<int>(target->inputs.size()) || DependsOn(from, to)) return false;
		target->inputs[input] = {from, output};
		return true;
	}
	static Graph Default(){
		Graph graph;
		graph.Add(*FindType("Output"), 420.0f, 80.0f);
		return graph;
	}
};

enum Outputs : unsigned { WritesBaseColor = 1, WritesNormal = 2, WritesMetallic = 4, WritesRoughness = 8, WritesAO = 16, WritesEmissive = 32, WritesOpacity = 64, WritesOffset = 128 };

struct Program {
	struct Value { int node = 0; int input = 0; int size = 1; bool color = false; std::string parameter; };
	struct Image { std::string path; std::string parameter; bool normal = false; };
	std::string code;                    // EvaluateMaterialGraph の HLSL (画素)
	std::string vertexCode;              // EvaluateMaterialVertex の HLSL (頂点)。WorldOffset につないだ時だけ
	std::vector<Value> values;           // MG_Values の並び
	std::vector<Image> images;           // TextureSlot_MaterialGraph からの並び
	std::vector<char> used;              // ノードごと (graph.nodes と同じ並び)
	std::map<int, int> sizes;            // id → 大きさ 0 のピンの実際の成分数
	std::string error;
	int errorNode = -1;
	unsigned outputs = 0;
	bool readsScene = false;             // Scene Color を使う
	bool Ok() const { return error.empty(); }
};

class Compiler {
public:
	explicit Compiler(const Graph& graph) : m_graph(graph){
		m_program.used.assign(graph.nodes.size(), 0);
		if(graph.nodes.empty() || std::strcmp(graph.nodes[0].type->name, "Output") != 0){
			Fail(0, "The graph has no Surface node");
			return;
		}
		const Node& output = graph.nodes[0];
		m_program.used[0] = 1;
		std::string results;
		static constexpr const char* kTargets[] = {"o.baseColor", "o.tangentNormal", "o.metallic", "o.roughness", "o.ao", "o.emissive", "o.opacity"};
		for(std::size_t input = 0; input < std::size(kTargets); ++input){
			if(output.inputs[input].node < 0) continue;
			const Expression value = Input(output, static_cast<int>(input), 0);
			if(!m_program.Ok()) return;
			m_program.outputs |= 1u << input;
			results += "    " + std::string(kTargets[input]) + " = " + Cast(value, output.type->inputs[input].size) + ";\n";
		}
		m_program.code = "#define MATERIAL_GRAPH_OUTPUTS " + std::to_string(m_program.outputs) + "\n" + m_functions +
			"void EvaluateMaterialGraph(GraphInput g, SamplerState s, inout GraphOutput o)\n{\n" + m_body + results + "}\n";

		// 頂点の分は別の Shader になるので、計算を初めから並べ直す。値と画像の並びは共有する。
		constexpr int kOffset = static_cast<int>(std::size(kTargets));
		if(output.inputs[kOffset].node < 0) return;
		m_results.clear();
		m_functions.clear();
		m_body.clear();
		const Expression offset = Input(output, kOffset, 0);
		if(!m_program.Ok()) return;
		m_program.outputs |= WritesOffset;
		m_program.vertexCode = m_functions + "void EvaluateMaterialVertex(GraphInput g, SamplerState s, out float3 offset)\n{\n" + m_body +
			"    offset = " + Cast(offset, 3) + ";\n}\n";
	}

	Program Take(){ return std::move(m_program); }

private:
	struct Expression { std::string text; int size = 1; };
	struct Result { int state = 0; std::vector<Expression> outputs; };

	void Fail(int node, std::string message){
		if(!m_program.error.empty()) return;
		m_program.error = std::move(message);
		m_program.errorNode = node;
	}

	static std::string Type(int size){ return size == 1 ? "float" : "float" + std::to_string(size); }

	static std::string Cast(const Expression& value, int size){
		if(value.size == size) return value.text;
		if(value.size == 1) return "(" + Type(size) + ")(" + value.text + ")";
		static constexpr const char* kPart[] = {"", ".x", ".xy", ".xyz"};
		if(value.size > size) return "(" + value.text + ")" + kPart[size];
		std::string text = Type(size) + "(" + value.text;
		for(int index = value.size; index < size; ++index) text += index == 3 ? ", 1.0f" : ", 0.0f";
		return text + ")";
	}

	// つないだ物の大きさ。0 = つないでいない。
	int LinkedSize(const Node& node, int input){
		const Link& link = node.inputs[input];
		if(link.node < 0) return 0;
		const Result* result = Evaluate(link.node, node.id);
		return result && link.output < static_cast<int>(result->outputs.size()) ? result->outputs[link.output].size : 0;
	}

	Expression Input(const Node& node, int input, int size){
		const Pin& pin = node.type->inputs[input];
		const int wanted = pin.size > 0 ? pin.size : size;
		const Link& link = node.inputs[input];
		if(link.node >= 0){
			const Result* result = Evaluate(link.node, node.id);
			if(!result) return {"0.0f", 1};
			if(link.output < 0 || link.output >= static_cast<int>(result->outputs.size())){
				Fail(node.id, "A link points at an output that does not exist");
				return {"0.0f", 1};
			}
			return wanted > 0 ? Expression{Cast(result->outputs[link.output], wanted), wanted} : result->outputs[link.output];
		}
		if(pin.source) return {pin.source, wanted};
		Program::Value value;
		value.node = node.id;
		value.input = input;
		value.size = wanted;
		value.color = pin.color;
		if(node.type->parameter && !node.type->image && input == 0) value.parameter = node.name;
		const std::size_t slot = m_program.values.size();
		if(slot >= MATERIAL_GRAPH_VALUE_MAX){
			Fail(node.id, "Too many values (" + std::to_string(MATERIAL_GRAPH_VALUE_MAX) + ")");
			return {"0.0f", 1};
		}
		m_program.values.push_back(std::move(value));
		static constexpr const char* kPart[] = {"", ".x", ".xy", ".xyz", ""};
		return {"MG_Values[" + std::to_string(slot) + "]" + kPart[wanted], wanted};
	}

	int ImageSlot(const Node& node){
		Program::Image image{node.image, node.name, std::strcmp(node.type->name, "NormalMap") == 0};
		for(std::size_t slot = 0; slot < m_program.images.size(); ++slot){
			const Program::Image& other = m_program.images[slot];
			if(other.path == image.path && other.parameter == image.parameter && other.normal == image.normal) return static_cast<int>(slot);
		}
		if(m_program.images.size() >= MATERIAL_GRAPH_TEXTURE_MAX){
			Fail(node.id, "Too many pictures (" + std::to_string(MATERIAL_GRAPH_TEXTURE_MAX) + ")");
			return 0;
		}
		m_program.images.push_back(std::move(image));
		return static_cast<int>(m_program.images.size()) - 1;
	}

	const Result* Evaluate(int id, int from){
		Result& result = m_results[id];
		if(result.state == 2) return &result;
		if(result.state == 1){
			Fail(id, "The links go round in a circle");
			return nullptr;
		}
		const Node* node = m_graph.Find(id);
		if(!node || node->type->outputs.empty()){
			Fail(from, "A link points at a node that does not exist");
			return nullptr;
		}
		result.state = 1;
		const NodeType& type = *node->type;
		m_program.readsScene |= type.scene;
		m_program.used[static_cast<std::size_t>(node - m_graph.nodes.data())] = 1;

		int size = 1;
		for(std::size_t input = 0; input < type.inputs.size(); ++input) if(type.inputs[input].size == 0) size = (std::max)(size, LinkedSize(*node, static_cast<int>(input)));
		if(!m_program.Ok()) return nullptr;
		m_program.sizes[id] = size;
		std::vector<std::string> arguments;
		for(std::size_t input = 0; input < type.inputs.size(); ++input) arguments.push_back(Input(*node, static_cast<int>(input), size).text);
		if(!m_program.Ok()) return nullptr;

		std::vector<Expression> outputs;
		for(std::size_t output = 0; output < type.outputs.size(); ++output){
			outputs.push_back({"n" + std::to_string(id) + "_" + std::to_string(output), type.outputs[output].size > 0 ? type.outputs[output].size : size});
		}
		m_body += "    // " + std::string(type.name) + "\n";
		if(type.text){
			const std::string function = "MG_Code" + std::to_string(id);
			m_functions += "float4 " + function + "(GraphInput g, SamplerState s, float4 A, float4 B, float4 C, float4 D)\n{\n#line 1 \"HLSL Code node\"\n" + node->code + "\n}\n";
			m_body += "    float4 " + outputs[0].text + " = " + function + "(g, s";
			for(const std::string& argument : arguments) m_body += ", " + argument;
			m_body += ");\n";
		}
		else if(type.code[0] == '@'){
			std::string call;
			if(type.image){
				const int slot = ImageSlot(*node);
				if(!m_program.Ok()) return nullptr;
				call = "MG_Textures[" + std::to_string(slot) + "], s";
			}
			for(const std::string& argument : arguments) call += (call.empty() ? "" : ", ") + argument;
			for(const Expression& output : outputs){
				m_body += "    " + Type(output.size) + " " + output.text + ";\n";
				call += (call.empty() ? "" : ", ") + output.text;
			}
			m_body += "    " + std::string(type.code + 1) + "(" + call + ");\n";
		}
		else{
			std::string_view code(type.code);
			for(const Expression& output : outputs){
				const std::size_t end = (std::min)(code.find(';'), code.size());
				m_body += "    " + Type(output.size) + " " + output.text + " = " + Fill(Trim(code.substr(0, end)), arguments, node->mode) + ";\n";
				code.remove_prefix((std::min)(end + 1, code.size()));
			}
		}
		Result& done = m_results[id];
		done.outputs = std::move(outputs);
		done.state = 2;
		return &done;
	}

	static std::string_view Trim(std::string_view text){
		while(!text.empty() && text.front() == ' ') text.remove_prefix(1);
		while(!text.empty() && text.back() == ' ') text.remove_suffix(1);
		return text;
	}
	static std::string Fill(std::string_view code, const std::vector<std::string>& arguments, int mode){
		std::string text;
		for(std::size_t at = 0; at < code.size(); ++at){
			if(code[at] != '$' || at + 1 >= code.size()){ text += code[at]; continue; }
			const char what = code[++at];
			if(what == 'm') text += std::to_string(mode);
			else text += "(" + arguments[static_cast<std::size_t>(what - '0')] + ")";
		}
		return text;
	}

	const Graph& m_graph;
	Program m_program;
	std::map<int, Result> m_results;
	std::string m_functions;
	std::string m_body;
};

inline Program Compile(const Graph& graph){ return Compiler(graph).Take(); }

} // namespace matgraph
