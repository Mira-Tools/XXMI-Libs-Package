# Settings of the runtime

Three optional files beside `d3d11.dll` hold what `d3dx.ini` has no place for. All are read at startup and on every reload. Without them nothing changes.

## mira-options.ini

```ini
[mira]
mods_key = f11
reload_key = off
menu_only = off
control_pipe = on
```

| Setting | Default | Meaning |
|---|---|---|
| `mods_key` | `off` | Hides every Mod and shows the game's own draws, and the next press shows the Mods again. |
| `reload_key` | `off` | Reloads the scripts, besides the `reload_config` key of `d3dx.ini`, which stays as it is. |
| `menu_only` | `off` | On, the `[Key…]` sections of scripts take no keyboard or controller input. |
| `control_pipe` | `on` | Off, the [control channel](control.md) is closed. |

A key is one name such as `f11`, `home`, `numpad4` or `xb_y`, optionally after `ctrl`, `shift` or `alt`. The `VK_` prefix is optional. A key without a modifier only works while the modifiers are up.

Here and in the `[Key…]` sections of scripts, the buttons of a controller also have the names they have on those of others, by the place they are in:

| Xbox | PlayStation | Nintendo |
|---|---|---|
| `xb_a`, `xb_b`, `xb_x`, `xb_y` | `ps_cross`, `ps_circle`, `ps_square`, `ps_triangle` | `ns_b`, `ns_a`, `ns_y`, `ns_x` |
| `xb_left_shoulder`, `xb_right_shoulder` | `ps_l1`, `ps_r1` | `ns_l`, `ns_r` |
| `xb_left_trigger`, `xb_right_trigger` | `ps_l2`, `ps_r2` | `ns_zl`, `ns_zr` |
| `xb_left_thumb`, `xb_right_thumb` | `ps_l3`, `ps_r3` | `ns_left_stick`, `ns_right_stick` |
| `xb_back`, `xb_start`, `xb_guide` | `ps_share` or `ps_create`, `ps_options`, `ps_ps` | `ns_minus`, `ns_plus`, `ns_home` |
| `xb_dpad_up` and so on | `ps_dpad_up` | `ns_dpad_up` |

`ps1_cross` to `ps4_cross` ask one controller, and a trigger can have `> 128` after it, as with `xb`. These are names only. Every controller is read through XInput, so one of Sony or Nintendo has to be presented as an Xbox controller, as Steam does. The touchpad, the microphone button and the capture button have no place there.

`mods_key` gives way to anything else that uses the same keys: `reload_key`, the reload, wipe, hunting and performance keys of `[Hunting]`, and any script. It then stays off, with a notice in the game. The `hotkeys` reply of the control channel names the winner.

A mistake in the file keeps all the previous settings, and the notice names the line. A setting that this version does not know is only noted in the log.

### While Mods are hidden

Hiding uses the engine's switch behind `show_original` and works without hunting. No draw reaches a script, and shaders that were patched or replaced go back to the game's. `[Present]` and the other global lists keep running, so an on-screen menu that a script draws there stays visible, but its keys do nothing. A held key is let go. A reload shows the Mods again.

## Silencing one Mod

When two Mods use the same key, put an empty file named `mira-menu-only.txt` into the folder of the one whose keys should go, and reload. It covers the scripts in that folder and below. The control channel and your own keys still work on them.

## Mods that are switched off

`mira-packs.ini` names folders below `Mods` that are off from the start, without renaming them:

```ini
[packs]
off = Mods\Role\Coat
off = Mods\Other
on = Mods\Other\Hat

[keys]
off = Mods\Role\Shoes
```

`[packs]` switches off all scripts in a folder and below, and `[keys]` only silences the keys of these scripts, or has them respond although there is a `mira-menu-only.txt`. Both take any number of lines. Where several name a script, the innermost folder decides, so `Mods\Other\Hat` stays on here. A folder that does not exist does no harm. Paths are relative to the runtime, in UTF-8, and may use either slash.

What is switched off behaves as if it were not installed, except that its files are read and its memory is taken. See [`pack`](control.md#pack) for what that covers, and for switching while the game runs. The runtime never writes this file. It is read again on a reload only when its text is another one, so that what a tool has switched since stays until then. Folders that others need are switched off all the same.

A mistake in the file keeps the previous choices, and the notice names the line.

## Keys of your own

`mira-binds.ini` gives keys to animation tracks and to `[Key…]` sections, also to silenced ones.

```ini
[BindIdle]
key = ctrl f5
file = Mods\Pack\body.ini
track = Idle
action = toggle

[BindHalfSpeed]
key = ctrl f6
file = Mods\Pack\body.ini
action = speed
speed = 0.5

[BindCoat]
key = ctrl f7
file = Mods\Pack\coat.ini
section = KeyCoat
action = back
```

| Setting | Meaning |
|---|---|
| `key` | As above. Several binds and scripts can share a key and then all respond. |
| `file` | The script's path from the runtime's folder. |
| `track` | A track's name. Without it the first track of the file. |
| `section` | A `[Key…]` section instead of a track. |
| `action` | For a track `toggle` (default), `play`, `pause`, `stop` or `speed`. For a section `press` (default) or, for a cycle, `back`. |
| `speed` | 0.1 to 4, for `action = speed`. |

`press` acts like the section's own key, including `hold`. A bind that is incomplete or has no target is left out with a notice, and the others work. When its script is not loaded, as with a Mod that is switched off, only the log says so. The keys follow the same rules as those of scripts: they need the game window in front when `check_foreground_window` is on, and `toggle_input` can switch them off.
