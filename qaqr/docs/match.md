# Matching sections after a game update

A `[TextureOverride…]` section names the mesh it is for by a hash of the game's vertex buffer. When an update of the game exports a mesh again, its hash changes and every script written for it goes silent, although often nothing the script depends on is different. The runtime counts which sections match, recognises such meshes while the game draws them, and lets the sections go by the new hash. No file of a mod is changed.

Nothing has to be set up. `mira-match.ini` in the runtime's folder can turn parts of it off; it is read again with every reload (F10):

```ini
remap = 0   ; keep the counts and tell which meshes seem to have moved, but change nothing
watch = 0   ; do not look for meshes at all, only count
```

## What is counted

For every section: whether it matched anything the scripts checked in this run, and the frames of the first and the last match. It costs one store next to data the match has just read, and is kept across reloads.

`Mira::Match::Scripts()` in `DirectX11/Mira/Match.h` returns this per script, with paths relative to the runtime's folder:

| Field | Meaning |
| --- | --- |
| `meshes` | sections with `match_first_index` or `match_index_count` |
| `mesh_hits` | of those, how many matched, under either hash |
| `remapped` | how many go by a new hash |
| `suspected`, `doubt` | how many seem to have a mesh in the game that is not certain enough, and why |
| `textures`, `texture_hits` | the other sections with a hash |

`Sections(path)` returns the sections of one script. Both are for the render thread. The control channel can offer them as `matches`:

```cpp
Mira::Control::add_command("matches", [](const Mira::Control::Call &call) { /* Mira::Match::Scripts() */ });
```

## When a mesh is recognised

An *old hash* is one that sections with an exact `match_first_index` and `match_index_count` are under and that has not been in the game in this run. A *segment* is such a pair. All draws with a skinned vertex layout whose segment some old hash also has are looked at once per mesh, by the hash of the buffer the scripts check (`vb0`, or the index buffer where `vb0` is never checked).

The old hash's sections go by a mesh's hash if **all** of this holds:

| Condition | What it rules out |
| --- | --- |
| At least two segments are the same, and they make up half of the old hash's indices or more | meshes that share a small part, such as the same eyes or teeth |
| A hash with a single segment: it has 3000 indices or more, and no other hash of any script has that segment | partial scripts that would fit any simple mesh |
| No draw of the mesh cuts through a segment of the script, and the index buffer is not shorter. Several whole segments in one draw are fine | other characters and outfits that begin with the same parts; levels of detail, which keep the smallest parts as they are but reduce the others |
| If the script covers the mesh from its first index on, nothing is drawn behind its last segment | an outfit with one more part |
| The mesh was drawn for one whole frame after its last new segment turned up | deciding before the draw that contradicts was seen |
| No second mesh fits, whether it was looked at completely or not | two outfits or two copies with different vertices |
| No other old hash fits the same mesh | scripts for two outfits that are cut into the same parts |
| The mesh's hash is not used by any script | meshes that are taken care of |
| The old hash was not in the game in this run, nor in an earlier one with the same version of the game | the outfit of the script exists and is merely not worn |
| The skeleton has as many bones as the script says, for each segment | a rebuilt skeleton, see below |
| The shape keys have the layout the script says | vertices that were added, removed or sorted anew |

From the next frame on, the sections of both hashes run for the mesh. It ends as soon as the old hash does show up, a later draw cuts through a segment, or a second mesh fits.

What is left: two outfits that are cut into exactly the same parts, with the same number of bones for each part and the same shape keys, look the same to all of these tests. If the one a script is for never appeared since the update, the other one gets its sections until it does. The pair is then remembered as two meshes for good.

### Cost

Scripts whose hashes are all known to be in the game cost nothing but a test of a flag. Otherwise each check of a vertex or index buffer looks up one bit for the segment of the draw, which takes 2 ns by itself and 7 to 9 ns per draw within the runtime. Only draws with a segment that some script waits for go further, and only the first one of a mesh does in full. A mesh whose bones have to be counted is copied once and read a frame or more later, at most one mesh per frame.

