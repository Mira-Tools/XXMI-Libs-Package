# How the game looks

These parts change what the game itself shows, through the objects of its engine: the effects of the picture, the light and the weather, the effects on a character, the interface piece by piece and the language of the voices. They only change what is seen and heard on this computer. Nothing here touches a fight: no damage, cooldown, movement, stamina, enemy, lock or speed of time, nothing of the network and nothing that is saved.

They need the [layer that reads the game's objects](objects.md), which only exists in Wuthering Waves and is off unless `mira-game.ini` beside the runtime has:

```ini
[game]
objects = on
```

Everything below is off as well until it is set, and gives the game's own value back when it is taken out again, when the layer is switched off and when it stops.

Nobody has looked at these parts in the game yet. What they were built on is at the [end](#what-it-rests-on), with what to look at first.

## Settings

Each part has a section in `mira-game.ini`. Every entry takes `game`, which is the same as leaving it out. The `settings` command of the [control pipe](control.md#settings) has changes applied without a reload. A section with a mistake stays as it was, and `game status` has the line under `problem`.

### `[picture]`

| Entry | Takes | |
|---|---|---|
| `motion_blur` | `off`, 0 to 1 | |
| `radial_blur` | `off`, 0 to 1 | The blur towards the edges of a sprint or a blow. The number is the share of it that stays. |
| `vignette` | `off`, 0 to 1 | The dark corners. |
| `chromatic_aberration` | `off`, 0 to 5 | |
| `lens_flare` | `off`, 0 to 8 | |
| `bloom` | `off`, 0 to 8 | |
| `depth_of_field` | `off` | Also in dialogues and menus. |
| `film_grain` | `off`, 0 to 1 | |
| `fog` | `off` | All fog. `fog` in `[weather]` makes it thinner or thicker instead. |
| `by` | `console` | Only uses console variables, for `off`. To try when the entries above have no effect. |

Numbers are those of Unreal's picture settings, where nothing else is said.

### `[weather]`

| Entry | Takes | |
|---|---|---|
| `look` | `clear`, `dusk`, `night`, `overcast`, `mist` | A whole weather. |
| `amount` | 0 to 1 | How much of that look. |
| `blend` | 0 to 30 | Seconds from one to the next, 3 if left out. |
| `sun`, `sky` | `off`, 0 to 10 | Times as much light as the game has, from the sun and moon and from the sky. |
| `sun_colour` | `#rrggbb` | |
| `sun_height` | -10 to 90 | Degrees above the horizon. |
| `sun_turn` | -360 to 360 | Where the light goes to, in degrees from the world's X axis. |
| `fog` | `off`, 0 to 50 | Times as thick. |
| `fog_colour` | `#rrggbb` | As bright as the fog was. |
| `fog_start` | 0 to 5000 | Metres from the camera. |
| `haze` | `off`, 0 to 20 | Times as much dust in the air, where the game has Unreal's atmosphere. |
| `clouds` | `off` | Only Unreal's volumetric clouds. |
| `brightness` | -4 to 4 | Stops, over the whole picture. |
| `warmth` | 1500 to 15000 | Kelvin. 6500 is neutral and more is warmer. |
| `saturation` | `off`, 0 to 2 | |
| `rain`, `snow` | `off`, 0 to 1 | What the game has for them: numbers that its materials share, and effects in the world. The number goes to the former, and more than 0 shows the latter. |
| `wetness` | `off`, 0 to 1 | Wet ground and puddles. |

An entry beside `look` takes the place of what the look has for it. The game's own clock and weather go on underneath, and what they change is the base for what is shown. Only the look changes: rain that is hidden still counts as rain for the game.

### `[effects]`

| Entry | Takes | |
|---|---|---|
| `own` | `off`, 0 to 100 | Percent of the effects on the player's character that are shown. |
| `scenery` | `off`, 0 to 100 | The same for effects that decorate the world. |

A share is a share of the kinds of effects, and always the same ones are left out. Nothing that could tell something is ever hidden: an effect stays when its name has to do with an enemy, a warning, an area, a mark, a lock or a hint, whoever it hangs on. So does whatever stands in the world without being decoration, among it what the player's own skills leave behind there. The status counts them as `kept`.

### `[hud]`

| Entry | Takes | |
|---|---|---|
| `all` | `off`, 0 to 100 | The whole interface. The number is its opacity in percent. |
| `minimap`, `quests`, `chat`, `team`, `hints` | `off`, 0 to 100 | One group. |
| `damage` | `off`, 0 to 100 | The numbers of hits. |
| `widget:<id>` | `off`, 0 to 100, `show` | One control, whatever group it is in. `show` keeps it out of its group. |

The groups are guesses from the names of the controls. `game hud widgets` lists all of them with their ids and groups, so that a wrong guess can be corrected and a missing one added.

* Health, stamina, skills, cooldowns and everything about enemies has no switch of its own. Such a control, and one that holds it, is listed with `"combat":true`, and a rule for it does nothing. It only goes with `all`.
* While the game shows the mouse pointer, as in its menus, everything is there.
* `all` covers what is on the screen in the first three seconds after it is set. What comes later stays unless its name belongs to what one sees while playing, so a menu that opens without a pointer can be seen. Loading screens, dialogues, subtitles and questions always stay.
* Controls that cannot be seen still work.

`hud` in [`mira-display.ini`](display.md) hides the whole interface as well, by what is drawn instead of by the game's objects. It does not need this layer.

### `[voice]`

| Entry | Takes | |
|---|---|---|
| `language` | `zh`, `en`, `ja`, `ko` | The language of the voices, without the game's settings and without a restart. |
| `confirm` | `off`, `on` | Plays one line of a voice after a change. On if left out. |

Only languages that the sound engine lists as available can be taken; another one is `missing_pack`, and nothing is downloaded. Download a language in the game's settings first. The game's settings still show its own language, which comes back when the entry goes.

### `[closeup]`

| Entry | Takes | |
|---|---|---|
| `fade` | `off`, `always` | `off` keeps the character whole when the [free camera](camera.md) comes close, `always` without it too. |

It looks for numbers of the character's materials that are about fading before the camera, by their names. Without such numbers the state is `unsupported`. Changing the shaders does the same in another way, and the two do not get in each other's way.

## Commands

Over the [control pipe](control.md#game). `game status` lists the parts under `features`. A part that is missing there is one that this build does not have.

| Request | Effect |
|---|---|
| `game <part>` | What can be set and what came of it. |
| `game <part> set <entry> <value>` | Sets an entry until the file is read again. |
| `game <part> restore [<entry>]` | Gives one entry or all of them back to the game, until then as well. |
| `game hud widgets [<offset>]` | The controls on the screen, 400 at a time. |
| `game voice test` | Plays one line of a voice that is loaded. |
| `game ground test` | Looks for the ground below the player. |

`<part>` is `picture`, `weather`, `effects`, `hud`, `voice` or `closeup`. `not_found` is an entry that does not exist, `range` a value that it does not take.

```json
{"protocol":1,"id":"p1","ok":true,
 "items":[{"id":"bloom","value":"off","state":"held","words":["off"],"range":[0,8]},
          {"id":"vignette","value":"game","state":"game","usable":true,"words":["off"],"range":[0,1]}],
 "way":"component","camera":false,"own":[]}
```

| `state` | |
|---|---|
| `game` | Not set. `usable` tells whether setting it would do anything, and is `null` while that is not known. |
| `held` | It is as it was set. |
| `waiting` | There is nothing now that it could be done to: no world, no character, a menu, or the search goes on. |
| `contested` | The game keeps writing its own value, so it has it. Tried again after half a minute, then after longer times. |
| `unsupported` | This game has nothing of the kind, or ignores it. |
| `missing_pack` | Only for the language. |

An item has `range` when it takes numbers and `"colour":true` when it takes a colour. The fields after `items`:

| Part | Fields |
|---|---|
| `picture` | `way`: `component`, `volume` (the game's own settings with a priority go before it), `console` or `none`. `camera`: the game's camera sets an effect itself and is held. `own`: fields of the game's own that go with an effect. |
| `weather` | `looks`, `blending` from 0 to 1, `fog_of_ours`, and `managers`: classes of the game that seem to run its weather. The report has their functions and properties. None of them is ever called. |
| `effects` | `own_seen`, `own_hidden`, `own_kept` and the same for `scenery`. |
| `hud` | `found`: the controls in each group, `menu`: the pointer shows, `rules`. |
| `voice` | `function` that changes the language, `current`, `culture` as the game names it, `installed` with `id` and `culture`, and `listed` once those are known. |
| `closeup` | `free_camera`, `materials` that can be changed and `fixed_materials` that cannot, `numbers` with `name`, `kind` (`amount` or `distance`) and `usual`. |

`game hud widgets`:

```json
{"widgets":[{"id":"wbp_main_c|wbp_minimap_c","name":"MiniMap","class":"WBP_MiniMap_C","depth":2,"group":"minimap","combat":false,"rule":null,"hidden":true}],"next":null}
```

`id` is what goes behind `widget:`. It has no blanks and stays the same in every run. Use `next` as the next offset until it is `null`.

## How it is done

* **Picture**: the engine mixes the picture settings of the whole world once a frame. An actor with a component of our own carries the ones that are set, with a priority above all others, so nothing of the game's is written. The camera goes before every component, so where it sets the same itself, that number is held. Where the engine makes no component, console variables do it, and are read back: a release build ignores some of them.
* **Weather**: the numbers and setters of the directional lights, the sky light, the height fog, the atmosphere and the clouds. Colours and brightness are in a component as above. A fog that the game writes in every frame is hidden, and one of ours takes its place, made from what the game goes on writing.
* **Rain, snow, wetness**: names with those words among the numbers of the material parameter collections of the world, and among its effects.
* **Interface**: the opacity of controls. Unreal's own widgets, and items on a canvas in the world as the LGUI plugin has them.
* **Voices**: `AkGameplayStatics.SetCurrentAudioCulture`, or a function of a library of the game that has one to set the language and one to tell it.

A value that the game changed is taken as the one to give back, and set again within half a second. When that happens most of the time, the game keeps it, as two that take turns flicker.

The work is done between two frames on the game's own thread, in slices of 0.15 milliseconds. Looking for lights, effects and canvases means going through all objects of the game, which takes some seconds of such slices, is done once for all parts and again every 15 to 30 seconds while something is set.

## The ground, for other modules

`Mira/game/Ground.h` tells how high the ground is below points of the world, such as the feet of a dancer. Any thread can ask; the answers come some frames later and keep being renewed while somebody asks.

```cpp
if (Mira::Game::GroundWorks()) {
	const Mira::Game::GroundPoint feet[] = {{x, y, z}, {x2, y2, z2}}; // centimetres, z is up
	Mira::Game::AskGround(feet);                                      // every frame, up to 16 points
	const auto left = Mira::Game::ReadGround(0);                      // .hit, .height, .normal, .asked, .time
}
```

It looks from 60 cm above a point to 120 cm below it, leaves out the player's own character, and takes nothing steeper than 60 degrees for ground. Four points are looked up in a frame.

## What it rests on

Of the engine, and so nearly certain: `PostProcessSettings`, `PostProcessComponent`, `PostProcessVolume`, `CameraComponent`, `DirectionalLightComponent`, `SkyLightComponent`, `ExponentialHeightFogComponent`, `SkyAtmosphereComponent`, `VolumetricCloudComponent`, `GameplayStatics`, `KismetSystemLibrary`, `KismetMaterialLibrary`, `SceneComponent`, `UserWidget` and `WidgetBlueprintLibrary`. Of plugins that the game is likely to have: `NiagaraComponent`, `AkGameplayStatics`, `UIItem`.

Only the game can tell:

* whether it still uses Unreal's picture settings, or has effects of its own for bloom and the like,
* whether its clock writes the lights in every frame, in which case the sun stays as it is,
* which names its rain, its interface and its materials have.

`mira-game-report.txt` answers the last of these. After the first start with `objects = on` and a minute in the world it has a part for each of these features with what was `found` and `missing`, the names for rain and snow, and the classes that run the weather, without anything being switched on. With `game hud widgets` once, it has the groups of the interface too.

In the log, lines that begin with `Game picture:`, `Game weather:` and so on tell what did not go as planned, each once in a map.
