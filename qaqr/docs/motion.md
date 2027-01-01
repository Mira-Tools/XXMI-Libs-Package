# Motions

Characters of Wuthering Waves dance to MikuMikuDance motions (VMD). Everything happens where the game draws:
the bone tables its vertex shaders read are exchanged for others. The game's animations, objects and files are not
touched, so positions, collisions and everything the server knows stay as they are. Models replaced through scripts
follow, because the scripts read the exchanged tables.

The module is off without `mira-stage.ini`. Then it starts no thread, and each call it looks at costs one test of a
flag.

## Use

Put `mira-stage.ini` beside `d3d11.dll`:

```ini
[stage]
play=F6
```

Put performances into the folder `MMD` beside it, one folder each. The layout is the one EFMR and BEM use:

```ini
; MMD\My dance\set.ini, UTF-8. Every file lies in this folder.
; A comment needs a line of its own. Behind a value it would be part of it.
[set]
name=Name to show
motion=motion.vmd
; to motion4, for the others on screen
motion2=a.vmd
; without it the camera in motion.vmd, if there is one
camera=camera.vmd
; to face4. Without it the expressions in the motion
face=face.vmd
music=music.mp3
; seconds. Time in the music = time in the motion + offset
audio_offset=0
; of this music, on top of the setting
volume=1
; on starts over at the end, whatever the setting says
loop=off
; the model the motion was made for. Only its bones are read
model=model.pmx
```

A motion plays on the usual MikuMikuDance skeleton, or on that of the model it was made for when `model` names it or the
folder holds exactly one `.pmx`. That brings out hands and feet better where the model has other proportions or bones
that pass their turns on. A model that cannot be used is named in the log and left out.

