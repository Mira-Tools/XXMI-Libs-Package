# Objects of the game

For features that change what the game itself shows, such as the language of the voices, effects or the weather, the runtime can read the objects of Wuthering Waves and call the functions that Unreal shows its blueprints. This page is about how it finds its way there. What features do with it has its own pages.

It exists only in `Client-Win64-Shipping.exe`. In any other game there is no setting, no command and no code that runs.

## Settings

`mira-game.ini` beside the runtime DLL:

```ini
[game]
objects = on   ; off without the file
```

Every feature has a section of its own under its name. Lines start a comment with `;` or `#`. A file with a mistake is refused as a whole and the settings before stay. The file is read again with the scripts, and by the `settings` command of the [control channel](control.md#settings) under the name `game`.

While it is off nothing happens: no thread, no hook, no look at the game's memory. A frame tests one flag.

## What happens when it is on

Each step begins only when the one before proved right. Where it stops, the game stays as it is.

1. **Waiting** for the game's window, of the class `UnrealWindow`.
2. **Searching.** A thread of its own reads the variables of the program and works out where things are. It only reads, asks Windows about each page before touching it, and rests after every two milliseconds of work. It first waits three seconds, and tries again after 10, 20, 40 and 60 seconds if the game was not ready.
3. **Entering** the game's thread. Unreal takes the messages of its windows between two frames. A message hook for this one thread makes an invisible window there that belongs to the runtime, and is removed at once. From then on the runtime posts that window a message when there is work, at most one for each presented frame and never from the game's thread itself.
4. **Proving.** Once there is a world, functions that only calculate are called: `2 + 3`, a vector times four, the engine's version, the name `Actor_7`. Each has to return what is known.
5. **Ready.** Features may run.

Work on the game's thread ends after half a millisecond and goes on in the next frame.

Nothing of the game's code is changed or replaced, and its files are not read. The game's protection is left alone. If it does not let the runtime do one of these things, the layer stops and says so.

### Limited

When the objects can be read but anything does not agree with Unreal 4.26, `state` is `limited`: objects can be looked up, and nothing is written or called. The same happens when three calls of functions failed.

### After a crash

Before the search the runtime writes `mira-game.mark`, and deletes it once everything ran for a minute, when the game closes, and when the setting is switched off. The same is done for a minute whenever a feature starts for the first time. A start that finds the mark leaves the layer `stopped` until `mira-game.ini` is saved again.

A feature that faults twice gives back what it changed and stays off until the next start. So does a function of the game that faults twice.

## How things are recognised

There is no address and no pattern of a certain build. Everything is found by what it has to be:

| What | How |
|---|---|
| Names | A pointer to a block that begins with `None`, `ByteProperty`, `IntProperty`, `BoolProperty`, `FloatProperty`, `ObjectProperty`, `NameProperty`, one after the other, with their lengths. The length and where the text begins follow from that. |
| Objects | A pointer to pointers to chunks of entries, whose objects begin with a pointer into the program. One number is the same as the place in the table in each of the first 128. The second chunk tells the size of a chunk, and the number of objects is the one beside the pointer after which the table is empty. |
| Game's thread | The program has the number of the window's thread among its variables, within 64 bytes of that of another of its threads. |
| Object | The class of the class of the class ends at `Class` for all. Outers end at packages. `Default__…` objects, and only those, are marked as defaults. |
| Class | `Class` → `Struct` → `Field` → `Object`, and `Character` → `Pawn` → `Actor` → `Object`. The functions of `Actor` form one chain. |
| Property | `Vector` has X, Y and Z at 0, 4 and 8, and likewise `Guid`, `Color` and `Transform`. The list that ends with the class is the one of its own properties. |
| Function | For hundreds of them the number of parameters, their size and the place of the result have to be what the parameters add up to. |
| `ProcessEvent` | The one virtual function that asks a function whether it is native and has outputs and reads the size of its parameters, at the same place in all classes that are no actors. |

If more than one place fits, the one of an unchanged 4.26 is taken, and without that the search ends.

Afterwards 26 properties, 6 functions and 2 default values of engine classes have to be exactly what Unreal 4.26 has. One that differs is enough for `limited`, and so are more than 18 that are missing.

`mira-game-cache.txt` keeps where the three variables were, with the size and time of the program. The next start looks there first and checks everything all the same.

## The report

`mira-game-report.txt` is written after the search, when the state changes, and 5 and 60 seconds after features could start. `game report` writes it anew. It has names of the engine and the game, and nothing of Mods, accounts or the player. Read it from the top:

* `state` and `missing` say how far it got and what it stopped at.
* `names`, `objects` and `game thread` are the three variables.
* Every offset follows, with `which is not where 4.26 has it` for one that the game moved.
* `different` and `not there` name the facts that do not hold.
* `ProcessEvent` is its place among the virtual functions. 4.26 has it at 68.
* What each feature found has a section with its name.

The log has one line for each change of the state, beginning with `Game layer:`.

## For features

A feature is a class made from `Feature` ([Feature.h](../../DirectX11/Mira/unreal/Feature.h)) and added with `AddFeature`. It gets a `UeEngine` ([Engine.h](../../DirectX11/Mira/unreal/Engine.h)), which has the same functions as SPF's.

* Classes, objects by their bare name and systems are looked for in slices, so null can mean "not yet". Ask again in a later tick. An object by its path is there at once, as the engine keeps a table for that.
* Keep objects with `Weak` and get them back with `Alive`, never as pointers.
* `LoadQuietly` loads a file without ever making the game wait for it. `LoadLater` waits for it after eight seconds.
* A function that an object has through an interface is not among those of its class. `Call(object, function, interface)` finds it in the class of the interface.
* `Pin` sets the flag `RootSet` in the object's entry of the table, which is what Unreal's `AddToRoot` does. Every pin is taken back when the layer ends. It is for assets: an actor or anything else in a world is refused, because it would keep its world, and Unreal ends the game when it loads a map while the last one is still there.
* Functions that go over the network do not exist for features.
* `qaqr/tests/fake_engine.h` is as much of Unreal as this layer reads, for tests without the game.

## For another host

The files in `DirectX11/Mira/unreal` need `Mira::Scripts::FrameBegin`, the control channel and `migoto_handle`. Two calls are the host's: `Mira::Scripts::Shutdown()` before its code is unloaded, and `Mira::Unreal::Exit()` from `DllMain` when the process ends. Without the second a game that is closed within the first minute counts as one that crashed.
