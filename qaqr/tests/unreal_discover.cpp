// Finds its way in the memory of a made-up game whose tables are among this program's own variables: laid out as 4.26 is,
// laid out differently, half gone, and not there at all.
// with: Mira/unreal/Bridge.cpp Mira/unreal/Engine.cpp Mira/unreal/Memory.cpp Mira/unreal/DiscoverTables.cpp Mira/unreal/DiscoverOffsets.cpp Mira/unreal/DiscoverFacts.cpp Mira/unreal/DiscoverEvent.cpp
#include "fake_engine.h"
#include "../../DirectX11/Mira/unreal/Discover.h"

#include <atomic>
#include <chrono>
#include <thread>
#pragma comment(lib, "user32.lib")

using namespace unreal_test;

#define CHECK(...) Check(!!(__VA_ARGS__), #__VA_ARGS__, "line " + std::to_string(__LINE__))

// The variables of the game:
static FakeRoots roots;
static volatile DWORD threads[4];
static const void *volatile misleading[8];

static const Rest no_rest = [] {};

// Everything in another order, as a vendor might have it.
struct MovedEvent { static constexpr uint32_t flags = 0xd4, size = 0xcc, result = 0xca; };
static Layout moved()
{
	Layout l;
	l.name_length_shift = 1;
	l.name_length_mask = 0x3ff;
	l.objects_count = 0x10;
	l.item_size = 32, l.item_object = 8, l.item_flags = 20, l.item_serial = 24;
	l.object_flags = 0x1c, l.object_index = 0x18, l.object_class = 8, l.object_name = 0x28, l.object_outer = 0x10;
	l.field_next = 0x30;
	l.struct_super = 0x58, l.struct_children = 0x40, l.struct_fields = 0x50, l.struct_size = 0x60, l.struct_align = 0x68;
	l.class_default = 0x140;
	l.enum_names = 0x48;
	l.function_flags = MovedEvent::flags, l.function_params = 0xc8, l.function_size = MovedEvent::size, l.function_return = MovedEvent::result;
	l.ffield_class = 0x10, l.ffield_next = 0x18, l.ffield_name = 0x30, l.ffield_class_name = 8;
	l.property_dim = 0x44, l.property_size = 0x40, l.property_flags = 0x50, l.property_offset = 0x48;
	l.bool_bits = 0x84;
	l.property_struct = 0x80, l.property_class = 0x88, l.property_inner = 0x80;
	l.byte_enum = 0x80, l.enum_inner = 0x88, l.enum_enum = 0x80;
	l.process_event = 71;
	return l;
}

// Reads of a function what ProcessEvent does.
__declspec(noinline) static void __fastcall twin(void *object, void *function, void *)
{
	const auto *f = static_cast<const volatile uint8_t *>(function);
	if (*reinterpret_cast<const volatile uint32_t *>(f + StockEvent::flags) & FUNC_HasOutParms)
		misleading[7] = object;
	if (*reinterpret_cast<const volatile uint32_t *>(f + StockEvent::flags) & FUNC_Native)
		misleading[6] = object;
	misleading[5] = reinterpret_cast<const void *>(uintptr_t(*reinterpret_cast<const volatile uint16_t *>(f + StockEvent::size)));
}

static void same(const Layout &a, const Layout &b)
{
#define SAME(field) Check(a.field == b.field, #field, std::to_string(a.field) + " instead of " + std::to_string(b.field))
	SAME(name_stride), SAME(name_header), SAME(name_text), SAME(name_length_shift);
	SAME(objects_count), SAME(chunk_items), SAME(item_size), SAME(item_object), SAME(item_flags), SAME(item_serial);
	SAME(object_flags), SAME(object_index), SAME(object_class), SAME(object_name), SAME(object_outer), SAME(field_next);
	SAME(struct_super), SAME(struct_children), SAME(struct_fields), SAME(struct_size), SAME(struct_align), SAME(class_default), SAME(enum_names);
	SAME(function_flags), SAME(function_params), SAME(function_size), SAME(function_return);
	SAME(ffield_class), SAME(ffield_next), SAME(ffield_name), SAME(ffield_class_name), SAME(property_dim), SAME(property_size), SAME(property_flags), SAME(property_offset);
	SAME(bool_bits), SAME(property_struct), SAME(property_class), SAME(property_inner), SAME(byte_enum), SAME(enum_inner), SAME(enum_enum);
#undef SAME
}

