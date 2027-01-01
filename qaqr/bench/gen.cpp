// Writes a set of scripts of our own in the shape the framework's public templates give them, for bench.exe.
//   gen.exe <directory> <framework Core directory> key=value...
#define NOMINMAX
#include <windows.h>
#include <cstdarg>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>
#include "scene.h"
namespace fs = std::filesystem;

static std::map<std::string, int> o = {
	{ "outfits", 1 }, { "toggles", 6 }, { "math", 30 }, { "keys", 6 }, { "extra", 20 }, { "hunting", 0 }, { "log", 0 }, { "mods", 40 },
	{ "chars", 40 }, { "vis", 3 }, { "comps", 8 }, { "texs", 4 }, { "bgvb", 200 }, { "vs", 60 }, { "ps", 40 }, { "semantics", 0 }, { "never", 200 }, { "enabled", 1 },
};

struct Ini {
	std::ofstream f;
	Ini(const fs::path &p) : f(p, std::ios::binary | std::ios::trunc) {}
	void operator()(const char *fmt, ...)
	{
		char s[4000];
		va_list ap; va_start(ap, fmt); vsprintf_s(s, fmt, ap); va_end(ap);
		f << s << "\n";
	}
};

static void WriteFile(const fs::path &p, const std::vector<uint8_t> &data) { std::ofstream(p, std::ios::binary).write((const char*)data.data(), data.size()); }
static void WriteDds(const fs::path &p, int seed)
{
	std::vector<uint8_t> v(128 + 64);
	DWORD *h = (DWORD*)v.data();
	h[0] = 0x20534444; h[1] = 124; h[2] = 0x1007; h[3] = 4; h[4] = 4; h[5] = 16; h[7] = 1; h[19] = 32; h[20] = 0x41; h[22] = 32;
	h[23] = 0xff; h[24] = 0xff00; h[25] = 0xff0000; h[26] = 0xff000000; h[27] = 0x1000;
	auto px = SeededBytes(seed, 64);
	std::copy(px.begin(), px.end(), v.begin() + 128);
	WriteFile(p, v);
}

