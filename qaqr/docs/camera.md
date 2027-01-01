# Free camera

A camera of the picture alone. Unreal Engine hands every pass the same View constants: the matrices of the camera, their inverses, the camera of the frame before. This module writes them again for another camera on their way to the graphics card. It does not touch the game's objects or code, so the character, the collisions and the game's own camera stay where they are.

It can fly by keys or gamepad, follow recorded keyframes, circle the character, show the camera of another module such as a MikuMikuDance motion, or only change the field of view.

What follows from that:

* The game still decides what to draw from its own camera. Things it does not see are missing in the picture. So the view keeps within `max_distance` of the game's camera, 8 metres unless set otherwise, and turns with it (`turn_with_game`). Without a character in the way, a view from the other side shows the character with little behind it.
* Text and markers that the game places over the world, such as names and damage numbers, stay where the game's camera had them.

## Settings

`mira-camera.ini` lies beside `d3d11.dll`. Without the file the module does nothing at all. It is read at the start, on F10, and through [`settings`](control.md#settings) without a reload of the scripts. A file with an error leaves the settings before in place; the overlay and the log name the line.

```ini
[camera]
toggle=f7
```

Every other key can be left out. These are the defaults:

```ini
[camera]
enabled=on
; while it flies, the game gets no input
take_input=on
; toggle, hold and slow keys
hold=off
fast=numpad0
slow=decimal
reset=home
; flying
forward=numpad8
back=numpad5
left=numpad4
right=numpad6
up=numpad9
down=numpad7
roll_left=numpad1
roll_right=numpad3
freeze_pose=off
around=off
turn_left=left
turn_right=right
turn_up=up
turn_down=down
zoom_in=add
zoom_out=subtract
turn_with_game=on
follow=off
smoothing=0
shake=0
mouse_invert_y=off
move_speed=3
turn_speed=90
roll_speed=45
wheel_zoom=1.1
mouse_turn=0.1
; how far it may go
max_distance=8
max_turn=off
; characters near the camera
no_fade=off
; the lens
fov=off
fov_offset=off
; gamepad
pad=off
pad_toggle=on
pad_chord=l3+r3
pad_move=left
pad_turn=right
pad_rise=rt
pad_sink=lt
pad_roll_left=lb
pad_roll_right=rb
pad_zoom_in=up
pad_zoom_out=down
pad_fast=l3
pad_reset=r3
```

`toggle` has no default. Key names are `a` to `z`, `0` to `9`, `f1` to `f24` except `f10`, `numpad0` to `numpad9`, `add`, `subtract`, `multiply`, `divide`, `decimal`, `up`, `down`, `left`, `right`, `prior`, `next`, `home`, `end`, `insert`, `delete`, `space`, `return`, `back`, `tab`, `escape`, `shift`, `control`, `alt` and their left and right forms such as `lshift`, `pause`, `capital`, `numlock`, `scroll`, `oem_1` to `oem_7`, `oem_plus`, `oem_minus`, `oem_comma`, `oem_period` and the mouse buttons. `off` unbinds. Two actions cannot share a key. Mods and the runtime's own hunting mode may use the same keys; both then answer, so choose others if that bothers.

* `toggle` switches the camera on where the picture is, and off again. `hold` leaves it in place while the character is played, and takes it back.
* `take_input` says what the game does without while the camera flies, see [below](#the-input). With `on` any key can be used for flying, such as `w`, `a`, `s` and `d`, and the mouse turns the view by `mouse_turn` degrees per count, `wheel_zoom` times nearer with each notch.
* `turn_with_game=on` turns the view by as much as the game's camera turns, on the spot. With `take_input=keys` or `off` that is how the mouse and the right stick turn it, with the game's own sensitivity, and what the game draws turns along. `mouse_invert_y` turns the up and down of the mouse over. The turn keys work besides.
* Movement goes along the view, up and down along the world's vertical. `fast` is four times, `slow` a quarter of `move_speed`, in metres a second.
* `smoothing`, 0 to 1, lets the picture trail the controls.
* `shake`, 0 to 1, lets the camera sway a little as if it were held by hand, in flight, at rest, and on a path or a shot. At 1 that is up to two thirds of a degree and one and a half centimetres.
* `around` names a key that takes the camera a quarter of the way around the character in under two seconds, looking at it. Four presses lead past both sides and the front. What it goes around is the subject of the [shots](#shots).
* `follow=on` takes the camera along with the character, by the place another module knows or else by the way the game's camera goes.
* `max_distance` in metres from the game's camera and `max_turn` in degrees from its direction, or `off`. The last quarter of the way slows down, so the view comes to rest at the limit. When the character walks away from a resting camera, the camera is drawn along at the limit. An overlay line says once when the view looks past what the game's camera sees.
* `no_fade` keeps characters whole when the camera comes close, see [below](#characters-near-the-camera). It works without the free camera and without a `toggle`.
* `fov` is the vertical field of view in degrees, 10 to 150, and `fov_offset` a number of degrees added to it or to the game's own. Both work without the free camera and without a `toggle`.

Switching to another place, a loading screen or a picture without the world switches the camera off. Another program in front leaves it as it is.

## The input

While the camera flies, the keys, the mouse and the gamepad are only the camera's. The character does not move and the game's own camera does not turn. Resting (`hold`), switching off, or another program in front gives the game its input back at once.

* `take_input=on`, the default: everything.
* `take_input=keys`: the way of the mouse and the right stick stay the game's. Its camera then turns with them, the view turns along, and the game draws what the view turns to. With `on` the view can turn to where the game draws little. With a gamepad set `pad_turn=off`, or the stick turns the view twice.
* `take_input=off`: nothing, as in versions before.

No key gets stuck. Keys that the game saw go down are let go of for it when the camera takes over. A key that is still held when the game gets its input back does not count as pressed: the game hears of it the next time it goes down. The same holds for the buttons and the sticks of a gamepad.

What goes on working while the camera flies: its own keys, those of the runtime, of Mods and of a tool beside the game, Alt+F4, and everything Windows handles itself, such as Alt+Tab.

How it is done on Direct3D 11: the functions of user32 and XInput that the game reads its input with (`PeekMessage`, `GetMessage`, `GetAsyncKeyState`, `GetKeyState`, `GetKeyboardState`, `GetRawInputBuffer`, `XInputGetState`) are hooked when the camera starts and released when it is off and all keys are up. Until then, and with `take_input=off`, there is no such hook. Only calls of the game itself are answered differently. On Direct3D 12 the input goes through ReShade, which wwmi-dx12 describes in `qaqr/docs/mira.md`.

Not covered:

* A PlayStation or Switch controller. The game reads those with libraries of its own, and goes on hearing them. Steam Input turns them into an XInput one.
* The mouse in a game that shows its cursor and reads no raw input: the view turns until the cursor reaches the edge of the screen.

## Characters near the camera

The game dissolves a character that its camera comes close to, in a pattern of pixels that are left out. That spoils a portrait.

* `no_fade=off`, the default: as the game has it.
* `no_fade=camera`: characters stay whole while the picture comes from the free camera or from another module's, such as a performance, and dissolve as before otherwise.
* `no_fade=on`: they always stay whole.

This is about the distance to the camera alone. A character that a skill hides, one that dissolves on leaving, and the parts that a game or a Mod hides for good stay hidden. Walls and plants near the camera dissolve as before.

The shaders of characters are recognised by what they do, when they are first drawn with a skinned mesh: one constant chooses between two opacities, the lesser of two other constants, and one in which a distance (the depth of the pixel, or the length of a vector) becomes a share between 0 and 1. The share is replaced by the end that hides nothing; whatever else goes into that opacity stays. A shader that has such a choice but does not follow this in every point is left alone, and the log says why. How the game's shaders look is known from their Direct3D 12 form, and only the choice itself; the rest is worked out. So after the first flight look at the log:

* `Near fade: 14 shaders of characters draw without it, 2 have it and are left as they are, the last one as the distance does not become a share of its own, 130 have none`. With `0 shaders` the game does it in another way than expected. If characters do not dissolve near the free camera at all, the game decides by its own camera, and there is nothing to do.
* `Near fade: 9 shaders were made before the option was on, and are not known.` The runtime only keeps the game's shaders while it is on, so switching it on for the first time needs a restart of the game. From `camera` to `on` and back does not.

## Characters that stand still

`freeze_pose` names a key, for example `freeze_pose=p`. One press while the camera flies keeps every character on screen in the pose of that moment, enemies and passers-by included, and the next one lets them go on. So a jump or a turn can be looked at from all sides.

* It is the pose alone. The game's time goes on: the scene, the weather, effects, and the place of a character. Somebody who was walking slides on in the pose, so let the character stand or jump on the spot first. With `take_input` it does not get new orders.
* Faces keep their expression as well. Cloth and hair stand still, as far as bones move them.
* Characters that come into view later move. So does one that comes back after more than a second and a half out of sight, and one that the game draws with another mesh, because its own camera went nearer or farther.
* Mods stand still like the characters they replace. So do dancers of the [stage](motion.md), while their music goes on.
* Everybody goes on when the camera rests or is switched off.

It exchanges the bones that characters are drawn with, by the way the stage makes them dance, but needs neither `mira-stage.ini` nor a skeleton that is known. In the log: `Stage: everybody on screen stands still` and `Stage: everybody goes on`. Before the press it costs nothing.

## Keyframes

Off until `path=on`, then:

```ini
path=on
path_add=insert
path_play=end
path_clear=delete
path_save=off
path_load=off
path_segment=3
path_loop=off
path_ease=on
path_place=world
path_mode=normal
path_subject_distance=5
path_target_fov=35
```

`path_add` records the view, up to 64 of them. `path_play` flies through them in `path_segment` seconds each and stops on a second press. `path_ease` starts and ends the whole way slowly. `path_mode=dolly_zoom` keeps the size of a subject `path_subject_distance` metres ahead of the first keyframe while the background changes; with a single keyframe it goes along the view to `path_target_fov`.

`path_save` and `path_load` use `mira-camera-path.txt` beside `d3d11.dll`: one keyframe per line, the position in metres, a rotation x y z w and the vertical field of view, separated by blanks. The axes are x right, y up, z forward, which in Unreal's world are Y, Z and X. Lines that begin with `;` are left out. Files that begin with `BE_CAMERA_PATH 1` hold the same rows and load as well. `path_place=view` puts the first keyframe of a loaded file where the view is, turned about the vertical, so that a path recorded elsewhere can be used here.

## Shots

```ini
shot=orbit
shot_key=multiply
shot_speed=15
shot_seconds=0
shot_height=1.2
subject_distance=4
```

`shot` is `off`, `orbit` (around the subject, degrees a second), `crane` (up, metres a second) or `truck` (to the right, metres a second); a negative speed goes the other way. `shot_key` starts it, and slows it down to a stop when pressed again. `shot_seconds=0` goes on until then. The subject is `shot_height` metres above the feet of the character when another module knows them, and otherwise the point `subject_distance` metres ahead of the game's camera, which is where a camera behind the character looks. An orbit wider than `max_distance` allows is bent to it.

## The log

With `log_level=info`, `d3d11_log.txt` has these lines:

* `Camera: View constants understood after 12 frames, 43 fields in 2656 bytes: TranslatedWorldToClip@0 …` — what was found, and the row of 16 bytes where it begins. The camera has to turn and move a little before that; the module learns while the game is played, about half a millisecond in every fourth frame.
* `Camera: matrices that change with the camera and are not understood begin at rows …` — comes after the line above if the game has some of its own. The camera works, but whatever uses them is drawn as if seen by the game's camera. If something looks wrong, this line is the first thing to report.
* `Camera: the View constants are not complete … missing: …` — the structure differs from what is known. The camera stays off. The names are those of Unreal's `ViewUniformShaderParameters`.
* `Camera: no View constants so far among … buffers …` — nothing that looks like a camera came by in a minute.
* `Camera: Views are passed over, first for …` — for a second not one View passed the check; the name is the first field that disagreed. After two seconds the module learns the layout again.
* `Camera: the input is kept from the game, prepared in 2.1 ms`, and `Camera: the game has the input again; 310 messages, 45 answers about keys and 600 about gamepads were kept from it, 2100 ways of the mouse went to the camera, 2 keys were let go of for it`. If the character moves all the same, these numbers say which way of reading the input was not seen.
* `Camera: off, by its switch; 5400 Views and 7200 other constants written, 900 Views left alone, 4.1 us each` — a View counts once per copy the game makes. The ones left alone are those of shadows, reflections and character screens.

## How it works

`CameraView` looks for sets of 16-byte rows with a perspective projection of reversed depth in them. It then searches for a pair of cameras, present and previous, that explains the most other rows as products and inverses: world to clip space, screen to world, the origin and its opposite, clip space now to clip space before. No offset is written down anywhere. Fields that are equal in one frame, such as the present and the previous camera at rest, are told apart by further frames, and Unreal's published order decides between those that never differ, such as the projections with and without anti-aliasing when there is none. The layout is complete only with everything the picture and its motion vectors need.

The shaders of game versions 3.4 and 3.5 that RenoDX publishes declare the shape of the game's View without names: 367 rows, in which the first 126 agree with Unreal 4.26 but for one more matrix among those of the previous camera, and one more vector follows. Nothing depends on that; the tests use the same shape.

Before each change every field is checked against the camera read from the same constants, so a buffer that merely resembles a View, or the View of a shadow, which keeps the main camera but looks along the light, is left alone.

`CameraFrames` picks the main view by size, shape, anti-aliasing and the number of copies, and remembers what was shown for each of the game's cameras. The previous camera of a View is looked up there, so the motion vectors always describe the way between two pictures that were shown. The jitter stays the game's.

Passes also get matrices that the game multiplied out itself. The most important one leads from the screen to a shadow map. `Carrier` recognises such matrices by the lens they begin with and puts the way from the shown camera to the game's in front. It handles the shadows of the sun and of spot lights, decals, light functions, and other copies of the camera's own matrices.

Not handled, as far as Unreal 4.26 is known:

* Light shafts and lens flares, whose centre is a point on the screen.
* The list of lamps per tile where it was culled in the camera's space on the CPU.
* Frame generation that is told the camera by the game rather than by the constants. Turn it off if edges tear while the camera flies.

## For other modules

`Mira/Camera.h` is the whole interface.

* `Patch(bytes, size)` changes constants in place. Call it once the game has filled them and before anything can read them. On Direct3D 12 that means before `ExecuteCommandLists` for every list that uses them, and for every copy: the upload heap has one per frame and further ones for passes with settings of their own. Handing the same memory in twice is harmless. `Wants(size)` tells beforehand whether a size is worth it; `Watching()` is a plain bool for the hot path. When the camera flies, constants of 4 KiB and less have to come through as well, for the shadows.
* `Frame(reload, width, height)` once per Present.
* `SetSource` takes a camera that another module plays. It gives a pose in metres with the axes above, and may tell where the character stands. `from_unreal` and `to_unreal` in `CameraRig.h` change the axes. The free camera goes before the source while it is on, and starts from where it is. The limits apply to both.
* `HoldsPose()` says that the characters are to stand still, which the stage sees to.
* `Act(action)` does what a key does, and `SetLens(fov, offset)` sets the lens until the settings are read again. Both need `mira-camera.ini`, but no `toggle` in it. They answer whether the camera is disabled, not ready or not on; what they ask for happens with the next frame. `GetStatus()` tells the rest.
* `Takes()` and `AddMouse()` are for whoever can take the input from the game: while the first asks for it, the second turns and zooms the view by what the mouse did. `CameraInput.h` has the rules about keys that are held, without any hook; `CameraInput11.cpp` is its use on Direct3D 11.

## Tests

`qaqr/tests/camera_view.cpp` makes up View constants with Unreal's arithmetic, in any order and with noise between, and checks finding, refusing, rewriting and the way from frame to frame. `camera_rig.cpp` checks the controls. `camera_input.cpp` checks what a made-up game hears of its keys before, during and after a flight, and `camera_runtime.cpp` the same with messages through the built runtime, and that no function of the system stays changed. `camera_d3d11.cpp` puts the hooks' entry points between a made-up game and the software adapter and reads the graphics memory back.
