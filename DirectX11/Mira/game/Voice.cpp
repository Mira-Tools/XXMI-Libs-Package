// The language of the voices, changed while the game goes on and without its
// settings. The sound engine (Wwise) has a function for it, with one that tells
// the languages there are. A language whose files are not on this computer is
// refused, as its voices would be silent, and nothing is ever downloaded.

#include "Features.h"
#include "Find.h"
#include "Held.h"
#include "Words.h"

#include "../unreal/Bridge.h"

#include <algorithm>

namespace Mira::Game {
namespace {

struct Language {
	const char *id;
	std::initializer_list<std::string_view> names; // that start with one of these, in lower case
};
const Language Languages[] = {
	{"zh", {"zh", "cn", "chs", "chinese", "mandarin"}},
	{"en", {"en", "us", "english"}},
	{"ja", {"ja", "jp", "jpn", "japanese"}},
	{"ko", {"ko", "kr", "kor", "korean"}},
};

std::string Lower(std::string_view text)
{
	std::string out(text);
	for (char &c : out)
		if (c >= 'A' && c <= 'Z')
			c += 32;
	return out;
}

const char *LanguageOf(std::string_view culture)
{
	const std::string name = Lower(culture);
	for (const Language &language : Languages)
		for (const auto start : language.names)
			// "English(US)" and "en-US", but not "encore"
			if (name.starts_with(start) && (name.size() == start.size() || !(name[start.size()] >= 'a' && name[start.size()] <= 'z')))
				return language.id;
	return "";
}

// Where a function may be that changes the language: Wwise's own library and
// names for the same that a game gives to one of its own.
constexpr const char *Setters[] = {"SetCurrentAudioCultureAsync", "SetCurrentAudioCulture", "SetAudioCulture", "SetCurrentAudioLanguage", "SetAudioLanguage", "SetVoiceLanguage"};
constexpr const char *Getters[] = {"GetCurrentAudioCulture", "GetAudioCulture", "GetCurrentAudioLanguage", "GetAudioLanguage", "GetVoiceLanguage"};
constexpr const char *Lists[] = {"GetAvailableAudioCultures", "GetAvailableAudioLanguages", "GetAvailableVoiceLanguages"};

class Voice final : public Look {
	std::string library, setter, getter, lister; // once they are found
	std::vector<std::string> libraries;
	TypeWalk types;
	uint64_t look_again = 0;
	int looks = 0;
	std::vector<std::string> there;   // the cultures on this computer
	bool listed = false;
	std::string own, asked, now_is;   // cultures as the game names them
	uint64_t asked_at = 0, due = 0;
	int tries = 0;
	bool arrived = false, confirmed = false;
	Sweep events{{"akaudioevent"}};
	std::vector<UeWeakObjectHandle> trying; // events that may be a line of a voice
	std::vector<std::string> others;  // functions of the game's own that sound like it, for the report

	bool Learn(UeEngine &engine, const Scene &scene)
	{
		if (!library.empty())
			return true;
		// Wwise's own, and else one of the game's own that has both, to set it and to tell it.
		if (libraries.empty())
			libraries.push_back("AkGameplayStatics");
		const bool all = types.Step(engine, scene, [&](const std::string &name, void *type) {
			const Words words(name);
			if (!words.HasAny({"audio", "voice", "sound", "wwise", "ak"}))
				return;
			if (words.HasAny({"statics", "library", "function library", "blueprint library"}) && libraries.size() < 32)
				libraries.push_back(name);
			if (words.HasAny({"language", "culture", "localization", "statics", "settings", "manager", "subsystem"}) && others.size() < 30)
				others.push_back(DescribeType(engine, type));
		});
		if (scene.now < look_again)
			return false;
		look_again = scene.now + 1000;
		for (const auto &name : libraries) {
			void *const object = engine.DefaultObject(name);
			if (!object)
				continue;
			for (const char *const set : Setters)
				for (const char *const get : Getters) {
					if (!Takes(engine, object, set) || !engine.Call(object, get).Exists())
						continue;
					library = name;
					setter = set;
					getter = get;
					for (const char *const list : Lists)
						if (lister.empty() && engine.Call(object, list).Exists())
							lister = list;
					Note(library + "." + setter, true);
					Note(library + "." + getter, true);
					Note(library + "." + (lister.empty() ? Lists[0] : lister), !lister.empty());
					others.clear();
					return true;
				}
		}
		if (all && ++looks == 5) {
			NoteFunction("AkGameplayStatics", "SetCurrentAudioCulture");
			NoteFunction("AkGameplayStatics", "GetCurrentAudioCulture");
		}
		return false;
	}

