// Two copies of a character under one Mod made by the WWMI template: each has to be drawn with its own bones.
#include "scene.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

using namespace scene;

namespace {

constexpr UINT TILE = 8, COPIES = 3, COMPONENTS = 2, BONES = 2;
constexpr UINT BONE_BYTES = 256 * 48, OBJECT_BYTES = 1024;

struct Position { float x, y, modded; };

// A tile per copy and component. What it shows is the translation of the bone its vertices follow:
const char VERTEX_SHADER[] = R"(
cbuffer Object : register(b2) { float4 Object[64]; }
#ifdef PREVIOUS
cbuffer Special : register(b3) { float4 Special[768]; }
#endif
cbuffer Bones : register(b4) { float4 Bones[768]; }
struct Out { float4 position : SV_Position; float4 bone : COLOR0; };
Out main(float3 position : POSITION, uint4 bone : BLENDINDICES)
{
	Out o;
	o.position = float4((position.x + Object[4].x) / 24.0 * 2 - 1, 1 - position.y * 2, 0.5, 1);
	o.bone = float4(Bones[bone.x * 3].w, Bones[bone.x * 3 + 1].w, position.z, 1);
#ifdef PREVIOUS
	o.bone.y = Special[bone.x * 3].w;
#endif
	return o;
}
)";
const char PIXEL_SHADER[] = "float4 main(float4 p : SV_Position, float4 bone : COLOR0) : SV_Target { return bone; }";

float bone_value(unsigned copy, unsigned component, unsigned bone, unsigned frame)
{
	return 1000.0f * (copy + 1) + 100.0f * component + 10.0f * bone + (frame % 1000) / 128.0f;
}

struct Character {
	Game &game;
	ComPtr<ID3D11VertexShader> shader, special_shader;
	ComPtr<ID3D11PixelShader> pixel;
	ComPtr<ID3D11InputLayout> layout;
	ComPtr<ID3D11Buffer> positions, blend, indices;
	ComPtr<ID3D11Texture2D> target;
	ComPtr<ID3D11RenderTargetView> target_view;
	std::vector<ComPtr<ID3D11Buffer>> bones, objects;
	size_t next_bones = 0, next_object = 0;
	std::vector<float> bone_data = std::vector<float>(BONE_BYTES / 4);
	std::vector<float> object_data = std::vector<float>(OBJECT_BYTES / 4);
	UINT position_bytes;

	explicit Character(Game &game) : game(game) {}

	static std::vector<Position> quads(float modded)
	{
		std::vector<Position> out;
		for (UINT c = 0; c < COMPONENTS; c++) {
			float x = (float)c;
			out.insert(out.end(), {{x, 0, modded}, {x + 1, 0, modded}, {x, 1, modded}, {x + 1, 1, modded}});
		}
		return out;
	}
	static std::vector<uint16_t> quad_indices()
	{
		std::vector<uint16_t> out;
		for (UINT c = 0; c < COMPONENTS; c++) {
			for (UINT i : {0, 1, 2, 2, 1, 3})
				out.push_back((uint16_t)(c * 4 + i));
		}
		return out;
	}
	static D3D11_BUFFER_DESC position_desc() { return {COMPONENTS * 4 * sizeof(Position), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER}; }
	static D3D11_BUFFER_DESC bone_desc() { return {BONE_BYTES, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE}; }

