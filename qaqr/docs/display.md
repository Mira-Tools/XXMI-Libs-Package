# Picture options

What this runtime does to the picture beyond running Mods. The options are in `mira-display.ini` beside the runtime DLL, read at start, again on every reload (F10), and without one through [`settings`](control.md#settings). Only `copies` and `hud_key` then wait for the next reload. The file is UTF-8, at most 4096 bytes. An option left out has its default. A mistake is reported on screen, and the last valid settings stay.

Without the file nothing is changed but two fixes: [copies of a character](#copies-of-a-character) and [textures by their mips](#textures).

These are the defaults once the file exists. Only `look` differs from having no file at all:

```ini
[skeleton]
copies = on

[textures]
mips = on
look = on
cache =
import =

[hide]
uid = off
outlines = off
hud = off
hud_key = off

[outlines]
width = 100

[light]
characters = off
brightness = 1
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

## Textures

A Mod names a texture by the hash of the full picture. The game also streams it in smaller, encodes it again in an update, or ships it larger in a UHD package. Each of these has a hash that no Mod knows, and stayed the game's own. Here such a texture runs the sections of the one it is known to be, `[TextureOverride]` and `filter_index` comparisons alike. A hash that a section names itself is never looked up. `match_dhash` filters are not affected.

`mips = on` uses proof alone:

* The full texture is created with its lower mips. Each of them is what the game's smaller texture has for its first.
* The game fills a larger texture's lower mips from the smaller one it replaces, so the smaller one is that texture. This is followed through any number of steps.
* The game fills a smaller texture from a mip of the larger one. The smaller one is drawn as the larger from then on, without a hash of its own.

Data that belongs to two textures proves neither, and is never used again.

`look = on` also takes textures that only look the same: five patches of each, compared by histogram and by structural similarity. What they are compared with are the full textures that were loaded while this was on, and the references of [files from elsewhere](#shared-matches). It works on a thread of its own, which starts with the first texture. A guess can be wrong, switch it off if a texture looks out of place.

### Shared matches

What was learned is kept in `mira-textures` beside the runtime DLL, or in the folder that `cache` names: `lod_tex_cache.lodcache` for proofs and guesses, `tex_look.bin` for references. Both have the format of [wwmi-dx12](https://github.com/lekarsenten/wwmi-dx12). They are written about every ten seconds of new matches, and only then does the folder appear.

At start and when either folder option changes, the runtime also reads, and never writes:

* `*.lodcache` and `*.texlook` in its own folder. Only proofs are taken from a `.lodcache`.
* The same in the folder that `import` names, and a `tex_look.bin` there. Without `import` it is `wwmi_dx12\cache` and `wwmi_dx12\texture_matches` beside the game's program, where wwmi-dx12 keeps what it learned and what it ships.

To hand matches on to wwmi-dx12, copy `lod_tex_cache.lodcache` into its `cache` folder under another name.

In the log: `Texture matches: 4843 textures known` after a load, `… proofs from …` per file read, `… looks like …` per guess.

### Limits

Textures below 64×64 pixels, arrays, and textures that are also drawn to are left alone. `track_texture_updates = 1`, WWMI's setting, is needed for textures written after creation. Unlike wwmi-dx12, a texture is not matched by the place it is drawn at.

The matching is `textures/tex_lod_*`, `tex_look_*` of wwmi-dx12 (GPL-3.0), the block decoder [bcdec](https://github.com/iOrange/bcdec) (MIT or public domain).

## Hiding

* `uid`: the player's number at the bottom right, in the Esc menu, the friends list and cutscenes, and the coordinates and time at the bottom left. The pixel shader of the interface's text is given a few tests in front of its own code. They leave out text of these colours in these places, scaled to the back buffer.
* `outlines`: the outline that the game draws around characters, modded ones included. It is a second, inflated shell of the mesh. Its vertex shader loses the push along the normal, and a small depth bias keeps it behind the mesh. It is not left out as a whole because its back faces fill clothing seen from the inside. Where the push is not found, the draw is left out. To keep an outline but change it, leave this off and use [`width`](#outline-width).
* `hud`: `on` starts with the whole interface hidden, menus included. `hud_key` switches between hidden and shown, and Escape shows it. The key is a name as in `[Key]` sections, such as `VK_F7`, and needs Shift, Ctrl and Alt to be up unless it says otherwise. A reload returns to `hud`, and so does a change of it through `settings`. Hidden are all blended draws into the back buffer, as the finished picture gets there by an opaque one. Mods do not see these draws, so a script that recognises a menu by them finds none. What Mods draw themselves on `[Present]` stays, and so do marks that are part of the scene, such as those over enemies.

Shaders are recognised by what they do rather than by hashes, the first time they are drawn with. In the log: `Hide UID: the interface's text is cut for 3840x2160` and `Outlines: a vertex shader lays them on the mesh now`. Without such a line the shader was not found: what is known of these shaders comes from their DX12 form. The runtime only keeps the game's shaders while an option here is on, a Mod has a `[ShaderRegex]` section or hunting is enabled. If none was the case, an option switched on later needs a restart of the game.

## Outline width

`width` in `[outlines]` makes the same outline thinner or wider, from 25 to 300 percent of the game's own, which still varies with the distance and with what the mesh asks for. At 100, the default, no shader is touched. `outlines = on` in `[hide]` goes first, whatever the width is.

The push along the normal is multiplied in the vertex shader, for the position of this frame and the one of the frame before alike, so a moving character leaves no trail. Where the push is not found, the outline keeps the game's width. A change is in effect with the next frame after [`settings`](control.md#settings), and a slider can send one for every step. In the log: `Outlines: a vertex shader draws them at 150% now`. `features` in the reply to `status` has `outline_width`. Wide outlines show where a mesh is open or has split normals, as the shell comes apart there.

## Light on characters

Lamps, lanterns and fires light the scenery and leave characters out. With `characters = on` they light characters like an ordinary surface, `brightness` times as strong as wwmi-dx12 found to look right, from 0 to 10. Characters cast no shadows from them, and the sun is left as it is.

The pixel shader that adds up a light is recognised by the question it asks the G-buffer, `(kind & 12) == 12` for a character, and by its answers, 13 or 12, for a kind that nothing lights. In the log: `Lights: a single lamp of the scenery light characters too`. Without such a line no shader was found, and nothing changes.

## Tests with a graphics card

`qaqr/tests/scene/run.ps1` builds a small game, runs the built `d3d11.dll` in it on a desktop of its own, and checks what it draws. It needs a graphics card, as the runtime does not wrap software devices, and a WWMI folder with `Core`.
