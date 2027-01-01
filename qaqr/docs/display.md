# Picture options

What this runtime does to the picture beyond running Mods. The options are in `mira-display.ini` beside the runtime DLL, read at start and again on every reload (F10). The file is UTF-8, at most 4096 bytes. An option left out has its default. A mistake is reported on screen, and the last valid settings stay.

Without the file nothing is changed but one fix, [copies of a character](#copies-of-a-character).

These are the defaults:

```ini
[skeleton]
copies = on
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

## Tests with a graphics card

`qaqr/tests/scene/run.ps1` builds a small game, runs the built `d3d11.dll` in it on a desktop of its own, and checks what it draws. It needs a graphics card, as the runtime does not wrap software devices, and a WWMI folder with `Core`.