static void Mod(const fs::path &root, const Scene &s, int m)
{
	int c = m % s.chars, outfit = m / s.chars;
	fs::path dir = root / "Mods" / ("Set" + std::to_string(m % 7)) / ("Mod" + std::to_string(m));
	fs::create_directories(dir / "Meshes"); fs::create_directories(dir / "Textures");
	int total = ComponentFirst(s.comps);
	std::vector<uint8_t> index(total * 4), position(1000 * 12), color(1000 * 4), remap(512 * 2);
	for (int i = 0; i < total; i++) ((uint32_t*)index.data())[i] = (i * 53 + m) % 1000;
	auto noise = SeededBytes(m + 7, position.size());
	for (int i = 0; i < 3000; i++) ((float*)position.data())[i] = noise[i] / 255.0f;
	color = SeededBytes(m + 9, color.size());
	WriteFile(dir / "Meshes/Index.buf", index); WriteFile(dir / "Meshes/Position.buf", position); WriteFile(dir / "Meshes/Color.buf", color);
	for (int t = 0; t < s.texs; t++) WriteDds(dir / "Textures" / ("Part" + std::to_string(t) + ".dds"), m * 16 + t);

	Ini w(dir / "mod.ini");
	w("; Generated for the bench");
	w("[Constants]");
	w("global $required_wwmi_version = 0.70");
	w("global $object_guid = %d", 100000 + m);
	w("global $export_scale = 1.00");
	w("global $mesh_vertex_count = 1000");
	w("global $mod_id = -1000");
	w("global $state_id = 0");
	w("global $mod_enabled = 0");
	w("global $object_detected = 0");
	w("global $menu_open = 0");
	w("global $menu_x = 0.1");
	w("global $phase = 0");
	for (int t = 0; t < o["toggles"]; t++) w("global persist $part_%d = %d", t, t % 2);
	for (int t = 0; t < o["toggles"]; t++) w("global $slide_%d = 0.5", t);
	w("");
	w("[Present]");
	w("if $object_detected");
	w("    if $mod_enabled");
	w("        post $object_detected = 0");
	w("        run = CommandListUpdateMergedSkeleton");
	w("        run = CommandListUpdateState");
	w("    else");
	w("        if $mod_id == -1000");
	w("            run = CommandListRegisterMod");
	w("        endif");
	w("    endif");
	w("endif");
	w("");
	w("[CommandListRegisterMod]");
	w("$\\WWMIv1\\required_wwmi_version = $required_wwmi_version");
	w("$\\WWMIv1\\object_guid = $object_guid");
	w("Resource\\WWMIv1\\ModName = ref ResourceModName");
	w("run = CommandList\\WWMIv1\\RegisterMod");
	w("$mod_id = $\\WWMIv1\\mod_id");
	w("if $mod_id >= 0");
	w("    $mod_enabled = %d", outfit < o["enabled"] ? 1 : 0);
	w("endif");
	w("");
	w("[CommandListUpdateMergedSkeleton]");
	w("if $state_id\n    $state_id = 0\nelse\n    $state_id = 1\nendif");
	w("ResourceMergedSkeleton = copy ResourceMergedSkeletonRW");
	w("ResourceExtraMergedSkeleton = copy ResourceExtraMergedSkeletonRW");
	w("");
	w("[CommandListUpdateState]");
	w("local $a = 0");
	w("local $b = 1");
	for (int i = 0; i < o["math"]; i++) {
		switch (i % 6) {
			case 0: w("$phase = ($phase + 0.25) %% 16"); break;
			case 1: w("$a = $slide_%d * 2.0 - 1.0 + $phase / 16", i % o["toggles"]); break;
			case 2: w("if $part_%d == 1 && $a > 0.25\n    $b = $b * 0.5 + $a\nelse if $part_%d == 0 && ($a < -0.5 || $phase >= 8)\n    $b = $b - 0.125\nelse\n    $b = $b + 0.0625\nendif", i % o["toggles"], i % o["toggles"]); break;
			case 3: w("$slide_%d = $slide_%d + ($part_%d - $slide_%d) * 0.1", i % o["toggles"], i % o["toggles"], i % o["toggles"], i % o["toggles"]); break;
			case 4: w("if $menu_open\n    $menu_x = cursor_x\nendif"); break;
			case 5: w("x%d = $b + $a", 10 + i % 4); break;
		}
	}
	w("");
	for (int k = 0; k < o["keys"]; k++) {
		w("[KeyPart%d]", k);
		w("condition = $object_detected == 1");
		w("key = no_modifiers %c", 'A' + (k + m) % 26);
		w("type = cycle");
		w("$part_%d = 0, 1%s", k % o["toggles"], k % 3 == 2 ? ", 2" : "");
		w("");
	}
	w("[TextureOverrideMarkBoneDataCB]");
	w("hash = %08x", 0xf02baf77 + c);
	w("match_priority = 0");
	w("filter_index = 3381.7777");
	w("");
	w("[CommandListMergeSkeleton]");
	w("$\\WWMIv1\\custom_mesh_scale = $export_scale");
	w("cs-cb8 = ref vs-cb4");
	w("cs-u6 = ResourceMergedSkeletonRW");
	w("run = CustomShader\\WWMIv1\\SkeletonMerger");
	w("cs-cb8 = ref vs-cb3");
	w("cs-u6 = ResourceExtraMergedSkeletonRW");
	w("run = CustomShader\\WWMIv1\\SkeletonMerger");
	w("");
	w("[CommandListOverrideSharedResources]");
	w("ResourceBypassVB0 = ref vb0");
	w("ib = ResourceIndexBuffer");
	w("vb0 = ResourcePositionBuffer");
	w("vb1 = ResourceColorBuffer");
	w("vs-cb3 = ResourceExtraMergedSkeleton");
	w("vs-cb4 = ResourceMergedSkeleton");
	w("if vs-cb3 == 3381.7777\n    vs-cb3 = ResourceExtraMergedSkeleton\nendif");
	w("if vs-cb4 == 3381.7777\n    vs-cb4 = ResourceMergedSkeleton\nendif");
	w("");
	w("[CommandListCleanupSharedResources]");
	w("vb0 = ref ResourceBypassVB0");
	w("");
	w("[CommandListTriggerResourceOverrides]");
	for (int t = 0; t < 8; t++) w("CheckTextureOverride = ps-t%d", t);
	w("");
	w("[CommandListSetTextures]");
	for (int t = 0; t < s.texs; t++) w("ps-t%d = ref ResourcePart%d", t, t);
	w("");
	int first = 0;
	for (int k = 0; k < s.comps; k++) {
		int count = ComponentCount(k);
		w("[TextureOverrideComponent%d]", k);
		w("hash = %08x", CharHash(c));
		w("match_first_index = %d", ComponentFirst(k));
		w("match_index_count = %d", count);
		w("$object_detected = 1");
		w("if $mod_enabled");
		w("    local $state_id_%d", k);
		w("    if $state_id_%d != $state_id", k);
		w("        $state_id_%d = $state_id", k);
		w("        $\\WWMIv1\\vg_offset = %d", k * 32);
		w("        $\\WWMIv1\\vg_count = 32");
		w("        run = CommandListMergeSkeleton");
		w("    endif");
		w("    if ResourceMergedSkeleton !== null");
		w("        handling = skip");
		w("        run = CommandListTriggerResourceOverrides");
		w("        run = CommandListOverrideSharedResources");
		if (k % 2) w("        run = CommandListSetTextures");
		w("        ; Part of the mesh each toggle shows");
		int third = count / 3;
		w("        drawindexed = %d, %d, 0", third, first);
		w("        if $part_%d == 0\n            drawindexed = %d, %d, 0\n        else if $part_%d == 1\n            drawindexed = %d, %d, 0\n        else\n            ps-t1 = ref ResourcePart0\n            drawindexed = %d, %d, 0\n        endif",
			k % o["toggles"], third, first + third, k % o["toggles"], third, first + 2 * third, third, first + third);
		w("        if $part_%d && $slide_%d > 0.2\n            drawindexed = %d, %d, 0\n        endif", (k + 1) % o["toggles"], (k + 2) % o["toggles"], third / 3 * 3, first);
		w("        run = CommandListCleanupSharedResources");
		w("    endif");
		w("endif");
		w("");
		first += count;
	}
	for (int t = 0; t < s.texs; t++) {
		w("[TextureOverridePart%d]", t);
		w("hash = %08x", TextureHash(TextureSeed(c, t)));
		w("match_priority = 0");
		w("if $object_detected && $mod_enabled\n    this = ref ResourcePart%d\nendif", t);
		w("");
	}
	w("[TextureOverrideShapeKeyOffsets]");
	w("hash = %08x", 0x11110000 + c);
	w("override_byte_stride = 16");
	w("$object_detected = 1");
	w("");
	// Sections a library is full of and this scene never reaches:
	for (int i = 0; i < o["extra"]; i++) {
		w("[TextureOverrideLater%d]", i);
		w("hash = %08x", 0x20000000 + m * 256 + i);
		w("match_priority = %d", i % 5);
		w("if $part_%d == %d\n    this = ref ResourcePart%d\nelse if $part_%d == %d\n    this = ResourcePart%d\nendif", i % o["toggles"], i % 3, i % s.texs, i % o["toggles"], i % 3 + 1, (i + 1) % s.texs);
		w("");
	}
	w("[ResourceModName]\ntype = Buffer\ndata = \"Bench %d\"", m);
	w("[ResourceBypassVB0]");
	w("[ResourceIndexBuffer]\ntype = Buffer\nformat = DXGI_FORMAT_R32_UINT\nstride = 4\nfilename = Meshes/Index.buf");
	w("[ResourcePositionBuffer]\ntype = Buffer\nformat = DXGI_FORMAT_R32G32B32_FLOAT\nstride = 12\nfilename = Meshes/Position.buf");
	w("[ResourceColorBuffer]\ntype = Buffer\nformat = DXGI_FORMAT_R8G8B8A8_UNORM\nstride = 4\nfilename = Meshes/Color.buf");
	w("[ResourceMergedSkeleton]");
	w("[ResourceMergedSkeletonRW]\ntype = RWBuffer\nformat = R32G32B32A32_FLOAT\narray = 768");
	w("[ResourceExtraMergedSkeleton]");
	w("[ResourceExtraMergedSkeletonRW]\ntype = RWBuffer\nformat = R32G32B32A32_FLOAT\narray = 768");
	for (int t = 0; t < s.texs; t++) w("[ResourcePart%d]\nfilename = Textures/Part%d.dds", t, t);
}

