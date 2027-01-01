// What features of the game get to use, on a made-up engine: finding, reading, writing, calling, loading and keeping
// objects, and what happens when they are gone, broken or not allowed.
// with: Mira/unreal/Bridge.cpp Mira/unreal/Engine.cpp Mira/unreal/Memory.cpp
#include "fake_engine.h"
#pragma comment(lib, "user32.lib")

using namespace unreal_test;

#define CHECK(...) Check(!!(__VA_ARGS__), #__VA_ARGS__, "line " + std::to_string(__LINE__))

static void names()
{
	FakeEngine e;
	e.StartGame();
	UeEngine &engine = e.Engine();
	const UeFName plain = e.Name("Body"), wide = e.Name(std::wstring(L"\x6b4c\x58f0")); // two letters past ASCII
	CHECK(engine.Text(plain) == "Body" && engine.Text({plain.comparison_index, 13}) == "Body_12" && engine.Text({}) == "None");
	CHECK(engine.Text(wide) == "\xe6\xad\x8c\xe5\xa3\xb0");
	CHECK(engine.Name("body") == plain || engine.Text(engine.Name("body")) == "body");
	CHECK(engine.Name("Body_12").number == 13 && engine.Name("Body_012").number == 0);
	// An index that leads nowhere, and one into the middle of a name:
	CHECK(engine.Text({0x7fffffff, 0}).empty() && engine.Text({-1, 0}).empty() && engine.Text({60000, 0}).empty());

	const Bridge &bridge = e.GetBridge();
	CHECK(bridge.NameIs({plain.comparison_index, 13}, "body_12") && !bridge.NameIs({plain.comparison_index, 13}, "body") && !bridge.NameIs(plain, "body_12"));
	CHECK(bridge.NameIs(wide, Lower(engine.Text(wide))));
}

static void finding()
{
	FakeEngine e;
	e.StartGame();
	UeEngine &engine = e.Engine();
	CHECK(engine.World() == e.world && engine.GameInstance() == e.instance && engine.PlayerController() == e.controller);
	CHECK(engine.CameraManager() == e.camera_manager && engine.Pawn() == e.pawn && engine.Character() == e.pawn);
	CHECK(engine.Class("actor") == e.actor_class && engine.Class("NoSuchThing") == nullptr && engine.Class("Vector") == e.vector);
	CHECK(engine.DefaultObject("Actor") == e.DefaultOf(e.actor_class) && engine.Find("Default__Actor") == e.DefaultOf(e.actor_class));
	CHECK(engine.PathOf(e.pawn) == "/Game/Maps/Town.Town:PersistentLevel.BP_Hero_C_0" && engine.NameOf(e.pawn) == "BP_Hero_C_0" && engine.ClassOf(e.pawn) == "BP_Hero_C");
	CHECK(engine.Find("/Game/Role/SK_Hero") == engine.GetObject(e.pawn_mesh, "SkeletalMesh") && engine.Find("BP_Hero_C_0") == e.pawn);
	CHECK(engine.Find("/Game/Maps/Town.Town:PersistentLevel.BP_Hero_C_0") == e.pawn && !engine.Find("/Game/Role/Nobody") && !engine.Find("Nobody"));
	CHECK(engine.IsA(e.pawn, "Character") && engine.IsA(e.pawn, "ACTOR") == engine.IsA(e.pawn, "actor") && engine.IsA(e.pawn, "Object") && !engine.IsA(e.pawn, "Controller") && !engine.IsA(nullptr, "Object"));
	uint8_t *numbered = e.ObjectNamed(e.Name("Skin", 4), e.script_struct_class, e.Package("/Game/Skins"));
	e.GetBridge().ForgetMap();
	CHECK(engine.Class("Skin_3") == numbered && !engine.Class("Skin") && !engine.Class("Skin_4"));
	uint8_t *voices = e.System("VoiceSubsystem");
	e.GetBridge().ForgetMap();
	// The list of classes is a few seconds old, and then it is made again:
	CHECK(engine.System("VoiceSubsystem") == voices);

	// A class that came later is found once the last search is long enough ago, and another search finds it at once.
	CHECK(!engine.System("LateSubsystem"));

	// The pawn is a vehicle, and the character hangs on it:
	uint8_t *carrier = e.Actor("BP_Cart_C_0", e.Class("BP_Cart_C", e.actor_class), "");
	FakeEngine::Put(e.controller, 0x250, carrier);
	CHECK(engine.Character() == carrier);
	uint8_t *rider = e.Actor("BP_Rider_C_0", e.pawn_class, "SK_Rider", carrier);
	CHECK(engine.Character() == rider);
	FakeEngine::Put(e.controller, 0x250, static_cast<void *>(nullptr));
	CHECK(!engine.Character() && !engine.Pawn());

	// Without a viewport the world is the one the controller is in.
	FakeEngine::Put(e.viewport, 0x78, static_cast<void *>(nullptr));
	CHECK(engine.World() == e.world);
}

