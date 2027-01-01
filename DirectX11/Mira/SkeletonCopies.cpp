#include "SkeletonCopies.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "../CommandList.h"
#include "EngineHooks.h"
#include "../globals.h"
#include "../HackerContext.h"
#include "SkeletonMatch.h"
#include "StageD3D11.h"

namespace Mira::SkeletonCopies {

std::atomic<bool> capturing = false;

namespace {

// What WWMI marks the buffers holding bones with, see [TextureOverrideMarkBoneDataCB]:
constexpr float BONE_DATA_FILTER_INDEX = 3381.7777f;
constexpr UINT BONE_ROWS_BYTES = kSkelMatchBones * 48;
constexpr UINT OBJECT_POSITION_OFFSET = 48;
// Frames a Mod is still followed after two copies were last seen, so that one of them can come back:
constexpr unsigned KEEP_FRAMES = 240;

DisplaySettings::Copies mode = DisplaySettings::Copies::ON;

// The part of a CustomResource that belongs to one copy: its D3D resource and what was derived from it.
// The description it is made from stays with the ini section, and is the same for all of them.
struct ResourceState {
	ID3D11Resource *resource = nullptr;
	ID3D11View *view = nullptr;
	ID3D11Device *device = nullptr;
	bool is_null = true;
	bool substantiated = false;
	ResourcePoolCache pool;
	std::unique_ptr<ResourceHandleInfo> handle_info;
	unsigned frame_no = 0;
	int copies_this_frame = 0;

	ResourceState() = default;
	ResourceState(ResourceState &&other) noexcept { Exchange(other); }
	ResourceState &operator=(ResourceState &&other) noexcept { Exchange(other); return *this; }

	~ResourceState()
	{
		if (view)
			view->Release();
		if (resource)
			resource->Release();
		for (auto &entry : pool) {
			if (entry.second.first)
				entry.second.first->Release();
		}
	}

	template <typename Other>
	void ExchangeFields(Other &other, ResourcePoolCache &other_pool)
	{
		std::swap(resource, other.resource);
		std::swap(view, other.view);
		std::swap(device, other.device);
		std::swap(is_null, other.is_null);
		std::swap(substantiated, other.substantiated);
		pool.swap(other_pool);
		handle_info.swap(other.handle_info);
		std::swap(frame_no, other.frame_no);
		std::swap(copies_this_frame, other.copies_this_frame);
	}
	void Exchange(ResourceState &other) { ExchangeFields(other, other.pool); }
	void Exchange(CustomResource &other) { ExchangeFields(other, other.resource_pool.cache()); }
};

struct Copy {
	std::vector<ResourceState> resources; // parallel to Mod::resources
	std::vector<float> gates;             // parallel to Mod::gates
	bool drawn = false;
};

struct SkeletonResource {
	CustomResource *resource;
	bool merged_into; // while drawing, rather than read by it
};

// What a draw has in the slots that identify a copy. The pointers are compared and looked up, never followed.
struct Bindings {
	ID3D11Buffer *object = nullptr;  // vs-cb2, the per-object constants
	ID3D11Buffer *cb3 = nullptr;
	ID3D11Buffer *cb4 = nullptr;
	UINT object_first = 0, cb3_first = 0, cb4_first = 0; // in constants of 16 bytes
	ID3D11VertexShader *vertex_shader = nullptr;
};

struct FirstDraw {
	unsigned frame = UINT_MAX;
	unsigned order = 0;
	Bindings bindings;
};

struct Mod;

struct Component {
	Mod *mod;
	int index;
};

struct Mod {
	std::wstring ini_namespace;
	std::vector<SkeletonResource> resources;
	std::vector<CommandListVariable*> gates; // which bones were merged already this frame
	std::vector<float> clean_gates;          // as [Present] leaves them
	ExplicitCommandListSection *update = nullptr;
	uint32_t bone_hash = 0;

	std::vector<std::unique_ptr<Component>> components;
	std::vector<FirstDraw> first_draws; // by component, of the frame it was last drawn in
	unsigned drawn_frame = UINT_MAX;

