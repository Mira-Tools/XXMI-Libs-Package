# Control channel

Mira and other tools on the same computer can operate the loaded Mods through a named pipe instead of sending keys to the game window. It works while the game is in the background, and every request gets a reply that says whether it took effect. A tool can reload the scripts, hide and show all Mods, use the keys that scripts declare, set the variables of those keys and play script animation. The pipe cannot read or write files, run code or read memory; [`game`](#game) lists names and layouts of the game's classes, where that is switched on, but no values.

Framing, access rights, reply fields and error names are those of EFMR's control pipe, so one client serves both. The [last section](#differences-from-efmr) lists what differs.

## Connecting

The pipe is `\\.\pipe\XXMI.Control.<pid>`, where `<pid>` is the game's process id. It exists from the first frame after the Mods have loaded. The log records `Control pipe XXMI.Control.<pid>`, or `Control pipe unavailable error=<code>` with a Win32 error.

1. Open the pipe with `CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr)`.
2. Call `SetNamedPipeHandleState` with `PIPE_READMODE_MESSAGE`.
3. Check that `GetNamedPipeServerProcessId` returns the game's process id.

The pipe serves one client at a time. Opening it while another client is connected fails with `ERROR_PIPE_BUSY` (231); wait and try again. The runtime closes a connection that sends nothing for 30 seconds, and one that does not read its reply within 5 seconds. Connect for a batch of requests rather than keeping the pipe open.

* Only local clients are accepted.
* The access list admits SYSTEM and the user account that runs the game and, when the game runs elevated, elevated administrators.
* The integrity label equals the game's own level and forbids reading and writing from below, so a tool that is not elevated cannot connect to an elevated game.
* The runtime creates the first instance of the name. When another process already holds it, the runtime does not serve.

## Messages

Each request is one pipe message of at most 1024 bytes. Each reply is one pipe message of UTF-8 JSON, at most 1 MiB. Send the next request only after reading the reply.

```
xxmi/1 <id> <command> [<argument> ...]
```

* A request consists of printable ASCII words separated by single spaces. One final LF or CRLF is allowed.
* `<id>` is chosen by the client and returned in the reply. It has 1 to 64 characters from `A-Z`, `a-z`, `0-9`, `.`, `_` and `-`.
* A number is a decimal integer from 0 to 4294967295 without a sign or leading zeros. A value is a finite decimal of at most 32 characters, for example `0.5`, `-2` or `1.5e-1`.

Every reply has `protocol` (always `1`), `id`, `ok` and, when `ok` is `false`, `error`. Ignore fields you do not know.

## Commands

| Request | Effect |
|---|---|
| `status` | Reports the runtime's version and state. |
| `reload` | Reloads the scripts as F10 does and replies when that has settled. |
| `mods hide`, `mods show` | Hides or shows every Mod, as `mods_key` does. |
| `hotkeys` | Lists the key bindings, their files and conflicts. |
| `files <generation> <offset>` | Lists the loaded scripts one page at a time. |
| `matches [<generation> <offset>]` | Counts the sections that match the game, for each script, one page at a time. |
| `matches <generation> <script> <offset>` | Lists the sections of one script, one page at a time. |
| `matches forget` | Forgets which meshes were found to have a new hash, and looks anew. |
| `settings [<name> ...]` | Reads the settings files again that changed, without the scripts. |
| `pack` | Lists the Mod folders and whether they are switched on. |
| `pack enable <generation> <packs> [disable <packs>] [force]` | Switches Mod folders on, and others off, without loading the scripts. `pack disable` takes the same in reverse. |
| `pack keys on <generation> <packs>`, `pack keys off …` | Lets the script keys of Mod folders respond or not. |
| `values <generation> <variables>` | Tells what these variables hold now. |
| `values <generation> pack <pack>` | The same for all variables that the keys of a Mod folder set. |
| `diagnostics [<level>]` | Tells or changes how much goes into the log. |
| `perf` | Reports frame times, video memory and what the engine, each Mod and each script cost. |
| `perf compare`, `perf cancel` | Measures the scene with and without the Mods, or ends that early. |
| `list` | Lists script keys with their variables, animation tracks and menus. |
| `key <generation> <key> [back]` | Uses a script key once. |
| `set <generation> <variable>=<value> ...` | Sets variables of script keys, all of them or none. |
| `play`, `pause`, `stop <generation> <track>` | Operates an [animation track](animation.md). |
| `speed <generation> <track> <value>` | Sets its speed from 0.1 through 4. |
| `button <generation> <menu> <control> [secondary]` | Uses a button of an on-screen menu. |
| `slider <generation> <menu> <control> <value>` | Sets a slider of an on-screen menu. |

Other parts of the runtime add [commands of their own](#commands-of-other-modules). `features` in the reply to `status` names what this build and configuration offers.

### status

The pipe answers `status` itself, even while the game presents no frames.

```json
{"protocol":1,"id":"s1","ok":true,"version":"1.4.6.30","ready":true,"generation":2,"hidden":false,"menuOnly":false,"reloading":false,"scripts":31,"nativeEntries":0,"fallbackPacks":0,"failures":0,"features":["animation","binds","menu_only","mods_key","set"]}
```

| Field | Meaning |
|---|---|
| `ready` | Frames are running and the Mods are loaded. Every other command returns `not_ready` before. |
| `generation` | Changes with every load of the scripts, and when Mods are [switched off or on](#pack). Indices are valid only within one generation. |
| `hidden`, `menuOnly` | All Mods are hidden, and the [`menu_only`](options.md) setting is on. |
| `reloading` | A reload is waiting or under way. |
| `scripts` | Loaded script files without `d3dx.ini`. |
| `failures` | Warnings about the scripts since the last load began, as counted by the notices in the game. |
| `features` | `set` and `animation` for those commands, `mods_key`, `menu_only` and `binds` for the [settings](options.md), and names that other parts add. |

A field can lag a change by one frame. `nativeEntries` and `fallbackPacks` are always zero here.

### reload

```json
{"protocol":1,"id":"r1","ok":true,"generation":3,"scripts":31,"nativeEntries":0,"fallbackPacks":0,"shaderConflicts":0,"failures":0,"unprovided":0,"ms":812.4}
```

The engine reloads on the render thread, so the game stands still for `ms` and the reply comes after that. It has no earlier set to return to: a script with mistakes loads in part, and `failures` counts the warnings. Requests made while a reload is waiting share its result. The log gets one line for each, also after F10:

```
Reload settled request=<ids> ok=1 generation=<n> scripts=<n> failures=<n> ms=<ms>
```

### mods

`{"protocol":1,"id":"m1","ok":true,"hidden":true,"changed":true}`. `changed` is `false` if the Mods were already in that state. A reload shows the Mods again. See [what hiding covers](options.md#while-mods-are-hidden).

### files

Take `generation` from `status` and start at offset `0`. Use each non-null `next` as the next offset. A page has up to 512 paths, relative to the runtime's folder, in load order. A nonzero offset at or beyond the end returns `range`. On `stale` start again. Paths that lead outside the folder are left out.

### matches

Tells which `[TextureOverride…]` sections match anything in the game, and which go by the new hash of their mesh after an update. [match.md](match.md) explains how that is found out. `features` has `matches`.

`matches` alone returns the first page for the present generation. Use each non-null `next` as the next offset, together with the `generation` of the first page. A page has up to 512 entries. A nonzero offset at or beyond the end returns `range`, a script that does not exist `not_found`, and after a reload both forms return `stale`.

```json
{"protocol":1,"id":"m1","ok":true,"generation":2,"frame":5012,"remap":true,"disabled":null,
 "meshes":214,"meshHits":40,"remapped":8,"suspected":3,"textures":900,"textureHits":310,
 "bones":{"agree":8,"compared":8,"usable":true},
 "scripts":[
  {"index":0,"path":"Mods\\Role\\Coat\\mod.ini","meshes":8,"meshHits":8,"remapped":8,"suspected":0,"textures":12,"textureHits":9,"doubt":null}],
 "next":null}
```

| Field | Meaning |
|---|---|
| `frame` | The present frame, on the same scale as `first` and `last` below. |
| `remap` | `false` with `remap = 0` in `mira-match.ini`: meshes are found but sections stay with their own hash. |
| `disabled` | `null`, or why meshes are not looked for at all: `watch` for `watch = 0`, `track_region_hashes` for that setting in `d3dx.ini`. The hits are counted all the same. |
| `meshes`, `meshHits` | Sections with `match_first_index` or `match_index_count`, and those that matched in this run, under either hash. |
| `remapped` | Sections that go by a new hash. |
| `suspected`, `doubt` | Sections whose mesh seems to be in the game under another hash without being certain enough, and [why](match.md#what-a-mod-takes-from-the-original-mesh) for the last of them. |
| `textures`, `textureHits` | The other sections with a `hash`. |
| `bones` | Whether the bone counts of scripts hold for meshes they still match: how many of those compared agree. They are of no use once three or more were compared and none agrees. |
| `index` | The `<script>` argument. |
| `path` | The same text as in `files`. `d3dx.ini`, which `files` leaves out, for sections of its own, and `null` for a script outside the runtime's folder. |

The numbers at the top are those of all scripts, on every page. Only scripts with such a section are listed.

```json
{"protocol":1,"id":"m2","ok":true,"generation":2,"frame":5040,"script":0,"path":"Mods\\Role\\Coat\\mod.ini",
 "sections":[
  {"section":"textureoverridecomponent0","type":"mesh","hash":"1a2b3c4d","current":"5e6f7a8b","doubt":null,"first":12,"last":5040}],
 "next":null}
```

`matches forget` puts every section back to its own hash, deletes `mira-remap.txt` and starts over with the scripts as they are. `features` has `matches_forget`. The reply has the `generation`, which stays, and `undone`, the number of meshes that went by a new hash. The same meshes may be found again a few frames later. What is in the game in this run stays known, and soon is in the new file.

`hash` is the one in the script and `current` the one the section goes by now, the same unless it was remapped. `type` is `mesh` or `texture`. `first` and `last` are the frames of the first and the last match in this run, or `null`.

### settings

Applies changes to the files below while the game goes on. The scripts are not loaded again, so nothing stands still, and the `generation` stays. `features` has `settings`.

| Name | Files |
|---|---|
| `camera` | [`mira-camera.ini`](camera.md#settings) |
| `display` | [`mira-display.ini`](display.md) |
| `game` | [`mira-game.ini`](objects.md#settings), in Wuthering Waves only |
| `match` | [`mira-match.ini`](match.md) |
| `media` | [`mira-media.ini`](media.md#settings) |
| `packs` | [`mira-packs.ini`](options.md#mods-that-are-switched-off) |
| `stage` | [`mira-stage.ini`](motion.md#settings), and the folder of the performances with their `set.ini` and `faces.ini`, and `mira-faces.ini` |
| `video` | [`mira-video.ini`](video-memory.md) |

```json
{"protocol":1,"id":"s1","ok":true,"read":["display"],"unchanged":["match","media","packs","stage","video"],
 "failed":[{"file":"mira-camera.ini","line":3,"problem":"fov does not take x"}],"reload":false}
```

| Field | Meaning |
|---|---|
| `read` | Whose files were read again. They are in effect with the next frame. |
| `unchanged` | Whose files have the size and time they had when they were last read, for whatever reason. They are left alone. |
| `failed` | Files with a mistake. Such a file is refused as a whole and the settings before stay, as with a reload. `line` is `null` where it is not known. A file is listed until it changes, without being read again. |
| `reload` | Something that was read only takes effect with the next `reload`: `copies` and `hud_key` in `mira-display.ini`, `hardware` and `max_size` for the videos that scripts already have. |

Modules that take anything for a value, `match`, `media` and `video`, only fail when another program keeps the file from being read. A reply can name modules that this list does not have, and lacks the ones a build is without. `mira-options.ini` and `mira-binds.ini` are not among them, as keys are bound when the scripts are loaded.

A request looks at the size and time of the files on the render thread, which takes 0.01 to 0.02 ms a file when none changed, so a slider may send one for every step it writes. Names after `settings` limit it to those modules, and one that this build does not have gives `not_found`. A slider should name its own: while the stage is on, every performance counts as two files. Write the file first, best under another name that then takes the place of the old one. The log gets a line for each request that found a change:

```
Control settings request=<id> read=<names> failed=<files> reload=<0 or 1>
```

### pack

Switches a Mod folder off and another one on without renaming files, and without loading the scripts: the game does not stand still. `features` has `pack`.

`pack` lists the Mod folders.

```json
{"protocol":1,"id":"p1","ok":true,"generation":5,"packs":[
 {"index":0,"path":"Mods\\Role\\Coat","enabled":true,"keys":true,"native":false,"scripts":1,"bindings":4,"requiredBy":[2]}]}
```

| Field | Meaning |
|---|---|
| `index` | The number for `pack` requests with the generation of the same reply. A load of the scripts can change it, switching does not. |
| `path` | The folder, relative to the runtime's. Scripts belong to the outermost folder below `Mods` that holds a script itself. So folders that only sort others are none, at any depth, and a script directly in `Mods` stands alone. One Mod can have several of these folders when it has no script at its top: they are those whose path starts with the Mod's. |
| `enabled` | `false` while the folder is switched off. It stays in the list. |
| `keys` | `false` while its script keys do not respond, either by `pack keys off` or by [`mira-menu-only.txt`](options.md#silencing-one-mod). |
| `native` | Always `false`. |
| `scripts`, `bindings` | Number of script files and of `[Key…]` sections. |
| `requiredBy` | Folders that would lose something if this one alone were switched off. |

`<packs>` is one index or several joined by commas, without spaces, where `3-7` stands for all from 3 through 7. To replace one outfit by another, put both in one request, so that no frame shows both or neither:

```
> xxmi/1 p2 pack enable 5 3 disable 0
< {"protocol":1,"id":"p2","ok":true,"generation":6,"scripts":31,"nativeEntries":0,"fallbackPacks":0,"shaderConflicts":0,"failures":0,"unprovided":0,"ms":50.2}
```

* A folder that is switched off behaves as if it were not installed: none of its `[TextureOverride]`, `[ShaderOverride]` and `[ShaderRegex]` sections apply, its lines in `[Present]` and the like do not run, its keys do nothing and a held one is let go, its animation stands still and its sounds fall silent. Shaders that its patterns had changed are the game's again. What it had bound is taken out of the slots. Its keys and tracks are missing in `list` and `hotkeys`, and the other ones keep their indices.
* Everything takes effect between two frames. A Mod that is switched on first rehearses for three frames, in which the one it replaces is still there, and the reply comes after that. A Mod with a skeleton of its own shows the bones it gathered in the frame before, so without that there would be a frame with old bones or with the game's own model. Nothing that it draws in this time is seen.
* Its variables keep what they held, as do persistent ones in `d3dx_user.ini`. Its `[Constants]` have run when the scripts were loaded, also when it was off by then, and do not run again. What it last wrote into the variables of the framework or of another Mod stays there until a load.
* The choices last until the game exits and survive F10. The runtime writes nothing to disk. A manager that wants to keep them writes [`mira-packs.ini`](options.md#mods-that-are-switched-off), which is read at the start, on F10 when it has changed, and through [`settings packs`](#settings), so writing the file and sending that is another way to switch.
* A folder whose shared variables, command lists or filled resources, such as a buffer of bones, another enabled folder uses is not switched off alone. The reply is the error `required`, and nothing changes. `requiredBy` names each folder with the `needs` it would lose and the first shared name. Switch those off in the same request or leave the folder on. Resources with a file of their own do not count, as they stay available, and neither do writes to another folder's variables. What a script finds out by a number alone, such as a `filter_index` from another Mod, is not known here.
* With `force` at the end it is switched off all the same. Command lists of it that others call still run, and its variables can still be read, but nothing of its own runs any longer that would keep them up to date.

```json
{"protocol":1,"id":"p3","ok":false,"error":"required","requiredBy":[{"index":2,"path":"Mods\\Role\\Shoes","needs":[0],"name":"$\\coat\\height"}]}
```

`pack keys off` has the effect of a `mira-menu-only.txt` in the folder, and `pack keys on` restores the keys even if that file is there. The [`menu_only`](options.md) setting still silences every script key.

The log gets one line, `Mods switched: 2 of 31 off`.

### values

`list` has the value of every variable, with names and keys. To show a few of them all the time, ask for these alone:

```
> xxmi/1 v1 values 5 0,4-5
< {"protocol":1,"id":"v1","ok":true,"generation":5,"values":[{"index":0,"value":1},{"index":4,"value":0.25},{"index":5,"value":0}]}
```

The indices are those of the variables in `list`, each at most once. One that does not exist makes the whole request `not_found`. `values 5 pack 0` has all variables that the keys of Mod folder 0 set, in the order of their indices, also while it is switched off. All values are from the same frame. `features` has `values`.

### diagnostics

Changes how much the log has without loading the scripts. `features` has `diagnostics`.

`diagnostics off`, `warning`, `info` and `debug` are the values of `log_level` in `d3dx.ini`, and `diagnostics default` goes back to what that says. The next load of the scripts does that as well. Where the log was off, it is opened as an empty file. `diagnostics flush` has Windows write what there is to disk, and `diagnostics` alone only tells:

```json
{"protocol":1,"id":"d1","ok":true,"level":"debug","configured":"info","bytes":48213}
```

`bytes` is the size of `d3d11_log.txt`, or `null` while there is none. At `debug` every call of the game leaves a line, which slows it down a lot and makes the file grow by megabytes a second.

### perf

`features` has `perf`. All `perf` requests reply with the same object:

```json
{"protocol":1,"id":"f1","ok":true,"panel":false,"hidden":false,"generation":2,"seconds":9.99,
 "frames":1190,"average":8.395,"median":8.310,"p95":9.800,"p99":12.020,"worst":45.100,"fps":119.1,"low1":83.2,
 "hitches":1,"hitch":{"ms":45.1,"ago":12.3},
 "memory":{"usage":10035.2,"budget":15257.6,"peak":10240.0,"mods":1830.5},
 "mods":{"ms":1.236,"draws":312.0,"dispatches":24.0},
 "stages":{"draws":{"ms":0.910,"calls":2950.0},"dispatches":{"ms":0.021,"calls":210.0},"uploads":{"ms":0.180,"calls":5200.0},
  "resources":{"ms":0.011,"calls":4.0},"shaders":{"ms":0.000,"calls":0.0},"present":{"ms":0.114,"calls":1.0}},
 "packs":[{"index":4,"path":"Mods\\Role\\Coat","ms":0.410,"draws":42.0,"dispatches":6.0}],
 "scripts":[{"path":"Core\\WWMI\\WuWa-Model-Importer.ini","ms":0.220,"runs":3100.0}],
 "compare":{"state":"done","part":null,"remaining":0.0,"reason":null,
  "shown":{"frames":358,"average":8.400,"median":8.300,"p95":9.100,"p99":12.000,"worst":14.200,"fps":119.0,"low1":88.0},
  "hidden":{"frames":395,"average":7.600,"median":7.500,"p95":8.000,"p99":10.900,"worst":11.300,"fps":131.6,"low1":96.1}}}
```

| Field | Meaning |
|---|---|
| `seconds`, `frames` | The time that the frame numbers cover, up to ten seconds, and the frames the game presented in it. |
| `average`, `median`, `p95`, `p99`, `worst` | Milliseconds per frame. |
| `low1` | Frame rate of the slowest 1% of the frames. |
| `hitches`, `hitch` | How many frames of these took at least 20 ms and also twice as long as usual, and the last one, with the seconds since it ended, or `null`. |
| `memory` | MiB of video memory of the whole game. `budget` is what Windows currently grants it, `peak` the most that a reply has seen, `mods` what files of Mods take. `null` where the runtime does not read it, as with `budget = off` in [`mira-video.ini`](video-memory.md). |
| `mods` | Milliseconds per frame that the runtime takes of the processor for all it does, the sum of the stages, and the draws and dispatches that Mods issue. |
| `stages` | The same by what it is for. `draws` and `dispatches` are everything before and after one of the game: finding sections, running scripts, binding. `uploads` is watching what the game writes, `resources` hashing what it creates, `shaders` going through new shaders for `[ShaderRegex]`, which is a part of the first two, and `present` everything once a frame, with `[Present]`. |
| `packs` | Up to 32 Mod folders, the most expensive first. `ms` covers their sections and all that these call, also in the framework. |
| `scripts` | Up to 32 script files by the time of the commands in them, whoever called these. |
| `compare` | See below. |

Everything after `memory` is averaged over the last two seconds. On several threads that record at the same time, the times add up. What the graphics card does is in none of them, only in the frame times.

A Mod folder is the outermost folder below `Mods` that holds a script itself. Folders that only sort others are none, and a script directly in `Mods` stands alone. What is outside of `Mods`, such as the framework in `Core`, is in none.

The runtime measures only while somebody asks. The first reply after a pause has `"frames":0` and no costs; ask again after half a second or more, and at least every five seconds to keep it going. Asking twice a second is enough for an overlay. While measured, a draw call takes a little longer, which [performance.md](performance.md#measuring-in-the-game) puts in numbers.

`perf compare` shows all Mods for three seconds and hides them for three, each after half a second to settle, and then restores what was there before. Stand still in the scene to compare. While it runs, `state` is `running`, `part` is `shown` or `hidden` and `remaining` counts the seconds, and the costs are those from before, as nothing but frame times is measured. Afterwards `state` is `done` and both halves have their numbers. It ends as `stopped`, and also restores the Mods, when the game loses the focus (`reason` `unfocused`) or on `perf cancel` (`cancelled`). When the player or another request shows or hides the Mods meanwhile (`switched`), or the scripts reload (`reload`), that state stays. Without the focus the request returns `unavailable`, because the game draws at another rate in the background; `check_foreground_window = 0` in `d3dx.ini` lifts that, and `additional_foreground_window` names a window that counts as the game's. The log keeps the result in a `Performance comparison done` line.

### list

```json
{"protocol":1,"id":"l1","ok":true,"generation":2,
 "animations":[
  {"index":0,"source":"Mods\\Pack\\body.ini","name":"Idle","group":"example.outfit.body","active":true,"paused":false,"speed":1}],
 "keys":[
  {"index":0,"scope":"mods\\pack\\coat.ini","section":"keycoat","type":"cycle","keys":["no_modifiers f8"],"back":["f6"],"steps":3,"current":1,"on":false,
   "variables":[{"index":0,"name":"$\\mods\\pack\\coat.ini\\coat","value":1}]}],
 "menus":[]}
```

`keys` lists every `[Key…]` section in the order in which the engine handles them. The first request after a load can take a few frames more, as a large library has thousands of them.

| Field | Meaning |
|---|---|
| `index` | The `<key>` argument of `key`. |
| `scope`, `section` | The script's `namespace`, or else its path, and the section's name, in lower case. |
| `type` | `activate`, `hold`, `toggle` or `cycle`. |
| `keys`, `back` | The chords in lower case and without `vk_`. Empty for a [silenced](options.md) section. |
| `steps`, `current` | The number of steps, and the one a cycle is at, or `null`. |
| `on` | A toggle or held key is in effect. |
| `variables` | The variables that the steps assign, with their current values. `index` is the `<variable>` argument of `set`, and a variable of several keys has one index. |

An entry of `animations` has `driven`, `stopped` and `finished` as well when the track has a duration or frequency. A stopped or finished track also reports `paused`. The array is missing when there are no tracks.

`menus` lists the on-screen menus of the runtime, and is empty without one. Its form is EFMR's: `index`, `scope`, `section`, `active`, `open`, `page` and `controls`, whose entries have `id`, `kind`, `page`, `image` and `enabled`, a button's `primary` and `secondary` action, or a slider's `variable`, `value`, `min` and `max`.

When the reply would exceed 1 MiB, it is a subset with `"truncated":true`, `totalKeys`, `totalMenus` and `totalControls`. Keys that cannot be pressed and controls that do nothing go first, then whatever does not fit. The indices stay the original ones.

### key

Acts as a short press: conditions, transitions and command lists run as for a real one, without its `delay`. `back` steps a cycle backwards. A `hold` key returns `unsupported`. `unavailable` means that the step's condition is false or that a cycle without `wrap` is at its end, and then nothing changes.

### set

`xxmi/1 v1 set 2 0=1 4=0.25` writes the two variables. All of them get their values between two frames, or, when one index does not exist (`not_found`), none does. A transition of the variable ends. Persistent variables are saved as after a key press.

Only variables that `list` shows can be set. The value can be any finite number. The next `list` shows a cycle at the step that matches the values.

### hotkeys

The reply has `generation`, `hidden`, `menuOnly`, `menu` (menus are switched on) and `hunting`, and:

| Field | Meaning |
|---|---|
| `files` | The scripts that declare a listed key or menu. |
| `keys` | As in `list`, with `file`, an index into `files` or `null`, instead of `variables`. |
| `menus` | Each menu's `index`, `scope`, `section`, `active`, `open`, `page`, `file` and `bindings`. |
| `shortcuts` | The runtime's own keys: `id`, `key` (`"off"` when unbound) and `disabledBy`. |

The ids are `framework:mods_key`, `framework:reload`, `framework:capture` for `analyse_frame`, and `bind:<name>` for each of the [user's own keys](options.md#keys-of-your-own). `disabledBy` is `null`, `{"key":<index>}` for a script key that has the key instead, or `{"row":"<id>"}` for another of the runtime's, among them `hunting:<name>` for the other keys of `[Hunting]`.

### button and slider

They act as a click would, without the menu being open. Without on-screen menus every index is outside the range, so both return `range`.

## Commands of other modules

### camera

For the [free camera](camera.md), with the feature `camera`. It needs `mira-camera.ini`, in which no key has to be set.

| Request | Effect |
|---|---|
| `camera` | Reports the camera. |
| `camera on`, `off`, `hold`, `resume`, `reset` | Switches the free camera, leaves it in place while the character is played, or takes it back to the game's. |
| `camera path add`, `play`, `clear`, `save`, `load` | What the keys of the camera path do. |
| `camera shot` | Starts the shot of the settings, or slows it down to a stop. |
| `camera around` | Takes the camera a quarter of the way around the character. Feature `camera_around`. |
| `camera pose hold`, `camera pose release` | Keeps the characters on screen [in their pose](camera.md#characters-that-stand-still), or lets them go on. Needs a camera that flies. Feature `freeze_pose`. |
| `camera fov <degrees> [<offset>]` | Sets the vertical field of view, with `off` the game's own, and degrees added to it, until the settings are read again. |

`unsupported` means that there is no settings file or that it has `enabled=off`, `unavailable` that the game's camera is not understood yet, and `inactive` that the free camera is off or rests. Everything takes effect with the next frame.

```json
{"protocol":1,"id":"c1","ok":true,"enabled":true,"ready":true,"on":true,"held":false,"playing":false,"input":true,"pose":false,"away":3.2,"turned":12.5,"fov":42,"beyond":false,"keyframes":0,"cost":11.4,"fade":"gone","fadeShaders":14,"fadeLeft":0}
```

`away` and `turned` are metres and degrees from the game's camera, `fov` is in vertical degrees and `beyond` says that the view looks where the game draws nothing. While `ready` is false, `missing` names what has not been seen so far. `cost` is the time for one View in microseconds. `fade` is `game`, or with `no_fade` in the settings `ready` or, while characters stay whole near the camera, `gone`; `fadeShaders` and `fadeLeft` count the shaders it was taken from and those that were left as they are (feature `no_fade`). `pose` says that the characters stand still. `input` says that the keys, the mouse and the gamepad are kept from the game now; a build that can has the feature `camera_input`.

### motion

Plays [MikuMikuDance motions](motion.md#commands), with the feature `motion`. Besides playing, `motion option` changes
a setting for the session and `motion options` lists them all, which a runtime without speed, stride and the like answers
with `malformed`. `motion faces` and `motion face accept`, `reject` and `forget` deal with the expressions of faces.

### game

Looks into the [objects of the game](objects.md), with the feature `game`, which only Wuthering Waves has. Elsewhere the command is unknown.

| Request | Effect |
|---|---|
| `game`, `game status` | Reports how far the layer got. Answered at once in any state. |
| `game find <word> [<offset>]` | Lists what has the word in its own name or in that of its class, in any case. At least two characters. |
| `game class <name> [all] [<offset>]` | Describes a class, a structure or an enumeration, with `all` also what it has from its parents. |
| `game report` | Writes `mira-game-report.txt` anew. |
| `game <feature> ...` | A command of a feature: [`picture`, `weather`, `effects`, `hud`, `voice`, `closeup`, `guests` and `ground`](game.md#commands). |

`inactive` means that `objects` is off, and `unavailable` that the layer is not as far as the command needs: `find`, `class` and `report` need `ready` or `limited`, a feature `ready`. `find` and `class` look a little in each frame, so an answer can take some seconds.

```json
{"protocol":1,"id":"g1","ok":true,"state":"ready","objects":true,"crashed":false,"why":null,"missing":null,"engine":"4.26.2-0+++UE4+Release-4.26",
 "calls":true,"thread":true,"count":312450,"facts":{"agree":34,"differ":0,"absent":0},
 "features":[{"name":"voices","busy":true,"failed":false,"problem":null,"cost":3.1,"most":212.4}]}
```

| Field | Meaning |
|---|---|
| `state` | `off`, `stopped` after a crash, `waiting` for the window, `searching`, `entering`, `proving`, `ready`, `limited` to looking, `failed`, or `closing`. |
| `objects` | The setting. |
| `crashed` | The last run with it ended too early. It stays off until `mira-game.ini` is saved again. |
| `why`, `missing` | Why it is not `ready`, as a sentence, and what it stopped at. |
| `calls`, `thread` | Functions may be called, and the game's thread is known for certain. |
| `count` | The objects there are. |
| `facts` | What is known of the engine's classes: how much is as it should be, otherwise, or not there. |
| `features` | `busy` has something to do, `failed` stays off until the next start, `problem` is what is wrong with its section, and `cost` and `most` are the microseconds of a tick on average and at the most. |

```json
{"protocol":1,"id":"g2","ok":true,"searched":312450,"typeCount":2,"objectCount":1,
 "types":[{"name":"BP_Weather_C","kind":"BlueprintGeneratedClass","path":"/Game/Weather/BP_Weather.BP_Weather_C","parent":"Actor","objects":1}],
 "objects":[{"name":"BP_Weather_C_0","class":"BP_Weather_C","path":"/Game/Maps/Town.Town:PersistentLevel.BP_Weather_C_0"}],
 "next":null}
```

`types` are classes, structures and enumerations, those with objects first, on the first page only and at most 256. `objects` are 256 on a page and 4096 in all, functions among them. Default objects are left out. `typeCount` and `objectCount` are all there are. Use a non-null `next` as the next offset.

```json
{"protocol":1,"id":"g3","ok":true,"name":"BP_Weather_C","kind":"BlueprintGeneratedClass","path":"/Game/Weather/BP_Weather.BP_Weather_C","size":1288,"parents":["Actor","Object"],
 "members":[{"name":"Rain","type":"Float","offset":1264,"size":4},{"name":"SetRain","function":"(Float Amount, out Bool Changed) -> Bool callable"}],
 "next":null}
```

A member is a property with its `type`, `offset` and `size`, or a function with what it takes and returns, followed by `static`, `native`, `event`, `callable` and `net` where they apply. With `all` each has the class it is declared `in`. An enumeration has `values` with `name` and `value` instead of `members`. Pages have 256 entries.

## Errors

| `error` | Meaning |
|---|---|
| `malformed` | The request does not follow the format, or `set` names a variable twice. |
| `version` | The protocol version is not `1`. |
| `too_long` | The request exceeds 1024 bytes. |
| `unknown_command` | This build does not know the command. |
| `not_ready` | The Mods are not loaded yet. |
| `stale` | The generation does not match. List again. |
| `not_found` | There is no key, variable, track, control or script with that index. |
| `unsupported` | A `hold` key, `back` on a key that is not a cycle, `stop` for a track without a duration, or a control of the other kind. |
| `inactive` | `pause` for a track that is not selected, stopped or finished, a menu that is not active, or a key of a Mod that is switched off. |
| `unavailable` | The key or control does nothing now. |
| `range` | A speed outside 0.1 to 4, a slider value or an offset out of bounds, or any button or slider while there are no menus. |
| `menu_disabled` | The menus are switched off. |
| `mods_hidden` | Keys, variables and tracks do not change while the Mods are hidden. |
| `failed` | An error stopped the action. |
| `required` | Other folders use something of a Mod folder that the request would switch off. See [pack](#pack). |
| `reload_failed` | Reserved. This engine does not return it. |
| `too_large` | The `hotkeys` snapshot, a single path or a single section does not fit in a reply. |
| `timeout` | The game did not handle the request in time: 10 seconds, or 120 for a reload. |
| `closing` | The runtime is closing the pipe. |

## Timing

* No thread and no hook exists for the pipe. The thread pool of the process answers while a client is connected.
* Every request but `status` runs on the render thread at the next presented frame. `reload`, `mods`, `hotkeys`, `files`, `list`, track commands and added commands run before the `[Present]` list, keys and `set` right after pressed keys were handled. The next frame draws with the result.
* If the game presents no frames, a request that had not started by the timeout never runs.
* While no request waits, a frame reads one flag and compares the published status.

## Adding commands

Include `Mira/Control.h` and register once, from any thread.

```cpp
Mira::Control::add_feature("motion");
Mira::Control::add_command("motion", [](const Mira::Control::Call &call) -> std::optional<std::string> {
	if (call.args.empty())
		return Mira::Control::reply_head(call.id, true).field("phase", "idle").close('}').take();
	if (!start(call.args[0]))
		return Mira::Control::error_reply(call.id, Mira::Control::Error::NotFound);
	return Mira::Control::done_reply(call.id);
});
```

A module with a settings file names it in `Mira/SettingsFiles.h` and calls `Begin()` where it reads it. `settings` then covers it, in every host that compiles the module.

The handler runs on the render thread before the scripts of a frame. Return nothing to be called again next frame with `call.again` set, until the timeout given as the third argument. An exception becomes `failed`. `set_menus()` takes the source of on-screen menus, and `add_shortcuts()` adds rows to `hotkeys`.

## Another host of the engine

The files in `DirectX11/Mira` know neither a Direct3D device nor `HackerContext`. A host that compiles the engine for another API, as WWMI-DX12 does, needs all of them, with their folder name since the engine's own files include them as `Mira/...`, and:

1. A `Mira::GetHost()` (`Mira/Host.h`): the version text, whether the Mods are loaded, the time in seconds, the frame number, how to request a reload and how to show the original draws. `HostD3D11.cpp` reads and sets only the engine's globals for that. It serves another host as it is when that host keeps them up to date and leaves the scripts out while `G->fix_enabled` is false.
2. `Mira::Scripts::FrameBegin(device)` each frame, after the engine's time was updated and before the `[Present]` list and before the frame number changes, so that `frame()` is what the last draws have read.
3. `Mira::Scripts::FrameInput(device)` right after `DispatchInputEvents()` and before `CurrentTransition.UpdatePresets()`.
4. `Mira::Scripts::FrameEnd()` after the last command list of the frame.
5. `Mira::Scripts::Shutdown()` before its code is unloaded while the process goes on.

6. `Mira::Scripts::OnPacksSwitched()`, for what it keeps of Mods outside of the engine, such as textures in descriptors. `PackOf()` and `PackOn()` tell whose a section is by the `script` of its `CommandList`, `CustomResource` or command, and a command of its own that stands in for the engine's has to take over that `script`. Without a `Mira::Packs::host` (`Mira/PackSwitch.h`, filled for Direct3D 11 in `Packs11.cpp`) a Mod is switched on without a rehearsal, and unbinding and shaders are left to the host.
7. `Mira::Perf::Timed()`, `Clock` or `Timer` (`Mira/Perf.h`) around its own work for a draw, a dispatch, an upload and a new resource, on any thread. Scripts and Mods are timed by the command lists themselves. A host that runs these in a way of its own has to do as `_RunCommandList()` does while `Mira::Perf::Sampling()`. `Mira::Perf::read_memory` gives the numbers of the card.

All of them run under whatever protects the engine. Everything else hangs on `IniHandler.cpp`, `Override.cpp` and `CommandList.cpp` and needs no call. Keys are read by `DispatchInputEvents()`, which checks the foreground window itself.

## Differences from EFMR

| EFMR | Here |
|---|---|
| Pipe `EFMR.Control.<pid>`, prefix `efmr/1`. | `XXMI.Control.<pid>`, `xxmi/1`. |
| The pipe exists before the first frame, and a thread waits on it. | It exists once the Mods are loaded, without a thread. |
| `version` has a commit after the number. | The number only. |
| — | `features` in `status`, `set`, an `index` for each variable in `list`, and added commands. |
| `diagnostics` reads a file of its own. | It takes a `log_level`. |
| `pack enable` and `disable` load the scripts again in the background. | Nothing is loaded. Hidden Mods stay hidden, `force` and ranges such as `3-7` are new, and the `keys`, `bindings` and resources of folders that are off differ as described. |
| `values` and `set` belong to a pack, with `choices` and ranges. | Both take the indices of `list`, and any value. |
| `reload` prepares in the background and can keep the old scripts (`reload_failed`). | It runs on the render thread and always loads. The log line has no counts of native packages. |
| `nativeEntries`, `fallbackPacks`, `shaderConflicts` and `unprovided` are counts. | Always zero. An unknown variable is a mistake that the engine reports in `failures`. |
| `perf show` and `perf hide` for a panel in the game. | `malformed`, and `panel` is always `false`. |
| — | `p95`, `worst`, `hitches`, `stages`, `scripts` and the `dispatches` of `perf`. Its `mods` has the time of everything the runtime does. |
| `hotkeys` has `outline` and `camera`. | Both are missing. |
| Ids `framework:hud_key`, `outline_key` and `skip`. | None. `bind:` and `hunting:` rows are new. |
| Controller chords are expanded to all brands. | Chords are as the script has them. |
| `current` of a cycle is the step last used. | The step that matches the variables now, unless the section sets `smart = false`. |
| `on` is also true for `activate` and `cycle` until their release. | Only for `toggle` and `hold`. |
| Buttons and sliders of a missing menu return `not_found`. | `range` while the runtime has no menus at all. |
| Hidden native menus are not drawn. | A menu that a script draws in `[Present]` stays visible, without input. |