// Every operator and most of the targets, read back through the variable channel. All values here are ours.
static void Semantics(const fs::path &root, const Scene &s)
{
	fs::create_directories(root / "Mods" / "Semantics");
	WriteDds(root / "Mods/Semantics/a.dds", 1); WriteDds(root / "Mods/Semantics/b.dds", 2);
	std::vector<uint8_t> buf(256); for (int i = 0; i < 64; i++) ((float*)buf.data())[i] = i * 1.5f - 7;
	WriteFile(root / "Mods/Semantics/v.buf", buf);
	Ini w(root / "Mods/Semantics/semantics.ini");
	Ini channel(root / "activity.ini");
	std::vector<std::string> present, at_draw, at_compute;
	int n = 0;
	std::vector<std::string> names;
	auto value = [&](std::vector<std::string> &list, const std::string &expr) { std::string v = "$v" + std::to_string(n++); names.push_back(v); list.push_back(v + " = " + expr); };

	std::vector<std::string> atoms = { "$one", "$two", "$neg", "$frac", "$zero", "3", "0.25", "-1.5", "1e3", "0x10", "$count", "$big" };
	std::vector<std::string> binary = { "+", "-", "*", "/", "//", "%", "**", "<", "<=", ">", ">=", "==", "!=", "===", "!==", "&&", "||", "&", "|", "^", "<<", ">>" };
	std::vector<std::string> unary = { "!", "-", "+", "~", "sin", "cos", "tan", "asin", "acos", "atan", "abs", "ceil", "floor", "round", "trunc", "frac", "sqrt", "rsqrt", "exp", "exp2", "log", "log2", "saturate", "sign", "countbits" };
	int k = 0;
	for (auto &op : binary) for (int i = 0; i < 6; i++, k++) {
		std::string a = atoms[(k * 5) % atoms.size()], b = atoms[(k * 7 + 3) % atoms.size()];
		if (op == "<<" || op == ">>") { a = i % 2 ? "$two" : "$count"; b = i % 3 ? "$one" : "3"; }
		if (op == "&" || op == "|" || op == "^") { a = i % 2 ? "$two" : "0x10"; b = i % 3 ? "$count" : "3"; }
		value(present, a + " " + op + " " + b);
	}
	for (auto &op : unary) for (int i = 0; i < 3; i++, k++) value(present, op + "(" + atoms[(k * 5) % atoms.size()] + ")");
	const char *mixed[] = {
		"$one + $two * $frac - $neg / 4", "($one + $two) * ($frac - $neg) / 4", "!$zero && $two > 1 || $neg", "-$two ** 2", "4 ** -2 + $one", "$count % 7 == 3 || $count // 2 > 4",
		"($a_local + 1) * 2", "1 + 2 * 3 - 4 / 2", "3 > 2 && $one", "0 && $one", "1 || $one", "$one * 1", "$one + 0", "hunting + $one", "$one == 1 == 1", "((($one)))", "- - $two", "!!$frac",
		"$\\WWMIv1\\wwmi_version", "x1 + y2 * 2", "res_width / res_height", "$PoolVals[$one] + $PoolVals[2]", "$PoolVals[-1]", "$PoolVals[$count]", "PoolVals->Size", "PoolBuffers[$count]->Index", "@PoolVals == @PoolBuffers", "FilterA->Confidence", "ResourceStruct->Stride", "ResourceVals->BindFlags", "PoolBuffers->Size", "ResourceVals->Size", "ResourceVals->Stride", "ResourceTexA->Width + ResourceTexA->Height * 100",
		"ResourceNone === null", "ResourceVals === null", "ResourceVals !== null", "ResourceTexA->Mips", "ResourceTexA->Format", "ResourceNone->Width", "@ResourceNone", "@ResourceTexA == @ResourceTexA", "@ResourceTexA == @ResourceTexB",
		"PoolBuffers[1] === null", "PoolBuffers[$two] === null", "PoolBuffers[$two]->Size",
	};
	for (auto e : mixed) value(present, e);
	const char *draw[] = {
		"vb0 === null", "vb1->Stride", "vb0->Size", "vb0->Offset", "ib->Stride", "ib->Format", "ps-t0 === null", "ps-t0->Width", "ps-t0->Height", "ps-t0->Format", "ps-t9 === null", "ps-t9", "ps-t0", "ps-t1", "ps-t2",
		"vs-cb3 === null", "vs-cb4->Size", "vs-cb0->Offset", "o0->Width", "oD->Format", "o1 === null", "index_count", "first_index", "vertex_count", "draw_type", "vs", "ps", "cs", "ps->srv_slot_count", "ps->srv_first_slot", "ps->srv_last_slot", "vs->cb_slot_count", "vs->cb_first_slot", "@vb0 == @vb1", "@ps-t0 == @ps-t1", "@ps-t9",
		"ps->srv_type(0)", "ps->srv_dimension(1)", "vs->cb_size(4)", "rt_width", "rt_height", "scissor_right", "ps-t[$one]->Width", "ps-t[$one + 1] === null", "$local_pick",
	};
	for (auto e : draw) value(at_draw, e);
	const char *compute[] = { "cs-u0 === null", "cs-u0->Size", "cs-u0", "cs-u0->Format", "cs-u1 === null", "thread_group_count_x", "cs-t0 === null", "cs", "cs->srv_slot_count" };
	for (auto e : compute) value(at_compute, e);

	w("namespace = Semantics");
	w("[Constants]");
	w("global $one = 1\nglobal $two = 2\nglobal $neg = -3.5\nglobal $frac = 0.375\nglobal $zero = 0\nglobal $big = 123456\nglobal persist $count = 0\nglobal persist $saved = 4\nglobal $draws = 0\nglobal $ticks = 0\nglobal $picked = 0\nglobal $deep = 0\nglobal $runs = 0\nglobal $stored = 0\nglobal $keyed = 0");
	for (auto &v : names) w("global %s = 0", v.c_str());
	w("$PoolVals[0] = 5\n$PoolVals[1] = 7\n$PoolVals[2] = 11");
	w("[PoolVals]\npool_size = 6\n[PoolBuffers]\npool_size = 4\n[PoolByKey]\npool_size = 3\npool_index_type = fifo\n[PoolByFrame]\npool_size = 4\npool_index_type = fifo\npool_allocate_slot_on_missing = 1\npool_expiration_timeout_frames = 3\n[FilterA]\nmatch_dhash = 1363895a02495a04\nmatch_format = R8G8B8A8_UNORM");
	w("[ResourceVals]\ntype = Buffer\nformat = R32_FLOAT\nfilename = v.buf");
	w("[ResourceTexA]\nfilename = a.dds\n[ResourceTexB]\nfilename = b.dds\n[ResourceNone]\n[ResourceKeepVB]\n[ResourceKeepT]\n[ResourceCopyVals]\n[ResourceCopyTex]\n[ResourcePart]");
	w("[ResourceRW]\ntype = RWBuffer\nformat = R32G32B32A32_FLOAT\narray = 64");
	w("[ResourceStruct]\ntype = StructuredBuffer\narray = 2\ndata = R32_FLOAT 1 2 3 4 5 6 7 8");
	w("[Present]");
	w("$count = $count + 1");
	w("local $a_local = $count * 0.5");
	w("x1 = $count\ny2 = $count / 4");
	for (auto &l : present) w("%s", l.c_str());
	w("$PoolVals[$count %% 6] = $count\n$PoolByKey[$count %% 5] = $PoolByKey[$count %% 5] + 1\n$PoolByFrame[$count // 2] = $PoolByFrame[$count // 2] + $count\n$keyed = $PoolByKey[2] + $PoolByFrame[1]");
	w("if $count %% 5 == 0\n    $saved = $saved + 1\nelif $count %% 5 == 1\n    $saved = $saved * 1.25\nelse if $count %% 5 == 2\n    if $saved > 10\n        $saved = $saved - 5\n    else\n        $deep = $deep + 1\n    endif\nelse\n    $runs = $runs + $deep\nendif");
	w("if 0\n    $deep = 1000\nendif\nif 1\n    $deep = $deep + 0.5\nelse\n    $deep = -1\nendif");
	w("if $zero\n    $picked = 1\nelse if $one == 2\n    $picked = 2\nelse if $two == 2 && $count > 3\n    $picked = 3\nelse\n    $picked = 4\nendif");
	w("run = CommandListShared\nrun = CommandListNested");
	w("post $ticks = $ticks + 1\npost run = CommandListShared");
	w("ResourceCopyVals = copy ResourceVals\nResourceCopyTex = copy ResourceTexA\nResourcePart = copy ResourceVals->Region(16, 64)");
	w("PoolBuffers[$count %% 4] = ref ResourceVals\nPoolBuffers[1] = copy ResourceCopyVals");
	w("store = $stored, ResourceVals, 3\nCommandListProxy = ref CommandListShared\nrun = CommandListProxy");
	w("clear = ResourceRW 0.25 0.5 0.75 1.0");
	w("[CommandListProxy]\n[CommandListShared]\n$runs = $runs + 1\npost $runs = $runs + 0.25");
	w("[CommandListNested]\nlocal $i = $count %% 3\nif $i == 0\n    run = CommandListShared\nelse if $i == 1\n    pre run = CommandListShared\nelse\n    $runs = $runs * 0.5\nendif");
	// One component of every character has the semantic checks as well:
	for (int c = 0; c < s.vis; c++) {
		w("[TextureOverrideSemantics%d]", c);
		w("hash = %08x\nmatch_first_index = %d\nmatch_priority = 7", CharHash(c), ComponentFirst(1));
		w("local $local_pick = %d", c);
		w("run = CommandListAtDraw%d", c);
		w("post ps-t9 = null");
		w("[CommandListAtDraw%d]", c);
		w("local $local_pick = %d + $draws", c);
		w("$draws = $draws + 1");
		if (c == 0) for (auto &l : at_draw) w("%s", l.c_str());
		w("ResourceKeepVB = ref vb0\nResourceKeepT = ref ps-t0");
		w("ps-t0 = ref ResourceTexA\nps-t1 = ref ResourceTexB\nps-t2 = ref ResourceNone unless_null\nps-t9 = ResourceVals\nps-t10 = copy ps-t1");
		w("if $draws %% 2\n    ps-t3 = ref ResourceTexB\nelse\n    ps-t3 = ref ResourceKeepT\nendif");
		w("ps-t[11 + $local_pick %% 3] = ref ResourceTexA");
		w("vs-cb2 = ref vs-cb3\nvs-t5 = ref ResourceStruct\ncs-t7 = ref ResourceStruct");
		w("PoolBuffers[0:1] = ref ps-t[0:1]\nps-t[12:14] = ref ResourceVals\nps-t[20:21] = ref PoolBuffers[0:1]\nps-t[12:13] = null");
		w("ps-t[FilterA] = ref ResourceTexB\nvb1->ElementOffset(TEXCOORD, 0) = 4");
		w("vb2 = ref ResourceKeepVB\nvb3 = ResourceVals\nz3 = $draws");
		w("if ps-t0->Width == 4 && vb0 !== null\n    w3 = ps-t0->Width + $draws\nendif");
		w("draw = 3, 0\ndrawindexed = 6, 3, 1");
		w("run = CustomShaderBlend%d", c);
		w("post ps-t0 = ref ResourceKeepT");
	}
	for (int c = 0; c < s.vis; c++) {
		w("[CustomShaderBlend%d]", c);
		w("blend = ADD SRC_ALPHA INV_SRC_ALPHA\nblend_state_merge = true\ncull = none\nrasterizer_state_merge = true\ndepth_enable = false\ndepth_stencil_state_merge = true\ntopology = triangle_strip\nps-t4 = ref ResourceTexB\no0 = set_viewport o0\ndrawindexed = 5, 0, 0\npost ps-t4 = null");
	}
	w("[ShaderRegexSemanticsCompute]\nshader_model = cs_5_0\nif cs-u0 !== null\n    run = CommandListAtCompute\nendif");
	w("[CommandListAtCompute]");
	for (auto &l : at_compute) w("%s", l.c_str());
	w("cs-t3 = ref ResourceVals\ncs-u2 = ResourceRW\npost cs-u2 = null\npost cs-t3 = null");

	channel("namespace = QAQM\\Activity\n[Constants]\nglobal $token = 515151");
	std::vector<std::string> extra = { "count", "saved", "draws", "ticks", "picked", "deep", "runs", "stored", "keyed" };
	for (size_t i = 0; i < names.size() + extra.size(); i++) channel("global $m%d = 0", (int)i);
	channel("[Present]");
	for (size_t i = 0; i < names.size(); i++) channel("$m%d = $\\Semantics\\v%d", (int)i, (int)i);
	for (size_t i = 0; i < extra.size(); i++) channel("$m%d = $\\Semantics\\%s", (int)(names.size() + i), extra[i].c_str());
}

