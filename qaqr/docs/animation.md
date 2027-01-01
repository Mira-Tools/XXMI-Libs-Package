# Script animation

A player can pause a script's animation, play it on or change its speed from 0.1× to 4×, through the [control channel](control.md#animation-tracks) or with a [key of their own](options.md#keys-of-your-own). Pausing holds the pose and a new speed goes on from the same position. The sections and rules are those of EFMR, so one piece of script works in both.

## Existing scripts

A script below `Mods` that reads `time` or `frame_number` in an expression gets one track, named after its file. Until someone changes its playback, both operands give exactly the engine's own values. Each file has its own clock, also when several files share a namespace.

Playback affects every read of those two operands in that file, which can include menu timers and other logic. The scripts in `Core`, `frame_time`, key transitions and other files keep their timing. A counter that a script advances itself, such as `$i = $i + 1`, still counts every run.

## Tracks in a script

```ini
[Constants]
global $idle = 0
global $idle_seconds = 0
global $stretch = 0
global $stretch_seconds = 0

[NativeAnimationIdle]
name = Idle
group = example.outfit.body
active = $idle
time = $idle_seconds

[NativeAnimationStretch]
name = Stretch
group = example.outfit.body
active = $stretch
time = $stretch_seconds
```

* Declare every variable as `global` in the same file's namespace. An output must not be `persist`, because it changes every frame, and only one section may write it.
* A track without a duration or frequency needs `time`, `frame` or both. They start at zero with the first frame. `time` advances by the elapsed seconds times the speed, `frame` by the speed with every presented frame, as whole numbers.
* The runtime writes the outputs before the `[Present]` list.
* A `group` needs `active`. The first track of a group in load order starts active. Playing another sets its `active` to 1 and the old one's to 0, and freezes the old clock. Group names are shared between scripts and ignore case. A track without a group runs on its own.
* `name` must be unique in the file. Without it the rest of the section's name is used, or the file name for `[NativeAnimation]`.
* A file with a track of its own gets no automatic one, so its `time` stays the engine's.

F10 keeps the playback of tracks with the same file, name and group, and the selected member of a group. When that member is gone the first remaining one starts active.

## Duration and frequency

```ini
[NativeAnimationPulse]
name = Pulse
duration = 2
playback = once
default_playing = false
waveform = sine
value = $amount
range = 0, 1
baseline = $manual
phase = $phase
active = $enabled
finished = $done
playing = $moving
```

| Setting | Meaning |
|---|---|
| `duration`, `base_frequency` | One of them: positive seconds, or 0 to 10 Hz. Zero holds the first phase. |
| `playback` | `loop` (default) wraps, `once` holds the last sample and sets `finished` to 1, `release` stops at the end and hands the value back. |
| `default_playing` | `true` (default) or `false`. |
| `speed_multiplier` | The speed it starts with, 0 to 10. |
| `phase` | Output: the position from 0 to 1. |
| `value`, `range`, `waveform` | Output: the waveform scaled to the range, 0 to 1 without one. |
| `baseline` | The variable whose value `value` has while the track is stopped or not selected. Without it that is the lower end of the range. |
| `active`, `finished` | Outputs, 0 or 1. |
| `playing` | Output: 1 only while the clock runs, so not while the track is paused, stopped, finished or not selected. |
| `time`, `frame` | Outputs: seconds and frames within this cycle. |

`sound`, `sound_gain`, `sound_loop` and `sound_offset` give a track, with or without a duration, a [sound](media.md#commands) that plays along. It follows the time and speed of the track and falls silent while the track is paused, stopped, finished or not selected and while the Mods are hidden.

The waveforms are `sawtooth` (default, a ramp), `pingpong` (up and down), `sine` (a smooth pulse), `step` (a jump at the midpoint) and `jitter` (a repeatable value in each of 64 intervals).

An explicit stop resets the phase and hands the value back. Playing a stopped or finished track starts it again.

## Curves

```ini
[NativeCurveLight]
source = $phase
target = $strength
samples = 0, 0.3, 1, 0.3, 0

[NativeCurveSleeve]
source = $length
available_when = $jacket
frame = 0, $short
frame = 250, neutral
frame = 500, $long
frame = 1000, $longest
```

* `samples` are 2 to 65,536 values spread evenly over 0 to 1. For other spacing use 2 to 64 lines `frame = coordinate, value` with increasing coordinates. Outside of them the end values hold.
* With one `neutral` frame and a variable for every other, the curve gives a weight for each frame instead of a value. The two neighbours of the source share the weight, and at the neutral coordinate all are zero. Use the weights to blend shapes that are given as absolute positions.
* While the variable named by `available_when` is zero, the curve uses the `neutral` coordinate, 0 unless given, and leaves the source alone.
* A curve cannot read the output of another curve.

Curves run before the `[Present]` list and again after the last script of the frame, so a value changed by a key reaches the next draw.

## Performances

```ini
[NativeMotionClockFan]
set = My dance
active = $dancing
time = $dance
phase = $progress
```

A script can follow a [performance](motion.md), for props, shapes or materials that belong to it. `active` is 1 while it plays or is paused, `time` its seconds and `phase` its progress from 0 to 1. All three are 0 otherwise. `set` limits the clock to the performance of one folder. Without it any counts. Each output needs a variable of its own that is not `persist`, and one of the three is enough.

The values are written before the `[Present]` list and belong to the picture that is drawn next, so a prop that is placed by `$dance` moves with the hand that holds it. They can be the source of a curve.

## In the log

A section with a mistake is left out and the rest of the file works. The notice in the game and the line in `d3d11_log.txt` name the setting and the section.