	void create()
	{
		ComPtr<ID3DBlob> code;
		shader = game.vertex_shader(VERTEX_SHADER, &code);
		special_shader = game.vertex_shader((std::string("#define PREVIOUS\n") + VERTEX_SHADER).c_str());
		pixel = game.pixel_shader(PIXEL_SHADER);
		const D3D11_INPUT_ELEMENT_DESC elements[] = {
			{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
			{"BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 4, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
		};
		EXPECT_HR(game.device->CreateInputLayout(elements, 2, code->GetBufferPointer(), code->GetBufferSize(), &layout));

		auto p = quads(0);
		positions = game.buffer((UINT)(p.size() * sizeof(p[0])), D3D11_BIND_VERTEX_BUFFER, p.data());
		std::vector<uint32_t> b(p.size(), 0);
		blend = game.buffer((UINT)(b.size() * 4), D3D11_BIND_VERTEX_BUFFER, b.data());
		auto i = quad_indices();
		indices = game.buffer((UINT)(i.size() * 2), D3D11_BIND_INDEX_BUFFER, i.data());
		target = game.target(24 * TILE, TILE, DXGI_FORMAT_R32G32B32A32_FLOAT, &target_view);

		// The game takes its constant buffers from a pool, so their addresses say nothing across frames:
		for (int n = 0; n < 23; n++)
			bones.push_back(game.buffer(BONE_BYTES, D3D11_BIND_CONSTANT_BUFFER, nullptr, true));
		for (int n = 0; n < 11; n++)
			objects.push_back(game.buffer(OBJECT_BYTES, D3D11_BIND_CONSTANT_BUFFER, nullptr, true));
	}

	void draw(const std::vector<unsigned> &copies, unsigned passes = 1)
	{
		struct Uploaded { ID3D11Buffer *object, *bones[COMPONENTS], *special[COMPONENTS]; };
		std::vector<Uploaded> uploaded;
		ID3D11DeviceContext *context = game.context.Get();

		for (unsigned copy : copies) {
			Uploaded u;
			for (UINT c = 0; c < COMPONENTS; c++) {
				for (int special = 0; special < 2; special++) {
					for (UINT b = 0; b < BONES; b++) {
						bone_data[b * 12 + 3] = bone_value(copy, c, b, game.frame) + (special ? 0.5f : 0.0f);
						bone_data[b * 12 + 7] = -bone_value(copy, c, b, game.frame);
					}
					ID3D11Buffer *buffer = bones[next_bones++ % bones.size()].Get();
					game.fill(buffer, bone_data.data(), BONE_BYTES);
					(special ? u.special : u.bones)[c] = buffer;
				}
			}
			object_data[12] = copy * 50.0f + std::sin(game.frame * 0.05f);
			object_data[16] = (float)(copy * COMPONENTS);
			u.object = objects[next_object++ % objects.size()].Get();
			game.fill(u.object, object_data.data(), OBJECT_BYTES);
			uploaded.push_back(u);
		}

		const float clear[4] = {};
		context->ClearRenderTargetView(target_view.Get(), clear);
		const D3D11_VIEWPORT viewport = {0, 0, 24.0f * TILE, (float)TILE, 0, 1};
		context->RSSetViewports(1, &viewport);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->IASetInputLayout(layout.Get());
		context->IASetIndexBuffer(indices.Get(), DXGI_FORMAT_R16_UINT, 0);
		const UINT position_stride = sizeof(Position), blend_stride = 4, zero = 0;

		// A depth pass without a target, then the picture, whose shader also reads the special skeleton:
		for (unsigned pass = 0; pass < 1 + passes; pass++) {
			context->OMSetRenderTargets(1, pass ? target_view.GetAddressOf() : std::vector<ID3D11RenderTargetView*>{nullptr}.data(), nullptr);
			context->VSSetShader(pass ? special_shader.Get() : shader.Get(), nullptr, 0);
			context->PSSetShader(pass ? pixel.Get() : nullptr, nullptr, 0);
			for (const Uploaded &u : uploaded) {
				for (UINT c = 0; c < COMPONENTS; c++) {
					ID3D11Buffer *slots[] = {u.object, pass ? u.special[c] : nullptr, u.bones[c]};
					context->IASetVertexBuffers(0, 1, positions.GetAddressOf(), &position_stride, &zero);
					context->IASetVertexBuffers(4, 1, blend.GetAddressOf(), &blend_stride, &zero);
					context->VSSetConstantBuffers(2, 3, slots);
					context->DrawIndexed(6, c * 6, 0);
				}
			}
		}
	}

	// The two values in the tile of a copy's component, or zeros where nothing was drawn with the mesh of this Mod:
	std::pair<float, float> shown(const std::vector<float> &pixels, unsigned copy, unsigned component, float modded = 1) const
	{
		const float *pixel = &pixels[((TILE / 2) * 24 * TILE + (copy * COMPONENTS + component) * TILE + TILE / 2) * 4];
		return pixel[2] == modded ? std::pair(pixel[0], pixel[1]) : std::pair(0.0f, 0.0f);
	}
	std::vector<float> picture() const
	{
		auto bytes = game.read(target.Get(), 16);
		return std::vector<float>(reinterpret_cast<float*>(bytes.data()), reinterpret_cast<float*>(bytes.data() + bytes.size()));
	}
};

std::string hex(uint32_t value)
{
	char text[16];
	snprintf(text, sizeof(text), "%08x", value);
	return text;
}

// The sections of WWMI Tools' merged.ini.j2 that have to do with the skeleton. The picture tells the Mod by `mark`:
std::string mod_ini(float mark = 1)
{
	auto positions = Character::quads(0);
	const std::string mesh = hex(buffer_hash(Character::position_desc(), positions.data()));
	const std::string bones = hex(buffer_hash(Character::bone_desc()));

	std::string ini = R"([Constants]
global $mod_enabled = 1
global $object_detected = 0
global $merge_status_id = 0
global $merge_status_id_0 = 0
global $merge_status_id_1 = 0
[Present]
if $object_detected
	post $object_detected = 0
	run = CommandListUpdateMergedSkeleton
endif
[CommandListUpdateMergedSkeleton]
$merge_status_id_0 = 0
$merge_status_id_1 = 0
ResourceMergedSkeleton = copy ResourceMergedSkeletonRW
ResourceExtraMergedSkeleton = copy ResourceExtraMergedSkeletonRW
[TextureOverrideMarkBoneDataCB]
hash = )" + bones + R"(
match_priority = 0
filter_index = 3381.7777
[CommandListMergeSkeleton]
if $merge_status_id == 0
	if vs-cb4 == 3381.7777
		cs-cb8 = ref vs-cb4
		cs-u6 = ResourceMergedSkeletonRW
		$\WWMIv1\custom_mesh_scale = 1.00
		run = CustomShader\WWMIv1\SkeletonMerger
		$merge_status_id = 1
	endif
endif
if $merge_status_id == 1
	if vs-cb4 == 3381.7777 && vs-cb3 == 3381.7777
		cs-cb8 = ref vs-cb3
		cs-u6 = ResourceExtraMergedSkeletonRW
		$\WWMIv1\custom_mesh_scale = 1.00
		run = CustomShader\WWMIv1\SkeletonMerger
		$merge_status_id = 2
	endif
endif
[CommandListOverrideSharedResources]
ResourceBypassVB0 = ref vb0
vb0 = ResourcePositionBuffer
vb4 = ResourceBlendBuffer
if vs-cb4 == 3381.7777
	vs-cb4 = ref ResourceMergedSkeleton
	if vs-cb3 == 3381.7777
		vs-cb3 = ref ResourceExtraMergedSkeleton
	endif
elif vs-cb3 == 3381.7777
	vs-cb3 = ref ResourceMergedSkeleton
endif
)";
	for (int c = 0; c < 2; c++) {
		const std::string id = std::to_string(c);
		ini += "[TextureOverrideComponent" + id + "]\nhash = " + mesh + "\nmatch_first_index = " + std::to_string(c * 6) + R"(
match_index_count = 6
$object_detected = 1
if $mod_enabled
	if $merge_status_id_)" + id + R"( != 2
		$\WWMIv1\vg_offset = )" + std::to_string(c * 2) + R"(
		$\WWMIv1\vg_count = 2
		$merge_status_id = $merge_status_id_)" + id + R"(
		run = CommandListMergeSkeleton
		$merge_status_id_)" + id + R"( = $merge_status_id
	endif
	if ResourceMergedSkeleton !== null
		handling = skip
		CheckTextureOverride = vs-cb3
		CheckTextureOverride = vs-cb4
		run = CommandListOverrideSharedResources
		drawindexed = 6, )" + std::to_string(c * 6) + R"(, 0
		vb0 = ref ResourceBypassVB0
	endif
endif
)";
	}