int main(int argc, char **argv)
{
	if (argc < 3) return 1;
	for (int i = 3; i < argc; i++) { std::string a = argv[i]; auto e = a.find('='); if (e == a.npos || !o.count(a.substr(0, e))) { printf("bad option %s\n", argv[i]); return 1; } o[a.substr(0, e)] = atoi(a.c_str() + e + 1); }
	fs::path root = argv[1];
	fs::create_directories(root / "Mods");
	fs::copy(argv[2], root / "Core", fs::copy_options::recursive | fs::copy_options::overwrite_existing);
	Scene s;
	for (auto &kv : o) s.Set(kv.first, kv.second);
	s.Save((root / "scene.txt").string().c_str());
	for (int m = 0; m < o["mods"]; m++) Mod(root, s, m);
	if (o["semantics"]) Semantics(root, s);
	{
		// Hashes of shaders and textures no scene has, as a library's leftovers:
		Ini w(root / "Mods" / "leftovers.ini");
		for (int i = 0; i < o["never"]; i++) w("[ShaderOverrideLeft%d]\nhash = %016llx\nallow_duplicate_hash = true\n[TextureOverrideLeft%d]\nhash = %08x\nmatch_priority = 0", i, 0x1234567800000000ull + i, i, 0x70000000 + i);
	}
	Ini d(root / "d3dx.ini");
	d("[Loader]\ntarget = bench.exe\n[Include]\ninclude = Core\\WWMI\\WuWa-Model-Importer.ini\ninclude_recursive = Mods\nexclude_recursive = DISABLED*\nexclude_recursive = desktop.ini");
	if (o["semantics"]) d("include = activity.ini");
	d("[Hunting]\nhunting = %d\nreload_config = no_modifiers VK_F10\ntoggle_hunting = no_modifiers VK_NUMPAD0\nanalyse_frame = no_modifiers VK_F8\nmarking_mode = skip\nmonitor_performance = ctrl no_shift no_alt F9", o["hunting"]);
	d("[Constants]\n$\\WWMIv1\\show_wwmi_version = 0\n$\\WWMIv1\\first_run = 0");
	d("[System]\nscreen_width = 1920\nscreen_height = 1080\ncheck_foreground_window = 0\nallow_check_interface = 1\nallow_create_device = 1\nallow_platform_update = 1\nskip_early_includes_load = 1\nconfig_initialization_delay = 0\nsettings_auto_save_interval = 60");
	d("[Device]\nupscaling = 0\nfull_screen = 0\nget_resolution_from = swap_chain\nhide_cursor = 0");
	d("[Rendering]\nshader_hash = 3dmigoto\ntexture_hash = 1\noverride_directory = ShaderFixes\ncache_directory = ShaderCache\nstorage_directory = ShaderFromGame\ncache_shaders = 0\ntrack_texture_updates = 1\ntrack_implicit_index_buffers = 0\ntrack_region_hashes = 0\nallow_buffer_resize = 1\nini_params = 120\nassemble_signature_comments = 1\ndisassemble_undecipherable_custom_data = 1\npatch_assembly_cb_offsets = 1\nrecursive_include = 1");
	d("[Present]\n[Logging]\n%s\nunbuffered = 0\nshow_warnings = 1", o["log"] ? "log_level = info" : "calls = 0");
	return 0;
}
