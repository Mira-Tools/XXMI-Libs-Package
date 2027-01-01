// The third step: what was worked out is used to read classes that every Unreal 4.26 has, and has to say what the
// engine's headers say. A game that changed one of these on purpose is not understood either.

#include "Discover.h"

namespace Mira::Unreal {
namespace {

struct PropertyFact { const char *cls, *name, *type; int32_t size; };
constexpr PropertyFact Properties[] = {
	{"Actor", "bHidden", "Bool", 1},
	{"Actor", "CustomTimeDilation", "Float", 4},
	{"Actor", "Owner", "Object<Actor>", 8},
	{"Actor", "Children", "Array<Object<Actor>>", 16},
	{"Actor", "RootComponent", "Object<SceneComponent>", 8},
	{"Actor", "Tags", "Array<Name>", 16},
	{"SceneComponent", "AttachParent", "Object<SceneComponent>", 8},
	{"SceneComponent", "AttachSocketName", "Name", 8},
	{"SceneComponent", "AttachChildren", "Array<Object<SceneComponent>>", 16},
	{"SceneComponent", "RelativeLocation", "Struct<Vector>", 12},
	{"SceneComponent", "RelativeRotation", "Struct<Rotator>", 12},
	{"SceneComponent", "RelativeScale3D", "Struct<Vector>", 12},
	{"SceneComponent", "bVisible", "Bool", 1},
	{"SkinnedMeshComponent", "SkeletalMesh", "Object<SkeletalMesh>", 8},
	{"Pawn", "Controller", "Object<Controller>", 8},
	{"Character", "Mesh", "Object<SkeletalMeshComponent>", 8},
	{"Controller", "Pawn", "Object<Pawn>", 8},
	{"Controller", "ControlRotation", "Struct<Rotator>", 12},
	{"PlayerController", "Player", "Object<Player>", 8},
	{"PlayerController", "PlayerCameraManager", "Object<PlayerCameraManager>", 8},
	{"World", "OwningGameInstance", "Object<GameInstance>", 8},
	{"GameInstance", "LocalPlayers", "Array<Object<LocalPlayer>>", 16},
	{"Player", "PlayerController", "Object<PlayerController>", 8},
	{"GameViewportClient", "World", "Object<World>", 8},
	{"Engine", "GameViewport", "Object<GameViewportClient>", 8},
	{"GameEngine", "GameInstance", "Object<GameInstance>", 8},
};

struct FunctionFact { const char *cls, *name, *parameters; };
constexpr FunctionFact Functions[] = {
	{"KismetMathLibrary", "Add_IntInt", "Int A@0, Int B@4, Int ReturnValue@8"},
	{"KismetMathLibrary", "Multiply_VectorFloat", "Struct<Vector> A@0, Float B@12, Struct<Vector> ReturnValue@16"},
	{"KismetSystemLibrary", "GetEngineVersion", "Str ReturnValue@0"},
	{"KismetSystemLibrary", "GetConsoleVariableFloatValue", "Str VariableName@0, Float ReturnValue@16"},
	{"KismetStringLibrary", "Conv_StringToName", "Str InString@0, Name ReturnValue@16"},
	{"Actor", "K2_GetActorLocation", "Struct<Vector> ReturnValue@0"},
};

constexpr int Enough = 16;

}

void Bind(Bridge &bridge, const Discovery &found, const Rest &rest)
{
	bridge.Bind(found.layout, found.symbols, Tier::Read);
	for (size_t i = 0; i < found.types.size(); ++i) {
		if (!(i & 63)) {
			rest();
			bridge.memory.Renew();
		}
		bridge.Know(found.types[i]);
	}
	// What the world is found by. The game's thread need not look through everything for it then.
	bool searching = true;
	while (bridge.FindInstance("GameEngine", &searching), searching) {
		rest();
		bridge.memory.Renew();
		bridge.Search(Deadline(1000));
	}
}

bool CheckFacts(Bridge &bridge, Findings &say)
{
	const auto judge = [&](const std::string &what, const std::string &wanted, const std::string &found) {
		if (found.empty()) {
			++say.absent;
			say.Say("not there: %s", what.c_str());
		} else if (found == wanted) {
			++say.agree;
		} else {
			++say.differ;
			say.Say("different: %s is %s, not %s", what.c_str(), found.c_str(), wanted.c_str());
		}
	};
	for (const auto &fact : Properties) {
		std::string found;
		bridge.EachProperty(bridge.FindClass(fact.cls), [&](const PropertyInfo &p) {
			if (bridge.Text(p.name) == fact.name)
				found = bridge.TypeOf(p) + ' ' + std::to_string(p.size);
			return found.empty();
		});
		judge(std::string(fact.cls) + '.' + fact.name, std::string(fact.type) + ' ' + std::to_string(fact.size), found);
	}
	for (const auto &fact : Functions) {
		std::string found;
		if (const auto function = bridge.FindFunction(bridge.FindClass(fact.cls), fact.name))
			bridge.EachProperty(function->object, [&](const PropertyInfo &p) {
				found += (found.empty() ? "" : ", ") + bridge.TypeOf(p) + ' ' + bridge.Text(p.name) + '@' + std::to_string(p.offset);
				return true;
			});
		judge(std::string(fact.cls) + '.' + fact.name + "()", fact.parameters, found);
	}
	// What the constructors write, so that an offset is known to lead to the value itself:
	const auto value = [&](const char *cls, const char *member, std::initializer_list<float> wanted) {
		const void *const type = bridge.FindClass(cls), *const object = bridge.DefaultOf(type);
		const auto *place = bridge.FindMember(type, member);
		std::string found, text;
		for (size_t i = 0; i < wanted.size(); ++i) {
			text += std::to_string(wanted.begin()[i]) + ' ';
			if (place && object && place->size >= int32_t((i + 1) * 4))
				found += std::to_string(bridge.memory.At<float>(object, place->offset + i * 4)) + ' ';
		}
		judge(std::string("the default of ") + cls + '.' + member, text, found);
	};
	value("SceneComponent", "RelativeScale3D", {1, 1, 1});
	value("Actor", "CustomTimeDilation", {1});

	say.Say("known classes: %d facts agree, %d differ, %d are not there", say.agree, say.differ, say.absent);
	if (say.differ)
		return say.Stop("classes as Unreal 4.26 has them");
	return say.agree >= Enough || say.Stop("enough of the classes of Unreal 4.26");
}

}
