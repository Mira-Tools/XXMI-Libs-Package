// The part of switching Mods that knows Direct3D 11, see PackSwitch.h.

#include "PackSwitch.h"

#include "globals.h"
#include "CommandList.h"
#include "HackerContext.h"
#include "HackerDevice.h"
#include "ShaderRegex.h"

#include <algorithm>
#include <array>
#include <memory>
#include <unordered_set>

namespace Mira::Packs {
namespace {

constexpr wchar_t Stages[] = {L'v', L'h', L'd', L'g', L'p', L'c'};
constexpr UINT Views = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, Constants = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT,
	Vertices = D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT, Writable = D3D11_PS_CS_UAV_REGISTER_COUNT, Targets = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;

// Everything a command list can bind without putting it back itself, as custom shaders do with the rest.
class Bindings {
	struct Stage {
		std::array<ID3D11ShaderResourceView *, Views> views{};
		std::array<ID3D11Buffer *, Constants> constants{};
		std::array<UINT, Constants> first{}, count{};
	};
	std::array<Stage, std::size(Stages)> stages{};
	std::array<ID3D11Buffer *, Vertices> vertices{};
	std::array<UINT, Vertices> strides{}, offsets{};
	ID3D11Buffer *indices = nullptr;
	DXGI_FORMAT index_format = DXGI_FORMAT_UNKNOWN;
	UINT index_offset = 0;
	D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
	std::array<D3D11_VIEWPORT, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> viewports{};
	UINT viewport_count = 0;
	std::array<ID3D11RenderTargetView *, Targets> targets{};
	ID3D11DepthStencilView *depth = nullptr;
	UINT target_count = 0;
	std::array<ID3D11UnorderedAccessView *, Writable> pixel{}, compute{};

	template <class List> static void release(List &list)
	{
		for (auto *&object : list)
			if (object)
				std::exchange(object, nullptr)->Release();
	}

public:
	Bindings() = default;
	Bindings(const Bindings &) = delete;
	~Bindings() { Clear(); }

	void Clear()
	{
		for (auto &stage : stages) {
			release(stage.views);
			release(stage.constants);
		}
		release(vertices);
		release(targets);
		release(pixel);
		release(compute);
		if (indices)
			std::exchange(indices, nullptr)->Release();
		if (depth)
			std::exchange(depth, nullptr)->Release();
	}

	void Save(CommandListState *state)
	{
		ID3D11DeviceContext1 *context = state->mOrigContext1;
		Clear();
		SettleBindings(state);
		for (size_t i = 0; i < std::size(Stages); ++i) {
			auto &stage = stages[i];
			state->slot_cache->GetShaderResources(context, Stages[i], 0, Views, stage.views.data());
			state->slot_cache->GetConstantBuffers(context, Stages[i], 0, Constants, stage.constants.data(), stage.first.data(), stage.count.data());
		}
		context->IAGetVertexBuffers(0, Vertices, vertices.data(), strides.data(), offsets.data());
		context->IAGetIndexBuffer(&indices, &index_format, &index_offset);
		context->IAGetPrimitiveTopology(&topology);
		viewport_count = UINT(viewports.size());
		context->RSGetViewports(&viewport_count, viewports.data());
		context->OMGetRenderTargets(Targets, targets.data(), &depth);
		target_count = Targets;
		while (target_count && !targets[target_count - 1])
			--target_count;
		if (target_count < Writable)
			context->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, target_count, Writable - target_count, pixel.data());
		context->CSGetUnorderedAccessViews(0, Writable, compute.data());
	}

	void Apply(CommandListState *state) const
	{
		ID3D11DeviceContext1 *context = state->mOrigContext1;
		UINT keep[Writable];
		std::fill(std::begin(keep), std::end(keep), UINT(-1));
		SettleBindings(state);
		// What is written to first, as it takes the same resource away from whoever reads it:
		context->CSSetUnorderedAccessViews(0, Writable, compute.data(), keep);
		if (target_count < Writable)
			context->OMSetRenderTargetsAndUnorderedAccessViews(target_count, targets.data(), depth, target_count, Writable - target_count, pixel.data(), keep);
		else
			context->OMSetRenderTargets(target_count, targets.data(), depth);
		for (size_t i = 0; i < std::size(Stages); ++i) {
			const auto &stage = stages[i];
			state->slot_cache->SetShaderResources(context, Stages[i], 0, Views, stage.views.data());
			state->slot_cache->SetConstantBuffers(Stages[i], 0, Constants, stage.constants.data(), stage.first.data(), stage.count.data());
		}
		context->IASetVertexBuffers(0, Vertices, vertices.data(), strides.data(), offsets.data());
		context->IASetIndexBuffer(indices, index_format, index_offset);
		context->IASetPrimitiveTopology(topology);
		context->RSSetViewports(viewport_count, viewports.data());
		SettleBindings(state);
	}
};

// What the game has bound for the call that a leaving Mod has changed by now.
struct Seen {
	Bindings bindings;
	const HackerContext *context = nullptr;
	const DrawCallInfo *draw = nullptr; // or null for the end of a frame, which has the number of the last call
	unsigned frame = 0, call = 0;