	bool tracking = false;
	unsigned last_copies_frame = 0;
	SkelCopyFrames frames;
	std::vector<Copy> copies; // [0] stays empty: that is what the ini's sections hold themselves

	// While a component runs, what each of resources was exchanged with, 0 for nothing:
	bool entered = false;
	unsigned entered_copy = 0;
	std::vector<unsigned> exchanged;
};

std::vector<std::unique_ptr<Mod>> mods;
std::vector<Mod*> drawn_mods; // this frame

// The bindings of the draw being processed, as its first component found them:
// a Mod before it on the same mesh may have replaced them since.
struct {
	unsigned frame = UINT_MAX;
	unsigned draw = UINT_MAX;
	Bindings bindings;
} current_draw;

// ----------------------------------------------- What the game writes -----------------------------------------------

struct Captured {
	unsigned frame = 0; // last written or read
	UINT bytes = 0;
	uint8_t data[BONE_ROWS_BYTES];
};

struct Scratch {
	std::unique_ptr<uint8_t[]> storage;
	uint8_t *data; // aligned to a cache line, as games write with streaming stores
	void *target;
	UINT width;
};

std::mutex capture_mutex; // everything below, up to the next blank line
std::unordered_map<ID3D11Resource*, Captured> captured;
std::unordered_map<ID3D11Resource*, Scratch> mapped_buffers;
std::vector<Scratch> spare_buffers;
std::vector<UINT> captured_widths; // sizes of the buffers seen to hold bones and object constants
bool following = false;            // some Mod is tracked

UINT BufferWidth(ID3D11Resource *resource)
{
	D3D11_RESOURCE_DIMENSION dimension;
	D3D11_BUFFER_DESC desc;

	resource->GetType(&dimension);
	if (dimension != D3D11_RESOURCE_DIMENSION_BUFFER)
		return 0;
	static_cast<ID3D11Buffer*>(resource)->GetDesc(&desc);
	return desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER ? desc.ByteWidth : 0;
}

bool WantsWidth(UINT width)
{
	return width && std::find(captured_widths.begin(), captured_widths.end(), width) != captured_widths.end();
}

void Capture(ID3D11Resource *resource, const void *data, UINT width)
{
	Captured &c = captured[resource];
	c.frame = G->frame_no;
	c.bytes = std::min(width, (UINT)sizeof(c.data));
	memcpy(c.data, data, c.bytes);
}

void UpdateCapturing()
{
	capturing = following || !mapped_buffers.empty();
}

void Follow(ID3D11Buffer *buffer)
{
	UINT width = buffer ? BufferWidth(buffer) : 0;

	std::lock_guard lock(capture_mutex);
	following = true;
	if (width && !WantsWidth(width))
		captured_widths.push_back(width);
	UpdateCapturing();
}

void StopFollowing()
{
	std::lock_guard lock(capture_mutex);
	following = false;
	captured_widths.clear();
	captured.clear();
	spare_buffers.clear();
	UpdateCapturing();
}

void ForgetOldCaptures()
{
	std::lock_guard lock(capture_mutex);
	std::erase_if(captured, [](const auto &entry) { return G->frame_no - entry.second.frame > KEEP_FRAMES; });
}

UINT ReadCaptured(ID3D11Buffer *buffer, UINT offset, void *out, UINT bytes)
{
	std::lock_guard lock(capture_mutex);
	auto i = captured.find(buffer);
	if (i == captured.end() || i->second.bytes < offset + bytes)
		return 0;
	i->second.frame = G->frame_no;
	memcpy(out, i->second.data + offset, bytes);
	return bytes;
}

struct MatchContext {
	ID3D11Buffer *bones;
	UINT bones_first;
	ID3D11Buffer *object;
	UINT object_first;
};

SkelBones ReadBones(const void *context)
{
	const MatchContext &c = *static_cast<const MatchContext*>(context);
	SkelBones bones;
	float rows[kSkelMatchBones * 12];

	if (!c.bones || !ReadCaptured(c.bones, c.bones_first * 16, rows, sizeof(rows)))
		return bones;
	bones.n = kSkelMatchBones;
	for (unsigned i = 0; i < bones.n; i++) {
		for (unsigned axis = 0; axis < 3; axis++)
			bones.t[i * 3 + axis] = rows[i * 12 + axis * 4 + 3];
	}
	return bones;
}

bool ReadPosition(const void *context, float position[3])
{
	const MatchContext &c = *static_cast<const MatchContext*>(context);
	return c.object && ReadCaptured(c.object, c.object_first * 16 + OBJECT_POSITION_OFFSET, position, 3 * sizeof(float));
}

// ------------------------------------------------ Which copy a draw is ------------------------------------------------

uint64_t SlotKey(ID3D11Buffer *buffer, UINT first)
{
	// User mode addresses leave the top 17 bits free
	return buffer ? reinterpret_cast<uint64_t>(buffer) + ((uint64_t)first << 47) : 0;
}

const Bindings &CurrentBindings(CommandListState *state)
{
	if (current_draw.frame == G->frame_no && current_draw.draw == state->mHackerContext->GetDrawNumber())
		return current_draw.bindings;

	ID3D11Buffer *buffers[3];
	UINT first[3], count[3];
	state->slot_cache->GetConstantBuffers(state->mOrigContext1, L'v', 2, 3, buffers, first, count);
	for (ID3D11Buffer *buffer : buffers) {
		if (buffer)
			buffer->Release(); // still held by the context
	}

	// A copy is told by the bones the game has for it, also while it dances to others:
	if (StageOn()) {
		buffers[1] = StageBehind(3, buffers[1]);
		buffers[2] = StageBehind(4, buffers[2]);
	}

	Bindings &b = current_draw.bindings;
	b.object = buffers[0];
	b.object_first = first[0];
	b.cb3 = buffers[1];
	b.cb3_first = first[1];
	b.cb4 = buffers[2];
	b.cb4_first = first[2];
	b.vertex_shader = state->mHackerContext->mCurrentVertexShaderHandle;
	current_draw.frame = G->frame_no;
	current_draw.draw = state->mHackerContext->GetDrawNumber();
	return b;
}

struct Palette {
	uint8_t slots = 3; // bit 0: vs-cb3 holds bones, bit 1: vs-cb4
	ID3D11Buffer *buffer = nullptr; // the bones the draw is skinned with
	UINT first = 0;
};

// The special skeleton of anti aliasing and outlines is in vs-cb3, but only while vs-cb4 holds the regular one.
Palette PaletteOf(const Mod &mod, const Bindings &b)
{
	Palette p;

	if (mod.bone_hash) {
		EnterCriticalSectionPretty(&G->mCriticalSection);
		p.slots = (b.cb3 && GetResourceHash(b.cb3) == mod.bone_hash ? 1 : 0) |
				(b.cb4 && GetResourceHash(b.cb4) == mod.bone_hash ? 2 : 0);
		LeaveCriticalSection(&G->mCriticalSection);
	} else if (!b.cb4) {
		p.slots = b.cb3 ? 1 : 0;
	}

	if (p.slots & 2) {
		p.buffer = b.cb4;
		p.first = b.cb4_first;
	} else if (p.slots & 1) {
		p.buffer = b.cb3;
		p.first = b.cb3_first;
	}
	return p;
}

SkelCopyPick Assign(Mod &mod, int component, const Bindings &b, bool shadow)
{
	const Palette palette = PaletteOf(mod, b);
	const MatchContext context = {palette.buffer, palette.first, b.object, b.object_first};
	SkelCopyDraw draw;

	draw.key = SlotKey(b.object, b.object_first);
	draw.b4_va = SlotKey(palette.buffer, palette.first);
	draw.comp = component;
	draw.shadow = shadow;
	draw.vs = reinterpret_cast<uint64_t>(b.vertex_shader);
	draw.where = ReadPosition;
	draw.palettes = palette.slots;

	Follow(palette.buffer);
	Follow(b.object);
	return mod.frames.Assign(draw, ReadBones, &context, mode == DisplaySettings::Copies::ONE);
}

// The way out for every draw of a character that is on screen once, so it asks for nothing else.
bool SameObject(const FirstDraw &first, CommandListState *state)
{
	if (first.frame != G->frame_no)
		return false;

	ID3D11Buffer *object;
	UINT object_first, object_count;
	state->mOrigContext1->VSGetConstantBuffers1(2, 1, &object, &object_first, &object_count);
	if (!object)
		return true;
	object->Release();
	return object == first.bindings.object && object_first == first.bindings.object_first;
}

// Whether this draw shows a second copy: a component drawn already this frame, now with another object and other bones.
// An overlay or a portrait has an object of its own too, but the bones of the character it belongs to.
bool SecondCopy(const Mod &mod, const FirstDraw &first, const Bindings &b)
{
	if (SlotKey(first.bindings.object, first.bindings.object_first) == SlotKey(b.object, b.object_first))
		return false;

	const Palette here = PaletteOf(mod, b), there = PaletteOf(mod, first.bindings);
	return here.buffer && there.buffer && SlotKey(here.buffer, here.first) != SlotKey(there.buffer, there.first);
}

void StartTracking(Mod &mod)
{
	SkelFrameEnd end;

	LogInfoW(L"Skeleton copies: two copies of one character, each gets its own merged skeleton: %ls\n", mod.ini_namespace.c_str());
	mod.tracking = true;
	mod.frames = SkelCopyFrames();
	mod.frames.Begin(G->frame_no, end);
	mod.copies.clear();
	mod.copies.resize(1);

	// The first copy's draws of this frame so far, so that it is the one the ini's own resources belong to:
	std::vector<int> drawn;
	for (size_t i = 0; i < mod.first_draws.size(); i++) {
		if (mod.first_draws[i].frame == G->frame_no)
			drawn.push_back((int)i);
	}
	std::sort(drawn.begin(), drawn.end(), [&](int a, int b) { return mod.first_draws[a].order < mod.first_draws[b].order; });
	for (int component : drawn)
		Assign(mod, component, mod.first_draws[component].bindings, false);
}

// -------------------------------------------------- Exchanging -----------------------------------------------------

Copy &CopyOf(Mod &mod, unsigned index)
{
	while (mod.copies.size() <= index)
		mod.copies.emplace_back();

	Copy &copy = mod.copies[index];
	if (copy.resources.size() != mod.resources.size()) {
		copy.resources.resize(mod.resources.size());
		copy.gates = mod.clean_gates;
		// Not known before the first [Present] a Mod was drawn in. Zero is where all of WWMI's start:
		copy.gates.resize(mod.gates.size(), 0.0f);
	}
	return copy;
}

void ExchangeGates(Mod &mod, Copy &copy)
{
	for (size_t i = 0; i < mod.gates.size(); i++)
		std::swap(mod.gates[i]->fval, copy.gates[i]);
}

void ExchangeAll(Mod &mod, Copy &copy)
{
	for (size_t i = 0; i < mod.resources.size(); i++)
		copy.resources[i].Exchange(*mod.resources[i].resource);
}

void *Enter(Mod &mod, unsigned copy, unsigned reads)
{
	if (!copy && !reads)
		return nullptr;

	if (copy)
		CopyOf(mod, copy);
	if (reads)
		CopyOf(mod, reads);

	for (size_t i = 0; i < mod.resources.size(); i++) {
		unsigned with = mod.resources[i].merged_into ? copy : reads;
		// Nothing was merged for that copy yet. The first copy's skeleton is what it is drawn with until the next frame,
		// instead of the game's own model:
		if (!mod.resources[i].merged_into && with && !mod.copies[with].resources[i].resource)
			with = 0;
		mod.exchanged[i] = with;
		if (with)
			mod.copies[with].resources[i].Exchange(*mod.resources[i].resource);
	}
	if (copy) {
		ExchangeGates(mod, mod.copies[copy]);
		mod.copies[copy].drawn = true;
	}
	mod.entered = true;
	mod.entered_copy = copy;
	return &mod;
}

void *EnterComponent(TextureOverride *override, CommandListState *state)
{
	Component *component = static_cast<Component*>(override->skeleton_component);
	Mod &mod = *component->mod;

	if (mode == DisplaySettings::Copies::OFF || mod.entered || !state->call_info
			|| state->mOrigContext1->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
		return nullptr;

	if (!mod.tracking && SameObject(mod.first_draws[component->index], state))
		return nullptr;

	const Bindings &bindings = CurrentBindings(state);
	if (!bindings.object)
		return nullptr;

	if (mod.drawn_frame != G->frame_no) {
		mod.drawn_frame = G->frame_no;
		drawn_mods.push_back(&mod);
	}

	if (!mod.tracking) {
		FirstDraw &first = mod.first_draws[component->index];
		if (first.frame != G->frame_no) {
			first.frame = G->frame_no;
			first.order = state->mHackerContext->GetDrawNumber();
			first.bindings = bindings;
			return nullptr;
		}
		if (!SecondCopy(mod, first, bindings))
			return nullptr;
		StartTracking(mod);
	}

	if (mod.frames.Frame() != G->frame_no) {
		SkelFrameEnd end;
		mod.frames.Begin(G->frame_no, end);
		if (end.went_off)
			LogInfoW(L"Skeleton copies: the objects of this character do not tell its copies apart, they share one: %ls\n", mod.ini_namespace.c_str());
	}
	if (mod.frames.Off())
		return nullptr;

	ID3D11RenderTargetView *target = nullptr;
	state->mOrigContext1->OMGetRenderTargets(1, &target, nullptr);
	if (target)
		target->Release();

	const SkelCopyPick pick = Assign(mod, component->index, bindings, !target);
	if (mod.frames.Current().size() > 1)
		mod.last_copies_frame = G->frame_no;
	return Enter(mod, pick.slot, pick.src);
}

void LeaveComponent(void *entered)
{
	Mod &mod = *static_cast<Mod*>(entered);

	for (size_t i = 0; i < mod.resources.size(); i++) {
		if (mod.exchanged[i])
			mod.copies[mod.exchanged[i]].resources[i].Exchange(*mod.resources[i].resource);
	}
	if (mod.entered_copy)
		ExchangeGates(mod, mod.copies[mod.entered_copy]);
	mod.entered = false;
}

// ------------------------------------------------- Frames and reloads -------------------------------------------------

// Every other copy's own [CommandListUpdateMergedSkeleton], which the Mod's [Present] ran for the first one.
void UpdateCopies(Mod &mod, HackerDevice *device, HackerContext *context)
{
	for (size_t i = 1; i < mod.copies.size(); i++) {
		Copy &copy = mod.copies[i];
		if (!copy.drawn)
			continue;
		copy.drawn = false;

		bool merged = false;
		for (size_t r = 0; r < mod.resources.size(); r++)
			merged = merged || (mod.resources[r].merged_into && copy.resources[r].resource);
		if (!merged) {
			copy.gates = mod.clean_gates;
			continue;
		}

		ExchangeAll(mod, copy);
		ExchangeGates(mod, copy);
		RunCommandList(device, context, &mod.update->command_list, nullptr, false);
		RunCommandList(device, context, &mod.update->post_command_list, nullptr, true);
		ExchangeGates(mod, copy);
		ExchangeAll(mod, copy);
	}
}

// One copy has been alone for a while. Whichever skeleton it was on becomes the ini's, and the others are freed.
void StopTracking(Mod &mod)
{
	const auto &last = mod.frames.Current();
	if (last.size() == 1 && last[0].slot && last[0].slot < mod.copies.size()
			&& mod.copies[last[0].slot].resources.size() == mod.resources.size())
		ExchangeAll(mod, mod.copies[last[0].slot]);

	mod.copies.clear();
	mod.frames = SkelCopyFrames();
	mod.tracking = false;
	LogInfoW(L"Skeleton copies: one copy left, back to the skeleton of the ini: %ls\n", mod.ini_namespace.c_str());

	for (auto &other : mods) {
		if (other->tracking)
			return;
	}
	StopFollowing();
}

// The name a section or variable has in its namespace, and that namespace in lower case.
std::wstring_view TailOf(std::wstring_view name)
{
	return name.substr(name.rfind(L'\\') + 1);
}
bool NamespaceOf(const std::wstring &name, std::wstring *ini_namespace)
{
	size_t first = name.find(L'\\'), last = name.rfind(L'\\');
	if (first == std::wstring::npos || first == last)
		return false;

	ini_namespace->assign(name, first + 1, last - first - 1);
	lower_text(ini_namespace);
	return true;
}

bool IsMergeGate(std::wstring_view name)
{
	return name.starts_with(L"merge_status_id") || name.starts_with(L"state_id");
}

// Sections of one range of the original mesh are one component, whichever shader or priority they are for.
std::wstring RangeOf(const TextureOverride &override)
{
	std::wstring range;
	for (const FuzzyMatch *match : {&override.match_first_index, &override.match_index_count, &override.match_first_vertex, &override.match_vertex_count})
		range += std::to_wstring((int)match->op) + L":" + std::to_wstring(match->val) + L",";
	return range;
}

void Build()
{
	std::unordered_map<std::wstring, Mod*> by_namespace;
	std::unordered_map<Mod*, std::unordered_map<std::wstring, int>> ranges;
	std::wstring ini_namespace;

	for (auto &mod : mods)
		mod->tracking = false;
	mods.clear();
	drawn_mods.clear();
	StopFollowing();
	if (mode == DisplaySettings::Copies::OFF)
		return;

	// The names of resources and variables are in lower case. There are thousands of them and of sections,
	// so what they are called is asked first and whose they are only after that.
	for (auto &entry : customResources) {
		if (TailOf(entry.first) != L"mergedskeletonrw" || !NamespaceOf(entry.first, &ini_namespace))
			continue;
		auto update = explicitCommandListSections.find(L"commandlist\\" + ini_namespace + L"\\updatemergedskeleton");
		if (update == explicitCommandListSections.end())
			continue;
		auto mod = std::make_unique<Mod>();
		mod->ini_namespace = ini_namespace;
		mod->update = &update->second;
		by_namespace[ini_namespace] = mod.get();
		mods.push_back(std::move(mod));
	}
	if (mods.empty())
		return;

	auto find = [&](const std::wstring &name) -> Mod* {
		if (!NamespaceOf(name, &ini_namespace))
			return nullptr;
		auto i = by_namespace.find(ini_namespace);
		return i == by_namespace.end() ? nullptr : i->second;
	};

	for (auto &entry : customResources) {
		const std::wstring_view tail = TailOf(entry.first);
		const bool merged_into = tail == L"mergedskeletonrw" || tail == L"extramergedskeletonrw";
		if (!merged_into && tail != L"mergedskeleton" && tail != L"extramergedskeleton"
				&& !tail.starts_with(L"remappedskeletoncomponent") && !tail.starts_with(L"extraremappedskeletoncomponent"))
			continue;
		if (Mod *mod = find(entry.first))
			mod->resources.push_back({&entry.second, merged_into});
	}
	for (auto &entry : command_list_globals) {
		if (!IsMergeGate(TailOf(entry.first)))
			continue;
		if (Mod *mod = find(entry.first))
			mod->gates.push_back(&entry.second);
	}
	for (auto &entry : G->mTextureOverrideMap) {
		for (TextureOverride &override : entry.second) {
			const bool bones = override.filter_index == BONE_DATA_FILTER_INDEX;
			const bool component = override.has_draw_context_match && !override.command_list.commands.empty();
			Mod *mod = bones || component ? find(override.ini_section) : nullptr;
			if (!mod)
				continue;
			if (bones)
				mod->bone_hash = entry.first;
			if (!component)
				continue;

			auto &indices = ranges[mod];
			auto range = indices.try_emplace(RangeOf(override), (int)indices.size());
			mod->components.push_back(std::make_unique<Component>(Component{mod, range.first->second}));
			override.skeleton_component = mod->components.back().get();
			for (CommandListVariable &variable : override.command_list.static_vars) {
				if (IsMergeGate(variable.name.substr(variable.name.starts_with(L"$"))))
					mod->gates.push_back(&variable);
			}
		}
	}
	for (auto &mod : mods) {
		mod->first_draws.resize(ranges[mod.get()].size());
		mod->exchanged.resize(mod->resources.size());
	}
	LogInfo("Skeleton copies: %Iu Mods merge a skeleton\n", mods.size());
}

} // namespace

void OnConfigLoaded(DisplaySettings::Copies new_mode)
{
	mode = new_mode;
	Build();
}

void OnPresent(HackerDevice *device, HackerContext *context)
{
	for (Mod *mod : drawn_mods) {
		mod->clean_gates.resize(mod->gates.size());
		for (size_t i = 0; i < mod->gates.size(); i++)
			mod->clean_gates[i] = mod->gates[i]->fval;
		if (mod->tracking)
			UpdateCopies(*mod, device, context);
	}
	drawn_mods.clear();

	if (!following)
		return;
	for (auto &mod : mods) {
		if (mod->tracking && G->frame_no - mod->last_copies_frame > KEEP_FRAMES)
			StopTracking(*mod);
	}
	if (G->frame_no % KEEP_FRAMES == 0)
		ForgetOldCaptures();
}

void OnMap(ID3D11DeviceContext *context, ID3D11Resource *resource, UINT subresource, D3D11_MAP type, D3D11_MAPPED_SUBRESOURCE *mapped)
{
	if (type != D3D11_MAP_WRITE_DISCARD || subresource || !mapped->pData || context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
		return;
	const UINT width = BufferWidth(resource);

	std::lock_guard lock(capture_mutex);
	if (!following || !WantsWidth(width) || mapped_buffers.contains(resource))
		return;

	Scratch scratch;
	auto spare = std::find_if(spare_buffers.begin(), spare_buffers.end(), [&](const Scratch &s) { return s.width == width; });
	if (spare != spare_buffers.end()) {
		scratch = std::move(*spare);
		*spare = std::move(spare_buffers.back());
		spare_buffers.pop_back();
	} else {
		scratch.storage = std::make_unique<uint8_t[]>(width + 64);
		scratch.data = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(scratch.storage.get()) + 63) & ~(uintptr_t)63);
		scratch.width = width;
	}
	scratch.target = mapped->pData;
	mapped->pData = scratch.data;
	mapped_buffers[resource] = std::move(scratch);
}

void OnUnmap(ID3D11DeviceContext *context, ID3D11Resource *resource, UINT subresource)
{
	if (context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
		return;

	std::lock_guard lock(capture_mutex);
	auto i = mapped_buffers.find(resource);
	if (subresource || i == mapped_buffers.end())
		return;

	Scratch &scratch = i->second;
	memcpy(scratch.target, scratch.data, scratch.width);
	if (following) {
		Capture(resource, scratch.data, scratch.width);
		spare_buffers.push_back(std::move(scratch));
	}
	mapped_buffers.erase(i);
	UpdateCapturing();
}

void OnWrite(ID3D11Resource *resource, const void *data)
{
	if (!data)
		return;
	const UINT width = BufferWidth(resource);

	std::lock_guard lock(capture_mutex);
	if (following && WantsWidth(width))
		Capture(resource, data, width);
}

static const bool hooked = [] {
	engine_hooks.enter_component = EnterComponent;
	engine_hooks.leave_component = LeaveComponent;
	return true;
}();

} // namespace Mira::SkeletonCopies