struct Result {
	bool tables = false, offsets = false, facts = false, event = false;
	Discovery found;
	Findings say;
	bool All() const { return tables && offsets && facts && event; }
	void Print() const
	{
		for (const auto &line : say.lines)
			printf("  %s\n", line.c_str());
		printf("  missing: %s\n", say.missing.c_str());
	}
};
static Result discover(const Spots &hint = {}, const Rest &rest = no_rest)
{
	Result r;
	Memory memory;
	const Image image = Image::OfProgram();
	r.tables = FindTables(memory, image, threads[1], hint, rest, r.say, r.found);
	r.offsets = r.tables && FindOffsets(memory, image, rest, r.say, r.found);
	if (r.offsets) {
		Bridge bridge;
		Bind(bridge, r.found, rest);
		r.facts = CheckFacts(bridge, r.say);
		r.event = FindEvent(bridge, image, r.found.types, rest, r.say);
		r.found.layout = bridge.Offsets();
	}
	return r;
}

static void usual()
{
	std::memset(&roots, 0, sizeof(roots));
	FakeEngine e({}, &roots);
	e.StartGame();
	e.Serial(e.pawn), e.Serial(e.controller), e.Serial(e.world);
	const auto began = std::chrono::steady_clock::now();
	const Result r = discover();
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
	CHECK(r.All() && r.found.thread && r.say.absent == 0 && r.say.differ == 0 && r.found.engine == e.engine);
	if (!r.All())
		r.Print();
	same(r.found.layout, e.layout);
	CHECK(r.found.layout.process_event == 68 && !r.found.types.empty());
	// Every offset is said, and as the usual one:
	size_t unusual = 0;
	for (const auto &line : r.say.lines)
		unusual += line.find("not where") != line.npos;
	CHECK(unusual == 0);

	const Result again = discover(r.found.spots);
	CHECK(again.All() && again.say.lines.front().find("last time") != std::string::npos && again.found.spots.names == r.found.spots.names);
	same(again.found.layout, e.layout);
	// Wrong places from another build of the program do no harm:
	CHECK(discover({r.found.spots.names + 8, r.found.spots.objects + 16, 4}).All() && discover({0xfffffff0, 1, 0xffffffff}).All());
	printf("found everything in %.1f ms among %d objects\n", ms, e.Count());
}

static void unusual()
{
	std::memset(&roots, 0, sizeof(roots));
	const Layout layout = moved();
	FakeEngine e(layout, &roots, &FakeEngine::ProcessEvent<MovedEvent>, 0x18);
	e.names_pointer = 0x10;
	e.StartGame();
	e.Serial(e.pawn), e.Serial(e.controller), e.Serial(e.world);
	const Result r = discover();
	CHECK(r.All() && r.found.engine == e.engine);
	if (!r.All())
		r.Print();
	same(r.found.layout, layout);
	CHECK(r.found.layout.process_event == 71);
	// And it works with that:
	Bridge bridge;
	bridge.Bind(r.found.layout, r.found.symbols, Tier::Full);
	UeEngine engine(bridge);
	auto add = engine.Library("KismetMathLibrary", "Add_IntInt");
	CHECK(engine.World() == e.world && add.Set("A", 2).Set("B", 3).Run() && add.Number() == 5 && engine.PathOf(e.pawn) == "/Game/Maps/Town.Town:PersistentLevel.BP_Hero_C_0");
}