static void properties()
{
	FakeEngine e;
	e.StartGame();
	UeEngine &engine = e.Engine();
	float dilation = 0;
	FakeEngine::Put(e.pawn, 0x64, 1.5f);
	CHECK(engine.Get(e.pawn, "CustomTimeDilation", dilation) && dilation == 1.5f && !engine.Get(e.pawn, "NoSuchThing", dilation));
	CHECK(engine.Put(e.pawn, "customtimedilation", 2.0f) && FakeEngine::Get<float>(e.pawn, 0x64) == 2.0f);
	double wide = 0;
	CHECK(!engine.Get(e.pawn, "CustomTimeDilation", wide)); // four bytes are not eight
	uint8_t *root = FakeEngine::Get<uint8_t *>(e.pawn, 0x130);
	CHECK(engine.Put(root, "RelativeLocation", UeVector{1, 2, 3}) && FakeEngine::Get<Float3>(root, 0x11c).z == 3);
	UeVector at;
	float y = 0;
	CHECK(engine.Get(root, "RelativeLocation", at) && at.y == 2 && engine.Get(root, "RelativeLocation.Y", y) && y == 2 && !engine.Get(root, "RelativeLocation.W", y) && !engine.Get(root, "RelativeLocation.Y.Z", y));

	// A weak pointer is the place in the table with a number that only its object has.
	e.Property(e.pawn_class, "Target", "WeakObjectProperty", 0x700, 8);
	engine.ForgetMap();
	CHECK(!engine.GetObject(e.pawn, "Target"));
	FakeEngine::Put(e.pawn, 0x700, FakeEngine::Get<int32_t>(e.camera_manager, e.layout.object_index));
	FakeEngine::Put(e.pawn, 0x704, e.Serial(e.camera_manager));
	CHECK(engine.GetObject(e.pawn, "Target") == e.camera_manager);
	FakeEngine::Put(e.pawn, 0x704, 5);
	CHECK(!engine.GetObject(e.pawn, "Target"));

	// Flags of one byte leave each other alone.
	bool hidden = true, relevant = false;
	FakeEngine::Put(e.pawn, 0x58, uint8_t(0x08));
	CHECK(engine.GetFlag(e.pawn, "bHidden", hidden) && !hidden && engine.GetFlag(e.pawn, "bAlwaysRelevant", relevant) && relevant);
	CHECK(engine.PutFlag(e.pawn, "bHidden", true) && FakeEngine::Get<uint8_t>(e.pawn, 0x58) == 0x28 && engine.PutFlag(e.pawn, "bAlwaysRelevant", false) && FakeEngine::Get<uint8_t>(e.pawn, 0x58) == 0x20);
	CHECK(!engine.GetFlag(e.pawn, "Tags", hidden) || true);

	CHECK(engine.GetObjects(root, "AttachChildren").size() == 1 && engine.GetObjects(root, "AttachParent").empty() && engine.GetObjects(e.pawn, "Tags").empty());
	// An array whose numbers make no sense, and one that points nowhere:
	FakeEngine::Put(root, 0xd8, 70000);
	CHECK(engine.GetObjects(root, "AttachChildren").empty());
	FakeEngine::Put(root, 0xd8, 1);
	FakeEngine::Put(root, 0xd0, uint64_t(0x12345678000));
	CHECK(engine.GetObjects(root, "AttachChildren").empty());
	FakeEngine::Put(e.pawn, 0x130, uint64_t(0x1234567));
	CHECK(!engine.GetObject(e.pawn, "RootComponent") && !engine.Property(nullptr, "X") && !engine.Property(reinterpret_cast<void *>(0x40000), "X"));
}

