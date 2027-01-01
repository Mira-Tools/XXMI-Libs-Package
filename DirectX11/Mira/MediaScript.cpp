#include "../lock.h"
#include "MediaScript.h"
#include "Audio.h"
#include "../globals.h"
#include "../IniHandler.h"
#include <algorithm>
#include <cmath>
#include <cwctype>

namespace Mira {
namespace {
std::vector<ScriptMedia *> all_media;
uint32_t failures_seen = 0;
bool settings_read = false;

// mira-media.ini, next to d3dx.ini. Everything has a default, so the file need not exist.
void ReadSettings()
{
	settings_read = true;
	wchar_t folder[MAX_PATH], text[32];
	if (!GetModuleFileNameW(migoto_handle, folder, MAX_PATH))
		return;
	wcsrchr(folder, L'\\')[1] = 0;
	const std::wstring file = std::wstring(folder) + L"mira-media.ini";
	const wchar_t *const path = file.c_str();
	AudioSettings audio;
	GetPrivateProfileStringW(L"Audio", L"volume", L"1", text, ARRAYSIZE(text), path);
	audio.volume = std::clamp(float(_wtof(text)), 0.f, 4.f);
	audio.enabled = GetPrivateProfileIntW(L"Audio", L"enabled", 1, path) != 0;
	audio.in_background = GetPrivateProfileIntW(L"Audio", L"mute_in_background", 0, path) == 0;
	SetAudio(audio);
}

float Value(CommandListExpression &expression, CommandListState *state, float otherwise, HackerDevice *device = nullptr)
{
	if (!expression.evaluatable)
		return otherwise;
	const float value = expression.evaluate(state, device);
	return std::isfinite(value) ? value : 0;
}

float Gain(float value) { return std::clamp(value, 0.f, 4.f); }

class SoundCommand final : public CommandListCommand {
public:
	enum class Verb { Play, Stop, Pause, Gain, Loop, Speed, Seek, Follow, Position };
	Verb verb;
	ResourceCopyTarget target;
	CommandListVariable *result = nullptr;
	std::array<CommandListExpression, 4> values;

