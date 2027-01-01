#include "FadeShader.h"

#include <bit>
#include <map>
#include <set>

#include "DxbcWriter.h"
#include "NearFade.h"

namespace Mira {

namespace {

using NearFade::Graph;
using NearFade::Node;

constexpr float HALF = 0.5f;

struct Constant {
	uint32_t buffer, row;
	uint8_t component;
};

// What every component of the shader's registers holds, followed through its branches. Loops are not followed: what
// they write is not known.
class Reader {
public:
	struct Choice {
		int node = -1;      // where the two opacities meet
		int camera = -1, fixed = -1;
	};
	Graph graph;
	std::map<int, Constant> constants; // by node
	std::vector<Choice> choices;

	explicit Reader(const Dxbc &shader) : shader(shader)
	{
		if (const Dxbc::Parameter *position = shader.Find(shader.inputs, "SV_Position"))
			position_register = (int)position->reg;
		for (uint32_t n = shader.FirstExecutable(); n < shader.instructions.size(); n++)
			Step(n);
	}
	// Whether the other side is the lesser of two constants of one buffer, before the sides meet or right after.
	bool Certain(const Choice &choice) const
	{
		if (IsFixed(choice.fixed))
			return true;
		const Node &met = graph.nodes[choice.node];
		if (!constants.count(choice.fixed) || met.users.size() != 1 || met.users[0] < 0)
			return false;
		const Node &lesser = graph.nodes[met.users[0]];
		if (lesser.op != Node::MIN)
			return false;
		const Node::Arg &other = lesser.args[lesser.args[0].node == choice.node ? 1 : 0];
		return PlainConstant(other) && constants.at(other.node).buffer == constants.at(choice.fixed).buffer;
	}
	// The place of a value: its instruction, and the component it writes.
	static uint32_t Place(uint32_t instruction, uint8_t component) { return instruction * 4 + component; }

private:
	using State = std::map<uint32_t, int>; // register * 4 + component -> node
	struct Branch {
		State before, first;
		int question = -1;
		bool nonzero = false, other = false;
	};
	const Dxbc &shader;
	int position_register = -1;
	State state;
	std::vector<Branch> branches;
	std::map<int, bool> camera_when; // a question about one half, and whether its yes is the camera's side
	std::set<int> squares; // sums of the squares of a vector
	unsigned loops = 0;