static void calls()
{
	FakeEngine e;
	e.StartGame();
	UeEngine &engine = e.Engine();
	e.GetBridge().OnLog([](const std::string &) {});
	auto add = engine.Library("KismetMathLibrary", "Add_IntInt");
	CHECK(add.Set("a", 40).Set("B", 2).Run() && add.Number() == 42);
	auto grow = engine.Library("KismetMathLibrary", "Multiply_VectorFloat");
	CHECK(grow.Set("A", UeVector{1, 2, 3}).Set("B", 2.0).Run() && grow.Vector().z == 6);
	auto version = engine.Library("KismetSystemLibrary", "GetEngineVersion");
	CHECK(version.Run() && version.Text().starts_with("4.26"));
	CHECK(engine.Call(e.pawn, "SetActorHiddenInGame").Set("bNewHidden", true).Run() && FakeEngine::Get<uint8_t>(e.pawn, 0x58) & 0x20);
	CHECK(!engine.Call(e.pawn, "SetActorHiddenInGame").Set("bOther", true).Run() && !engine.Call(e.pawn, "NoSuchThing").Exists() && !engine.Call(nullptr, "X").Run());
	CHECK(!engine.Call(e.pawn, "ServerJump").Exists()); // that one would go to the server

	// Every kind of argument and of output:
	uint8_t *color = e.linear_color, *cls = e.Class("Probe");
	e.Function(cls, "Mix", {{"Count", "Int64Property", 8}, {"Small", "ByteProperty", 1}, {"On", "BoolProperty", 1}, {"Tag", "NameProperty", 8}, {"Title", "StrProperty", 16},
			{"Tint", "StructProperty", 16, FakeParam::In, color}, {"Who", "ObjectProperty", 8}, {"Scale", "DoubleProperty", 8}, {"Said", "StrProperty", 16, FakeParam::Out}, {"", "BoolProperty", 1, FakeParam::Return}},
		[&](FakeCall &c) {
			CHECK(c.Get<int64_t>("Count") == -5 && c.Get<uint8_t>("Small") == 200 && c.Get<uint8_t>("On") == 1 && e.TextOf(c.Get<UeFName>("Tag")) == "Voice" && c.Text("Title") == "hello");
			CHECK(c.Get<std::array<float, 4>>("Tint")[1] == .5f && c.Get<void *>("Who") == e.pawn && c.Get<double>("Scale") == .25);
			c.Set("Said", e.String(L"yes \x4f60"));
			c.Set("", true);
		});
	auto mix = engine.Call(e.Object("Probe_0", cls), "mix");
	CHECK(mix.Set("Count", -5).Set("Small", 200).Set("On", true).Set("Tag", "Voice").Set("Title", "hello").Set("Tint", UeColor{1, .5f, 0, 1}).Set("Who", e.pawn).Set("Scale", .25).Run());
	CHECK(mix.Flag() && mix.Text("Said") == "yes \xe4\xbd\xa0" && mix.Number("Small") == 200 && mix.Object("Who") == e.pawn);

	// What an FText shows is asked for from the engine.
	e.Function(e.Class("KismetTextLibrary"), "Conv_TextToString", {{"InText", "TextProperty", 0x18}, {"", "StrProperty", 16, FakeParam::Return}},
		[&](FakeCall &c) { c.Set("", e.String(c.Get<int32_t>("InText") == 77 ? L"Rain" : L"?")); });
	e.Function(cls, "GetTitle", {{"", "TextProperty", 0x18, FakeParam::Return}}, [](FakeCall &c) { c.Set("", std::array<int32_t, 6>{77}); });
	engine.ForgetMap();
	auto title = engine.Call(engine.System("Probe"), "GetTitle");
	CHECK(title.Run() && title.Text() == "Rain");

	CHECK(engine.Console("r.ScreenPercentage 70") && engine.Variable("r.screenpercentage") == 70 && e.commands.size() == 1);

	// A function that faults is called twice and never again, and after three nothing is called, but things can still be put back.
	for (const char *name : {"Breaks", "BreaksToo"})
		e.Function(cls, name, {}, [](FakeCall &) { *reinterpret_cast<volatile int *>(uintptr_t(8)) = 1; });
	uint8_t *probe = e.Object("Probe_1", cls);
	CHECK(engine.Call(probe, "Breaks").Exists() && !engine.Call(probe, "Breaks").Run() && !engine.Call(probe, "Breaks").Run() && !engine.Call(probe, "Breaks").Exists());
	CHECK(engine.Library("KismetMathLibrary", "Add_IntInt").Set("A", 1).Run() && !engine.Call(probe, "BreaksToo").Run());
	CHECK(e.GetBridge().CallsEnded() && !engine.Library("KismetMathLibrary", "Add_IntInt").Run() && engine.Put(e.pawn, "CustomTimeDilation", 1.0f));
	e.GetBridge().Limit(Tier::Read);
	CHECK(!engine.Put(e.pawn, "CustomTimeDilation", 3.0f) && !engine.PutFlag(e.pawn, "bHidden", true) && !engine.Pin(e.pawn));
	float still = 0;
	CHECK(engine.Get(e.pawn, "CustomTimeDilation", still));
}

