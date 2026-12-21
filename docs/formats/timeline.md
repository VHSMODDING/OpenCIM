# Timeline (`.timeline`)

Next to most maps (`berlin.grid`, `scenario03/map.grid`...) a file of the same name ending in `.timeline` holds how the
city grows: what is built, demolished and renamed, day after day from 1 January 1920 (day 0). The map file holds the
city as it is on the day the timeline was saved at; the game applies the days after it.

Read in the engine: the loader, the list of days (`FUN_10105560`, `applyChanges`) and the function of each kind of action,
found through its table of functions. The values below were checked on every timeline of the game with
`opencim-cli timeline`.

## Layout

One chunk `0x07080000`:

| Type | Content |
|---|---|
| u32 | Past the last day (*assumed*: the value is always beyond the last day block) |
| u32 | The day the map file was saved at (`currentDay` of the scripts) |
| chunks | One `0x07081000` per day |

Day `0x07081000`: `u32 day`, `u32 0`, then chunks. Each is a group `0x07081010` (`char[32]` name, then actions) or a
lone action: the strokes of the ground brush sit directly in the day.

## Actions

Most actions name an object of the map with 44 bytes:

| Type | Content |
|---|---|
| char[32] | Object name |
| i16 | x, in cells |
| i16 | Height |
| i16 | z, in cells |
| i16 | Rotation, in quarter turns |
| u32 | Flags of the item when it is added; for the other actions, its part flag (`0x2000000`) or 0 |

| Type | Content | Engine |
|---|---|---|
| `0x07081020` | Add an item: the 44 bytes | `FUN_10105a50` |
| `0x07081030` | Add an item hanging on another: the 44 bytes, then 44 bytes naming the parent | `FUN_10105a50` |
| `0x07081040` | Remove an item: the one with that name, cell and rotation | `FUN_10103b30` |
| `0x07081050` | A stroke of the ground brush: u8 kind, u8 radius in cells, u16 count, i16 strength, 2 bytes, then count times (i16 x, i16 z) | `FUN_10101800` |
| `0x07081060` | Water on a cell: i16 x, 2 bytes, i16 z, u16 value (1 water, 0 none). Once in all the timelines | `FUN_10101020` |
| `0x07081070` | A label: the 44 bytes, then text in Latin-1, ended by NUL and zeros up to a multiple of 4 bytes | `FUN_10103fc0` |
| `0x07081071` | The same with UTF-8 text, as the labels of the maps | `FUN_10103fc0` |
| `0x07081080` | The low flags of an item (texture variation...): the 44 bytes, then u32 | `FUN_101041e0` |

A label or a value finds its item exactly: same height and part flag as well. The value becomes the item's own flags;
the item keeps the flags of `0x72500000` it had.

## Applying

The loader appends each day to a list. `applyChanges(from, to, ahead, conflicts)` goes through the days of `[from, to]`
and applies each day's groups from the last one, each group from its last action. Days beyond the last one the city may
reach are cut off.

- **Adding** places the item, then looks at everything in conflict with it (`FUN_100ea530`, the rule of the construction
  tools). Item types 1 to 18 (roads, rails, stations, docks) and 20 (buildings) take the place of it all: the whole each
  conflicting part belongs to is demolished, and so is the same object at the same place. The timelines count on this:
  they do not name what goes. Demolishing is the bulldozer's action (`FUN_100ec260`), so the roads that led there are closed.
  Any other item (props, trees,
  the runways) in conflict is taken back instead, except over optional ones (most trees): those are hidden.
- **Removing** takes the item away with the items that hang on it (*assumed*: the rails on a road go with it).
- **Water**: the cell gets the value when one of its corners is below -0x140.
- **Ground brush**: weight `(sin((t + 0.5) pi) + 1) / 2`, `t` the squared distance over the squared radius, the cells on
  both sides of the middle counting as at distance 0. Kind `0x14` raises the ground by `strength * weight` (never below
  -0x600), `0x13` brings it towards `strength`, `0x15` makes each height the mean of itself and its four neighbours,
  `0x16` wears the grass (the engine draws `(rand() & 31) + 68` per cell; OpenCiM takes 84). Kinds 1 to 8 pave a yard,
  9 clears it, 10 to 17 lay fields, `0x12` clears them. Cells with attribute bit `0x1000` stay as they are. After raising
  or smoothing, water cells whose corners all rose above the water dry up.
