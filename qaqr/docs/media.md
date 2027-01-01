# Sounds and videos

## Sounds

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

### Commands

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

[`[NativeAnimation…]` sections](animation.md#tracks-in-a-script) take the keys `sound`, `sound_gain`, `sound_loop` and `sound_offset`, which do the same. Each such section has its own voice.

### When it is silent

Everything stops when the config is reloaded; sounds started from `[Constants]` start again. While the mods are hidden (`show_original`) the voices go on unheard. Unchanged files are not decoded again after a reload.

The sounds go to the default output device next to the game's own, not through its sound engine: the game's volume sliders do not reach them. In the volume mixer of Windows they have an entry of their own, Mira. They move along when Windows switches to another device.

### Sections of EFMR

Scripts made for EFMR have sounds of their own kind, for a click, a line or a hum. They work here as well:

```ini
[NativeSoundClick]
file = click.wav

[NativeSoundLine]
files = line1.mp3, line2.wav, line3.mp3
cooldown = 8
duck_music = on

[CommandListSwitch]
$outfit = 1 - $outfit
sound.play = NativeSoundClick
sound.play = NativeSoundLine
```

| Key | Meaning | Default |
|---|---|---|
| `file` or `files` | One file, or up to 64 of which one is picked. Found as for any resource | |
| `pick` | `no_repeat` picks any but the last one, `random` any, `in_order` one after the other | `no_repeat` |
| `volume` | 0 to 4 | 1 |
| `pitch` | Speed and pitch, 0.25 to 4. With two numbers any between them each time | 1 |
| `loop` | Until `sound.stop` | `off` |
| `fade` | Seconds. Loops fade in and out, others out when they are stopped | 0.05 |
| `cooldown` | Seconds in which another `sound.play` does nothing | 0 |
| `duck_music` | Turns the music of performances, and sounds with `bus = bgm`, down to a third meanwhile. The game's own music has a [setting of its own](motion.md#the-games-own-sound) | `off` |
| `bus` | `sfx`, `voice` or `bgm`. The volumes of the game's settings are not known here, so only `bgm` makes a difference | `sfx` |

Several commands for one sound in a frame count as the last of them. Playing a file that is still heard starts it over. `spatial`, `model`, `bone` and the distances are accepted without effect, because nothing here knows where things of the game are; the log says so. A reload ends these sounds.

## Videos

A resource section with `type = Video` is an ordinary Texture2D that shows the picture of this moment. It can be bound to any texture slot, copied, and used in a custom shader.

```ini
[ResourceScreen]
type = Video
filename = screen.mp4
loop = 1

[TextureOverrideScreen]
hash = 01234567
this = ResourceScreen
```

| Key | Meaning | Default |
|---|---|---|
| `filename` | MP4, MOV, M4V, MKV, WMV, AVI and whatever else Windows plays. H.264 works everywhere; HEVC, VP9 and AV1 need Windows' extension for them | |
| `loop` | Start over at the end. Otherwise the last picture stays | 0 |
| `speed` | An expression, read in every frame. 0 pauses, below that counts as 0 | 1 |
| `time` | An expression with the second to show, instead of a clock of its own. `speed` is not used then | |
| `color_space` | `sRGB` for slots where the game has sRGB textures, which is where colours go, or `Linear` | `sRGB` |
| `width`, `height` | Scale the pictures. One of them alone keeps the proportions | size of the video, at most `max_size` |
| `mips` | 0 makes all the smaller levels as well, which helps with screens seen from afar | 1 |

With `loop`, a `time` past the end counts on from the beginning, and one that wraps by itself, like the phase of an animation, comes round without a pause. Moving on in time is cheap. Jumping far or going backwards makes the decoder look for the place, and the old picture stays until it has it.

The video makes no sound. Give the same file to a resource with `type = Audio` and start both together.

What it costs follows from use. Nothing is opened until something binds the resource, and nothing is decoded that is not going to be shown. Without a `time` the clock stops when the resource is not bound. After three seconds without use the decoder, the file and all textures are let go; the next use opens them again, and the texture is empty for the few frames that takes. The device the card decoded with stays for another half minute, because making it is the slow part. A copy by reference (`ResourceB = ref ResourceScreen`) keeps the texture but is no use of the video: bind the resource itself.

The video engine of the card decodes where it can, on a device of its own, and hands two finished pictures at a time to the game's device, which copies the one that is due. With the texture itself that makes three textures of the final size, and the decoder keeps about ten pictures of its own: some 80 MB in all for 1080p. A frame of the game pays a few hundredths of a millisecond. If the card does not know the format, or with `hardware = 0`, the processor decodes on up to four threads, and there is only the one texture, 8 MB for 1080p. Videos that play at the same time share the device. `width` and `height` are the way to save memory for a video that only fills a small surface.

## Settings

`mira-media.ini` next to `d3dx.ini` is optional and read with every reload, or without one through [`settings`](control.md#settings). `hardware` and `max_size` then apply to the videos of the next reload:

```ini
[Audio]
enabled = 1
volume = 1
mute_in_background = 0

[Video]
enabled = 1
hardware = 1
; longer sides are scaled down to this, 0 for no limit
max_size = 1920
```

## What the log says

* `Cannot play …` on the overlay: the file is missing or Windows has no decoder for it. The section stays silent until the next reload.
* `Cannot show …`: the same for a video. "decoding this format" with 0xc00d5212 or 0xc00d36b4 means that Windows lacks the codec.
* `Mira video: [resource…] 1920x1080, 30 pictures per second, decoded by the card`: it is open. `processor` instead of `card` is the slower way.
* `Mira audio: no output, …`: there is no output device. The voices run on unheard and come back with the device.

## For developers

`Mira/Audio.h` is the interface for other parts of the runtime, `Mira::Music` in `Mira/AudioMusic.h` the one for soundtracks, and `Mira::SoundTrack` in `Mira/MediaScript.h` the one for sections with a time of their own. All of them are voices of the same mixer. `Sound::Now()` and `Music::report()` tell the second the listener hears, the delay of the output device included, and it moves on smoothly between two blocks of the mixer, so a clock can lean on it. The audio thread (`AudioOutput`, `AudioMixer`) takes no lock and allocates nothing while it plays. It ends after two seconds of silence, the decoding thread (`Audio.cpp`) after ten without work. None of this touches a graphics interface. `qaqr/tests/audio.cpp` covers it and sends nothing but silence to the real device.

`Mira/MediaVideo.h` is the decoder, with a thread for each open video. It hands pictures to a `VideoSurface`, which is all a graphics interface has to provide: `Upload()` takes rows of BGRA, or NV12 where `WantsNv12()` says so, together with what is needed to convert it. `D3D11Surface` in `Mira/MediaSurface.h` is the one the runtime uses, and `create_video_surface` is where another one goes. Of a device that cannot share textures it asks only `CreateTexture2D`, `CreateShaderResourceView` and `UpdateSubresource` of the whole texture, so it also works on the wrapped device of WWMI-DX12, with the processor decoding. `MediaDevice.cpp` belongs to the DX11 runtime alone; leaving it out turns decoding on the card off. `qaqr/tests/video.cpp` covers all of it, with the card where there is one.

A port that brings its own frame loop has to call `Mira::MediaFrame()` once per frame while `Mira::media_in_use` is true, and to count `G->frame_no` and `G->gSystemTickCount` as the runtime does.