	int Read(const Dxbc::Operand &operand, uint8_t component)
	{
		if (operand.type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
			return graph.Literal(std::bit_cast<float>(operand.immediate[component]));
		const uint8_t from = operand.swizzle[component];
		if (operand.type == D3D10_SB_OPERAND_TYPE_TEMP) {
			auto held = state.find(operand.index[0] * 4 + from);
			if (held != state.end())
				return held->second;
			return graph.Add({});
		}
		Node node;
		if (operand.type == D3D10_SB_OPERAND_TYPE_INPUT && operand.dimensions == 1 && (int)operand.index[0] == position_register && from >= 2)
			node.op = Node::WAY;
		const int at = graph.Add(node);
		if (operand.type == D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER && operand.dimensions == 2 && !operand.relative[0] && !operand.relative[1])
			constants[at] = {operand.index[0], operand.index[1], from};
		return at;
	}
	Node::Arg Argument(const Dxbc::Operand &operand, uint8_t component)
	{
		const int node = Read(operand, component);
		if (operand.type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32)
			return {node};
		return {node, operand.negate, operand.absolute};
	}
	bool PlainConstant(const Node::Arg &arg) const { return arg.node >= 0 && !arg.negate && !arg.absolute && constants.count(arg.node); }
	bool IsHalf(const Node::Arg &arg) const { return graph.nodes[arg.node].op == Node::LITERAL && graph.nodes[arg.node].value == HALF; }
	// The lesser of two constants of one buffer:
	bool IsFixed(int n) const
	{
		const Node &node = graph.nodes[n];
		if (node.op == Node::MOVE && !node.args[0].negate && !node.args[0].absolute)
			return IsFixed(node.args[0].node);
		return node.op == Node::MIN && PlainConstant(node.args[0]) && PlainConstant(node.args[1]) &&
			constants.at(node.args[0].node).buffer == constants.at(node.args[1].node).buffer;
	}

	void Choose(int node, int question, int yes, int no)
	{
		auto asked = camera_when.find(question);
		if (asked == camera_when.end())
			return;
		choices.push_back({node, asked->second ? yes : no, asked->second ? no : yes});
	}

	void Meet(Branch &branch)
	{
		State &first = branch.other ? branch.first : branch.before; // what the side of the condition left
		State *yes = &first, *no = &state;
		if (!branch.other)
			std::swap(yes, no); // the only side there is has just ended
		State met;
		for (const State *side : {yes, no}) {
			for (const auto &[place, value] : *side) {
				if (met.count(place))
					continue;
				auto a = yes->find(place), b = no->find(place);
				if (a == yes->end() || b == no->end() || a->second == b->second) {
					met[place] = value;
					continue;
				}
				Node node;
				node.op = Node::CHOOSE;
				node.args = {{a->second}, {b->second}};
				met[place] = graph.Add(node);
				Choose(met[place], branch.question, branch.nonzero ? a->second : b->second, branch.nonzero ? b->second : a->second);
			}
		}
		state = std::move(met);
	}

	void Step(uint32_t n)
	{
		const Dxbc::Instruction &i = shader.instructions[n];
		switch (i.opcode) {
			case D3D10_SB_OPCODE_IF: {
				Branch branch;
				branch.question = Argument(i.operands[0], 0).node;
				graph.nodes[branch.question].users.push_back(-1);
				branch.nonzero = DECODE_D3D10_SB_INSTRUCTION_TEST_BOOLEAN(shader.tokens[i.at]) == D3D10_SB_INSTRUCTION_TEST_NONZERO;
				branch.before = state;
				branches.push_back(std::move(branch));
				return;
			}
			case D3D10_SB_OPCODE_ELSE:
				if (!branches.empty() && !loops) {
					branches.back().first = std::move(state);
					branches.back().other = true;
					state = branches.back().before;
				}
				return;
			case D3D10_SB_OPCODE_ENDIF:
				if (!branches.empty()) {
					if (!loops)
						Meet(branches.back());
					branches.pop_back();
				}
				return;
			case D3D10_SB_OPCODE_LOOP: case D3D10_SB_OPCODE_SWITCH:
				loops++;
				return;
			case D3D10_SB_OPCODE_ENDLOOP: case D3D10_SB_OPCODE_ENDSWITCH:
				loops -= loops ? 1 : 0;
				return;
		}

		const bool writes = !i.operands.empty() && i.operands[0].mask && i.operands[0].dimensions == 1 && !i.operands[0].relative[0];
		const bool two = i.opcode == D3D10_SB_OPCODE_SINCOS || i.opcode == D3D10_SB_OPCODE_UDIV || i.opcode == D3D10_SB_OPCODE_IMUL
			|| i.opcode == D3D10_SB_OPCODE_UMUL || i.opcode == D3D11_SB_OPCODE_SWAPC || i.opcode == D3D11_SB_OPCODE_UADDC || i.opcode == D3D11_SB_OPCODE_USUBB;
		if (loops || !writes || two) {
			// Everything it reads is used, and what it writes is not known
			for (const Dxbc::Operand &operand : i.operands) {
				for (uint8_t c = 0; c < 4; c++) {
					if (operand.type != D3D10_SB_OPERAND_TYPE_TEMP)
						continue;
					auto held = state.find(operand.index[0] * 4 + (operand.mask ? c : operand.swizzle[c]));
					if (held != state.end())
						graph.nodes[held->second].users.push_back(-1);
				}
			}
			for (const Dxbc::Operand &operand : i.operands) {
				for (uint8_t c = 0; c < 4; c++) {
					if (operand.type == D3D10_SB_OPERAND_TYPE_TEMP && operand.mask >> c & 1)
						state[operand.index[0] * 4 + c] = graph.Add({});
				}
			}
			return;
		}

		std::map<uint8_t, int> written;
		for (uint8_t c = 0; c < 4; c++) {
			if (i.operands[0].mask >> c & 1)
				written[c] = Value(n, i, c);
		}
		for (const auto &[c, node] : written) {
			if (i.operands[0].type == D3D10_SB_OPERAND_TYPE_TEMP)
				state[i.operands[0].index[0] * 4 + c] = node;
			else
				graph.nodes[node].users.push_back(-1);
		}
	}

	int Value(uint32_t n, const Dxbc::Instruction &i, uint8_t c)
	{
		Node node;
		node.saturate = i.saturate;
		node.place = Place(n, c);
		unsigned count = 0; // of sources, each read below the component
		switch (i.opcode) {
			case D3D10_SB_OPCODE_MOV: node.op = Node::MOVE; count = 1; break;
			case D3D10_SB_OPCODE_ADD: node.op = Node::ADD; count = 2; break;
			case D3D10_SB_OPCODE_MUL: node.op = Node::MULTIPLY; count = 2; break;
			case D3D10_SB_OPCODE_MAD: node.op = Node::MAD; count = 3; break;
			case D3D10_SB_OPCODE_DIV: node.op = Node::DIVIDE; count = 2; break;
			case D3D10_SB_OPCODE_MIN: node.op = Node::MIN; count = 2; break;
			case D3D10_SB_OPCODE_MAX: node.op = Node::MAX; count = 2; break;
			case D3D10_SB_OPCODE_EXP: node.op = Node::EXP; count = 1; break;
			case D3D10_SB_OPCODE_LOG: node.op = Node::LOG; count = 1; break;
			case D3D11_SB_OPCODE_RCP: node.op = Node::RECIPROCAL; count = 1; break;
			case D3D10_SB_OPCODE_GE: case D3D10_SB_OPCODE_LT: count = 2; break;
			case D3D10_SB_OPCODE_MOVC: count = 3; break;
			case D3D10_SB_OPCODE_SQRT: case D3D10_SB_OPCODE_RSQ: count = 1; break;
		}
		if (i.operands.size() != count + 1)
			count = 0;
		if (!count) {
			// All that it reads, in whatever way
			for (size_t k = 1; k < i.operands.size(); k++) {
				for (uint8_t s = 0; s < 4; s++)
					node.args.push_back(Argument(i.operands[k], s));
			}
			const int at = graph.Add(node);
			const unsigned length = i.opcode == D3D10_SB_OPCODE_DP3 ? 3 : i.opcode == D3D10_SB_OPCODE_DP2 ? 2 : 0;
			if (length && SameVector(i.operands[1], i.operands[2], length))
				squares.insert(at);
			return at;
		}
		for (unsigned k = 1; k <= count; k++)
			node.args.push_back(Argument(i.operands[k], c));

		if (i.opcode == D3D10_SB_OPCODE_MOVC) {
			const int question = node.args[0].node;
			node.args.erase(node.args.begin());
			node.op = Node::CHOOSE;
			graph.nodes[question].users.push_back(-1);
			const int at = graph.Add(node);
			if (!node.saturate && !node.args[0].negate && !node.args[0].absolute && !node.args[1].negate && !node.args[1].absolute)
				Choose(at, question, node.args[0].node, node.args[1].node);
			return at;
		}
		if ((i.opcode == D3D10_SB_OPCODE_SQRT || i.opcode == D3D10_SB_OPCODE_RSQ) && squares.count(node.args[0].node))
			node.op = Node::WAY;
		const int at = graph.Add(node);
		if ((i.opcode == D3D10_SB_OPCODE_GE || i.opcode == D3D10_SB_OPCODE_LT) && PlainConstant(node.args[0]) && IsHalf(node.args[1]))
			camera_when[at] = i.opcode == D3D10_SB_OPCODE_GE;
		return at;
	}
	static bool SameVector(const Dxbc::Operand &a, const Dxbc::Operand &b, unsigned length)
	{
		if (a.type != D3D10_SB_OPERAND_TYPE_TEMP || b.type != a.type || a.index[0] != b.index[0] || a.negate != b.negate)
			return false;
		return std::equal(a.swizzle.begin(), a.swizzle.begin() + length, b.swizzle.begin());
	}
};

} // namespace

FadeFinding FindNearFade(const Dxbc &shader)
{
	FadeFinding found;
	// Cheap to ask, and most shaders lack one of them: a pixel shader that discards, and the lesser of two constants
	if (!shader.IsPixelShader())
		return found;
	bool discards = false, lesser = false;
	for (const Dxbc::Instruction &i : shader.instructions) {
		discards = discards || i.opcode == D3D10_SB_OPCODE_DISCARD;
		lesser = lesser || (i.opcode == D3D10_SB_OPCODE_MIN && i.operands.size() == 3 && i.operands[1].type == D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER
			&& i.operands[2].type == D3D10_SB_OPERAND_TYPE_CONSTANT_BUFFER);
	}
	if (!discards || !lesser)
		return found;

	const Reader reader(shader);
	for (const Reader::Choice &choice : reader.choices) {
		if (!reader.Certain(choice))
			continue;
		const Graph::Finding share = reader.graph.Find(choice.camera, choice.node);
		if (share.share < 0) {
			found.kind = found.kind == FadeFinding::FOUND ? found.kind : FadeFinding::LEFT;
			found.why = share.why;
			continue;
		}
		const uint32_t place = reader.graph.nodes[share.share].place;
		const Dxbc::Operand &target = shader.instructions[place / 4].operands[0];
		found.kind = FadeFinding::FOUND;
		found.shares.push_back({place / 4, target.index[0], (uint8_t)(place % 4), share.visible});
	}
	return found;
}

std::vector<uint8_t> ClearNearFade(const Dxbc &shader, const FadeFinding &fade)
{
	DxbcWriter w;
	for (uint32_t n = 0; n < shader.instructions.size(); n++) {
		const Dxbc::Instruction &i = shader.instructions[n];
		w.out.insert(w.out.end(), shader.tokens.begin() + i.at, shader.tokens.begin() + i.at + i.size);
		for (const FadeFinding::Share &share : fade.shares) {
			if (share.instruction != n)
				continue;
			w.out.push_back(DxbcWriter::Opcode(D3D10_SB_OPCODE_MOV, 8));
			w.Temp(share.reg, 1u << share.component);
			w.Literal({share.visible, share.visible, share.visible, share.visible});
		}
	}
	return shader.Save(w.out);
}

} // namespace Mira