	// The mesh of a Mod is not bound to the bones of the component it is drawn for. This one uses the other's:
	auto modded = Character::quads(mark);
	ini += "[ResourceBypassVB0]\n[ResourceMergedSkeleton]\n[ResourceExtraMergedSkeleton]\n[ResourceMergedSkeletonRW]\ntype = RWBuffer\nformat = R32G32B32A32_FLOAT\narray = 768\n"
		"[ResourceExtraMergedSkeletonRW]\ntype = RWBuffer\nformat = R32G32B32A32_FLOAT\narray = 768\n"
		"[ResourcePositionBuffer]\ntype = Buffer\nformat = R32G32B32_FLOAT\nstride = 12\ndata = R32_FLOAT";
	for (const Position &p : modded)
		ini += " " + std::to_string(p.x) + " " + std::to_string(p.y) + " " + std::to_string(p.modded);
	ini += "\n[ResourceBlendBuffer]\ntype = Buffer\nformat = R8G8B8A8_UINT\nstride = 4\ndata = R8_UINT";
	for (int v = 0; v < 8; v++)
		ini += v < 4 ? " 3 0 0 0" : " 0 0 0 0";
	return ini + "\n";
}

// The bone of the Mod's mesh for a component: component 0 follows bone 1 of component 1, component 1 bone 0 of component 0.
float expected(unsigned copy, unsigned component, unsigned frame)
{
	return component ? bone_value(copy, 0, 0, frame) : bone_value(copy, 1, 1, frame);
}

