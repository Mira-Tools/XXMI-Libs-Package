#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// The game dissolves a character that the camera comes close to. In its pixel shaders one constant chooses between two
// opacities: below one half the lesser of two other constants, which is how characters are hidden for a reason, and
// otherwise one that is worked out from the distance to the camera. That much is known from rabbitfx/rfx_dxil.cpp of
// lekarsenten/wwmi-dx12 (GPL-3.0). This finds the place where the distance becomes a share between 0 and 1, and the
// share with which it hides nothing. Everything else that goes into that opacity stays.
//
// A front end for each kind of bytecode writes down what a shader computes as a graph, and changes the shader.

namespace Mira::NearFade {

struct Node {
	enum Op : uint8_t {
		UNKNOWN, LITERAL,
		WAY, // the distance to the camera: the depth of the pixel, or the length of a vector
		MOVE, ADD, MULTIPLY, MAD, DIVIDE, MIN, MAX, EXP, LOG, RECIPROCAL,
		CHOOSE, // one of several, by something that is not looked at
	};
	struct Arg {
		int node = -1;
		bool negate = false, absolute = false;
	};
	Op op = UNKNOWN;
	bool saturate = false;
	float value = 0;
	std::vector<Arg> args; // earlier nodes
	std::vector<int> users; // -1: something that computes no number
	uint32_t place = 0; // for the front end
};

class Graph {
public:
	std::vector<Node> nodes;

	int Add(Node node)
	{
		const int at = (int)nodes.size();
		for (const Node::Arg &arg : node.args) {
			if (arg.node >= 0)
				nodes[arg.node].users.push_back(at);
		}
		nodes.push_back(std::move(node));
		return at;
	}
	int Literal(float value)
	{
		Node node;
		node.op = Node::LITERAL;
		node.value = value;
		return Add(std::move(node));
	}

