# Which sections match

A `[TextureOverride…]` section that is written for a hash the game does not have any longer never runs, and nothing tells. The runtime counts which sections matched anything the scripts checked in this run, and the frames of the first and the last match. It costs one store next to data the match has just read, and is kept across reloads.

`Mira::Match::Scripts()` in `DirectX11/Mira/Match.h` returns this per script, with paths relative to the runtime's folder:

| Field | Meaning |
| --- | --- |
| `meshes` | sections with `match_first_index` or `match_index_count` |
| `mesh_hits` | of those, how many matched |
| `textures`, `texture_hits` | the other sections with a hash |

`Sections(path)` returns the sections of one script. Both are for the render thread. Sections with `match_…` conditions instead of a hash are not counted.

With `calls = 1` in `d3dx.ini` the log has one line at each reload and one when the game ends:

```
Match: 40 of 214 mesh sections matched, 310 of 900 texture sections
```