	bool Of(const CommandListState *state) const
	{
		return context && context == state->mHackerContext && draw == state->call_info && frame == G->frame_no && call == state->mHackerContext->GetCallNumber();
	}
};
Seen &seen = *new Seen;

void Witness(CommandListState *state)
{
	// One is enough for the whole call. Others than the immediate context may run at the same time, and have none.
	if (rehearsing || state->mOrigContext1->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE || seen.Of(state))
		return;
	seen.bindings.Save(state);
	seen.context = state->mHackerContext;
	seen.draw = state->call_info;
	seen.frame = G->frame_no;
	seen.call = state->mHackerContext->GetCallNumber();
}

void Rehearse(CommandListState *state, const std::function<void()> &run)
{
	if (rehearsing)
		return run();
	const auto before = std::make_unique<Bindings>();
	before->Save(state);
	if (state->mOrigContext1->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE && seen.Of(state))
		seen.bindings.Apply(state);

	DrawCallInfo none, *const call = state->call_info;
	if (!call)
		state->call_info = &none;
	const DrawCallInfo was = *state->call_info;
	const bool aborted = state->aborted;
	const auto layouts = state->input_layout_overrides;
	const auto params = G->iniParams;

	state->call_info->hunting_skip = true;
	rehearsing = true;
	run();
	rehearsing = false;

	*state->call_info = was;
	state->call_info = call;
	state->aborted = aborted;
	state->input_layout_overrides = layouts;
	G->iniParams = params;
	state->update_params = true;
	before->Apply(state);
}

void Settled()
{
	seen.bindings.Clear();
	seen.context = nullptr;
}

void Unbind(HackerDevice *device, std::span<ID3D11Resource *const> resources)
{
	std::unordered_set<ID3D11Resource *> gone(resources.begin(), resources.end());
	{
		// A script can also hold on to what belongs to the game:
		CriticalSectionGuard(&G->mResourcesLock);
		std::erase_if(gone, [](ID3D11Resource *resource) { return G->mResources.contains(resource); });
	}
	if (gone.empty() || !device)
		return;
	ID3D11DeviceContext1 *context = device->GetPassThroughOrigContext1();
	const auto belongs = [&](ID3D11View *view) {
		ID3D11Resource *resource = nullptr;
		if (!view)
			return false;
		view->GetResource(&resource);
		const bool found = gone.contains(resource);
		if (resource)
			resource->Release();
		return found;
	};

#define STAGE(S) { \
		ID3D11ShaderResourceView *views[Views] = {}, *const no_view = nullptr; \
		ID3D11Buffer *buffers[Constants] = {}, *const no_buffer = nullptr; \
		context->S##GetShaderResources(0, Views, views); \
		for (UINT i = 0; i < Views; ++i) { \
			if (belongs(views[i])) \
				context->S##SetShaderResources(i, 1, &no_view); \
			if (views[i]) \
				views[i]->Release(); \
		} \
		context->S##GetConstantBuffers(0, Constants, buffers); \
		for (UINT i = 0; i < Constants; ++i) { \
			if (gone.contains(buffers[i])) \
				context->S##SetConstantBuffers(i, 1, &no_buffer); \
			if (buffers[i]) \
				buffers[i]->Release(); \
		} \
	}
	STAGE(VS) STAGE(HS) STAGE(DS) STAGE(GS) STAGE(PS) STAGE(CS)
#undef STAGE

	ID3D11Buffer *buffers[Vertices] = {}, *const no_buffer = nullptr, *indices = nullptr;
	UINT strides[Vertices], offsets[Vertices], offset;
	const UINT zero = 0;
	DXGI_FORMAT format;
	context->IAGetVertexBuffers(0, Vertices, buffers, strides, offsets);
	for (UINT i = 0; i < Vertices; ++i) {
		if (gone.contains(buffers[i]))
			context->IASetVertexBuffers(i, 1, &no_buffer, &zero, &zero);
		if (buffers[i])
			buffers[i]->Release();
	}
	context->IAGetIndexBuffer(&indices, &format, &offset);
	if (gone.contains(indices))
		context->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);
	if (indices)
		indices->Release();

	ID3D11UnorderedAccessView *views[Writable] = {}, *const no_view = nullptr;
	context->CSGetUnorderedAccessViews(0, Writable, views);
	for (UINT i = 0; i < Writable; ++i) {
		if (belongs(views[i]))
			context->CSSetUnorderedAccessViews(i, 1, &no_view, nullptr);
		if (views[i])
			views[i]->Release();
	}
}

void Shaders(std::span<const uint32_t> groups)
{
	CriticalSectionGuard(&G->mCriticalSection);
	for (auto &[shader, info] : G->mReloadedShaders) {
		if (!info.deferred_replacement_candidate || !info.deferred_replacement_processed)
			continue;
		if (!info.regex_partial && std::none_of(info.regex_match_ids.begin(), info.regex_match_ids.end(),
				[&](uint32_t id) { return std::find(groups.begin(), groups.end(), id) != groups.end(); }))
			continue;
		unlink_shader_regex_command_lists_and_filter_index(info.hash);
		if (info.replacement && info.replacement == info.regex_shader)
			std::exchange(info.replacement, nullptr)->Release();
		if (info.regex_shader)
			std::exchange(info.regex_shader, nullptr)->Release();
		info.regex_match_ids.clear();
		info.regex_tagline.clear();
		info.regex_result_valid = info.regex_partial = false;
		info.deferred_replacement_processed = false;
	}
	ShaderMapsChanged();
}

const bool known = (host = {Rehearse, Witness, Unbind, Shaders, Settled}, true);

}
}