struct Tally {
	unsigned right = 0, wrong = 0, vanilla = 0;
};

Tally look(const Character &character, const std::vector<unsigned> &copies, float modded = 1)
{
	Tally tally;
	const auto pixels = character.picture();
	for (unsigned copy : copies) {
		for (unsigned c = 0; c < COMPONENTS; c++) {
			// Merged in the frame before, as WWMI does it:
			const float want = expected(copy, c, character.game.frame - 1);
			const auto [regular, special] = character.shown(pixels, copy, c, modded);
			if (!regular)
				tally.vanilla++;
			else if (std::abs(regular - want) < 0.001f && std::abs(special - want - 0.5f) < 0.001f)
				tally.right++;
			else
				tally.wrong++;
		}
	}
	return tally;
}

} // namespace

SCENE_CASE(skeleton_copies)
{
	game.start(mod_ini());
	Character character(game);
	character.create();
	std::mt19937 random(7);
	game.warm_up([&] { character.draw({0}); });

	struct Phase { const char *what; std::vector<unsigned> copies; unsigned frames; };
	const Phase phases[] = {
		{"one", {0}, 60}, {"two", {0, 1}, 200}, {"three", {0, 1, 2}, 100}, {"the second alone", {1}, 400},
		{"two again", {0, 1}, 100}, {"none", {}, 300}, {"the first alone", {0}, 60}, {"two once more", {0, 2}, 60},
	};
	for (const Phase &phase : phases) {
		Tally settled, all;
		for (unsigned f = 0; f < phase.frames; f++) {
			std::vector<unsigned> order = phase.copies;
			// Not at the change itself, where the first one drawn takes over the skeleton at hand:
			if (f > 2)
				std::shuffle(order.begin(), order.end(), random);
			character.draw(order);
			Tally tally = look(character, order);
			all.wrong += tally.wrong;
			if (f >= 2) {
				settled.right += tally.right;
				settled.wrong += tally.wrong;
				settled.vanilla += tally.vanilla;
			}
			game.present();
		}
		printf("  %-16s right %4u, wrong %4u, not the Mod's %4u; wrong in the first two frames %u\n", phase.what, settled.right, settled.wrong, settled.vanilla, all.wrong - settled.wrong);
		check(!settled.wrong && !settled.vanilla, "%s: a copy is not drawn with its own bones", phase.what);
	}

	const std::string log = game.log();
	check(log.find("each gets its own merged skeleton") != std::string::npos && log.find("one copy left") != std::string::npos, "the log tells");
}

