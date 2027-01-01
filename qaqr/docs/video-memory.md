# Video memory of Mods

The DX11 runtime loads every texture and buffer a Mod uses at full size. `mira-video.ini`, in the folder of the runtime, sets what happens to them when the card runs short. The file is optional. It is read at the start, again with F10, and without a reload of the scripts through [`settings`](control.md#settings).

```ini
[VideoMemory]
budget = on
game_share = 50
card_limit = off
texture_max_size = off
mips = off
background_load = off
log = on
```

| Setting | Values | Without the file |
| --- | --- | --- |
| `budget` | `on`, `off` | `on` |
| `game_share` | 10 to 80, percent of the budget | 50 |
| `card_limit` | `off`, or MiB | `off` |
| `texture_max_size` | `off`, `1024`, `2048`, `4096` | `off` |
| `mips` | `on`, `off` | `off` |
| `background_load` | `on`, `off` | `off` |
| `log` | `on`, `off` | `on` |

## budget

Four times a second the runtime reads what Windows allows the game on the card and what the game uses (`IDXGIAdapter3::QueryVideoMemoryInfo`). `card_limit` lowers the allowance, to leave more of the card to other programs. While more than 5 % of that budget is free, nothing changes: every texture is the resource it was created as.

Once less is free, Mod textures give way until 7.5 % is free again:

1. Those no shader has used for 5 seconds go down two mip levels, the longest unused first. The smaller levels are copied on the card, so the disk is not read. If the file has none, [they are made](#levels-the-file-does-not-have), unless the texture can go out right away.
2. Those unused for 20 seconds are released. A DDS file is read again when it is needed, usually from the file cache of Windows. A PNG, a JPG or a texture whose file has changed or gone moves to system memory instead, if at least 2 GiB of that are free.
3. If the card is still short after 3 seconds and Mod textures together take more than what `game_share` leaves them, everything unused for 1 second is released, then textures on screen go down one level at a time, the largest first. They never go below 512 texels this way.

The driver keeps some released textures for later use. If more than 64 MiB do not return to Windows within a second and the card is still short, the runtime asks for them (`IDXGIDevice3::Trim`), at most once a minute. That frame takes about 25 ms longer.

A texture that is used again comes back at once. If only its smaller levels are on the card, the draw gets those, and the whole texture follows from another thread. If it was released and its file has mip levels, the draw waits for those up to 1024 texels. A released texture without mip levels is read whole before the draw, as it is the first time. Textures on screen return to full size as soon as they fit.

## Levels the file does not have

Most textures of Mods are BC7 without mip levels. When such a texture has to go down, a compute shader makes the smaller levels from its first one. After that it is like any other: it can go down further, and comes back from its file, bit for bit. Every level is the average of the first one, for sRGB formats in linear light, so none is made from one that was compressed before. Nothing is written to the disk.

- This is for BC7, BC1, BC3, BC4 and BC5 (`UNORM`), with both sides at least 256 texels and made of whole 4x4 blocks. BC7 is encoded with modes 5 and 6. Other formats without mip levels go out, but not down.
- A side is only ever halved exactly. A texture of 1000 x 1000 gets the levels down to 125, one with powers of two gets all.
- The runtime measures how close the encoded levels are to the averages, over the blocks that have any detail. Below 30 dB in color or in alpha, the texture stays as it is and is not tried again. Made-up cloth reaches 44 dB, four unrelated channels 35, a steep relief in two channels 33 in BC7 and 35 in BC5, and random blocks, which are left alone, 19.
- One frame reads up to 4 million texels, that is a quarter of a 4096 x 4096 texture. On an RTX 5080 this takes 0.12 ms, 0.5 ms for the whole texture with all levels, and less than 0.1 ms of the thread that renders. The new texture is created on the other thread. The result is read back some frames later without waiting. Until then the texture is what it was, and both are on the card.
- The shader is compiled on another thread once 82 % of the budget is in use, or `mips` needs it, which takes about half a second. It is first used 3 seconds after that, as the driver compiles it again in the background.

A texture that went down this way has mip levels where it had none, so it also looks smoother from a distance.

## texture_max_size

Limits the longest edge of Mod textures. A DDS file starts at its first stored mip level that fits. Nothing is decoded or resampled, and no levels are made for this. The file loads unchanged if it has no such level, if that level is not made of whole 4x4 blocks, or if it is a PNG, a JPG, an array, a cube map or an integer format.

## mips

`on` completes the mip levels of textures that a pixel shader of the game samples and whose file has only one, in the way [described above](#levels-the-file-does-not-have). The first level stays as it is. The texture is used as it was loaded until all levels are there. This takes away the flicker of fine detail at a distance, and the card reads less from memory for it. The picture changes, which is why it is off by default.

The levels take a third more memory, and count against the budget. None are made while the card is short or would be with them, nor while textures wait to return to full size. When the card runs short, they are what the texture goes down to. `off` takes them away again.

## background_load

`on` has Mod textures read and created by another thread the first time they are used. Until a texture is ready, the slot keeps what the game bound to it. `off` loads them before the draw, so the first frame is already right.

## What is left alone

Only textures that come from a file and are read by shaders are ever changed. A texture is left alone if

- a command list copies from it, assigns or clears it, or it belongs to a pool,
- its section asks for bind flags or misc flags beyond a shader resource,
- it is bound with another format than its own.

`texture_max_size`, `mips`, `background_load` and the smaller levels apply only where a pixel shader of the game reads the texture. A Mod's own `[CustomShader]` with a pixel shader, and every vertex, hull, domain, geometry or compute slot may read texels by position, so a texture bound there is always whole. It can still be released while unused, and is read again before it is used.

`->Width`, `->Height`, `->Mips`, `->Format` and comparisons of resources answer as if the texture had never been changed. `GetDimensions()` in a shader of the game, or in a patched one, reports the size and levels it has while it is bound.

A texture that is bound once and never again, such as from `[Constants]`, counts as unused. The shader keeps the full texture it was given, and the card keeps its memory.

## Buffers

Buffers from files are created in video memory with their contents (`D3D11_USAGE_DEFAULT`) from a mapped view of the file, which is closed right after. No copy stays in system memory. They are counted, not released.

## Log

`d3d11_log.txt` has one line with the settings whenever they are read, and at most one line every 10 seconds when something was reduced, released, restored or loaded behind the game:

```
Mod video memory: textures 1840 MiB (212, 31 smaller, 58 out), buffers 402 MiB, card 6912 of 7340 MiB, short; since the last line 12 reduced, 4 released, 9 restored, 0 loaded behind; longest restore 3.1 ms, behind 41.0 ms
```

`longest restore` is the longest a draw waited for one texture since the start, and `behind` the longest one took to return from the other thread. `Mira::Textures::GetStats()` returns the same numbers.

Once levels have been made on the card, the line ends with what that came to:

```
...; made on the card since the start: 41 smaller (486 MiB less), 0 mip chains (0 MiB more), 2 not good enough
```

`smaller` are textures that were reduced to levels their file does not have, and what that freed at the time. `mip chains` are those completed with `mips`, and what they took.

`Cannot load <file> again` means that a released or reduced texture could not be read again. F10 loads it anew.
