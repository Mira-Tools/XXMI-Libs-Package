# Video memory of Mods

The DX11 runtime loads every texture and buffer a Mod uses at full size. `mira-video.ini`, in the folder of the runtime, sets what happens to them when the card runs short. The file is optional. It is read at the start, again with F10, and without a reload of the scripts through [`settings`](control.md#settings).

```ini
[VideoMemory]
budget = on
game_share = 50
card_limit = off
texture_max_size = off
background_load = off
log = on
```

| Setting | Values | Without the file |
| --- | --- | --- |
| `budget` | `on`, `off` | `on` |
| `game_share` | 10 to 80, percent of the budget | 50 |
| `card_limit` | `off`, or MiB | `off` |
| `texture_max_size` | `off`, `1024`, `2048`, `4096` | `off` |
| `background_load` | `on`, `off` | `off` |
| `log` | `on`, `off` | `on` |

## budget

Four times a second the runtime reads what Windows allows the game on the card and what the game uses (`IDXGIAdapter3::QueryVideoMemoryInfo`). `card_limit` lowers the allowance, to leave more of the card to other programs. While more than 5 % of that budget is free, nothing changes: every texture is the resource it was created as.

Once less is free, Mod textures give way until 7.5 % is free again:

1. Those no shader has used for 5 seconds go down two stored mip levels, the longest unused first. The smaller levels are copied on the card, so the disk is not read.
2. Those unused for 20 seconds are released. A DDS file is read again when it is needed, usually from the file cache of Windows. A PNG, a JPG or a texture whose file has changed or gone moves to system memory instead, if at least 2 GiB of that are free.
3. If the card is still short after 3 seconds and Mod textures together take more than what `game_share` leaves them, everything unused for 1 second is released, then textures on screen go down one level at a time, the largest first. They never go below 512 texels this way.

The driver keeps some released textures for later use. If more than 64 MiB do not return to Windows within a second and the card is still short, the runtime asks for them (`IDXGIDevice3::Trim`), at most once a minute. That frame takes about 25 ms longer.

A texture that is used again comes back at once. If it has mip levels, the draw waits only for those up to 1024 texels, and the rest follows from another thread. A texture without mip levels is read whole before the draw, as it is the first time. Textures on screen return to full size as soon as they fit.

## texture_max_size

Limits the longest edge of Mod textures. A DDS file starts at its first stored mip level that fits. Nothing is decoded or resampled. The file loads unchanged if it has no such level, if that level is not made of whole 4x4 blocks, or if it is a PNG, a JPG, an array, a cube map or an integer format.

## background_load

`on` has Mod textures read and created by another thread the first time they are used. Until a texture is ready, the slot keeps what the game bound to it. `off` loads them before the draw, so the first frame is already right.

## What is left alone

Only textures that come from a file and are read by shaders are ever changed. A texture is left alone if

- a command list copies from it, assigns or clears it, or it belongs to a pool,
- its section asks for bind flags or misc flags beyond a shader resource,
- it is bound with another format than its own.

`texture_max_size`, `background_load` and the smaller levels apply only where a pixel shader of the game reads the texture. A Mod's own `[CustomShader]` with a pixel shader, and every vertex, hull, domain, geometry or compute slot may read texels by position, so a texture bound there is always whole. It can still be released while unused, and is read again before it is used.

`->Width`, `->Height`, `->Mips`, `->Format` and comparisons of resources answer as if the texture had never been changed. `GetDimensions()` in a shader of the game, or in a patched one, reports the smaller size while it is bound.

A texture that is bound once and never again, such as from `[Constants]`, counts as unused. The shader keeps the full texture it was given, and the card keeps its memory.

## Buffers

Buffers from files are created in video memory with their contents (`D3D11_USAGE_DEFAULT`) from a mapped view of the file, which is closed right after. No copy stays in system memory. They are counted, not released.

## Log

`d3d11_log.txt` has one line with the settings whenever they are read, and at most one line every 10 seconds when something was reduced, released, restored or loaded behind the game:

```
Mod video memory: textures 1840 MiB (212, 31 smaller, 58 out), buffers 402 MiB, card 6912 of 7340 MiB, short; since the last line 12 reduced, 4 released, 9 restored, 0 loaded behind; longest restore 3.1 ms, behind 41.0 ms
```

`longest restore` is the longest a draw waited for one texture since the start, and `behind` the longest one took to return from the other thread. `Mira::Textures::GetStats()` returns the same numbers.

`Cannot load <file> again` means that a released or reduced texture could not be read again. F10 loads it anew.