SCENE_CASE(skeleton_copies_off)
{
	game.start(mod_ini(), "[skeleton]\ncopies = off\n");
	Character character(game);
	character.create();
	game.warm_up([&] { character.draw({0}); });
	Tally total;
	for (unsigned f = 0; f < 60; f++) {
		character.draw({0, 1});
		Tally tally = look(character, {0, 1});
		total.right += tally.right;
		total.wrong += tally.wrong;
		game.present();
	}
	printf("  right %u, wrong %u\n", total.right, total.wrong);
	check(total.wrong > 0, "off mixes the copies as the ini does by itself");
	check(game.log().find("Skeleton copies") == std::string::npos, "off does nothing");
}

// One Mod for another on the same character while it is on screen, with the framework's own shader for the skeletons. No
// frame has the game's model, and none the bones of another frame, also of a Mod that was off for a while.
SCENE_CASE(switch_skeletons)
{
	const std::string other = mod_ini(2);
	game.add_file("Mods/Other/mod.ini", std::vector<uint8_t>(other.begin(), other.end()));
	game.start(mod_ini());
	Character character(game);
	character.create();
	game.warm_up([&] { character.draw({0}); });

	float shown = 0; // the Mod that was there last
	Tally all;
	unsigned changes = 0;
	const auto frame = [&] {
		character.draw({0});
		const Tally first = look(character, {0}, 1), second = look(character, {0}, 2);
		all.right += first.right + second.right;
		all.wrong += first.wrong + second.wrong;
		all.vanilla += first.right + second.right != COMPONENTS;
		const float now = second.right ? 2.0f : 1.0f;
		changes += shown && now != shown;
		shown = now;
		game.present();
	};
	const auto ask = [&](const std::string &command) {
		const std::string reply = game.ask(command, frame);
		check(reply.find("\"ok\":true") != std::string::npos, "%s: %s", command.c_str(), reply.c_str());
		return reply;
	};
	const auto number = [](const std::string &text, const char *mark) { return std::stoi(text.substr(text.find(mark) + strlen(mark))); };

	const std::string packs = ask("pack");
	int generation = number(packs, "\"generation\":");
	const int test = packs.find("Mods\\\\Test") > packs.find("Mods\\\\Other") ? 1 : 0;
	for (int i = 0; i < 30; i++) {
		const int on = i & 1 ? 1 - test : test;
		const std::string word = i ? "pack enable " + std::to_string(generation) + " " + std::to_string(on) + " disable " + std::to_string(1 - on)
			: "pack disable " + std::to_string(generation) + " " + std::to_string(1 - on);
		if (i == 1)
			all = {}, changes = 0;
		generation = number(ask(word), "\"generation\":");
		for (int f = 0; f < i % 9 + 1; f++)
			frame();
		check(shown == (on == test ? 1 : 2), "the Mod that was asked for is there");
	}
	printf("  right %u, wrong %u, frames without a Mod %u, changes %u\n", all.right, all.wrong, all.vanilla, changes);
	check(!all.wrong && !all.vanilla && changes == 29, "every frame has one of the Mods with the bones it should have");
}

// The processor time of modded draws while one copy is on screen. Compare runtimes with it, see run.ps1.
SCENE_CASE(skeleton_cost)
{
	game.start(mod_ini());
	Character character(game);
	character.create();
	game.warm_up([&] { character.draw({0}); });

	LARGE_INTEGER frequency, start, end;
	QueryPerformanceFrequency(&frequency);
	std::vector<double> times;
	for (unsigned f = 0; f < 600; f++) {
		QueryPerformanceCounter(&start);
		character.draw({0}, 200);
		QueryPerformanceCounter(&end);
		times.push_back((double)(end.QuadPart - start.QuadPart) * 1e9 / frequency.QuadPart / (201 * COMPONENTS));
		game.present();
	}
	std::sort(times.begin(), times.end());
	printf("  ns per modded draw: median %.0f, 10%% %.0f\n", times[times.size() / 2], times[times.size() / 10]);
}
