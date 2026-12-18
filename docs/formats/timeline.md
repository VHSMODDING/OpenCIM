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
| `0x07081060` | Water on a cell: i16 x, 2 bytes, i16 z, u16 value. Once in all the timelines | `FUN_10101020` |
| `0x07081070` | A label: the 44 bytes, then text in Latin-1, ended by NUL | `FUN_10103fc0` |
| `0x07081071` | The same with UTF-8 text, as the labels of the maps | `FUN_10103fc0` |
| `0x07081080` | The low flags of an item (texture variation...): the 44 bytes, then u32 | `FUN_101041e0` |

A label or a value finds its item exactly: same height and part flag as well. The value becomes the item's own flags;
the item keeps the flags of `0x72500000` it had.

## Applying

The loader appends each day to a list. `applyChanges(from, to, ahead, conflicts)` goes through the days of `[from, to]`
and applies each day's groups from the last one, each group from its last action. Days beyond the last one the city may
reach are cut off.

- **Adding** places the item. A road or a building takes away what it overlaps; the timelines remove the other objects
  themselves, while the trees of the maps were drawn again since and are not always the ones the timelines name, so
  OpenCiM only takes away the trees under it (within 256 height units).
- **Removing** takes the item away with the items that hang on it (*assumed*: the rails on a road go with it).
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

## In OpenCiM

`City::load(vfs, map, day)` applies the days up to the start before the city is built: that is how a scenario finds the
markers it looks for (`findItem("$college")`). During the game, `Simulation::applyTimeline` applies each new day: what
comes is laid as the player's own pieces are, without paying, and what goes is taken away as with the bulldozer; the stops
of the player on it go too and fire `forcedDemolish`. Conflicts are looked for among the removals only (*assumed*).
During the game, the ground brush, water and flags are left out, and new buildings get no residents nor jobs until the game
is loaded again.

Not all actions find their item: most of those that do not are removals of trees drawn again since, and children whose
parent is missing (the engine skips those too).
