# CPU time and memory

What the runtime keeps ready so that a draw call, a frame and a config reload do no more than they have to, and what has to be told when something under it changes. Nothing here changes what a script does: the state every draw call is made with, the variables and the saved settings are the same as without it.

## Per draw call

| What | Where | Out of date when |
| ---- | ----- | ---------------- |
| Hash, replacement, pending ShaderRegex analysis and `[ShaderOverride]` of a shader | `HackerContext::FindShaderRecord()` | `ShaderMapsChanged()` is called |
| `ResourceHandleInfo` of a resource, which has its `[TextureOverride]` candidates | `HackerContext::FindResourceRecord()`, immediate context only. `mCriticalSection` is still taken to read the candidates of a texture, as its hash can change. `texture_override_candidates_current()` says whether they are good. That a resource is not one of the game's is remembered, too | The resource is released, or the game creates one in its place, see `ResourceGeneration()` |
| What the vertex buffer and view slots that scripts check hold | `SlotCache::BorrowVertexBuffer()`, `BorrowShaderResource()`, for the time of one draw call. View slots checked one after the other are read seven at a time | A script binds the slot or an output, see `OnVertexBufferChanged()` |
| The resource of a view that scripts check | `Mira::ViewResources::Of()`, from any thread | The view is destroyed, which an object of ours in its private data tells |
| The `match_first_index` and `match_index_count` of all sections of a hash | `TextureOverrideList::DrawTests()` | The next load makes new ones |
| Expressions as steps | `ExpressionSteps.inc`, written by `CommandListCommand::seal()` after the optimiser | Never, the next load parses new ones |
| Outputs and viewports a `[CustomShader]` puts back | `SavedOutputs`, read by the first command that is about to change them | |

An expression that comes down to one variable is that variable after `compile()`, and has no `evaluatable` any longer. A command that asks for that to see whether an expression was given must not compile it.

Code that changes `mShaders`, `mReloadedShaders` or `mShaderOverrideMap` for a shader the game may already have bound has to call `ShaderMapsChanged()` afterwards, with `mCriticalSection` held.

A command that binds a render target, depth target, stream output target or UAV straight on the context, rather than through `ResourceCopyTarget::SetResource()`, has to call `before_outputs_change()` first, and `before_viewports_change()` before it sets viewports. Otherwise a custom shader running it does not know there is anything to restore.

The candidates of a buffer are read without a lock. Whoever changes them during play, as `Mira/Match` does at the end of a frame, has to keep what it replaces until the next load.

`COMMAND_LIST_LOG` and the methods of `FrameAnalysisContext` only work out their arguments while a frame is analysed or `log_level = debug`.

A `Map` of a buffer is passed on as it is unless `cache_resource_data` or `track_region_hashes` needs its data. Before, every constant buffer update was written to a temporary block and copied.

## Per frame

`GetAsyncKeyState` is asked once a frame for each key that any binding uses. All bindings see that one answer.

Requests over the control pipe are answered between frames. What takes long is not done there: the pipe's own thread formats `list`, `hotkeys` and `matches`, the texts of all keys are put together once per load, and going through the keys or sections of a large library stops after 250 µs (`Control::Share`) and goes on in the next frame. A command of another module can do the same: return nothing to be called again, and a function in place of the text.

## Switching Mods

`pack` (`Mira/PackSwitch.h`) switches a Mod off and on between two frames, with nothing loaded again. No draw asks whether a Mod is on: what draws and frames run is changed instead.

- A `[TextureOverride]` that is off matches on a first instance that no draw has, so the tests every section goes through anyway leave it out. Nobody's list or cache of sections has to change.
- The commands of a Mod are taken out of the lists of its `[ShaderOverride]`, `[ShaderRegex]`, `[Present]` and clear sections, in which those of several scripts can stand next to each other. Commands know their script, and two slot operations of different scripts are not merged into one.
- Shaders are looked through again when a `[ShaderRegex]` pattern of the Mod had changed them, or, once it is back, when they were new while it was off. The cache files are neither read nor written for these.
- Everything else stays where it is: variables, resources, command lists that others may call.

What belongs to which Mod is found out the first time, in slices of a frame after `pack` was asked for, or at once if something is switched before that is done.

While a Mod rehearses, its commands stand in the same places inside of one that saves what is bound, sets what the game had bound in case the leaving Mod has been there first, and puts everything back after. Draws are left out as they are while hunting skips one, dispatches run.

## Loading and reloading

- The lower case of characters past ASCII comes from a table filled in from the C runtime as they are met. It is only used between `enter_config_locale()` and `leave_config_locale()`.
- The lines of the sections are pieces of the text of their file, not copies, and share the name of its namespace (`ini_names`). They keep the case they were written in. A piece does not end with a null character. Whoever needs a line for longer than the load makes a copy.
- A key is looked for among the lines of its section, after one bit per key has told whether it can be there at all.
- The last section found is remembered, as it is asked for every key it could have, and so is that the next one is asked for after it. Code that removes sections from `ini_sections` has to reset `last_section_found`.
- The folders and files of an `include_recursive` are listed, read and decoded ahead of the parser by up to three threads of the pool Windows keeps for a process (`Mira/ScriptFiles`). There are none outside a load. The parser takes them in the same order as before, and reads itself what no thread has got to, so it never waits for a thread that cannot start.
- Nothing is made for a line before it is known to be what it is made for, and the strings used to look names up are kept for the next line. They are static, as everything that parses runs under the engine lock.
- What `dynamic_cast` comes to is remembered per class (`Mira/KnownCast.h`), as the parser and the optimiser ask it several times for every line.
- Whether a `[Resource]` file exists is answered from the listing of its folder, which for the folders of scripts is the one they were found with.
- What the HLSL of a `[CustomShader]` was compiled to is given again while the source, its name, the macros, entry, target and flags, and every file it includes are the same (`Mira/ShaderCompiles`). Includes are read again through the include handler each time. With `recursive_include = -1` the compiler opens them itself, so a source with includes is then always compiled. What three loads in a row had no use for is let go of.