// A table with what a running game has in it: freed entries, objects that are being made, pages that go away.
static void rough()
{
	std::memset(&roots, 0, sizeof(roots));
	FakeEngine e({}, &roots);
	e.StartGame();
	e.Serial(e.pawn), e.Serial(e.controller);
	uint8_t *page = static_cast<uint8_t *>(VirtualAlloc(nullptr, 0x10000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
	for (int i = 0; i < 67000; ++i)
		e.Object("Filler", e.actor_class, e.level, 0, 0x60);
	uint8_t *late = e.Class("LateClass");
	uint8_t *here = e.Object("Flickers", e.actor_class, e.level, 0, 0x1000, page);
	uint8_t *half = e.Object("Half", nullptr);
	FakeEngine::Put(half, e.layout.object_name, UeFName{0x7ffffff, -5});
	e.Destroy(e.Object("Freed", e.actor_class));
	uint8_t *wild = e.Object("Wild", e.actor_class);
	FakeEngine::Put(e.Item(wild), 0, uint64_t(0x6b6b6b6b6b6b6b6b));
	uint8_t *wilder = e.Object("Wilder", e.actor_class);
	FakeEngine::Put(e.Item(wilder), 0, uint64_t(0x0000123456789ab0));
	uint8_t *odd_class = e.Object("OddClass", e.class_class);
	FakeEngine::Put(odd_class, e.layout.struct_super, uint64_t(0x10));
	FakeEngine::Put(odd_class, e.layout.struct_fields, odd_class);
	// Names of the right letters in the wrong place, and lists of objects that are not the table:
	static char text[64] = "\0\1None\0\0IntProperty";
	void **list = reinterpret_cast<void **>(e.Blob(4096)), **lists = reinterpret_cast<void **>(e.Blob(64));
	for (int i = 0; i < 256; ++i)
		list[i] = e.pawn;
	lists[0] = list;
	char *heap_text = reinterpret_cast<char *>(e.Blob(64));
	std::memcpy(heap_text, text, sizeof(text));
	misleading[0] = heap_text, misleading[1] = lists, misleading[2] = list, misleading[3] = page + 0xfff0, misleading[4] = e.pawn;

	std::atomic<bool> stop = false;
	std::thread flicker([&] {
		DWORD old = 0;
		for (int i = 0; !stop; ++i)
			VirtualProtect(page, 0x1000, i % 3 == 0 ? PAGE_NOACCESS : i % 3 == 1 ? PAGE_READWRITE : PAGE_READWRITE | PAGE_GUARD, &old);
		VirtualProtect(page, 0x1000, PAGE_READWRITE, &old);
	});
	const auto began = std::chrono::steady_clock::now();
	const Result r = discover();
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
	CHECK(r.All() && r.found.layout.chunk_items == 65536);
	if (!r.All())
		r.Print();
	same(r.found.layout, e.layout);

	// Searches go in slices here, as the table is a large one, and meet the same things.
	Bridge bridge;
	bridge.Bind(r.found.layout, r.found.symbols, Tier::Full);
	UeEngine engine(bridge);
	bool searching = false;
	int slices = 0;
	double longest = 0;
	CHECK(!engine.Class("LateClass") && bridge.Searching());
	while (!bridge.FindClass("LateClass", &searching) && searching && slices < 10000) {
		const auto from = std::chrono::steady_clock::now();
		bridge.memory.Renew();
		bridge.Search(Deadline(300));
		longest = std::max(longest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
		++slices;
	}
	CHECK(engine.Class("LateClass") == late && engine.Class("BP_Hero_C") == e.pawn_class && slices > 1);
	bridge.FindObject("Flickers");
	bridge.FindInstance("NoSuchSystem");
	for (int i = 0; i < 100000 && bridge.Search(Deadline(300)); ++i)
		bridge.memory.Renew();
	CHECK(!bridge.Searching() && !bridge.FindInstance("NoSuchSystem", &searching) && !searching);
	stop = true;
	flicker.join();
	bridge.memory.Renew();
	CHECK(engine.IsAlive(here) && !engine.IsAlive(half) == false);
	for (auto &m : misleading)
		m = nullptr;
	VirtualFree(page, 0, MEM_RELEASE);
	printf("with %d objects %.1f ms, searched in %d slices, the longest %.2f ms\n", e.Count(), ms, slices, longest);
}

// Whatever is missing or otherwise than it has to be ends it, and says what.
static void refuses()
{
	std::memset(&roots, 0, sizeof(roots));
	{
		const Result r = discover();
		CHECK(!r.tables && r.say.missing == "the table of names");
	}
	const auto with = [](const std::function<void(FakeEngine &)> &change, const Layout &layout = {}, ProcessEventFn event = &FakeEngine::ProcessEvent<StockEvent>) {
		std::memset(&roots, 0, sizeof(roots));
		FakeEngine e(layout, &roots, event);
		e.StartGame();
		change(e);
		return discover();
	};
	CHECK(with([](FakeEngine &) {}).All());
	CHECK(with([](FakeEngine &e) { FakeEngine::Put(roots.objects, uint32_t(e.objects_pointer), static_cast<void *>(nullptr)); }).say.missing == "the table of objects");
	// A table whose entries do not know their places:
	CHECK(with([](FakeEngine &e) { FakeEngine::Put(e.struct_class, e.layout.object_index, 999); FakeEngine::Put(e.object_class, e.layout.object_index, 998); }).say.missing != "");
	CHECK(with([](FakeEngine &e) { FakeEngine::Put(e.vector, e.layout.object_name, e.Name("Direction")); }).say.missing == "the type Vector");
	CHECK(with([](FakeEngine &e) { FakeEngine::Put(e.vector, e.layout.struct_fields, static_cast<void *>(nullptr)); }).say.missing == "fields of a structure");
	CHECK(with([](FakeEngine &e) { FakeEngine::Put(e.actor_class, e.layout.struct_children, static_cast<void *>(nullptr)); }).say.missing == "functions of a class");
	CHECK(with([](FakeEngine &e) { FakeEngine::Put(e.transform, e.layout.struct_size, 96); }).say.missing == "size of a structure"); // larger numbers, as in Unreal 5
	// The offsets are right, but the engine is not the one that is known:
	{
		const Result r = with([](FakeEngine &e) {
			FakeEngine::Put(e.DefaultOf(e.scene_component_class), 0x134, Float3{1, 2, 1});
		});
		CHECK(r.offsets && !r.facts && r.say.differ == 1 && r.say.missing == "classes as Unreal 4.26 has them");
	}
	{
		const Result r = with([](FakeEngine &e) {
			for (const char *name : {"Character", "GameViewportClient", "PlayerController"}) // not one of them is there under its name
				if (void *const cls = e.Engine().Class(name); cls && std::string(name) != "Character")
					FakeEngine::Put(cls, e.layout.object_name, e.Name(std::string("Our") + name));
		});
		CHECK(r.offsets && !r.facts && r.say.absent > 0);
	}
	// No function is like ProcessEvent, two are, or the classes do not agree on it:
	CHECK(with([](FakeEngine &) {}, {}, reinterpret_cast<ProcessEventFn>(+[](void *, void *, void *) {})).say.missing == "ProcessEvent");
	CHECK(with([](FakeEngine &e) { FakeEngine::Get<void **>(e.DefaultOf(e.object_class), 0)[40] = reinterpret_cast<void *>(&twin); }).say.missing == "ProcessEvent");
	const Result differs = with([](FakeEngine &e) {
		static void *copy[96];
		auto *table = FakeEngine::Get<void **>(e.DefaultOf(e.object_class), 0);
		std::memcpy(copy, table, sizeof(copy));
		std::swap(copy[68], copy[50]);
		FakeEngine::Put(e.DefaultOf(e.object_class), 0, static_cast<void *>(copy));
	});
	CHECK(differs.say.missing == "the same ProcessEvent in all classes");
	if (differs.say.missing != "the same ProcessEvent in all classes")
		differs.Print();
	// The thread of the window is none that the program knows:
	{
		const DWORD own = std::exchange(const_cast<DWORD &>(threads[1]), GetCurrentThreadId()), other = std::exchange(const_cast<DWORD &>(threads[2]), 0);
		std::memset(&roots, 0, sizeof(roots));
		FakeEngine e({}, &roots);
		Result r;
		Memory memory;
		r.tables = FindTables(memory, Image::OfProgram(), own, {}, no_rest, r.say, r.found);
		CHECK(r.tables && !r.found.thread);
		const_cast<DWORD &>(threads[1]) = own, const_cast<DWORD &>(threads[2]) = other;
	}
	// And it can be ended at any time.
	{
		std::memset(&roots, 0, sizeof(roots));
		FakeEngine e({}, &roots);
		e.StartGame();
		for (int after : {0, 1, 5, 20, 60}) {
			bool ended = false;
			int n = 0;
			try { discover({}, [&] { if (n++ >= after) throw Cancelled(); }); } catch (const Cancelled &) { ended = true; }
			CHECK(ended);
		}
	}
}

static void machine_code()
{
	const Layout l;
	const auto reads = [&](std::initializer_list<uint8_t> bytes) { return ReadsOf(std::span(bytes.begin(), bytes.size()), l); };
	// test dword ptr [rdi+0B0h],400h / test dword ptr [r14+0B0h],400000h
	CHECK(reads({0xf7, 0x87, 0xb0, 0, 0, 0, 0, 4, 0, 0}).native && reads({0x41, 0xf7, 0x86, 0xb0, 0, 0, 0, 0, 0, 0x40, 0}).outs);
	// test byte ptr [rdx+0B1h],4 / test byte ptr [r12+0B2h],40h
	CHECK(reads({0xf6, 0x82, 0xb1, 0, 0, 0, 4}).native && reads({0x41, 0xf6, 0x84, 0x24, 0xb2, 0, 0, 0, 0x40}).outs);
	// mov eax,[rdx+0B0h] / nop / test eax,400h / bt eax,16h / test ah,4
	CHECK(reads({0x8b, 0x82, 0xb0, 0, 0, 0, 0x90, 0xa9, 0, 4, 0, 0}).native && reads({0x8b, 0x82, 0xb0, 0, 0, 0, 0x0f, 0xba, 0xe0, 0x16}).outs && reads({0x8b, 0x82, 0xb0, 0, 0, 0, 0xf6, 0xc4, 4}).native);
	// movzx r8d,word ptr [rdi+0B6h] / movzx eax,word ptr [r14+0B8h] / cmp word ptr [rdi+0B8h],-1
	CHECK(reads({0x44, 0x0f, 0xb7, 0x87, 0xb6, 0, 0, 0}).size && reads({0x41, 0x0f, 0xb7, 0x86, 0xb8, 0, 0, 0}).result && reads({0x66, 0x83, 0xbf, 0xb8, 0, 0, 0, 0xff}).result);
	// Other flags, other offsets, a number that only looks like one, and code that ends in the middle:
	const auto none = [](const EventReads &r) { return !r.native && !r.outs && !r.size && !r.result; };
	CHECK(none(reads({0xf7, 0x87, 0xb0, 0, 0, 0, 0, 8, 0, 0})) && none(reads({0xf7, 0x87, 0xd0, 0, 0, 0, 0, 4, 0, 0})) && none(reads({0xb8, 0xb0, 0, 0, 0, 0, 4, 0, 0})) && none(reads({0xf7, 0x87, 0xb0})));
	CHECK(none(reads({0x8b, 0x87, 0xb8, 0, 0, 0})) && none(ReadsOf({}, l)));
}

int main()
{
	// A game has more than one thread, and writes their numbers down next to each other.
	std::atomic<bool> stop = false;
	std::thread other([&] { while (!stop) Sleep(5); });
	threads[1] = GetCurrentThreadId(), threads[2] = GetThreadId(other.native_handle());
	machine_code();
	usual();
	unusual();
	rough();
	refuses();
	stop = true;
	other.join();
	return Finish("unreal_discover");
}