	struct Finding {
		int share = -1; // the node to replace, or -1 for the reason in why
		float visible = 1; // by this
		const char *why = "";
	};
	// opacity: what the camera's side arrives at. merge: where the two sides meet.
	Finding Find(int opacity, int merge) const
	{
		Finding none;
		std::vector<char> seen(nodes.size());
		Reach(opacity, -1, seen);
		if (!HasWay(seen)) {
			none.why = "the other side knows no distance to the camera";
			return none;
		}

		// The last one on the way, which everything about the distance goes through:
		int share = -1;
		for (int n = opacity; n >= 0 && share < 0; n--) {
			if (!seen[n] || !IsShare(nodes[n]))
				continue;
			std::vector<char> without(nodes.size());
			Reach(opacity, n, without);
			if (!HasWay(without))
				share = n;
		}
		if (share < 0) {
			none.why = "the distance does not become a share of its own";
			return none;
		}

		// Whatever is worked out from the share must be for this opacity alone:
		std::vector<char> follows(nodes.size());
		follows[share] = true;
		for (int n = share; n <= opacity; n++) {
			if (!seen[n])
				continue;
			for (const Node::Arg &arg : nodes[n].args)
				follows[n] = follows[n] || (arg.node >= 0 && follows[arg.node]);
			if (!follows[n])
				continue;
			for (int user : nodes[n].users) {
				if (user != merge && (user < 0 || user > opacity || !seen[user])) {
					none.why = "the distance is used for something else as well";
					return none;
				}
			}
		}

		// Which end hides nothing? Constants that are not known count as harmless, and only then as anything else.
		auto at = [&](float value, float others) { return Evaluate(opacity, share, value, others); };
		for (float others : {1.0f, 0.25f, 0.0f}) {
			const auto low = at(0, others), high = at(1, others);
			if (!low || !high) {
				none.why = "the share goes through something that is not understood";
				return none;
			}
			if (!(std::abs(*high - *low) > 1e-3f))
				continue;
			const float visible = *high > *low ? 1.0f : 0.0f;
			if (std::abs(*at(visible, 1) - 1) > 1e-3f)
				break;
			return {share, visible, ""};
		}
		none.why = "the share does not lead to a full opacity";
		return none;
	}

private:
	// What a node is computed from, without what lies behind `blocked`.
	void Reach(int from, int blocked, std::vector<char> &seen) const
	{
		std::vector<int> open = {from};
		while (!open.empty()) {
			const int n = open.back();
			open.pop_back();
			if (n < 0 || n == blocked || seen[n])
				continue;
			seen[n] = true;
			if (nodes[n].op == Node::WAY)
				continue;
			for (const Node::Arg &arg : nodes[n].args)
				open.push_back(arg.node);
		}
	}
	bool HasWay(const std::vector<char> &seen) const
	{
		for (size_t n = 0; n < nodes.size(); n++) {
			if (seen[n] && nodes[n].op == Node::WAY)
				return true;
		}
		return false;
	}
	bool Has(const Node &node, float literal) const
	{
		return std::any_of(node.args.begin(), node.args.end(), [&](const Node::Arg &arg) {
			return arg.node >= 0 && !arg.negate && nodes[arg.node].op == Node::LITERAL && nodes[arg.node].value == literal;
		});
	}
	// A number that ends at 1, and at 0 as well unless only the 1 matters.
	bool IsShare(const Node &node) const
	{
		if (node.saturate || (node.op == Node::MIN && Has(node, 1)))
			return true;
		return node.op == Node::MAX && Has(node, 0) && std::any_of(node.args.begin(), node.args.end(), [&](const Node::Arg &arg) {
			return arg.node >= 0 && !arg.negate && (nodes[arg.node].saturate || (nodes[arg.node].op == Node::MIN && Has(nodes[arg.node], 1)));
		});
	}
	std::optional<float> Evaluate(int opacity, int share, float value, float others) const
	{
		std::vector<char> follows(nodes.size());
		std::vector<float> values(nodes.size(), others);
		values[share] = value;
		follows[share] = true;
		for (int n = 0; n <= opacity; n++) {
			const Node &node = nodes[n];
			if (node.op == Node::LITERAL)
				values[n] = node.value;
			for (const Node::Arg &arg : node.args)
				follows[n] = follows[n] || (n > share && arg.node >= 0 && follows[arg.node]);
			if (n == share || node.op == Node::LITERAL)
				continue;
			if (node.op == Node::UNKNOWN || node.op == Node::WAY) {
				if (follows[n])
					return std::nullopt;
				continue;
			}
			auto arg = [&](size_t i) {
				float v = node.args[i].node < 0 ? others : values[node.args[i].node];
				if (node.args[i].absolute)
					v = std::abs(v);
				return node.args[i].negate ? -v : v;
			};
			float v = 0;
			switch (node.op) {
				case Node::MOVE: v = arg(0); break;
				case Node::ADD: v = arg(0) + arg(1); break;
				case Node::MULTIPLY: v = arg(0) * arg(1); break;
				case Node::MAD: v = arg(0) * arg(1) + arg(2); break;
				case Node::DIVIDE: v = arg(0) / arg(1); break;
				case Node::MIN: v = (std::min)(arg(0), arg(1)); break;
				case Node::MAX: v = (std::max)(arg(0), arg(1)); break;
				case Node::EXP: v = std::exp2(arg(0)); break;
				case Node::LOG: v = std::log2(arg(0)); break;
				case Node::RECIPROCAL: v = 1 / arg(0); break;
				case Node::CHOOSE: {
					// The side that the distance is on:
					size_t i = 0;
					while (i + 1 < node.args.size() && (node.args[i].node < 0 || !follows[node.args[i].node]))
						i++;
					v = arg(i);
					break;
				}
				default: return std::nullopt;
			}
			if (std::isnan(v)) {
				if (follows[n])
					return std::nullopt;
				v = others;
			}
			values[n] = node.saturate ? std::clamp(v, 0.0f, 1.0f) : v;
		}
		return std::isfinite(values[opacity]) ? std::optional<float>(values[opacity]) : std::nullopt;
	}
};

} // namespace Mira::NearFade