Without `set.ini` the names of the files decide. F10 reads the settings and the folder again, and so does
[`settings`](control.md#settings) when something in them changed, without a reload of the scripts.

While the stage is on it watches who is drawn and works out the skeleton of each character once, in the background.
That takes a few seconds in which the character should be on screen, idle or moving. The result is kept in
`mira-rigs`. A performance started earlier waits for it, up to a minute.

### Settings

| Key | Default | Meaning |
|---|---|---|
| `enabled` | `on` | `off` keeps the file but switches everything off. |
| `folder` | `MMD` | The folder of the performances, a single name. |
| `play`, `pause`, `next`, `previous`, `lead` | none | Keys. `play` starts and stops. `lead` hands the first part to the next character on screen. |
| `loop` | `off` | Start over at the end. |
| `camera` | `on` | The camera of a performance leads, where a camera module takes it. |
| `music`, `volume` | `on`, `0.6` | The soundtrack plays through Windows, apart from the game's volume. |
| `game_volume` | `0.25` | What is left of the game's own sound while the soundtrack is heard, from 0 to 1. `1` leaves it alone. See below. |
| `speed` | `1` | How fast it is danced, from 0.25 to 2. The music keeps up, which changes its pitch. |
| `audio_offset` | `0` | Milliseconds from -2000 to 2000, on top of the `audio_offset` of a `set.ini`. Raise it when the sound reaches you late, as through Bluetooth headphones. The dance then waits for it. |
| `stride` | `1` | How far the steps go, from 0, which keeps the dancers on their spot, to 2. See below. |
| `spacing` | `1` | How far the dancers of one work are apart, from 0.25 to 4 times what the motions say. |
| `blend` | `0.25` | Seconds to turn from one pose to the next where a performance starts over, jumps, or gives way to another one. `0` jumps. |
| `squad` | `off` | A motion for one is danced by up to four characters on screen, each in its own place. |
| `stop_on_move` | `on` | The dance ends when the character is moved by more than 30 cm. |
| `cloth` | `swing` | How hair, skirts and the like move, see below. `swing`, `live`, `stable` or `frozen`. |
| `legs` | `on` | Legs lift the skirt in front of them, and with `swing` keep it off. |
| `faces`, `guess_faces` | `on` | Expressions, and whether to find out what the keys of a face do, see below. |
| `fade` | `0.4` | Seconds to blend in and out. |
| `camera_distance`, `camera_height`, `camera_fov` | `1`, `0`, `0` | A factor, metres and degrees on top of the camera. |
| `place_...`, `place`, `place1` to `place8`, `drag` | none | See the next two sections. |

Two parts of one work are placed around the first dancer. With `squad` everyone keeps their place.

- Steps are as long as the legs of the character make them. `stride` is a factor on top. Only the way a foot goes from
  where it rests is scaled, so a foot that stands in the motion stands on the floor with any value, and the legs are no
  further apart. Beyond 1 the hips come down a little where a leg would not reach its next step. From about 1.8 on, wide
  steps no longer get there and the foot slides the last centimetres.
- `spacing` moves the places of the dancers away from the middle between them, not their steps. While they change places
  their feet slide a little with it. It has no effect with `squad`, where everyone dances where they stand.
- `blend` bends the body only. The camera cuts, as camera work is made to.

### Hair and clothes

The game moves them for a character who stands there and does not know of the dance. What `cloth` makes of that:

| Value | Meaning |
|---|---|
| `swing` | Chains of bones swing on springs of their own, with the dance. Their shape is the slow average of what the game shows. Skirts stay outside the legs and hair outside the head, the trunk and the arms. |
| `live` | What the game shows, moved along with the body. |
| `stable` | A quarter of its movement around that average. |
| `frozen` | Stiff. |

- With all of them a raised leg lifts the skirt in front of it, unless `legs` is `off`.
- With `swing` some parts stay as with `live`: bones without a second one behind them, such as short strands and the
  chest, chains whose joints were not worked out to within 3 cm, and those the game bends far from the reference pose,
  such as a hose or a strap that ends somewhere else.
- A skirt can still cut a leg right below the waist, where no bone moves it, and for a moment in the wildest kicks.
- What is shown is the same at every frame rate, and costs about 0.1 ms a frame for a dancer with 150 such bones.

### The game's own sound

While the soundtrack of a performance is heard, the game is turned down to `game_volume` of what it was, within 0.3
seconds, and back again when the performance is paused or ends, or when its music does. A performance without music
changes nothing.

It is the volume of the game in Windows' mixer that changes, not a setting of the game. What this runtime plays has an
entry of its own there, named Mira.

- Move the game's slider in the mixer during a performance, and it stays where you put it: nothing touches it again
  before the next performance.
- Windows remembers that volume. So what it was is written to `mira-game-volume.txt` beside the runtime first, and the
  file goes away with the performance. When the game crashes, its next start reads the file and puts the volume back.
  If it cannot be written, the game's volume is left alone and the log says so.
- The volume also comes back when no frame was shown for one and a half seconds, and as soon as the game's window is
  gone.

### Placing the dancers

While a performance plays, the whole stage and each dancer can be put elsewhere and turned:

```ini
[stage]
place_next=F8
place_left=NUMPAD4
place_right=NUMPAD6
place_forward=NUMPAD8
place_back=NUMPAD5
place_up=NUMPAD9
place_down=NUMPAD3
place_turn_left=NUMPAD7
place_turn_right=NUMPAD1
place_reset=NUMPAD0
place=0.000,0.000,1.500,180.0
place2=-0.400,0.000,0.000,0.0
```

- `place_next` chooses what the other keys move: first the stage, then one dancer after another. The log names the
  choice. Held keys move by 1 m and turn by 90 degrees a second, and up or down by 0.3 m. `place_reset` takes the choice
  back to where it was.
- `place` belongs to the stage and `place1` to `place8` to the dancers by number, the leading one first. The numbers are
  metres to the right, up and forward, then degrees to the right, as the leading character faces when the performance
  starts. A dancer's own place is counted on the moved stage. The reach is 5 m, 2 m up or down.
- The camera of the performance follows the stage, not a single dancer.
- A second after the last change the places are written to `mira-stage.ini`. The rest of the file keeps its text. They
  hold for every performance until they are reset. Without a file one is made in which the module is off, so nothing else
  changes.
- Only the picture moves. The game still has the character where it stood, with its bounds, light and effects. A dancer
  who is far from there disappears at the edge of the screen sooner. Nothing tells this module where the ground is:
  on a slope use `place_up` and `place_down`.

### Pulling with the mouse

Bind `drag`, for example `drag=XBUTTON1`. While the game shows its cursor, press the key over a dancer and move the
mouse. The part under the cursor comes along: a hand, a foot, the head, the chest or the hips. The dance goes on
meanwhile. When you let go, the part swings back.

An elbow leads the hand and a knee the foot. The hips leave the feet where they stand. A part moves in the plane of the
picture and only so far: 0.8 m for a hand, 0.6 m for a foot, about 0.3 m for the rest. The camera has to be understood
for this, which takes a moment after the stage was switched on ([camera.md](camera.md)).

### Hands that touch

A motion is made for other bodies, so two people who hold hands in the original can miss each other here. A contact
leads one hand to a point while the rest of the body dances. Write one section for each into `set.ini`. The part after
`contact` is a name for the log.

```ini
[contact palms]
dancer=2
hand=right
to=1:Bip001_L_Hand
offset=0.03,0,0
from=12.5
until=20
fade_in=0.4
fade_out=0.4

[contact hip]
hand=left
to=Bip001_Pelvis
offset=0.02,-0.12,0.08
```

| Key | Meaning |
|---|---|
| `dancer` | Whose hand, counted from 1, the default. |
| `hand` | `left` or `right`. |
| `to` | A bone of the same dancer, such as `Bip001_Pelvis`, or of another one, such as `1:Bip001_L_Hand`. `stage` is the point where the performance stands. |
| `offset` | Metres to the right, up and forward as the bone stands in the reference pose, and turns with it, or on the stage. |
| `turn` | Optional rotation of the hand in the same axes as `x,y,z,w`. Without it the hand keeps its bend against the forearm. |
| `from`, `until` | Seconds of the motion. Without them the contact lasts all the time. |
| `fade_in`, `fade_out` | Seconds to get there and back, 0.3 by default. They lie within `from` and `until`. |
| `weight` | How far the hand goes, from 0 to 1. With 0.5 on both sides two hands meet in the middle. |

- The bones are those the skeleton was found to have: `Bip001_Pelvis`, `_Spine`, `_Spine1`, `_Spine2`, `_Neck`, `_Head`
  and for `L` and `R` `_Clavicle`, `_UpperArm`, `_Forearm`, `_Hand`, `_Finger0` to `_Finger42`, `_Thigh`, `_Calf`,
  `_Foot`, `_Toe0`. Blanks, underscores and case do not matter.
- The elbow bends in the plane that the motion gives it. The arm is never stretched: out of reach it points at the goal.
- All bodies are posed before the first hand moves, so hands can reach for each other. Contacts of one hand that overlap
  share it by weight.
- A contact with a wrong setting is left out and named when the performance starts, as is one whose bone or dancer is
  missing. `2 of 3 contacts` counts those that work.

## Limits

- Only what hangs from the character's own mesh follows. Weapons and other separate objects stay with the game's pose.
- The game decides which characters exist on screen. Alone that is one. [`[guests]`](game.md#guests) in `mira-game.ini`
  puts doubles of her or other characters beside her, up to the four that can dance. Then the player's own character
  leads, unless `lead` names another one. Nobody has seen this in the game yet.
- Doubles are the same mesh in the same pose. They are told apart by the object each belongs to, by where it stands
  and by the order in which the game fills their bones. A Mod for the character is drawn on each of them.
- Effects, lights and contact points still follow the game's skeleton.
- The dance stays above the character's own root. On stairs and slopes the feet do not follow the ground.
- Bones are single matrices per bone. A character whose limbs the game stretches is shown with constant lengths.
- Half a turn of the whole body leaves shadows and reflections right, since they read the same tables. Ray traced
  copies of the mesh, if the game makes any, are skinned elsewhere and keep the old pose.

## How the skeleton is found

A bone table says how each bone moved from the reference pose. It holds no names and no hierarchy. The steps
(`Mira/rig`):

1. The vertices, weights and indices are read back once. Slots of different sections with the same bits in every frame
   are one bone. All tables list bones in the order of the skeleton, parents first.
2. Two connected bones move their common joint alike: `(Rp-Rc) x = tc-tp`. Many poses, and the difference between the
   reference pose and any pose, give the joint. What they leave open, such as the place along the axis of a hinge, is
   filled in from the vertices both bones share. The parent is the earlier bone that keeps the joint together and shares
   the skin.
3. The mirror plane, legs with feet, arms with fingers, then trunk, neck and head name the bones of the body. Clothes,
   hair, ornaments and helpers follow one of them. Twist and helper bones get the share they showed.
4. A motion moves the body bones. The rest keeps its movement against the bone it follows: `M' = M'a Ma^-1 M`.

It refuses when it is not sure, and says why in the log. Refused meshes are looked at up to three times.

| Log | Meaning |
|---|---|
| `Stage: rig ... worked out from N frames` | The character can dance. |
| `Stage: rig ... read from the cache` | The same, from an earlier session. |
| `refused: too few bones`, `not the size of a person` | A weapon, an animal, a thing. |
| `refused: the reference pose has no two like halves` | No mirror plane, or most of the mesh is one-sided. |
| `refused: no pair of legs`, `no pair of arms`, `no head above the shoulders`, `no spine ...`, `no bone between the legs` | Not a human body, or that part is hidden so well that no vertex shows it. |
| `refused: the feet do not show which way the body faces` | Feet without a front. |
| `refused: the joint of the ... is not clear yet` | The bones never turned against each other and share no vertex. Move the character and let it be looked at again. |
| `refused: the hands are not clear yet` | No fingers were found, and the arm goes on beyond what would be the hand. |
| `refused: uneven ...`, `arms and legs do not belong together` | Something else was taken for limbs. Dancing on it would look broken. |
| `Stage: playing ... with N dancers` | Started. `bone tracks without a counterpart` are tracks for bones of a special model. |
| `Stage: ended, ...` | Why it ended. |

A wrong rig can be made anew: delete its file in `mira-rigs`. For each refused mesh that folder gets a text file with
the reason and the numbers the solver worked with, one bone a line.

## Expressions

The game moves faces with shape keys, up to 127 a batch, added up by a compute shader (`9bf4420c82102011`). Which key
does what differs from face to face and is written nowhere. So it is guessed from what each key does to the vertices: a
lid that comes down, a line that closes upwards or downwards, a mouth that opens, widens or narrows, the ends of a brow.
This happens once per face and session, a moment after a dance with expressions begins, and needs nothing from you.

| Found | For the names of a motion |
|---|---|
| Closed eyes, both or one | `まばたき`, `なごみ`, `はぅ`, `ウィンク２`, `ウィンク２右` |
| Closed eyes that smile | `笑い`, `ウィンク`, `ウィンク右` |
| Wide and narrow eyes | `びっくり`, `じと目` |
| Vowels | `あ`, `い`, `う`, `え`, `お`. A face with nothing but an open mouth says all of them with it, more or less open. |
| Corners of the mouth | `にやり`, `にっこり`, `口角下げ`, `む` |
| Brows | `怒り`, `真面目`, `困る`, `悲しい`, `上`, `下` |

- Every guess has a confidence. Below 55% it is told, but not used. The log has one line per face:
  `Stage: face 0123456789abcdef shows まばたき 100%, あ 96%; not sure of じと目 41%`.
- Two ways to close an eye, or two vowels, at the same time share the key's full weight instead of adding up.
- Keys that no expression needs stay the game's, and so does the whole face when the motion has no expressions.
- Scripts that replace shape keys see the changed weights. A Mod that keeps the numbers of the game's keys follows. One
  with keys of its own needs a line in `faces.ini` for them, because its vertices are not looked at.
- The game must run the shader for the face, which it does while any key is in use.
- `guess_faces=off` in `mira-stage.ini` ends the guessing and leaves only what `faces.ini` says.

`MMD\faces.ini` has the last word. What it names is not guessed, and `off` leaves an expression out:

```ini
; [face <key>], as `faces` lists it
[face 0123456789abcdef]
あ = 12
; two keys, the second one weaker
まばたき = 3, 4 0.8
じと目 = off
```

Send `motion faces` to list the faces on screen with the keys the game uses at that moment and the guesses, and
`motion face <key> <number> <weight>` to try a number. `motion face off` ends the trials. With
`motion face accept <key> <expression>` and `reject` a guess is confirmed, however sure it was, or taken out. These
decisions are kept in `mira-faces.ini` beside the runtime, and `motion face forget <key> [<expression>]` drops them. The [control channel](control.md) only
takes plain letters, so a tool there writes `MMD\faces.ini` and sends `settings stage` instead.

```json
"faces":[{"face":"0123456789abcdef","keys":74,"weights":{"12":0.300},
  "guesses":[{"expression":"まばたき","confidence":0.97,"used":true,"by":"guess","keys":{"3":1,"4":1}},
             {"expression":"じと目","confidence":0.41,"used":false,"by":"guess","keys":{"9":1}}],"problem":null}]
```

`by` is `guess`, `accepted`, `rejected` or `file`. Two keys are the left and the right side. `guesses` is missing until
the face was looked at, and `problem` tells why that failed.

## Scripts

A Mod can follow the performance with a `[NativeMotionClock…]` section: whether one plays, its seconds and its progress,
for all performances or for one. See [animation.md](animation.md#performances).

## Commands

Requests of a tool have the form of `Mira/Control.h`: the words after `motion` go to `Mira::StageCommand`, which
returns the fields of the reply or the name of an error. It is safe from any thread. The first ones are those of EFMR.

| Words | Effect |
|---|---|
| (none) | The performances and the state. Without a settings file the first request starts reading the folder. |
| `status` | The state without the list, for a progress bar. |
| `play <library> <index>` | Starts one. `library` comes from the reply that listed it, and `stale` says that the list has changed since. |
| `stop`, `pause`, `resume`, `seek <seconds>`, `loop on`, `loop off` | |
| `option <name> <value>` | One of the settings above until they are read again, except keys, `folder` and `enabled`. |
| `options` | All of those as they are now: `"options":{"loop":false,"camera":true,...,"volume":0.6,"speed":1,...,"cloth":"live"}`. |
| `cast`, `lead <actor>`, `lead next`, `lead auto` | Who is on screen and what is known about them, and who takes the first part. |
| `faces`, `face <key> <number> <weight>`, `face off` | See above. |
| `face accept\|reject <key> <expression>`, `face forget <key> [<expression>]` | What was guessed about a face, see above. `not_found` when nothing was guessed for it. |
| `place <dancer> <right> <up> <forward> <turn>`, `place <dancer> reset` | Puts the stage, which is 0, or a dancer elsewhere, as the settings of that name do. |
| `on`, `off` | Switches the module without a file. |

```json
{"protocol":1,"id":"m","ok":true,"enabled":true,"library":2,"phase":"playing","current":0,"time":12.40,"length":184.33,
 "loop":false,"dancing":1,"tables":51230,"draws":120450,"swaps":9880,"meshes":14,"rigs":2,"refused":3,"problem":null,
 "places":[{"dancer":2,"x":-0.400,"y":0.000,"z":0.000,"turn":0.0}],
 "sets":[{"index":0,"id":"My dance","name":"My dance","dancers":1,"camera":true,"music":true}]}
```

`phase` is `idle`, `loading`, `waiting` (for a character that can dance), `playing` or `paused`. `tables`, `draws` and
`swaps` count what was seen since the start. Without `tables` the game fills its bones in a way the module does not
see, which the log says after a minute. Errors are `malformed`, `stale`, `not_found`, `range` and `not_ready`.

`Mira/Commands.cpp` connects it to the [control channel](control.md), where `features` names it `motion`.

## For a camera

`Mira::Stage()->view()` returns a `mira::stage::View` once a frame: the sample of the camera track, the scale of the
stage in centimetres per MMD unit, and the place and axes of the stage in the world. `mira::stage::to_world` turns it
into an eye position, three axes and a vertical field of view.
`StageCamera.cpp` hands that to the [free camera](camera.md) as its `Source` while the stage is on, and learns from it
through which camera the picture is seen, for the mouse. The limits of
`mira-camera.ini` hold for it as well: 8 metres from the game's camera unless `max_distance` says otherwise.

The view, like the tables, is for the frame that follows the `tick` that made it, so both show the same moment.
`playing` is true while the camera track should lead, `placed` once the placement of the first dancer was read. A
performance of a camera alone is placed around the character who would dance first.

## The music

`stage/soundtrack.h` is everything the stage knows of a player: play a file from a time, pause, seek, stop, volume, and
what is heard now, and how much of the game's own sound is left meanwhile. `make_soundtrack` in `soundtrack.cpp` names the one in use. The clock of a performance follows what
is heard, so a player only has to report it with the delay of the device.

## For another graphics API

`Mira/motion`, `Mira/rig` and `Mira/stage` know no graphics API. A layer such as `StageD3D11.cpp` provides, all on the
thread that draws:

- **Tables.** When the game fills a buffer with 256 x 3 rows: `cast().write(id)` for the memory, then
  `cast().written(id)`. The id is the buffer. It must stay the same until the game writes there again. Where nobody
  sees the game write, as on Direct3D 12, set `cast().load` instead: it is asked for the contents behind an id, the
  address of the constants, once they are needed. Such a layer may hand over its draws in any order, each with the first
  64 bytes of vs-cb2 in `world`. They tell the characters apart, and no place is asked for.
- **Draws.** For an indexed draw with four bones a vertex or more: `cast().draw(...)` with the identities of the
  position and index buffers, the range of indices, the ids bound to vs-cb3 and vs-cb4 and the id of vs-cb2. The answer
  holds the rows for each slot and an id that changes with them, so one upload serves every pass. Bind them before
  scripts read the slots, and bind the game's own again when the answer is empty.
- **Meshes.** When `answer.fetch` is set, the bytes of the position, skin and index buffers through
  `cast().geometry(id, read)`. `decode` turns them into a mesh, on the worker.
- **Doubles.** Without `world`, `object` has to be one and the same for all sections of a character within a frame, and
  another one for each other character. Where it is not, doubles of a character can take each other's parts.
- **Places.** When `answer.locate` is set, the first 64 bytes of vs-cb2 through `cast().place(actor, rows)`. A few
  frames late is fine.
- **Frames.** `tick(seconds, focused)` before each present, and `reload()` with the scripts.
- **Faces.** One `stage::Faces`: `load` with the scripts, `frame` once a frame, and while it watches, the 1056 bytes of
  cs-cb0 and the buffer behind cs-u0 through `dispatch` at a dispatch of `shapeKeyShader`, and the vertex buffers of
  the draws of a dancer through `drawn`. When `wanted` names the face after a dispatch, its keys are to be guessed:
  hand `study` a function that reads cs-t0 (vertex numbers), cs-t1 (six numbers an entry, the first three of them a move)
  and the positions of the dancer that reads the result as vertices. `decode` turns them into what it returns.
- **Standing still.** `hold(true)` keeps everybody on screen in the pose of the next frame, whether the stage is
  switched on or not; `on()` is true from then until nothing of it is needed any more after `hold(false)`. The answers
  to draws carry it like a dance. `freeze_pose` of the [free camera](camera.md#characters-that-stand-still) uses it.