### What a mod takes from the original mesh

WWMI draws a mod's own vertices with its own indices, so the vertices of the game do not matter as such. Three things do (`Core/WWMI`):

* **The order of the bones.** `SkeletonMerger.hlsl` copies the first `$\WWMIv1\vg_count` matrices of the game's skeleton for a segment to `$\WWMIv1\vg_offset`. The game leaves out bones no vertex of the segment follows, so another number of bones means another order. The runtime reads the game's index and blend buffers once, counts the bones of each segment (highest index plus one), and compares that with the `vg_count` set in the script's section. A skeleton that has the same number of bones for every segment but in another order would go unnoticed.

  This rests on `vg_count` being counted the same way by the tools that write scripts. Meshes that scripts still match tell whether it is: for up to eight of them per version of the game, one after the other, the runtime counts the bones once and compares them, too. If three or more were compared and not one agrees, the comparison says nothing about a new mesh either. Nothing is remapped on a guess then. Such sections stay as they are, with `bones_unusable` for a doubt instead of `bones`.
* **The number of vertices**, where shape keys are concerned: the hash of the section for the game's shape key buffer (`cs-u0`) is one of its size. Unless such a section of the script matches, its shape keys would not run, and the offsets of the original vertices would be applied to those of the mod.
* **The shape key layout.** `ShapeKeyOverrider.hlsl` only replaces offsets whose sum equals `$\WWMIv1\shapekey_checksum`, and the start of a batch where it equals `$\WWMIv1\shapekey_vertex_offset_original_batch…`. The runtime reads the same constants at a dispatch of the shader WWMI marks with `filter_index = 3381.3333`.

A script that says nothing about one of them, such as one that only hides a part, is not held to it. Scripts under the same hash are judged one by one.

`doubt` says what stands in the way: `few_segments`, `ambiguous`, `bones` (another number of them), `bones_unusable` (the same, but the counts of scripts hold for no mesh), `bones_unread`, `shape_keys` (another layout), `shape_keys_unseen` (they never ran: a face that has not moved yet, or another number of vertices), `off` (`remap = 0`).

## `mira-remap.txt`

What was found is written to the runtime's folder and used from the first frame on at the next start. The file is tied to the version of the game's program (file version, link time and size). After an update nothing in it is believed until the same conditions hold again. A damaged file is ignored as a whole. Delete it to start over.

## Log

With `calls = 1` in `d3dx.ini`:

```
Match: mesh 1a2b3c4d goes by 5e6f7a8b: 7 of 8 segments and 152340 of 160002 indices are the same, so are the bones; 2 of 2 scripts
Match: mesh 1a2b3c4d does not go by 5e6f7a8b any longer: it is in the game itself
Match: 3 meshes go by the hashes found in this version of the game before
Match: 40 of 214 mesh sections matched, 8 by a new hash, 3 in doubt; 310 of 900 texture sections
Match: bone counts agree for 8 of 8 meshes the scripts know
```

The line before the last comes with each reload, and in a shorter form when the game ends. The last one comes once the eighth mesh was compared, or the third without any that agrees, and otherwise with the next reload or the end of the game if there is news.

## Limits

* A hash that was in the game with the present version of its program is not looked for again. If the game replaces a mesh without replacing its program, delete `mira-remap.txt`.
* With `track_region_hashes` only the counts are kept, as parts of a buffer have hashes of their own there.
* Textures keep their hashes. Sections with `match_…` conditions instead of a hash are not counted.
* `DirectX11/Mira/MatchRules.*` knows neither the engine nor the graphics API. `Match.cpp` is the part for 3DMigoto's sections and works wherever its command lists do; `MatchMesh.cpp` reads the game's buffers through Direct3D 11.