## Memory

- The text of the scripts is released once it is parsed (`ReleaseScriptSections()`). It, the lines and the sections are in memory of their own (`Mira/LoadMemory.h`), which goes back to Windows in one piece instead of leaving holes in the heap. A container with that memory has to be made anew after `Renew()`, even an empty one. Sections without a name of their own, such as `[Hunting]` or `[Rendering]`, stay. Anything that wants to read another section has to do so while the config is loaded, and keep what it needs, as `Mira/Scripts` does for the keys it lists and `Mira::Match::Keep()` for the meshes that are still looked for.
- The line a command was made from and the names of sections and command lists are only read for the log, a frame analysis and profiling. They are a `Mira::CommandText`, which has the section once for all its commands and takes a byte per character. Its `c_str()` makes the whole text when it is first asked for, so nothing that runs for every command may call it unless it writes a log.
- Expression trees, the empty lists of `if` blocks, and the arguments and resource pools most commands do not use are not kept either.
- The original bytecode of every shader is kept compressed, and once for all shaders created from the same code (`ShaderBytecode.h`).
- With `hunting = 0` in the `d3dx.ini`, and no `dump_usage`, the history of every resource hash is not collected. Setting `hunting` and reloading starts it, for the resources created from then on.

## Measuring in the game

[`perf`](control.md#perf) over the control channel tells frame times and what the engine, each Mod and each script cost, from a game that runs (`Mira/Perf.h`). Until somebody asks, every place that is measured only tests `sampling`, which in the bench below is lost in the 2 % by which two runs of the same build differ. Once nobody has asked for five seconds it ends by itself.

The places are around a draw, a dispatch, an upload, a new resource and the work of a frame (`Perf::Timer`), and around every command list (`Perf::Turn`). Objects that end with their scope cost a function something even when they do nothing, so what runs for every draw, upload and command list has them in a function of its own, entered only while measuring (`Perf::Timed`), or a `Perf::Clock` that is stopped by hand. A thread always runs the commands of one script for one Mod. When either changes, the time since the last change goes to who had the turn until then, so nothing is counted twice and the sum is right. A section that the game's draws run, such as `[TextureOverride]`, has a turn for its own Mod, even when another Mod's command looked it up. Everything else works for the Mod that called it. Commands know their script from the line they were parsed from (`CommandListCommand::script`), as the lines of all scripts share one `[Present]`.

Each thread has counters that only it writes. The thread that presents adds them up four times a second and never resets them, so no thread has to wait and nothing is lost between two readings. They are read with the processor's own clock. In the bench below, an ordinary draw takes 0.15 µs longer while this goes on and one that a Mod replaces 0.5 µs, which is a third of a millisecond for the 2000 draws of a frame, and about half of that is in the numbers.

## Measuring

`qaqr/bench` runs a built DLL on the software adapter, on a desktop of its own, without a game.

```
build.cmd                                                       bench.exe and gen.exe
gen.exe runs\small <WWMI Core directory> mods=40 chars=40       scripts of our own, in the shape of the public templates
gen.exe runs\check <WWMI Core directory> mods=8 chars=4 vis=2 comps=4 semantics=1 log=1 extra=3 never=5 vs=6 ps=5 bgvb=10 outfits=2
run.ps1 -Fixture small -Dll new -Mode frame                     time per draw call, dispatch, map and frame
run.ps1 -Fixture small -Dll new -Mode frame -Options perf=1     the same while the runtime measures itself for a tool
run.ps1 -Fixture small -Dll new -Mode frame -Options "sample=1 section=chars"    where it goes, by function
run.ps1 -Fixture small -Dll new -Mode load -Options "reloads=20 census=20"       load, reload, memory
run.ps1 -Fixture small -Dll new -Mode load -Options "reloads=8 leaks=1"          what one reload leaves behind in any module, by caller
run.ps1 -Fixture small -Dll new -Mode load -Options "reloads=1 leaks=1"          all that one load keeps, by who allocated it
run.ps1 -Fixture small -Dll new -Mode load -Options "reloads=1 leaks=1 brief=1"  what it allocates only to free it again
run.ps1 -Fixture small -Dll new -Mode load -Options "sample=1 section=reload under=NtCreateFile"   who calls something
run.ps1 -Fixture small -Dll new -Mode control                   the longest frame each request over the control pipe makes
run.ps1 -Fixture small -Dll new -Mode session                   memory and time for thousands of shaders and buffers
measure.ps1 -Dlls base,new -Rounds 5                            alternating runs, medians and ranges
compare.ps1 base new                                            the state of every draw call, images, variables, settings and logs of two DLLs
```

`dll\<name>\d3d11.dll` with its `d3d11.pdb` is what `-Dll` names. The bench gives the software adapter another vendor, as the runtime leaves the real one unwrapped, and replaces the context the runtime holds with one that records or drops the calls.