	static bool Takes(UeEngine &engine, void *object, const char *function)
	{
		auto &bridge = engine.GetBridge();
		const auto known = bridge.FindFunction(bridge.ClassOf(object), function);
		return known && std::any_of(known->params.begin(), known->params.end(), [](const auto &p) { return p.kind == Unreal::ReflectedParamKind::String && !p.is_return_param; });
	}

	std::string Current(UeEngine &engine)
	{
		UeCall call = engine.Library(library, getter);
		return call.Run() ? call.Text() : std::string();
	}

	// The arrays and texts that come back are never freed, so this is done once in a map.
	void List(UeEngine &engine, const Scene &scene)
	{
		if (listed)
			return;
		if (!lister.empty()) {
			UeCall call = engine.Library(library, lister);
			if (call.Run()) {
				const auto list = call.As<Unreal::UeTArray<Unreal::UeFString>>();
				for (int32_t i = 0; i < list.num && list.num <= list.max && i < 32; ++i) {
					Unreal::UeFString text;
					if (UeEngine::Copy(&text, list.data + i, sizeof(text)) && !TextOf(text).empty())
						there.push_back(TextOf(text));
				}
			}
			listed = !there.empty();
		}
		// Otherwise by the folders of what is loaded: .../Localized/English(US)/...
		if (!listed && events.Step(engine, scene, 30000)) {
			listed = true;
			for (void *const event : events.Of(engine, 0)) {
				const std::string path = engine.PathOf(event);
				const size_t at = path.find("/Localized/");
				if (at == path.npos)
					continue;
				const std::string culture = path.substr(at + 11, path.find('/', at + 11) - at - 11);
				if (!culture.empty() && std::find(there.begin(), there.end(), culture) == there.end())
					there.push_back(culture);
			}
		}
	}

	std::string CultureFor(const std::string &language) const
	{
		const auto at = std::find_if(there.begin(), there.end(), [&](const auto &culture) { return language == LanguageOf(culture); });
		return at == there.end() ? std::string() : *at;
	}

	bool Ask(UeEngine &engine, const std::string &culture)
	{
		auto &bridge = engine.GetBridge();
		void *const object = engine.DefaultObject(library);
		const auto known = object ? bridge.FindFunction(bridge.ClassOf(object), setter) : nullptr;
		UeCall call = engine.Library(library, setter);
		bool named = false;
		for (const auto &p : known ? known->params : std::vector<Unreal::ReflectedParamInfo>{}) {
			if (p.kind == Unreal::ReflectedParamKind::String && !p.is_return_param && !std::exchange(named, true))
				call.Set(p.name, std::string_view(culture));
			if (p.name == "LatentInfo") {
				// One that finishes later tells an object of the caller's; linkage -1 is nobody.
				struct { int32_t linkage = -1, id = 0x4d697261; UeFName function; void *target = nullptr; } latent;
				latent.target = engine.World();
				call.Raw(p.name, &latent, sizeof(latent));
			}
		}
		return named && call.Run();
	}

	// A line of a voice, so that the player hears what came of it. Nothing while
	// one is looked for.
	std::optional<bool> Say(UeEngine &engine, const Scene &scene)
	{
		if (!events.Complete())
			return events.Step(engine, scene, 60000), std::nullopt;
		if (trying.empty())
			for (void *const event : events.Of(engine, 0))
				trying.push_back(engine.Weak(event));
		while (!trying.empty()) {
			if (scene.slice.Used())
				return scene.more = true, std::nullopt;
			void *const event = engine.Alive(trying.back());
			trying.pop_back();
			const Words words(engine.NameOf(event));
			if (!words.HasAny({"vo", "voice", "vox"}) || words.HasAny({"stop", "pause", "mute", "set"}) || IsCombat(words))
				continue;
			trying.clear();
			return engine.Library("AkGameplayStatics", "PostEvent").Set("AkEvent", event).Set("Actor", engine.Character()).Run();
		}
		return false;
	}

public:
	Voice() : Look("voice", {{"language", "zh en ja ko"}, {"confirm", "off on"}}) {}

