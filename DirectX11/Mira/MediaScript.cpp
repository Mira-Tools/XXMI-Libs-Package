#include "../lock.h"
#include "MediaScript.h"
#include "Audio.h"
#include "MediaSurface.h"
#include "NativeSound.h"
#include "SettingsFiles.h"
#include "../globals.h"
#include "../IniHandler.h"
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <unordered_map>

namespace Mira {
struct ScriptVideo {
	VideoPlayer player;
	std::unique_ptr<VideoSurface> surface;
	ID3D11Device *device = nullptr; // of the surface
	SurfaceOptions look;
	CommandListExpression time, speed;
	double clock = 0;             // seconds into the video, without a time of its own
	uint64_t ticks = 0;           // of the engine when the clock was last read
	unsigned frame = UINT_MAX;
	ULONGLONG shown = 0;          // when it was last bound
	std::vector<CustomResource *> holders; // with a reference to the texture
	explicit ScriptVideo(VideoOptions options) : player(std::move(options)) {}
	void Release();
};

namespace {
constexpr ULONGLONG unseen = 3000; // milliseconds after which decoder and textures go
std::vector<ScriptMedia *> all_media;
uint32_t failures_seen = 0;
bool settings_read = false;
struct {
	bool enabled = true, hardware = true;
	uint32_t longest = 1920;
} video_settings;

std::vector<std::filesystem::path> SettingsPath()
{
	wchar_t path[MAX_PATH];
	if (!GetModuleFileNameW(migoto_handle, path, MAX_PATH))
		return {};
	return {std::filesystem::path(path).replace_filename(L"mira-media.ini")};
}

// mira-media.ini, next to d3dx.ini. Everything has a default, so the file need not exist.
void ReadSettings()
{
	settings_read = true;
	auto &outcome = SettingsFiles::Begin("media");
	const auto paths = SettingsPath();
	if (paths.empty())
		return;
	const wchar_t *const path = paths.front().c_str();
	wchar_t text[32];
	AudioSettings audio;
	GetPrivateProfileStringW(L"Audio", L"volume", L"1", text, ARRAYSIZE(text), path);
	audio.volume = std::clamp(float(_wtof(text)), 0.f, 4.f);
	audio.enabled = GetPrivateProfileIntW(L"Audio", L"enabled", 1, path) != 0;
	audio.in_background = GetPrivateProfileIntW(L"Audio", L"mute_in_background", 0, path) == 0;
	SetAudio(audio);
	video_settings.enabled = GetPrivateProfileIntW(L"Video", L"enabled", 1, path) != 0;
	video_settings.hardware = GetPrivateProfileIntW(L"Video", L"hardware", 1, path) != 0;
	video_settings.longest = GetPrivateProfileIntW(L"Video", L"max_size", 1920, path);
	// A video has these from when its section was read:
	outcome.reload = std::any_of(all_media.begin(), all_media.end(), [](const ScriptMedia *media) {
		return media->video && (media->video->player.options.hardware != video_settings.hardware || media->video->player.options.longest != video_settings.longest);
	});
}
const bool settings_known = SettingsFiles::Add("media", SettingsPath, ReadSettings);

void ReplaceTexture(CustomResource *resource, ID3D11Resource *texture, ID3D11View *view)
{
	if (texture)
		texture->AddRef();
	if (view)
		view->AddRef();
	if (resource->resource)
		resource->resource->Release();
	if (resource->view)
		resource->view->Release();
	resource->resource = texture;
	resource->view = view;
	resource->is_null = !texture;
}

// Case only matters to file names, and variables are looked up in lower case.
bool ReadLower(const wchar_t *section, const wchar_t *key, std::wstring *value)
{
	wchar_t text[MAX_PATH];
	if (!GetIniStringAndLog(section, key, 0, text, MAX_PATH))
		return false;
	*value = text;
	for (wchar_t &c : *value)
		c = wchar_t(std::towlower(c));
	return true;
}

void ReadExpression(const wchar_t *section, const wchar_t *key, const std::wstring *ini_namespace, CommandListExpression *expression)
{
	std::wstring value;
	*expression = {};
	if (ReadLower(section, key, &value) && !expression->parse(&value, ini_namespace, nullptr))
		*expression = {};
}

float Value(CommandListExpression &expression, CommandListState *state, float otherwise, HackerDevice *device = nullptr)
{
	if (!expression.evaluatable)
		return otherwise;
	const float value = expression.evaluate(state, device);
	return std::isfinite(value) ? value : 0;
}

float Gain(float value) { return std::clamp(value, 0.f, 4.f); }

// The sections of the scripts that are loaded now, by name. Their commands keep them.
struct KnownSound { std::weak_ptr<NativeSound> sound; uint32_t script = NoScript; };
std::unordered_map<std::wstring, KnownSound> native_sounds;

std::shared_ptr<NativeSound> ReadNativeSound(const std::wstring &section)
{
	auto &known = native_sounds[section];
	if (auto sound = known.sound.lock())
		return sound;
	IniSectionVector *entries = nullptr;
	GetIniSection(&entries, section.c_str());
	std::vector<NativeSound::Line> lines;
	for (const auto &entry : *entries) {
		std::string key;
		for (const wchar_t c : std::wstring(entry.first))
			key += char(std::towlower(c));
		lines.emplace_back(std::move(key), std::wstring(entry.second));
	}
	// As the files of resources: next to the script, else next to d3dx.ini.
	const auto path = [&](const std::wstring &file) {
		wchar_t module[MAX_PATH];
		GetModuleFileNameW(migoto_handle, module, MAX_PATH);
		const auto root = std::filesystem::path(module).parent_path();
		std::wstring script;
		std::error_code error;
		if (get_section_path(section.c_str(), &script))
			if (const auto beside = (root / script).parent_path() / file; std::filesystem::exists(beside, error))
				return beside.wstring();
		return (root / file).wstring();
	};
	if (!settings_read)
		ReadSettings();
	std::string error, note;
	auto sound = NativeSound::Parse(lines, path, error, note);
	if (!sound)
		LogOverlayW(LOG_WARNING, L"%S\n - [%ls]\n", lines.empty() ? "there is no such section" : error.c_str(), section.c_str());
	else if (!note.empty())
		LogInfo("[%S] %s\n", section.c_str(), note.c_str());
	known = {sound, get_section_script(section.c_str())};
	return sound;
}

class NativeSoundCommand final : public CommandListCommand {
	const std::shared_ptr<NativeSound> sound;
	const bool play;
public:
	NativeSoundCommand(std::shared_ptr<NativeSound> sound, bool play) : sound(std::move(sound)), play(play) {}
	void run(CommandListState *) override { play ? sound->Play() : sound->Stop(); }
};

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

ScriptMedia::ScriptMedia(std::wstring name) : name(std::move(name)), script(get_section_script(this->name.c_str()))
{
	all_media.push_back(this);
}

ScriptMedia::~ScriptMedia()
{
	std::erase(all_media, this);
}

std::shared_ptr<ScriptMedia> ScriptMedia::Clone(const std::wstring &name)
{
	if (!sound)
		return shared_from_this();
	auto copy = std::make_shared<ScriptMedia>(name);
	copy->sound = std::make_unique<Sound>(sound->defaults);
	copy->script = script;
	return copy;
}

void ScriptVideo::Release()
{
	for (CustomResource *holder : holders)
		if (surface && holder->resource == surface->Texture())
			ReplaceTexture(holder, nullptr, nullptr);
	holders.clear();
	player.Close();
	surface.reset();
}

void ParseMediaResource(const wchar_t *section, CustomResource *resource)
{
	if (resource->filename.empty()) {
		LogOverlayW(LOG_WARNING, L"Sounds and videos need a filename\n - [%ls]\n", section);
		return;
	}
	if (all_media.empty())
		ReadSettings();
	auto media = std::make_shared<ScriptMedia>(resource->name);
	const bool loop = GetIniBool(section, L"loop", false, NULL);
	if (resource->override_type == CustomResourceType::AUDIO) {
		SoundOptions sound;
		sound.path = resource->filename;
		sound.stream = GetIniBool(section, L"stream", false, NULL);
		sound.loop = loop;
		sound.gain = Gain(GetIniFloat(section, L"gain", 1, NULL));
		sound.speed = GetIniFloat(section, L"speed", 1, NULL);
		sound.offset = GetIniFloat(section, L"offset", 0, NULL);
		media->sound = std::make_unique<Sound>(std::move(sound));
	} else {
		VideoOptions options;
		options.path = resource->filename;
		options.loop = loop;
		options.hardware = video_settings.hardware;
		options.width = uint32_t(std::clamp(resource->override_width, 0, 8192));
		options.height = uint32_t(std::clamp(resource->override_height, 0, 8192));
		options.longest = video_settings.longest;
		media->video = std::make_unique<ScriptVideo>(std::move(options));
		media->video->look.srgb = resource->override_color_space != CustomColorSpace::LINEAR;
		media->video->look.mips = resource->override_mips == 0 ? 0 : 1;
		std::wstring ini_namespace;
		get_section_namespace(section, &ini_namespace);
		ReadExpression(section, L"time", &ini_namespace, &media->video->time);
		ReadExpression(section, L"speed", &ini_namespace, &media->video->speed);
	}
	resource->media = std::move(media);
	media_in_use = true;
}

void UpdateMediaResource(CommandListState *state, CustomResource *resource)
{
	ScriptVideo *const video = resource->media->video.get();
	if (!video || !video_settings.enabled)
		return;
	ID3D11Device *const device = state->mOrigDevice1;
	// Every draw of a frame shows the same picture.
	const bool moved = video->surface && video->device != device;
	if (video->frame != G->frame_no || moved) {
		if (moved)
			video->Release();
		// A recorded command list cannot say when the card is done with a picture.
		if (state->mOrigContext1->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
			return;
		video->frame = G->frame_no;
		video->shown = GetTickCount64();
		if (video->time.evaluatable) {
			video->clock = Value(video->time, state, 0);
		} else {
			// The clock stands still while nothing shows the video.
			const uint64_t ticks = G->gSystemTickCount;
			if (video->ticks)
				video->clock += std::min(double(ticks - video->ticks) / 1e6, .25) * std::max(Value(video->speed, state, 1), 0.f);
			video->ticks = ticks;
		}
		if (!video->surface) {
			video->look.bind_flags = resource->bind_flags;
			video->surface = create_video_surface(device, video->look);
			video->device = device;
		}
		video->surface->Use(state->mOrigContext1);
		video->player.Show(video->clock, *video->surface);
	}
	ID3D11Resource *const texture = video->surface ? video->surface->Texture() : nullptr;
	if (resource->resource != texture) {
		ReplaceTexture(resource, texture, texture ? video->surface->View() : nullptr);
		if (std::find(video->holders.begin(), video->holders.end(), resource) == video->holders.end())
			video->holders.push_back(resource);
	}
	resource->device = device;
}

CommandListCommand *ParseSoundCommand(const wchar_t *section, const wchar_t *key, const std::wstring &value,
	const std::wstring *ini_namespace, CommandListScope *scope)
{
	if (!wcscmp(key, L"sound.play") || !wcscmp(key, L"sound.stop")) {
		std::wstring name = value;
		if (_wcsnicmp(name.c_str(), L"NativeSound", 11)) {
			LogOverlayW(LOG_WARNING, L"%ls needs a [NativeSound...] section: %ls\n - [%ls] @ [%ls]\n", key, value.c_str(), section, ini_namespace->c_str());
			return nullptr;
		}
		if (!ini_namespace->empty())
			get_namespaced_section_name_lower(&value, ini_namespace, &name);
		auto sound = ReadNativeSound(name);
		return sound ? new NativeSoundCommand(std::move(sound), !wcscmp(key, L"sound.play")) : nullptr;
	}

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
	NativeSound::FrameAll(double(GetTickCount64()) / 1000);
	AudioFrame(G->fix_enabled);
	if (const uint32_t failures = AudioFailures(); failures != failures_seen) {
		failures_seen = failures;
		NativeSound::Problems([](const std::wstring &file, const std::string &why) { LogOverlayW(LOG_WARNING, L"Cannot play %ls: %S\n", file.c_str(), why.c_str()); });
		for (const ScriptMedia *media : all_media)
			if (media->sound)
				if (const auto error = media->sound->Error(); !error.empty())
					LogOverlayW(LOG_WARNING, L"Cannot play %ls: %S\n - [%ls]\n", media->sound->defaults.path.c_str(), error.c_str(), media->name.c_str());
	}
	if (const auto error = AudioError(); !error.empty())
		LogInfo("Mira audio: no output, %s\n", error.c_str());
	for (const ScriptMedia *media : all_media) {
		ScriptVideo *const video = media->video.get();
		if (!video || !video->surface)
			continue;
		if (GetTickCount64() - video->shown > unseen) {
			video->Release();
		} else if (const auto error = video->player.Error(); !error.empty()) {
			LogOverlayW(LOG_WARNING, L"Cannot show %ls: %S\n - [%ls]\n", video->player.options.path.c_str(), error.c_str(), media->name.c_str());
		} else if (const auto description = video->player.Description(); !description.empty()) {
			LogInfo("Mira video: [%S] %s\n", media->name.c_str(), description.c_str());
		}
	}
	if (all_media.empty()) {
		const auto left = CountAudio();
		media_in_use = left.sounds || left.files || left.streams || left.retired;
	}
}

void ForgetNativeSounds() { native_sounds.clear(); }

void SilenceMedia(const std::function<bool(uint32_t script)> &of)
{
	for (const ScriptMedia *media : all_media)
		if (media->sound && of(media->script))
			media->sound->Stop();
	for (const auto &[section, known] : native_sounds)
		if (const auto sound = known.sound.lock(); sound && of(known.script))
			sound->Stop();
}

SoundTrack::SoundTrack() = default;
SoundTrack::~SoundTrack() = default;
SoundTrack::SoundTrack(SoundTrack &&) noexcept = default;
SoundTrack &SoundTrack::operator=(SoundTrack &&) noexcept = default;

bool SoundTrack::Parse(const wchar_t *section, const std::wstring *ini_namespace)
{
	std::wstring name;
	sound.reset();
	if (!ReadLower(section, L"sound", &name))
		return false;
	ResourceCopyTarget target;
	const CustomResource *resource = target.ParseTarget(name.c_str(), true, ini_namespace, nullptr) &&
		target.type == ResourceCopyTargetType::CUSTOM_RESOURCE ? target.GetCustomResource(nullptr) : nullptr;
	if (!resource || !resource->media || !resource->media->sound) {
		LogOverlayW(LOG_WARNING, L"sound needs a resource with type = Audio: %ls\n - [%ls]\n", name.c_str(), section);
		return false;
	}
	ReadExpression(section, L"sound_gain", ini_namespace, &gain);
	ReadExpression(section, L"sound_loop", ini_namespace, &loop);
	ReadExpression(section, L"sound_offset", ini_namespace, &offset);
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