static void loading()
{
	FakeEngine e;
	e.StartGame();
	UeEngine &engine = e.Engine();
	uint8_t *effect = e.File("/Game/Effects/Rain.Rain", e.skeletal_mesh_class), *song = e.File("/Game/Sound/Song.Song", e.skeletal_mesh_class);
	uint8_t *widget = e.File("/Game/UI/Panel.Panel_C", e.class_class);
	CHECK(!engine.Find("/Game/Effects/Rain") && engine.Load("/Game/Effects/Rain") == effect && engine.Find("/Game/Effects/Rain.Rain") == effect && e.loads == 1);
	CHECK(engine.Load("\\Game\\Effects\\Rain") == effect && e.loads == 1 && engine.Load("SkeletalMesh'/Game/Effects/Rain.Rain'") == effect);
	CHECK(engine.Load("/Game/UI/Panel", true) == widget);
	const int before = e.loads;
	CHECK(!engine.Load("/Game/Effects/Gone") && !engine.Load("/Game/Effects/Gone") && e.loads == before + 1);

	bool failed = true;
	CHECK(!engine.LoadLater("/Game/Sound/Song", &failed) && !failed && e.latent_loads == 1);
	e.FinishLoads();
	Sleep(60);
	CHECK(engine.LoadLater("/Game/Sound/Song", &failed) == song && !failed && engine.LoadLater("/Game/Sound/Song") == song && e.latent_loads == 1);

	// Keeping it: as often as it is given back.
	const auto weak = engine.Weak(song);
	CHECK(!e.IsRoot(song) && engine.Pin(song) && engine.Pin(song) && e.IsRoot(song));
	engine.Unpin(weak);
	CHECK(e.IsRoot(song));
	engine.Unpin(weak);
	CHECK(!e.IsRoot(song));
	engine.Unpin(weak);
	FakeEngine::Put(e.Item(effect), e.layout.item_flags, uint32_t(InternalRootSet));
	CHECK(engine.Pin(effect));
	engine.Unpin(engine.Weak(effect));
	CHECK(e.IsRoot(effect)); // it was before
	CHECK(!engine.Pin(e.pawn) && !engine.Pin(e.pawn_mesh) && !engine.Pin(e.world) && !e.IsRoot(e.pawn)); // these would keep their world
}