	explicit SoundCommand(Verb verb) : verb(verb) {}
	bool optimise(HackerDevice *device) override
	{
		bool changed = false;
		for (auto &value : values)
			if (value.evaluatable)
				changed |= value.optimise(device);
		return changed;
	}
	void run(CommandListState *state) override
	{
		CustomResource *resource = target.GetCustomResource(state, verb == Verb::Play || verb == Verb::Follow);
		Sound *sound = resource && resource->media ? resource->media->sound.get() : nullptr;
		if (verb == Verb::Position)
			result->fval = sound ? float(sound->Position()) : -1;
		if (!sound)
			return;
		const SoundOptions &own = sound->defaults;
		const auto value = [&](size_t index, float otherwise) { return Value(values[index], state, otherwise); };
		switch (verb) {
		case Verb::Play:
			sound->Play(Mira::Gain(value(0, own.gain)), value(1, own.loop) != 0, value(2, float(own.offset)), value(3, own.speed));
			break;
		case Verb::Follow:
			sound->Follow(value(0, 0) + own.offset, Mira::Gain(value(1, own.gain)), value(2, own.loop) != 0, value(3, own.speed));
			break;
		case Verb::Stop: sound->Stop(); break;
		case Verb::Pause: sound->Pause(value(0, 1) != 0); break;
		case Verb::Gain: sound->Gain(Mira::Gain(value(0, 1))); break;
		case Verb::Loop: sound->Loop(value(0, 0) != 0); break;
		case Verb::Speed: sound->Speed(value(0, 1)); break;
		case Verb::Seek: sound->Seek(value(0, 0)); break;
		case Verb::Position: break;
		}
	}
};
}

ScriptMedia::ScriptMedia(std::wstring name) : name(std::move(name))
{
	all_media.push_back(this);
}

ScriptMedia::~ScriptMedia()
{
	std::erase(all_media, this);
}

std::shared_ptr<ScriptMedia> ScriptMedia::Clone(const std::wstring &name) const
{
	auto copy = std::make_shared<ScriptMedia>(name);
	if (sound)
		copy->sound = std::make_unique<Sound>(sound->defaults);
	return copy;
}

void ParseMediaResource(const wchar_t *section, CustomResource *resource)
{
	if (resource->filename.empty()) {
		LogOverlayW(LOG_WARNING, L"A sound needs a filename\n - [%ls]\n", section);
		return;
	}
	if (all_media.empty())
		ReadSettings();
	auto media = std::make_shared<ScriptMedia>(resource->name);
	SoundOptions sound;
	sound.path = resource->filename;
	sound.stream = GetIniBool(section, L"stream", false, NULL);
	sound.loop = GetIniBool(section, L"loop", false, NULL);
	sound.gain = Gain(GetIniFloat(section, L"gain", 1, NULL));
	sound.speed = GetIniFloat(section, L"speed", 1, NULL);
	sound.offset = GetIniFloat(section, L"offset", 0, NULL);
	media->sound = std::make_unique<Sound>(std::move(sound));
	resource->media = std::move(media);
	media_in_use = true;
}

CommandListCommand *ParseSoundCommand(const wchar_t *section, const wchar_t *key, const std::wstring &value,
	const std::wstring *ini_namespace, CommandListScope *scope)
{
	using Verb = SoundCommand::Verb;
	static const struct { const wchar_t *key; Verb verb; size_t least, most; } commands[] = {
		{L"sound_play", Verb::Play, 0, 4}, {L"sound_stop", Verb::Stop, 0, 0},
		{L"sound_pause", Verb::Pause, 0, 1}, {L"sound_gain", Verb::Gain, 1, 1},
		{L"sound_loop", Verb::Loop, 1, 1}, {L"sound_speed", Verb::Speed, 1, 1}, {L"sound_seek", Verb::Seek, 1, 1},
		{L"sound_follow", Verb::Follow, 1, 4}, {L"sound_position", Verb::Position, 0, 0}};
	const auto found = std::find_if(std::begin(commands), std::end(commands), [&](const auto &c) { return !wcscmp(c.key, key); });
	if (found == std::end(commands))
		return nullptr;

	// Arguments behind the resource, going by the commas outside of brackets:
	size_t given = 0;
	for (int depth = 0; const wchar_t c : value) {
		depth += (c == L'(' || c == L'[') - (c == L')' || c == L']');
		given += c == L',' && !depth;
	}

	auto command = std::make_unique<SoundCommand>(found->verb);
	CommandArgumentReader args(key, value, section, ini_namespace, scope);
	const auto fail = [&] { args.Fail(); return nullptr; };
	if (found->verb == Verb::Position && (!args.GetVariable(command->result, false) || !args.ConsumeSeparator(SeparatorMode::Comma)))
		return fail();
	if (!args.GetTarget(&command->target, true))
		return fail();
	const CustomResource *resource = command->target.type == ResourceCopyTargetType::CUSTOM_RESOURCE
		? command->target.GetCustomResource(nullptr) : nullptr;
	if (!resource || !resource->media || !resource->media->sound) {
		LogOverlayW(LOG_WARNING, L"%ls needs a resource with type = Audio: %ls\n - [%ls] @ [%ls]\n", key, value.c_str(), section, ini_namespace->c_str());
		return nullptr;
	}
	for (size_t i = 0; i < found->most && (i < found->least || i < given); ++i) {
		std::unique_ptr<CommandListExpression> expression;
		if (!args.ConsumeSeparator(SeparatorMode::Comma))
			return fail();
		if (!args.GetExpression(&expression))
			return nullptr; // it said why
		command->values[i] = std::move(*expression);
	}
	if (!args.Finished())
		return fail();
	return command.release();
}

void MediaFrame()
{
	if (!settings_read)
		ReadSettings();
	AudioFrame(G->fix_enabled);
	if (const uint32_t failures = AudioFailures(); failures != failures_seen) {
		failures_seen = failures;
		for (const ScriptMedia *media : all_media)
			if (media->sound)
				if (const auto error = media->sound->Error(); !error.empty())
					LogOverlayW(LOG_WARNING, L"Cannot play %ls: %S\n - [%ls]\n", media->sound->defaults.path.c_str(), error.c_str(), media->name.c_str());
	}
	if (const auto error = AudioError(); !error.empty())
		LogInfo("Mira audio: no output, %s\n", error.c_str());
	if (all_media.empty()) {
		const auto left = CountAudio();
		media_in_use = left.sounds || left.files || left.streams || left.retired;
	}
}

SoundTrack::SoundTrack() = default;
SoundTrack::~SoundTrack() = default;
SoundTrack::SoundTrack(SoundTrack &&) noexcept = default;
SoundTrack &SoundTrack::operator=(SoundTrack &&) noexcept = default;

bool SoundTrack::Parse(const wchar_t *section, const std::wstring *ini_namespace)
{
	wchar_t text[MAX_PATH];
	const auto read = [&](const wchar_t *key) {
		if (!GetIniStringAndLog(section, key, 0, text, MAX_PATH))
			return false;
		for (wchar_t *c = text; *c; ++c)
			*c = wchar_t(std::towlower(*c));
		return true;
	};
	sound.reset();
	if (!read(L"sound"))
		return false;
	ResourceCopyTarget target;
	const CustomResource *resource = target.ParseTarget(text, true, ini_namespace, nullptr) &&
		target.type == ResourceCopyTargetType::CUSTOM_RESOURCE ? target.GetCustomResource(nullptr) : nullptr;
	if (!resource || !resource->media || !resource->media->sound) {
		LogOverlayW(LOG_WARNING, L"sound needs a resource with type = Audio: %ls\n - [%ls]\n", text, section);
		return false;
	}
	for (const auto &[key, expression] : {std::pair(L"sound_gain", &gain), std::pair(L"sound_loop", &loop), std::pair(L"sound_offset", &offset)}) {
		*expression = {};
		if (!read(key))
			continue;
		const std::wstring value(text);
		if (!expression->parse(&value, ini_namespace, nullptr))
			*expression = {};
	}
	// A voice of its own, so that two sections with the same sound do not take it from each other.
	sound = std::make_unique<Sound>(resource->media->sound->defaults);
	return true;
}

void SoundTrack::Follow(HackerDevice *device, double seconds, float speed)
{
	if (!sound)
		return;
	const SoundOptions &own = sound->defaults;
	const auto value = [&](CommandListExpression &key, float otherwise) { return Value(key, nullptr, otherwise, device); };
	sound->Follow(seconds + value(offset, float(own.offset)), Gain(value(gain, own.gain)), value(loop, own.loop) != 0, speed * own.speed);
}

void SoundTrack::Stop()
{
	if (sound)
		sound->Stop();
}
}
