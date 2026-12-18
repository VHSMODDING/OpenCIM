# Scripts (`.script`, `.scenario`, `.strings`)

Plain text in a C-like language: `//` and `/* */` comments, `$name` variables, `this.name` members. Texts use a
single-byte Western encoding.

OpenCiM parses all 3,253 scripts in the tested Collection installation (`src/script/Parser.cpp`,
`opencim-cli scripts`). Its interpreter runs the menus and gameplay interface; for object metadata and maps it also reads assignments and literal arguments.

## The language

Rebuilt from the scripts themselves: the engine (`GSystem.dll`, which exports `compileScript`) keeps no list of its
keywords as text.

- **Values**: `null`, `true`, `false`, integers (also `0x1F` and `'a'`, a character code), reals (`1.5`), strings in
  double quotes with `\n`, `\t`, `\"` and `\\`, lists `[a, b]`, maps `map ["key", value, ...]`.
- **Names**: `$name` is a variable, kept by the script (or by the object it belongs to); `local $x` makes it the
  function's own and `global $x` the shared one. A bare name is a function, a constant (`GRID_ITEM_COVER`) or an engine
  global (`MAIN`). A function's name without parentheses is the function itself, passed as a callback.
- **Members**: `a.name` is a property or method of the engine, `a.$name` a variable stored on the object. Alone, `.name`
  is a member of the object of the closest `with` or `foreach`, else of `this`.
- **Operators**, loosest first: `=` and `+= -= *= /= %= |= &= ^= <<= >>=`; `c ? a : b`, and `a : b` which gives `b` when
  `a` cannot be read; `||`; `&&`; `|`; `^`; `&`; `== !=`; `< <= > >=`; `<< >>`; `+ -`; `* / %`; prefixes `! - ~ ++ --`,
  `#a` (length), `@a` (a live reference, read again each time it is used), `defined a`, `keys a`, `values a`, `load a`;
  suffixes `++ --`, calls, `.member`, `[index]`, and `a[] = v` which appends.
- **Statements**: blocks, `if`/`else`, `while`, `do ... while`, `for (;;)`, `loop` (for ever), `foreach (list)` and
  `foreach_reverse`, where `current` is the element; `with (object)`; `function name($a, $b = default) { }`;
  `return`, `break`, `continue`; `delete a` (destroys an engine object or a variable); `echo a` (log).
- **Events**: `event object.name::(params) statement` runs the statement when the engine fires the event;
  `event object.keyDown::["Esc"]()` only for that key.
- **Callbacks**: `macro($a, $b) :: expression` takes the values of `$a` and `$b` when it is made; the expression reads them
  as `$0` and `$1`.
- **Threads**: `thread "group" :: statement` runs beside the rest. In a thread, `wait 0.5` pauses half a second,
  `wait_until condition` until it holds, and `skip_frame` until the next frame (its value is the time elapsed).
  `pause "group"` and `resume "group"` stop and restart a group. `load "group" :: file` loads a script whose threads
  join the group; a plain `load file` puts them in no group, not in the loader's. `loading.script` loads the game's
  scripts in "loading" and pauses it after each one: Line Statistics Plus, loaded by an add-on's `game.script`, waits
  with `skip_frame` for the desktop and only goes on in the game, as it did in the original. `load (file)`, with
  parentheses, is the same operator.

## Which objects a map can use

1. `<map>.scenario` sets `$locationSetup`, a folder.
2. `<folder>/location.script` sets `$envsets`, a list of scripts.
3. Those scripts call:

| Call | Arguments |
|---|---|
| `loadGridObject` | name, mesh |
| `loadBuilding` | category, name, model, width, length, optional diagonal width and length |
| `loadProp` | category, name, model, diagonal variant |
| `loadTree` | name, model, diagonal variant |
| `loadAIVehicle`, `loadPlayerVehicle` | name, model |

Models are relative to `metro/objects/`, unless they start with `/`. `metro/scripts/environment.script` and
`addons/*/scripts/environment.script` add objects to every map: only the `scripts` folder at the top of each add-on,
as `addons.script` reads them (`metro-mainline/footbridges/scripts` is not one).

## Object scripts

The `.script` next to a mesh sets `this.width` and `this.length` (cells), `this.type`, `this.diagonals`, `this.colorMap`
and `this.flags`. Known flags: `GRID_ITEM_COVER` hides the ground below, `GRID_ITEM_ENABLE_BASE` paves it.

## Names of maps

`$cityName` in the `.scenario` file refers to a text in `strings/en_US.strings`. Missions use `$<id>_location_text`, where
`scenario01` becomes `s01`.

## Lanes

`this.setPathFlags("t-a1", FLAGS)` in the script of a tile applies to the segment that starts at that node.

| Flag | Use in OpenCiM |
|---|---|
| `GRID_PATH_INTERSECTION` | Give way before it, never stop on it |
| `GRID_PATH_LANE_CHANGE` | Connects two lanes of the same direction |
| `GRID_PATH_PARK` | Parking spot |
| `GRID_PATH_STOP` | A stop can be built here, see [grid.md](grid.md) |
| others | `START`, `END`, `EXTERNAL`, `ROAD_SMALL`, `ROAD_EXPRESS`, `IGNORE_TRAFFIC`, `TRAIN_TRACK`, `RUNWAY`...: not used yet |

