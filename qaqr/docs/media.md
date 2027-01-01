# Sounds

A resource section with `type = Audio` is a sound. Nothing is decoded, no library is loaded and no thread exists until the first one plays.

```ini
[ResourceVoice]
type = Audio
filename = voice.mp3

[ResourceTheme]
type = Audio
filename = theme.flac
loop = 1
gain = 0.6

[KeyVoice]
key = no_modifiers VK_F7
run = CommandListVoice

[CommandListVoice]
sound_play = ResourceVoice
```

WAV, MP3, M4A, AAC, FLAC and WMA work, and so does the sound of an MP4. OGG does not: Windows cannot read it. An MP3 or AAC file has a few hundredths of a second of silence at its ends, so use WAV or FLAC for loops without a gap.

| Key | Meaning | Default |
|---|---|---|
| `filename` | As for any resource, first next to the ini, then next to `d3dx.ini` | |
| `loop` | Start over at the end | 0 |
| `gain` | Loudness, 0 to 4 | 1 |
| `speed` | Speed and pitch, 0 to 4 | 1 |
| `offset` | Where in the file playing starts, in seconds | 0 |
| `stream` | Decode while playing instead of keeping the samples in memory. Always so for files over 120 seconds | 0 |

These are the values the commands fall back to. A section is one voice: playing it again starts it over. Two sections with the same file have a voice each and share the samples. Elements of a `[Pool…]` with `type = Audio` have a voice each as well. Eight voices sound at a time. A ninth takes the place of the one that has been playing longest, with loops going after the rest and streamed sounds last of all.

## Commands

They go into any command list. Everything behind the resource is an expression, and what is left out comes from the section.

```ini
sound_play = ResourceVoice
sound_play = ResourceVoice, $gain, $loop, $offset, $speed
sound_stop = ResourceVoice
sound_pause = ResourceVoice, 1
sound_gain = ResourceVoice, $gain
sound_loop = ResourceVoice, 0
sound_speed = ResourceVoice, 1.5
sound_seek = ResourceVoice, 12.5
sound_follow = ResourceVoice, $seconds, $gain, $loop, $speed
sound_position = $where, ResourceVoice
```

`sound_play`, `sound_stop` and `sound_seek` act each time they run, so run them once and not in every frame. `sound_gain`, `sound_loop`, `sound_speed` and `sound_pause` may run in every frame. A paused sound keeps its voice and its place until `sound_pause` with 0 or another `sound_play`. `sound_position` stores the second the listener hears now, and -1 when the sound is silent.

`sound_follow` is for sounds that belong to an animation. Run it in every frame with the time of the animation in seconds. It starts the sound, jumps when the time jumps, and lets it fade out within a quarter of a second when the time stands still or the line is no longer run, so an object that is not drawn is not heard. An animation that runs at another speed has to pass that speed, or the sound will be corrected again and again. `offset` is added to the time.

Sections that play something over time by themselves take the keys `sound`, `sound_gain`, `sound_loop` and `sound_offset`, which do the same. Each such section has its own voice.

## When it is silent

Everything stops when the config is reloaded; sounds started from `[Constants]` start again. While the mods are hidden (`show_original`) the voices go on unheard. Unchanged files are not decoded again after a reload.

`mira-media.ini` next to `d3dx.ini` is optional and read with every reload:

```ini
[Audio]
enabled = 1
volume = 1
mute_in_background = 0
```

The sounds go to the default output device next to the game's own, not through its sound engine: the game's volume sliders do not reach them, the volume mixer of Windows does. They move along when Windows switches to another device.

## What the log says

* `Cannot play …` on the overlay: the file is missing or Windows has no decoder for it. The section stays silent until the next reload.
* `Mira audio: no output, …`: there is no output device. The voices run on unheard and come back with the device.

## For developers

`Mira/Audio.h` is the interface for other parts of the runtime, `Mira::Music` in `Mira/AudioMusic.h` the one for soundtracks, and `Mira::SoundTrack` in `Mira/MediaScript.h` the one for sections with a time of their own. All of them are voices of the same mixer. `Sound::Now()` and `Music::report()` tell the second the listener hears, the delay of the output device included, and it moves on smoothly between two blocks of the mixer, so a clock can lean on it. The audio thread (`AudioOutput`, `AudioMixer`) takes no lock and allocates nothing while it plays. It ends after two seconds of silence, the decoding thread (`Audio.cpp`) after ten without work. None of this touches a graphics interface. `qaqr/tests/audio.cpp` covers it and sends nothing but silence to the real device.

A port that brings its own frame loop has to call `Mira::MediaFrame()` once per frame while `Mira::media_in_use` is true.
