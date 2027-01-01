# Picture options

What this runtime does to the picture beyond running Mods. The options are in `mira-display.ini` beside the runtime DLL, read at start and again on every reload (F10). The file is UTF-8, at most 4096 bytes. An option left out has its default. A mistake is reported on screen, and the last valid settings stay.

Without the file nothing is changed but one fix, [copies of a character](#copies-of-a-character).

These are the defaults:

```ini
[skeleton]
copies = on

[hide]
uid = off
outlines = off
hud = off
hud_key = off
```

## Copies of a character

Two copies of one character on screen, such as an idle pose or the clone of an ultimate, run the same Mod. The Mod merges the bones of both into one buffer, so parts of either follow the other. With `copies = on`, the default, each copy has its own merged skeleton. Mods need no change.

* `on`: every copy is drawn with its own bones.
* `one`: every copy is drawn with the bones of the main one, the copy that the most passes draw.
* `off`: as the ini does it by itself.

It applies to Mods with a `[ResourceMergedSkeletonRW]` and a `[CommandListUpdateMergedSkeleton]`, the names WWMI Tools gives them. Exchanged with them are the other skeleton resources of that template and the `$merge_status_id…` and `$state_id…` variables. A Mod that keeps a skeleton per copy itself, under other names, is left alone.

Nothing happens until one frame draws the same component twice, with different objects (`vs-cb2`) and different bones. From then on the runtime keeps the first 32 bones and the position of each object as the game uploads them. By these it recognises a copy in the next frame, where all addresses are new. It stops 240 frames after the last frame with two copies.

A new copy is drawn with the first copy's bones for one frame, because WWMI draws with what was merged in the frame before.

In the log: `Skeleton copies: 12 Mods merge a skeleton` after a load, `two copies of one character, each gets its own merged skeleton` and `one copy left, back to the skeleton of the ini` as it starts and ends. `the objects of this character do not tell its copies apart` means the character draws its parts with an object each. Its copies then share one skeleton until the next reload.

The matching is `skel_copy_match` of [wwmi-dx12](https://github.com/lekarsenten/wwmi-dx12) (GPL-3.0). `qaqr/tests/skeleton_match.cpp` runs it on made-up frames.

## Hiding

* `uid`: the player's number at the bottom right, in the Esc menu, the friends list and cutscenes, and the coordinates and time at the bottom left. The pixel shader of the interface's text is given a few tests in front of its own code. They leave out text of these colours in these places, scaled to the back buffer.
* `outlines`: the outline that the game draws around characters, modded ones included. It is a second, inflated shell of the mesh. Its vertex shader loses the push along the normal, and a small depth bias keeps it behind the mesh. It is not left out as a whole because its back faces fill clothing seen from the inside. Where the push is not found, the draw is left out.
* `hud`: `on` starts with the whole interface hidden, menus included. `hud_key` switches between hidden and shown, and Escape shows it. The key is a name as in `[Key]` sections, such as `VK_F7`, and needs Shift, Ctrl and Alt to be up unless it says otherwise. A reload returns to `hud`. Hidden are all blended draws into the back buffer, as the finished picture gets there by an opaque one. Mods do not see these draws, so a script that recognises a menu by them finds none. What Mods draw themselves on `[Present]` stays, and so do marks that are part of the scene, such as those over enemies.

Shaders are recognised by what they do rather than by hashes, the first time they are drawn with. In the log: `Hide UID: the interface's text is cut for 3840x2160` and `Outlines: a vertex shader lays them on the mesh now`. Without such a line the shader was not found: what is known of these shaders comes from their DX12 form. The runtime only keeps the game's shaders while an option here is on, a Mod has a `[ShaderRegex]` section or hunting is enabled. If none was the case, an option switched on by a reload needs a restart of the game.

## Tests with a graphics card

`qaqr/tests/scene/run.ps1` builds a small game, runs the built `d3d11.dll` in it on a desktop of its own, and checks what it draws. It needs a graphics card, as the runtime does not wrap software devices, and a WWMI folder with `Core`.