	uint32_t Pace() const override { return 250; }
	bool Lingers() const override { return !own.empty(); }

	void Changed() override
	{
		tries = 0;
		due = 0;
	}

	void Act(UeEngine &engine, const Scene &scene) override
	{
		Item &item = At("language");
		if (At("confirm").set)
			At("confirm").state = State::Held;
		if (!item.set) {
			if (!own.empty())
				Restore(engine, true);
			return;
		}
		if (!Learn(engine, scene)) {
			item.state = looks > 20 ? State::Unsupported : State::Waiting;
			return;
		}
		List(engine, scene);
		if (!listed || scene.now < due)
			return;
		due = scene.now + 1000;
		const std::string wanted = CultureFor(item.word);
		if (wanted.empty()) {
			item.state = "missing_pack";
			Tell(engine, "there are no voices for " + item.word + " on this computer");
			return;
		}
		now_is = Current(engine);
		if (now_is == wanted) {
			item.state = State::Held;
			arrived = true;
			tries = 0;
			if (!asked.empty() && !confirmed && !At("confirm").Is("off")) {
				const auto said = Say(engine, scene);
				if (!said)
					return void(due = 0);
				if (!*said)
					Tell(engine, "no loaded line of a voice was found to try the language with");
			}
			confirmed = true;
			due = scene.now + 15000; // every look costs the game a text that is never freed
			return;
		}
		// Still under way, or the game put its own back.
		if (asked == wanted && scene.now < asked_at + 8000)
			return;
		if (++tries > 3) {
			item.state = asked.empty() ? State::Unsupported : State::Contested;
			due = scene.now + 30000;
			return;
		}
		if (own.empty() || now_is != asked)
			own = now_is;
		arrived = confirmed = false;
		if (!Ask(engine, wanted)) {
			item.state = State::Unsupported;
			own.clear();
			return;
		}
		asked = wanted;
		asked_at = scene.now;
		item.state = State::Waiting;
		Tell(engine, library + "." + setter + " " + now_is + " to " + wanted);
	}

	void Restore(UeEngine &engine, bool calls) override
	{
		// Unless the game has taken another one since. One that is still on its way is followed by this.
		if (calls && !own.empty() && !library.empty() && own != asked && (!arrived || Current(engine) == asked))
			Ask(engine, own);
		own.clear();
		asked.clear();
		tries = 0;
	}

	// The language belongs to the sound engine, which outlives the map.
	void Forget(UeEngine &) override
	{
		events.Forget();
		confirmed = true;
		due = 0;
	}

	bool Survey(UeEngine &engine, const Scene &scene) override { return Learn(engine, scene) || looks >= 6; }

	std::optional<bool> Usable(UeEngine &engine, const Item &) override
	{
		return Learn(engine, {GetTickCount64()}) ? std::optional(true) : looks > 20 ? std::optional(false) : std::nullopt;
	}

	void More(UeEngine &engine, JsonWriter &out) override
	{
		const Scene scene{GetTickCount64()};
		const bool known = Learn(engine, scene);
		if (known) {
			List(engine, scene);
			if (now_is.empty())
				now_is = Current(engine);
		}
		out.field("function", std::string_view(known ? library + "." + setter : ""));
		out.field("current", LanguageOf(now_is)).field("culture", std::string_view(now_is));
		out.key("installed").open('[');
		for (const auto &culture : there)
			out.open('{').field("id", LanguageOf(culture)).field("culture", std::string_view(culture)).close('}');
		out.close(']');
		out.field("listed", listed);
	}

	std::optional<Control::Error> Command(UeEngine &engine, std::span<const std::string> words, JsonWriter &out) override
	{
		if (words[0] != "test" || words.size() != 1)
			return Control::Error::NotFound;
		const auto said = Say(engine, {GetTickCount64()});
		if (!said)
			return {};
		out.field("played", *said);
		return Control::Error::None;
	}

	void DescribeMore(std::string &out) const override
	{
		for (const auto &line : others)
			out += "  the game's own: " + line + "\n";
	}
};

}

std::unique_ptr<Look> MakeVoice() { return std::make_unique<Voice>(); }

}
