#include "UidShader.h"

#include <algorithm>
#include <set>

#include "DxbcWriter.h"

namespace Mira {

bool IsTextShader(const Dxbc &shader)
{
	if (!shader.IsPixelShader() || shader.outputs.size() != 1 || shader.outputs[0].name != "SV_Target" || shader.outputs[0].index)
		return false;

	for (const char *required : {"SV_Position", "COLOR", "TEXCOORD"}) {
		if (!shader.Find(shader.inputs, required))
			return false;
	}
	// The source's TEXCOORD10_centroid is number 10 to this compiler, and a name of its own to the one for DX12
	static const std::set<std::pair<std::string, uint32_t>> KNOWN = {
		{"SV_Position", 0}, {"SV_IsFrontFace", 0}, {"COLOR", 0}, {"TEXCOORD", 0}, {"TEXCOORD", 10}, {"TEXCOORD", 11},
		{"TEXCOORD10_centroid", 0}, {"TEXCOORD11_centroid", 0},
	};
	for (const Dxbc::Parameter &input : shader.inputs) {
		if (!KNOWN.contains({input.name, input.index}))
			return false;
	}

	unsigned textures = 0, samplers = 0, buffers = 0, material_rows = 0;
	for (const Dxbc::Instruction &i : shader.instructions) {
		if (!i.declaration)
			break;
		switch (i.opcode) {
			case D3D10_SB_OPCODE_DCL_RESOURCE:
				if (DECODE_D3D10_SB_RESOURCE_DIMENSION(shader.tokens[i.at]) != D3D10_SB_RESOURCE_DIMENSION_TEXTURE2D)
					return false;
				textures++;
				break;
			case D3D10_SB_OPCODE_DCL_SAMPLER:
				samplers++;
				break;
			case D3D10_SB_OPCODE_DCL_CONSTANT_BUFFER:
				buffers++;
				if (i.operands[0].index[0] == 3)
					material_rows = i.operands[0].index[1];
				break;
			case D3D11_SB_OPCODE_DCL_RESOURCE_RAW:
			case D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED:
			case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED:
			case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW:
			case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED:
				return false;
		}
	}
	// The compiler declares only as many rows as are read
	return textures == 2 && samplers == 2 && buffers == 4 && material_rows && material_rows <= 3;
}

std::vector<TextCut> UidCuts(uint32_t width, uint32_t height)
{
	constexpr float BIG = 3.4e38f;
	constexpr float CUTSCENE_ASPECT = 64.f / 27.f;
	struct Place {
		bool right;    // against the right edge, else the left
		bool bottom;   // against the bottom edge, else the top
		bool cutscene; // also in that corner of a letterboxed cutscene's picture
		float w, h;    // interface pixels of a 1920x1080 screen
		float low[3], high[3];
	};
	static constexpr Place PLACES[] = {
		{true, true, true, 270.72f, 22.68f, {0.99f, 0.99f, 0.99f}, {BIG, BIG, BIG}},
		{true, true, true, 270.72f, 22.68f, {0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}},
		{false, false, false, 672.f, 432.f, {0.792f, 0.698f, -BIG}, {0.793f, 0.699f, BIG}},
		{false, true, false, 585.6f, 108.f, {0.9097f, 0.9097f, 0.9097f}, {0.9099f, 0.9099f, 0.9099f}},
		{false, true, false, 576.f, 23.76f, {0.9999f, 0.9999f, 0.9999f}, {BIG, BIG, BIG}},
		{false, true, false, 576.f, 23.76f, {0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}},
	};

	std::vector<TextCut> cuts;
	const float w = (float)width, h = (float)height, picture = w / CUTSCENE_ASPECT;
	auto add = [&](const Place &p, float top, float picture_height) {
		const float scale = std::min(w / 1920.f, picture_height / 1080.f);
		TextCut cut;
		cut.x0 = p.right ? w - p.w * scale : 0.f;
		cut.x1 = p.right ? w : p.w * scale;
		cut.y0 = top + (p.bottom ? picture_height - p.h * scale : 0.f);
		cut.y1 = top + (p.bottom ? picture_height : p.h * scale);
		std::copy(std::begin(p.low), std::end(p.low), cut.low);
		std::copy(std::begin(p.high), std::end(p.high), cut.high);
		cuts.push_back(cut);
	};
	for (const Place &p : PLACES) {
		add(p, 0.f, h);
		if (p.cutscene && picture < h)
			add(p, (h - picture) / 2.f, picture);
	}
	return cuts;
}

std::vector<uint8_t> CutText(Dxbc shader, const std::vector<TextCut> &cuts, std::string *why)
{
	const Dxbc::Parameter *position = shader.Find(shader.inputs, "SV_Position");
	const Dxbc::Parameter *color = shader.Find(shader.inputs, "COLOR");
	if (!shader.IsPixelShader() || !position || !color || (position->mask & 3) != 3 || (color->mask & 7) != 7) {
		*why = "it has no position or colour";
		return {};
	}

	// The components read here have to be declared: an unused input has no declaration, a partly used one lacks some.
	DxbcWriter w;
	std::vector<uint32_t> &out = w.out;
	struct Needed { uint32_t reg; uint32_t mask; bool position; bool found; } needed[] = {
		{position->reg, 3, true, false}, {color->reg, 7, false, false},
	};
	const uint32_t first = shader.FirstExecutable(), temps = shader.Temps();
	bool temps_declared = false;
	for (uint32_t n = 0; n < first; n++) {
		const Dxbc::Instruction &i = shader.instructions[n];
		const size_t start = out.size();

		// Inputs come before temporary registers, and a shader without any has no such declaration:
		if (i.opcode == D3D10_SB_OPCODE_DCL_TEMPS) {
			w.Temps(temps + 2);
			temps_declared = true;
			continue;
		}
		out.insert(out.end(), shader.tokens.begin() + i.at, shader.tokens.begin() + i.at + i.size);
		if (i.opcode != D3D10_SB_OPCODE_DCL_INPUT_PS && i.opcode != D3D10_SB_OPCODE_DCL_INPUT_PS_SIV)
			continue;
		for (Needed &need : needed) {
			if (i.operands[0].Is(D3D10_SB_OPERAND_TYPE_INPUT, need.reg) && (i.operands[0].mask & (need.position ? position->mask : color->mask))) {
				out[start + i.operands[0].at - i.at] |= need.mask << 4;
				need.found = true;
			}
		}
	}
	for (const Needed &need : needed) {
		if (need.found)
			continue;
		const uint32_t interpolation = need.position ? D3D10_SB_INTERPOLATION_LINEAR_NOPERSPECTIVE : D3D10_SB_INTERPOLATION_LINEAR;
		out.push_back(DxbcWriter::Opcode(need.position ? D3D10_SB_OPCODE_DCL_INPUT_PS_SIV : D3D10_SB_OPCODE_DCL_INPUT_PS, need.position ? 4 : 3)
			| ENCODE_D3D10_SB_INPUT_INTERPOLATION_MODE(interpolation));
		out.insert(out.end(), {DxbcWriter::Masked(D3D10_SB_OPERAND_TYPE_INPUT, need.mask), need.reg});
		if (need.position)
			out.push_back(ENCODE_D3D10_SB_NAME(D3D10_SB_NAME_POSITION));
	}
	if (!temps_declared)
		w.Temps(temps + 2);
	shader.UseInput(*position, 3);
	shader.UseInput(*color, 7);

	const uint32_t inside = temps, colored = temps + 1;
	for (const TextCut &cut : cuts) {
		// inside.xy = position >= low corner, .zw = position < high corner
		out.push_back(DxbcWriter::Opcode(D3D10_SB_OPCODE_GE, 10));
		w.Temp(inside, 0x3);
		w.Source(D3D10_SB_OPERAND_TYPE_INPUT, position->reg, {0, 1, 0, 0});
		w.Literal({cut.x0, cut.y0, 0, 0});
		out.push_back(DxbcWriter::Opcode(D3D10_SB_OPCODE_LT, 10));
		w.Temp(inside, 0xc);
		w.Source(D3D10_SB_OPERAND_TYPE_INPUT, position->reg, {0, 0, 0, 1});
		w.Literal({0, 0, cut.x1, cut.y1});
		w.And(inside, 0x3, inside, {0, 1, 0, 0}, inside, {2, 3, 2, 2});
		w.And(inside, 0x1, inside, w.All(0), inside, w.All(1));

		for (int bound = 0; bound < 2; bound++) {
			out.push_back(DxbcWriter::Opcode(D3D10_SB_OPCODE_GE, 10));
			w.Temp(colored, 0x7);
			if (!bound)
				w.Source(D3D10_SB_OPERAND_TYPE_INPUT, color->reg, {0, 1, 2, 0});
			const float (&limit)[3] = bound ? cut.high : cut.low;
			w.Literal({limit[0], limit[1], limit[2], 0});
			if (bound)
				w.Source(D3D10_SB_OPERAND_TYPE_INPUT, color->reg, {0, 1, 2, 0});
			for (uint8_t c = 0; c < 3; c++)
				w.And(inside, 0x1, inside, w.All(0), colored, w.All(c));
		}

		w.DiscardIf(inside, 0);
	}
	if (first < shader.instructions.size())
		out.insert(out.end(), shader.tokens.begin() + shader.instructions[first].at, shader.tokens.end());
	return shader.Save(out);
}

} // namespace Mira