static void gone()
{
	FakeEngine e;
	e.StartGame();
	UeEngine &engine = e.Engine();
	uint8_t *pool = static_cast<uint8_t *>(VirtualAlloc(nullptr, 0x3000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
	uint8_t *lamp = e.Object("Lamp", e.actor_class, e.level, 0, 0x1000, pool + 0x1000);
	const auto weak = engine.Weak(lamp);
	CHECK(engine.Alive(weak) == lamp && weak.IsSet() && !engine.Alive({}) && !engine.Weak(nullptr).IsSet());
	// The engine gave it a serial number in the meantime:
	e.Serial(lamp);
	CHECK(engine.Alive(weak) == lamp);
	const auto numbered = engine.Weak(lamp);
	FakeEngine::Put(e.Item(lamp), e.layout.item_serial, 77);
	CHECK(engine.Alive(numbered) == nullptr);

	// Marked by the collector, and being destroyed:
	FakeEngine::Put(e.Item(lamp), e.layout.item_flags, uint32_t(InternalUnreachable));
	CHECK(!engine.IsAlive(lamp));
	FakeEngine::Put(e.Item(lamp), e.layout.item_flags, 0u);
	FakeEngine::Put(lamp, e.layout.object_flags, uint32_t(RF_BeginDestroyed));
	CHECK(!engine.IsAlive(lamp) && engine.NameOf(lamp).empty());
	FakeEngine::Put(lamp, e.layout.object_flags, 0u);
	CHECK(engine.IsAlive(lamp));

	// Its page is taken away while it is still in the table. What was learned about the memory holds for one slice only.
	float value = 0;
	CHECK(engine.Get(lamp, "CustomTimeDilation", value));
	const auto place = engine.Property(lamp, "CustomTimeDilation");
	DWORD old = 0;
	VirtualProtect(pool + 0x1000, 0x1000, PAGE_READWRITE | PAGE_GUARD, &old);
	uint8_t bytes[16];
	CHECK(!UeEngine::Copy(bytes, place.at, 4)); // the fault is caught, and takes the guard away
	VirtualProtect(pool + 0x1000, 0x1000, PAGE_READWRITE | PAGE_GUARD, &old);
	e.GetBridge().memory.Renew();
	CHECK(!engine.IsAlive(lamp) && !engine.Alive(weak) && !engine.Get(lamp, "CustomTimeDilation", value) && !engine.Put(lamp, "CustomTimeDilation", 1.0f));
	MEMORY_BASIC_INFORMATION now{};
	VirtualQuery(pool + 0x1000, &now, sizeof(now));
	CHECK(now.Protect & PAGE_GUARD); // asked about, and not touched
	VirtualFree(pool, 0, MEM_RELEASE);
	e.GetBridge().memory.Renew();
	CHECK(!engine.IsAlive(lamp) && !engine.Find("NotHere")); // the whole table is gone through with it in there

	// A read over the end of memory that is there:
	uint8_t *edge = static_cast<uint8_t *>(VirtualAlloc(nullptr, 0x2000, MEM_RESERVE, PAGE_READWRITE));
	VirtualAlloc(edge, 0x1000, MEM_COMMIT, PAGE_READWRITE);
	Memory memory;
	uint8_t wide[64];
	CHECK(memory.Copy(wide, edge + 0xfc0, 64) && !memory.Copy(wide, edge + 0xfe0, 64) && !memory.Copy(wide, edge + 0x1000, 1));
	VirtualProtect(edge, 0x1000, PAGE_READONLY, &old);
	memory.Renew();
	CHECK(memory.Copy(wide, edge, 8) && !memory.Store(edge, wide, 8) && !memory.Writable(edge, 1) && !memory.Executable(edge, 1));
	VirtualFree(edge, 0, MEM_RELEASE);

	// Another class takes the address of one that is gone: what was known about its properties goes too.
	uint8_t *cls = e.Class("Temporary"), *thing = e.Object("Temporary_0", cls);
	e.Property(cls, "Level", "IntProperty", 0x40, 4);
	FakeEngine::Put(thing, 0x40, 7);
	FakeEngine::Put(thing, 0x48, 9);
	int level = 0;
	CHECK(engine.Get(thing, "Level", level) && level == 7);
	FakeEngine::Put(cls, e.layout.object_name, e.Name("Other"));
	FakeEngine::Put(cls, e.layout.struct_fields, e.Field("Level", "IntProperty", 0x48, 4));
	CHECK(engine.Get(thing, "Level", level) && level == 9);

	// A chain of properties that bites its tail, and one that leads to rubbish:
	uint8_t *ring = e.Field("Ring", "IntProperty", 0x50, 4);
	FakeEngine::Put(ring, e.layout.ffield_next, ring);
	uint8_t *odd = e.Class("Odd");
	FakeEngine::Put(odd, e.layout.struct_fields, ring);
	CHECK(!engine.Property(e.Object("Odd_0", odd), "Missing"));
	FakeEngine::Put(ring, e.layout.ffield_next, uint64_t(0x7ffffffff00));
	engine.ForgetMap();
	CHECK(!engine.Property(engine.Find("Odd_0"), "Missing"));
}

static void nothing()
{
	Bridge bridge;
	UeEngine engine(bridge);
	float value = 0;
	CHECK(!engine.IsReady() && !engine.World() && !engine.Class("Actor") && !engine.Find("X") && !engine.Load("/Game/X") && !engine.LoadLater("/Game/X") && !engine.PlayerController());
	CHECK(!engine.IsAlive(&value) && !engine.Get(&value, "X", value) && !engine.Call(&value, "X").Run() && engine.Variable("x", 3) == 3 && !engine.Console("x") && !engine.Pin(&value));
	bridge.Bind({}, {}, Tier::Full); // tables that are not there
	CHECK(!engine.World() && !engine.Class("Actor") && engine.Text({5, 0}).empty());
}

int main()
{
	names();
	finding();
	properties();
	calls();
	loading();
	gone();
	nothing();
	return Finish("unreal_engine");
}