No script tells who goes first at an intersection, and traffic lights are only decoration. What the saved games show is
in [grid.md](grid.md).

## Vehicles

`speed` multiplies the speed limit of the road. `acceleration` is in cells per second squared (*assumed*). `frontOffset` and `rearOffset` are the distances in metres from the
origin to the bumpers: a tractor and its trailer are `rearOffset + frontOffset` apart, 5.3 m, as in the saved games. The front is
on the -z side.

`loadPlayerVehicle(name, model, from, to)` also has the two dates between which a vehicle is on sale. Its script sets
`this.capacity`, `$price`, `$type` (0 bus, 7 trolleybus), `this.displayName`, and `$trailers` with the other units of an
articulated vehicle. Their places add up. Its paths `doorR0-enter`, `doorR1-exit`... are its doors, each counted once.

People get on and off one at a time in OpenCiM, as before. Two options of OpenCiM's General settings (Simulation section) change that, from
the next city loaded: realistic capacities (`src/game/VehicleCapacity.h`: the floor of each unit, from its offsets and
mesh, times 2.8 places per m2 for a bus, 3.5 for a double-decker, 2.9 for a tram or monorail, 3.2 for a metro, 1.6 of
deck for a boat; helicopters keep their seats), and boarding through every door of the units at once.
`opencim-cli vehicles MAP` lists both.

A third option, the realistic city, gives buildings the homes and jobs their floors would hold and lets the cars and
pedestrians follow; see grid.md, "How citizens behave". `opencim-cli simulate MAP SEC realistic` shows its counts.

A fourth option, realistic time (sandbox only), slows `mainClock` by `timeScale` so that a day lasts the length of the
day and night cycle. `player.script` and `annualreport.script` are served with `onMonth` and `onYear` renamed
`onAccountsMonth` and `onAccountsYear`, which the clock fires every month of the original's time, and `minimap.script`
shows the weekday and the hour. See grid.md, "How citizens behave".

## Citizens

| Call | Meaning |
|---|---|
| `this.addHomePlaces(citizen, n)` | A building houses n citizens of that kind |
| `this.addWorkPlaces(citizen, n, visit)` | Jobs. With the optional `visit`, their holders also make trips of that kind |
| `grid.citizens.setUtilProbability(visit, p)` | Chance of such a trip |
| `this.addVisitPlaces(visit, n)` | Places for shopping, leisure, government... |
| `grid.citizens.addCar(visit, citizen, eras, weight, model, trailer...)` | Choice of a car. Without a model: no car |
| `grid.citizens.addCharacter(citizen, eras, gender, model)` | Model of a pedestrian |
| `grid.citizens.setReasonProbability(citizen, work, shopping, leisure, government)` | Reasons for a trip |

Bit 0 of `eras` is era 1, up to bit 3 for era 4. Eras start in 1945, 1970 and 1995. From one departure to the next
`minCycleDuration` to `maxCycleDuration` seconds pass, 300 to 600. `economy.script` computes the share of car owners who
drive, from the population and the "private cars" setting.

## Light and sound

`location.script` gives each place one fixed hour, sun colour and fog colour. The light of the original never moves.
New York and Tokyo are the original night cities, and their add-ons contain many authored illumination maps.
The optional Remastered cycle uses these maps at night and adapts their glazing in daylight; for other cities,
window and vehicle lighting can be inferred from the original material textures.

`ambience.script` picks the music by era, and one of seven background sounds by the area around the camera.

## State machines (`.states`)

Binary. A list of blocks, each with an 8-byte head: level (u8), depth (u8), kind (u8), 5 bytes, then a u32 size. Depth 0 is the list itself.

- Kind 1, a state: name (32 bytes), u32 flags (1 junction, 2 timed, 4 initial, 8 final), f32 seconds (a timed state performs `timeout` after them), 4 bytes for the editor.
- Kind 2, a transition: action (32 bytes), u32 kind (1: back to the previous state), u32 order (the order in which a junction tries its transitions), u16 from, u16 to, 4 bytes for the editor. Sub-blocks: level 1 the condition, level 2 code, both as text.

The machine runs the `.script` of the same name with the machine as `this`. `perform("action")` follows the transition of that name from the current state; the script receives `exit::["State"]`, then `enter::["State"]`, and `onEnd` on a final state. The three machines of the game: `metro/scripts/main.states` (75 states), `metro/scripts/system.states` and `metro/ui/loading/loading.states`.

## Text patterns

`expandPattern(pattern, values...)` puts `%0` to `%9` in, `%%` gives `%`. `%i` formats a number: `t` and a character for the thousands separator, `d`, a character and a digit for the decimal separator and the number of decimals, `p` and a digit to pad with zeros, then the number of the value (`%it,d.20` gives `1,234.56` from the value 0). `{n:...}` spans choose a format of the control and stay in the text.

## Engine constants

The values of `GRIDMODE_*`, `GRID_ITEM_*`, `GRID_VIEW_*`, `GRID_PATH_*`, `GRID_CITIZEN_*`, `GRID_VISIT_*`, `MATERIAL_*`, `TRANSPORTLINE_*`, `ALIGN_*`, `BORDER_*` and `BLEND_*` are those the engine registers them with, listed in `src/ui/Constants.cpp`.
