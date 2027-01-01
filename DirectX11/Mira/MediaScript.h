#pragma once
// What scripts see of sounds and videos: resource sections with type = Audio and type = Video, the
// sound_ commands, and the sound keys of sections that play something over time. The syntax is in
// qaqr/docs/media.md.
#include "../CommandList.h"
#include <atomic>
#include <functional>
#include <memory>
#include <string>

namespace Mira {
class Sound;
struct ScriptVideo;

// What a [Resource...] section of type Audio or Video plays. The elements of a pool have a sound
// each, but they all show the same video.
class ScriptMedia : public std::enable_shared_from_this<ScriptMedia> {
public:
	const std::wstring name;
	uint32_t script; // the section is from
	std::unique_ptr<Sound> sound;
	std::unique_ptr<ScriptVideo> video;

	explicit ScriptMedia(std::wstring name);
	~ScriptMedia();
	std::shared_ptr<ScriptMedia> Clone(const std::wstring &name);
};

extern std::atomic<bool> media_in_use; // see Audio.h
void MediaFrame(); // once per presented frame while media_in_use
// Silences the sounds of these scripts.
void SilenceMedia(const std::function<bool(uint32_t script)> &of);

// Called with the keys every type of resource shares already read.
void ParseMediaResource(const wchar_t *section, CustomResource *resource);
// Before the scripts are read again. Commands that are still there keep their sounds.
void ForgetNativeSounds();
// Puts the picture of this frame in the resource, right before it is bound or copied from.
void UpdateMediaResource(CommandListState *state, CustomResource *resource);
// Null, with a warning on the overlay, when the line is wrong.
CommandListCommand *ParseSoundCommand(const wchar_t *section, const wchar_t *key, const std::wstring &value,
	const std::wstring *ini_namespace, CommandListScope *scope);

// The keys sound, sound_gain, sound_loop and sound_offset of a section that plays over time.
class SoundTrack {
	std::unique_ptr<Sound> sound;
	CommandListExpression gain, loop, offset;
public:
	SoundTrack();
	~SoundTrack();
	SoundTrack(SoundTrack &&) noexcept;
	SoundTrack &operator=(SoundTrack &&) noexcept;
	// After the resource sections are parsed. False when the section has no sound or names a wrong one.
	bool Parse(const wchar_t *section, const std::wstring *ini_namespace);
	explicit operator bool() const { return !!sound; }
	// In every frame that plays the section, with the time since its beginning in seconds and how many
	// of them pass per second. It falls silent by itself when the time stands still or the calls end,
	// so pausing, stopping, hiding and reloading need nothing more.
	void Follow(HackerDevice *device, double seconds, float speed = 1);
	void Stop();
};
}