- **Ahead**: with a third argument (182 in the scripts), the engine also marks what the next days will change (item flags
  `0x500000`). With a fourth, it returns where those plans meet the player's network: `game.script` shows a zoning
  conflict in the news, and `forcedDemolish` follows when the day comes.

When the scripts call it:

- `level.script`, when a map is opened: from the saved day to the day before the start.
- `game.script`, `onDay`: the new day, with the conflicts of the next 182 days.
- `main.script` saves `memory/map.timeline` with the day reached, next to the saved game.

## In the map editor

`level.script` brings the editor's time bar (`timebar.script`) to the day of the map as it opens: the map becomes
`memory/base.grid` and the player gets the timeline (`$player.timeline`), so that every tool records what it does on the
day the time bar is at (the bar itself only shows with `$debug` in the settings). From `FUN_100fd820`, `FUN_100fb460` and
the actions' own functions:

- A tool opens a group (`FUN_10102c60`) named by a pattern of the time bar: `%0 <object>` the bulldozer, `%1` trees,
  `%2` renaming several objects, `%3` tracks, `%4` bridges, `%5` tunnels, `%6` tram tracks, `%7` alleys, `%8` roads,
  `%9 <object>` placing, `%!10` stops, `%!26` texture variations. `%!NN` is a value of two digits in `expandPattern`.
  In it go the removals, then each new item with its texture as a value action. A group left empty goes away
  (`FUN_101015d0`).
- The ground tools record strokes of their own (`FUN_10102480`): one stroke goes on while kind, radius and strength stay
  the same. Kinds: paving toolMode + 1 (9 with the right button), fields toolMode + 10 (0x12), level 0x13 with the level
  as strength, raise and lower 0x14, soften 0x15, ruin 0x16. Water is an action of its own, as is renaming one object.
- The newest action comes first in the day, as in the files. `getActions` gives the titles of the day's actions, the
  newest first: a group's name, or for an action of its own `%!11` adding, `%!12` removing, `%!13` to `%!21` the strokes
  by kind, `%!22` and `%!23` water on and off, `%!24` a label, `%!25` a value. `removeLastAction`, `removeAction(i)` and
  `removeDay` take them away and fire `onChange`. `checkDay(0)` is always true.
- Undo (`editor.script`) takes the newest action away, loads `memory/base.grid` again and applies the day once more.
  Going to another day saves the base again; saving the map on the first day takes that day's actions into the base.
- `removeRedundantActions` (`FUN_10106320`, `FUN_10106490`) takes away the removals of the day whose item is not on the
  map as the day starts. *Assumed*: a group left empty goes too.
- OpenCiM writes the timeline back byte for byte as it read it (every timeline of the game, checked by a test).

## In OpenCiM

`City::load(vfs, map, day)` applies the days up to the start before the city is built: that is how a scenario finds the
markers it looks for (`findItem("$college")`). During the game, `Simulation::applyTimeline` applies each new day: what
comes is laid as the player's own pieces are, without paying, and what goes is taken away as with the bulldozer; the stops
of the player on it go too and fire `forcedDemolish`. Conflicts are looked for among the removals and
what the new roads and buildings take the place of; the player's own pieces and stops there go too.
During the game, the ground brush, water and flags are left out, and new buildings get no residents nor jobs until the game
is loaded again.

Not all actions find their item: most of those that do not are removals of trees drawn again since, and children whose
parent is missing (the engine skips those too).

OpenCiM action `0x4f435701` sets the profile of a connected body of water. Its
8-byte payload follows the water action's layout: i16 seed x, u16 reserved,
i16 seed z, u16 profile (0 River, 1 Lake, 2 Sea). It changes only the profile
metadata, following four-neighbour water cells from the seed. It is replayed
by the editor and during map loading; it is skipped during live city growth,
as the existing ground and water actions are. Grid and timeline chunk IDs are
separate namespaces. Verified by serialization and native editor undo tests.
