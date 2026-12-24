# Map (`.grid`)

Verified on 29 maps unless noted.

Chunk `0x07000000` fills the file: `u32` width, `u32` depth, `f32` cell size (3 m), `u32` 4, `u32` 512, `u32` 0, then
chunks:

| Type | Content |
|---|---|
| `0x07010000` | Cells, row by row: index = z * width + x |
| `0x07020000` | Objects |
| `0x07040000` to `0x07070000` | State of a running game, see below. Empty on the plain city maps |

## Animal runtime (OpenCiM)

Extension `0x4f43570c`, version `u32 1`, stores a `u32` count followed by
records: `u32` byte length, unpadded model-name bytes, three `f32` world
coordinates and `f32` yaw in OpenCiM orientation. An empty table is distinct
from an absent extension. Coordinates and yaw must be finite. Names must be
nonempty and at most 4,096 bytes. Version 2 appends, per record: origin and
target (six `f32`), pause and animation phase (two `f32`), the random-generator
state (`u64`, low word first), and a moving flag (`u32`, 0 or 1). Runtime
coordinates must be finite, pause and phase nonnegative, and the generator state
nonzero. Version 1 remains readable; unsupported versions are skipped.

Native animals are identified by their catalogue mesh under `/animals/` in
the native walker table. Their poses are kept independently of pavement paths,
including the altitude of birds. OpenCiM uses the models' walk/flight and idle
clips, with independent animation frames in the renderer. Ground animals roam
within 6 m of their origin, with 1–5 s pauses, avoiding water, different surface
and coverage flags, and terrain more than 1.5 m above or below their origin.
Birds fly within 40 m at their recorded altitude, avoiding low terrain clearance.
Speed comes from the model. These movement rules are OpenCiM approximations;
ground animals first follow their decoded native planar walking routes. Native
animation progress and bird flight behaviour are not decoded. Future heights
on layered walking surfaces remain approximate.

A map without native walker/citizen records or an animal extension creates one
animal per animal placement, with birds starting 20 m above their marker.
An explicit saved animal table, including an empty one, takes precedence.
Targets, pauses, animation phases and per-animal random states survive saves,
so reloading continues the same OpenCiM movements. Version 3 additionally
appends a `u32` waypoint count and that many world-space `Vec3` values per
animal, next waypoint last. Earlier versions remain readable. The route is
finished before local roaming resumes; the local roaming radius does not limit
the original route.

## Cell

`i16` height, `u16` attributes. 256 height units are 3 m. Flat ground is 512, the water surface is -302.

| Bits | Meaning |
|---|---|
| 0-2 | Wear of the grass, or paving type of a yard |
| 0-1 | Field type, when bit 5 is set |
| 3 | Yard |
| 5 | Field |
| 8-11 | Triangles covered by an object: -z, +x, +z, -x |
| 12 | Reserved (*assumed*) |
| 13 | Water |
| others | Unknown |

## Objects

`u32` number of names, `u32` number of items, then:

| Type | Content |
|---|---|
| `0x07020100` | Names, each ended by NUL |
| `0x07020210` | Items, 16 bytes each |
| `0x07020310` | Labels such as street names, padded to 4 bytes. One per item |
| `0x07020300` | The older layout of the labels, on 7 scenario maps: one per item too, each ended by NUL, without padding |

Item:

| Type | Content |
|---|---|
| u16 | Name index (low 14 bits), rotation in quarter turns (high 2 bits) |
| u16 | x, in cells |
| i16 | Height |
| u16 | z, in cells |
| u32 | 1 + index of the parent item, 0 for none. Always an earlier item |
| u32 | Flags. Bits 0-1: texture variation. Bit 25 (`0x2000000`): a part of its parent, such as the pillar of a bridge or the stairs of a station; they are demolished together (`FUN_100fa330`). Others unknown |

OpenCiM writes maps in this layout for its saved games, with the items built since (rails as children of the road under
them, metro pieces as parts of what they came with, new stops), their labels and the lines. Versioned OpenCiM extensions described below retain the simulation state of traffic, pedestrians and citizens.

## Placing objects

The world is right-handed: x east, y up, z south.

- The item's cell is the corner with the lowest x and z of the rotated footprint. For odd rotations, width and length are
  swapped. The mesh is centred on the footprint.
- Yaw is 180 degrees plus 90 degrees per rotation step, counter-clockwise seen from above.
- `offsetx` and `offsetz` in the object scripts must **not** be added. With them, 89 %, 81 % and 93 % of the road cells
  lie on covered ground in Berlin, Vienna and Amsterdam. Without them it is 95 %, 92 % and 97 %. The rest is unexplained.

**Generated diagonal variants.** A name ending in `b` without its own mesh is the base mesh turned by 45 more degrees.
Its size becomes `int(n / sqrt(2) + 0.5)` diagonal steps, it is scaled to fit, and its centre is (width + length) / 2
cells from the item in both directions. Checked for 84 buildings. For trees and props this is *assumed*.

**Colour tint.** The colour comes from the object's palette. Which pixel the game picks is unknown; OpenCiM derives it
from the position.

## State of a running game

Present in the scenario maps. Partly decoded, on scenarios 1 to 4.

| Type | Content |
|---|---|
| `0x07040000` | Vehicles: `u32` model count, `u32` vehicle count, names in `0x07040100`, one `0x07040200` per vehicle |
| `0x07050000` | People on foot, same structure with `0x07050100` and `0x07050200` |
| `0x07060000` | Lines, see below |
| `0x07070000` | Citizens: `u32` number, 35 counters (*assumed*: trips by kind of citizen), one `0x07070100` per citizen |

In scenario 1 the number of citizens equals the sum of the home places of all buildings of the same city: 30,255.
The native vehicle record headers and model indices were checked on 48,508 vehicles across 32 installed scenario maps. The current segment and adjacent saved segments are matched against the geometry and direction of the rebuilt graph.

Start of a vehicle record:

| Offset | Type | Content |
|---|---|---|
| 0 | u16 | Model index |
| 12 | i32 | Distance along the current segment, in 1/65536 m (negative values occur on trailing units) |
| 16, 20 | u32 | Following unit and leading unit references, 1-based; 0 for none |
| 24 | f32 | Speed, in cells (3 m) per second |
| 68 | u32 | Current segment |
| 72 | u32 | Adjacent segment towards the rear, 0 when parked |
| 88 | u32[] | Adjacent packed segments towards the destination, nearest first, up to the value `0x07030100` |

A segment is `(1 + item index) << 8 | segment number in the tile`. Segments are numbered lane by lane: lanes with a lane
change first, then by number of segments, then by name. The earlier candidate ordering resolves many links, but those links point rearwards. Comparing the stored adjacent-list endpoints to the original citizen targets showed movement towards the target in 920/1,015 records in Berlin, 1,331/1,442 in London and 1,070/1,248 in Helsinki. The linked train units also lie on the side of the offset-72 segment. OpenCiM now follows the contiguous forward entries in the recorded list, matches the adjacent rear tile, and measures distance along the resolved forward segment. This distance convention is verified by 417 linked pairs of vehicles sharing a segment, all with the leading unit at a greater distance than its follower. Only the unresolved remainder is searched on its own graph. Unresolved references are left for normal simulation.

### Native walking route

Checked from the data in 33,795 walker records across 32 installed maps.
In each `0x07050200` record, offsets 36, 40 and 44 are the current target's
integer x, height and z. Horizontal targets are quarter-cell centres:
`(coordinate + 0.5) * cellSize / 4`; height uses `cellSize / 256` units.
Offsets 48–56 hold the current centred world position; yaw is at offset 72.
A motion word follows at 76, then child chunks beginning at 80.

Child `0x07030100` has:

| Offset | Type | Meaning |
| --- | --- | --- |
| 0 | `u32` | Expanded step count |
| 4 | `u32` | Encoded nibble count |
| 8 | `f32` | Original path cost, unused by import |
| 12 | `u32` | Packed progress cursor |
| 16 | `u32` | Original path flags, not interpreted |
| 20 | bytes | Direction nibbles, low nibble first, padded to words |

Codes 0–7 mean east, south, west, north, southeast, northeast, southwest
and northwest. Each step is one quarter cell on each affected axis. Codes
8–15 repeat the preceding direction 1–8 additional times. Decoding must match
the expanded count. A repeat cannot precede the first direction.

The next code index is `cursor / 8`. A nonzero remainder denotes a partially
consumed repeat, with `8 - cursor % 8` steps left. That remainder must fit the
repeat code. The current waypoint precedes the remaining decoded steps.
Missing paths and negative origin coordinates use logical-trip recovery.
All 31,922 nonempty path blocks match these count and cursor rules; 31,841
have a usable current waypoint. Two original routes briefly leave the map's
edge; a four-cell margin is accepted.

The stream describes planar movement. The recorded first waypoint height is
kept; subsequent heights use terrain interpolation, so exact bridge/layer
continuity is still open. Original animation progress is not decoded.

Retained native routes are appended to OpenCiM walking extension
`0x4f435703` version 3 and stroller extension `0x4f435707` version 2. Each
walking record appends an active flag (`u32`, 0 or 1), a waypoint count (`u32`)
and world-space `Vec3` points with the next point last. The active flag also
retains an exhausted walk pending its single arrival notification. Earlier
walking/stroller extension versions remain readable. See the
[validation report](../NATIVE-SAVE-VALIDATION.md) for scope and limits.

### Line

Read on the 16 scenario maps that have lines. `u32` number of vehicle names, of lines, of vehicles and of stops, then the names
in `0x07060100` and one `0x07060200` per line. Stops, vehicles and lines are counted from 1 in the fields below.

| Offset | Type | Content |
|---|---|---|
| 0 | f32 | Unknown |
| 4 | u32 | 0 bus, 1 tram or trolleybus, 2 metro, 3 boat (in the engine; no saved game has one), 4 helicopter |
| 8 | f32 | Unknown |
| 12, 16 | u32 | Number of vehicles, of stops |
| 20 | f32 | Close to the average wait in seconds (*assumed*) |
| 24 | f32 | Ticket price, 380 for a bus as in `gamedata.script` |
| 28 | u32 | Passengers (*assumed*) |
| 32 | u32 | 1 while the line runs |
| 36 | | One `0x07060220` per stop, in order, then one `0x07060210` per vehicle |

Stop, 20 bytes: `u32` item, `u32` 0, `f32` seconds since the last visit, `u32` passengers who got on, `u32` seconds they waited in all.

Vehicle, 60 bytes and 4 per unit:

| Offset | Type | Content |
|---|---|---|
| 0 | u32 | Number in the list of vehicles on the road |
| 4, 8 | u32 | Last and next stop |
| 12 | u32 | Stop where it stands, 0 on the way |
| 16 | f32 | Seconds before it leaves |
| 28 | u32 | Places. Not always the number of today's script |
| 32 | u32 | Passengers aboard |
| 36 | u32 | Passengers still getting on (*assumed*) |
| 40 | f32 | Attractiveness: the model's `$attractiveness` times the vehicle's condition, as `player.script` sets it each month |
| 44 | f32 | Distance driven since it was bought, in metres |
| 48 | u32 | Number of units, for articulated buses and trains |
| 56 | u32 | Passengers carried |
| 60 | u32[] | Name of each unit. The high half of the last one marks a wagon that is turned round (*assumed*) |

OpenCiM writes an optional child chunk `0x4f435301` in each line for its daily service hours:
three `u32` values, version (1), opening minute and closing minute (0–1439). Equal endpoints,
or no chunk, mean 24-hour service. A closing time before the opening time spans midnight.
The original game's handling of this extension is unverified; it is intended for OpenCiM saves.


### Citizen

64-byte base record, sometimes followed by a variable-length itinerary. Verified on 32 installed scenario maps (902,639 records). Items are numbered from 1; 0 means none.

| Offset | Content |
|---|---|
| 0 | Bits 0-2: kind of citizen. Bits 12-15: trip for work, as in the plan below. Others: what the citizen is doing |
| 4 | Identifier |
| 8 | Plan |
| 16 | u32 seconds until the next departure is allowed; 0–600 on the installed scenario maps |
| 20 | u32 elapsed waiting time, 0–473 for passengers queued at stops |
| 24, 28 | Number of the person on foot, and of the car, in the lists above |
| 32, 36 | Waiting stop and line vehicle, counted from 1 across their line records; 0 means none |
| 40, 44 | Items: home, workplace |
| 48, 52 | Items: start of the trip or current place, and target |
| 56 | Index in the citizen class’s complete ordered `addCharacter` list |
| 60 | Index in the citizen class’s complete ordered generic `addCar` list, across all eras; `0xffffffff` means no owned vehicle |

State bits: `0x10` walking, `0x20` driving, `0x30` using a line, `0x120` and `0x220` on foot to and from
the car, `0x100000` car parked.

The **plan** is a list of 6-bit numbers, the next stop in the lowest bits: 1 home, 2 work, 3 shopping, 4 leisure, 6 heavy
industry, 7 delivery, 9 injury, 10 fire, 11 police, 12 army. Home is always last. In scenario 4 the current place is still
the first entry.

For the records in transit, chunk `0x07061000` follows the base record.
Its payload contains a four-byte route cost, u32 stop count, u32 cursor, and
one u32 global stop index per step. Stops are numbered from 1 in line order.
The cursor points at the next stop (equal to the count on the final walk).
The line vehicle field at offset 36 was verified by comparing the assigned
passengers against the recorded aboard counts in Berlin, Vienna, Munich
and London. A sequence of adjacent entries belonging to one line is a ride;
a change of line identifies the next leg. The elapsed wait at offset 20 is restored for queued passengers.

Native ownership was checked against the original `game.script` lists on all 32 scenario maps: 92,958 citizens have a valid choice and 809,681 have none. Of 37,487 private moving or parked vehicles compared, 37,456 match the owned model or its parked variant. The remaining 31 are motorcycles whose parked variant is from a different era. The owned and current models are distinct in the native records. The following-unit links were checked on all 5,518 nonzero references, without cycles.

The 16,411 parked references are on `parking-space` (offset 0), `parking-spaceb` (0–3), and `pgarage`/`pgarageb` (33–72). The garage lanes are the 24 `p-*` and 16 `q-*` lanes declared with `GRID_PATH_PARK` in their original scripts. Lane ordering within the garage uses the node names; the exact original assignment of each garage bay has not been independently compared visually. OpenCiM retains the parked model and reserves the corresponding bay. The citizen's walks to or from the car resume from their recorded pedestrian pose with a reconstructed path. The identity extension has version 3 for character choices; driver composition, walker and schedule extensions use version 2 when the new fields or states are present.

The garage access paths use 84 segments: exits are numbered 32 down to 0 along the `s-*` groups, parking bays occupy 33–72, and entrances are numbered 123 down to 73 along the `e-*` groups. The mesh paths are matched to adjacent road endpoints at the `GRID_PATH_CONNECT_TO` and `GRID_PATH_CONNECT_FROM` nodes. Curbs and road entrance/exit paths use the original `s-*` and `e-*` mesh groups. Native road progress exceeding the length of its current lane can be carried across the following connected references. Of the 25,661 records with the driving-state mask, 30 also have the parked bit `0x100000`; this is a parked car with a pending arrival on foot. Its parking spot is retained and the citizen resumes the final walk. The remaining 25,631 driving records all restore a moving vehicle.

### Native water and flight routes

The `0x7f000000 | index` water references identify the segments produced by the same four-cell water grid algorithm as OpenCiM, in reverse order of insertion. All 11,000 consecutive saved water references on the 32 installed scenario maps match connected segments in that ordering. The original route ahead is used directly when it is available, and only the unresolved remainder is reconstructed.

The native watercraft progress refers to the stern of each unit. In the two Helsinki maps, 52 of 53 tug–barge pairs have a recorded separation equal to the length of the following barge (35 or 38 m), to within a centimetre. One curved route differs by 1.053 m in the rebuilt graph. The tug itself measures 24 m. OpenCiM converts the leading unit’s stern progress to bow progress using its full length and retains close positions on complete recorded routes. Existing obstacle handling separates the vessels as their journeys continue.

Trailing rail vehicles may record a negative distance when their head has entered the first lane but the tail has not. The rear reference is zero and the current reference identifies the starting lane. OpenCiM reconstructs these offsets along the extension of that lane, retaining the full consist and its recorded progress. The trailing vehicles also retain suffixes of the same recorded itinerary, allowing the correct branch at ambiguous switches to be recovered. Three station exits in the installed maps omit one or two six-metre mesh segments between native references; the connected intermediate rail geometry bridges those references and the recorded suffix is retained. All 407 autonomous trains match their recorded forward references.

An aircraft or helicopter may also contain `0x07030200` chunks after the list of packed route references and before `0x07030100`. Each has an 84-byte payload. There are 11,201 such chunks across the installed saves. Their indices are used by the `0x80000000 | index` route references; the dynamic segments belong to the particular aircraft. Payload offsets 12 and 40 are the centred x/y/z endpoints, with stored quaternions at 24 and 52. The quaternion is conjugated and used to rotate the forward -z axis; all measured tangents agree with their chords (minimum dot product 0.9801). Offset 68 is the length in metres, offset 72 the speed limit in cells per second. The original length, endpoints, tangents and speed limit are retained for the aircraft's path. Origin translation follows the map's centred coordinate system. OpenCiM's world-state extension version 2 preserves the geometry and speeds of these private segments so that continuing a loaded original game can be saved and resumed without losing its in-flight aircraft. The two helicopters in scenario 6 use the same dynamic references; their original position and direction are projected onto the generated heliport flight network. Their speeds and paths then survive the ordinary line-vehicle motion extension.

### Native pedestrian poses

The original `0x07050200` record starts with a u16 model index in the name
table of `0x07050000`. At offset 48 are three f32 coordinates (x, y, z) in
the centred script coordinate system. Offsets 60–68 contain a direction
vector; offset 72 is its f32 angle, the negative of OpenCiM's yaw. Position
bounds and model indices were checked on 33,795 records of 32 installed
scenario maps. The angle agrees with `atan2(dx, -dz)` to a median error below
one millionth of a radian (33,498 nonzero vectors). The packed walking
directions after the pose remain to be decoded; OpenCiM searches its own
pavement graph from the saved position to the saved destination.

## How citizens behave

Measured on those records, or read in the engine where a function is quoted. OpenCiM does the same unless noted.

- **Cycle**: the timer is set to 300 to 600 s at departure and runs during the trip.
- **A stop with nowhere to go** (`FUN_100d18f0`, `FUN_100cc6c0`): when the place of a stop is missing or is where the
  citizen already is, the stop is done without starting a new cycle; the next one is tried a second later.
- **Opening times** (`FUN_100d18f0`, `FUN_100ce5d0`, set by `addVisitPlaces(kind, count, open, period)`, `+0x3c0` =
  `open << 16 | period`): a building with them takes visitors only while `(counter + its cell x + z) % period < open`,
  and a visitor's timer runs to the end of that window (`remaining * 8.64` s, 10 s at least). The wait is counted in
  units of 8.64 s, a game day at normal speed, so these are days of events rather than hours: a theatre plays 10 days
  in 50, a stadium 10 in 60, the church 15 in 45, each building at its own phase. The original has no time of day
  otherwise. OpenCiM does the same (`Citizens::opened`), counting with the game date in both clocks.
- **Plans** (`FUN_100cbd50`, `FUN_100cbdf0`): three draws among work, shopping, leisure and government, with the chances of
  `setReasonProbability`. A reason drawn twice counts once. Without a job, work is never drawn.
  The original setter (`FUN_100cc470`, checked on 23 December 2026) stores the four values directly. A draw out of
  100 is compared with the cumulative first three values; the remaining range leads to government. The values
  are not normalized by their sum, even when the script supplies a total above 100.
- **Choice of a place** (`FUN_100ce5d0`): up to 32 random places, each taken with the chance `131072 / (131072 + d * d)`,
  `d` being the distance **from home** in cells. Half of the places 362 cells (1,086 m) away are refused.
- **Jobs** (`FUN_100ce420`): the same draw among the work places still free. A place taken leaves the pool. Before each new
  plan (`FUN_100d18f0`) a citizen loses the job with a chance of `joblessRate` percent, and one without a job looks for one
  otherwise. `economy.script` sets `joblessRate` to `int(1 + (3 - 0.6 * economy)^2)`. Share without a job at the start,
  from `opencim-cli jobs`:

  | Scenario | Class | Saved | OpenCiM |
  |---|---|---|---|
  | 2 (Amsterdam) | 0, 1, 2, 3 | 30.6, 53.3, 6.1, 32.7 % | 30.6, 53.3, 2.4, 32.7 % |
  | 8 | 0, 1, 2, 3 | 22.8, 33.1, 16.0, 23.4 % | 22.9, 33.1, 3.7, 23.3 % |
  | 12 | 0, 1, 2, 3 | 2.6, 2.6, 2.2, 2.8 % | 2.0, 2.0, 1.5, 1.9 % |

  Where there are fewer work places than people, the shortage decides. Class 2 of scenario 8 is not explained.
- **Years**: one time in 32, a citizen who sets out draws a car and a look again among those of `modelMask`
  (`FUN_100d18f0`). OpenCiM does so for the car; the look follows the years at once, from the next walk.
- **Walk or drive**: people walk up to about 250 m in a straight line, and drive further. Further away, without a car or a
  line, the engine has them arrive at once (see below).
- **The engine's rule** (`GSystem.dll` of the Windows version, `FUN_100d18f0`, read in December 2026). Three costs, in
  seconds:
  - *on foot*: the straight distance between the two buildings divided by the walking speed of the citizen's model;
  - *by car*, only for a citizen with a car and a trip of at least 100 s on foot: the time of the route on the roads, plus
    `priceSignificance * 0.1` times that time, plus the walks from the building to the road and from the road to the target;
  - *by line*: the best journey of `FUN_1011a200`, see "Stops and lines".
  The citizen takes a line if there is a journey, it costs less than the car (or there is no car) and less than walking.
  Otherwise the car if it costs less than walking, otherwise on foot. A walk of over 250 m is not shown: the citizen is
  counted as walking and arrives at once. The counters of the city statistics follow: walk, drive, travel, could travel,
  price too high (the line would have won without its ticket).
  `priceSignificance` is set by `economy.script` for each kind of citizen (0.03 to 0.20 times the price multiplier
  `1.7 - 0.14 * economy of seven months ago`). The walking speed is the `this.speed` of the citizen's model (1.4 to 1.72 m/s).
  Whether a citizen has a car: drawn again one time in 32 with the chance `carMultiplier` (`FUN_100ce250`); OpenCiM keeps the
  share of drivers it had. OpenCiM follows this rule. The time of a car route is OpenCiM's: lengths over the speed limits
  times the model's `speed`.
- **Trips for work** start at the workplace and lead back to it.
- **Realistic city** (OpenCiM's own option, Settings, General, Simulation section, from the next city loaded;
  `src/game/RealisticCity.h`). Each building holds the usable floor of its mesh, measured metre by metre: the top of
  the geometry over each square metre where it stands at least 2.5 m high (gardens, yards and forecourts stay out), in
  storeys of 3.3 m (an attic counts where it is high enough); halls (industry, harbours, stations, farms, churches,
  markets...) have one floor; 85 % of it is usable. That floor is divided by the room of a place: 45 m2 a home (35 a hotel bed),
  45 m2 a blue collar job, 18 white collar, 15 business, 10 a school place, 30 others. One factor per building, never
  below 1, keeps the original's mix; visitor places and work trips follow. The city's saved population is scaled by the
  same ratio. The size shrink of `carMultiplier` (`economy.script`, smaller for a big city) is divided out, so the share
  of private cars stays that of the city's `privateCars`. Walks of up to 800 m are shown instead of 250 m, and the car
  route search is greedier (A* weight 2) to keep the larger city fast. Helsinki: 10,286 homes become 17,643, 8,796 jobs
  18,914; Tokyo 2004-2008: 42,000 homes become 93,795. `opencim-cli buildings MAP` lists the measure of every
  building.
- **Realistic time** (OpenCiM's own option, Settings, General, Simulation section, sandbox only, from the next game;
  `src/game/Calendar.h`, `Citizens::planDay`, `Citizens::onTime`, `Citizens::stay`). The calendar and the day and night
  cycle become one clock: a day lasts the "length of a day" of the World section (24 min by default), so the game clock
  runs at `86400 / length / 10000` of its speed (0.006 at 24 min). The date at the bottom shows the weekday and the hour
  ("Mar. 1 Janvier 1980", "08:42"), its tooltip the holiday.
  - *Calendar*: weekday `(date + 5) % 7` as `minimap.script`; public holidays of each region with the years they
    existed (Finland, Germany, Austria, Netherlands, England, France, Russia and the Soviet Union, Japan, the United
    States, a common set elsewhere; Easter computed); Saturday a working day before the five-day week (United States
    1940, Finland 1966, Russia 1967, Japan 1989, 1960 elsewhere), shops closing at 14 on Saturdays before 1990 and on
    Christmas Eve, Sundays closed except in the United States, Japan, England from 1994 and Russia from 1992; school
    holidays; Christmas shopping from 1 to 23 December (20 to 30 in Russia and Japan), Black Friday, New Year's Eve.
  - *A day*: the plan keeps the original's reasons and proportions (`makePlan`), then work only on working days (on a
    day off a share of each class still works: 25 %, 8 %, 12 %), pupils follow school, then errands, shops and going
    out; after work only half go to the shops and a third go out. Work starts between 6 and 9 h by class with a
    personal spread, people leave an hour before and give up three hours late; shifts last 6.5 to 9.5 h. Shops from 9 h
    to their closing, offices from 8 to 15:30 on working days, going out from 10 to 23 h (workers after 17:30).
    Nobody sets out between midnight and 5:30; people sleep from the evening to a personal hour between 5:30 and 9.
  - *Accounts*: `player.script` and `annualreport.script` run on `onAccountsMonth` and `onAccountsYear`, fired every
    30.44 days of the original's time (4.4 min at normal speed), so money, loans and wear keep the original's pace
    while the calendar slows down. Without the option they fire with the calendar's months and years.
  - *Trips*: vehicles and people still move in real time, so a second of play is about a minute of the day. A car trip is
    seen for at most an hour and a half of the day and then ends at once. Visible pedestrians finish their paths;
    they are never removed because their walk exceeds that time. A driver who has stood still for a minute of play
    leaves the car there, people leave for work a quarter of an
    hour plus their trip ahead of the start (a straight line 30 % longer at 1.5 m/s on foot, 9 by car, 7 by line), shifts
    end within an hour either side of their length, and workers go out between 18 and 22 h (OpenCiM's limits and paces).
  - *Light*: the day and night cycle follows the clock's hour; lit windows follow a share by hour and day.
  `opencim-cli rhythm MAP [YYYY-MM-DD] [MINUTES]` prints a simulated day hour by hour.
- About 10 % of the people near a road are on the roadway, mostly at junctions. Others cross open ground.

## Stops and lines

Measured on 279 stops and 2,000 passengers of those maps. OpenCiM does the same unless noted.

- **Place of a stop.** It covers the pavement side of half a road tile whose script has `GRID_PATH_STOP`, and turns with it:

  | Road | Model | Middle of the stop from the middle of the tile |
  |---|---|---|
  | Small | `stop_bus0N_small` | 3 m to the side |
  | Large | `stop_bus0N_large` | 6 m to the side |
  | Avenue | `stop_bus0N_avenue` | 10.5 m to the side |
  | Diagonal | `stop_bus0N_smallb`, `_largeb` | 3 m along both axes |

- **Where a bus stops.** With its front 5 m past the middle of the tile, whatever its length. This reading supposes that the
  distance in a vehicle record is the one of the rear bumper.
- **Stopping time** (`FUN_101152a0`): between 4 and 15 s, 4 s plus what the vehicle is ahead of the line's headway. While people
  get on the clock waits 1 s before the end, for 30 s at most. OpenCiM stops 4 s and does not space the vehicles out: where
  the headway comes from was not found.
- **Breakdowns** (`FUN_101152a0`): each second of driving, with the chance `0.001 * (1 - condition) / condition`, the vehicle will
  break down at its next stop. It stands there 60 s unless the script's `onBroken` sets `stopTime`, and nobody gets on.
- **How a line is put together.** A line starts open. The tool adds a stop at the end (`FUN_10119660`); a stop the line already
  has is refused, but the first one closes a line of two stops or more. On a closed line a new stop goes where the detour is
  the shortest. Deleting the first stop of a closed line only opens it (`FUN_10119980`). Nothing runs on an open line.
- **Names of stops** (`FUN_100c62b0`): the labels of the items around, and the kinds of large buildings (10 tourist homes, 20
  jobs, or 20 places for shopping, leisure and government). The reach of an item is half its width plus length, at least
  20 cells; street markers (`GRID_ITEM_MARKER`) reach 1.667 times their width. The score is the squared distance over the squared
  reach, under 4 to count, 1 less for a label; markers come after the others for a stop and before them for a station.
- **Walk to a stop**: within the stop's catchment area, 100 m in a straight line for bus and tram stops, 150 m for metro
  platforms, docks and heliports (`FUN_10119070` sets it by the item type of the stop; `FUN_10114560` looks for the stops in
  reach). **From a stop** to the target: within 50 cells (150 m) along each axis (`FUN_1011a200`). Checked with
  `opencim-cli walks` on the 18 saved games with lines: of 5,127 citizens riding, 5,101 have a journey of three lines at
  most under these rules, against 4,990 with the distances measured before (140 m, 200 m in a circle, 140 m at a change).
  The 140 m seen before were walks to metro platforms. The 26 others are not explained.
- **Who takes a line**: nearly everyone within reach. In five scenarios 743 such trips of over 500 m are made by line, 64 by car
  and none on foot. OpenCiM follows the engine's rule above.
- **Cost of a journey** (`FUN_1011a200`, a search for the cheapest path over the stops). `rand(a, b)` is a random number
  between `a` and `b`, drawn at each search. Boarding a line at the first stop costs the walk to it, plus
  `rand(0, 1 - 0.8 * stop attractiveness) * 6`, plus the ticket `max(1, ticketPrice - 200) * priceSignificance`.
  Each stretch between two stops costs `rand(1, 2 - 0.8 * q) * its time`, where `q` is a value of the line that scripts do
  not see (probably the attractiveness of its vehicles), and 5 s more at each stop passed. Changing to another line costs
  the walk, `rand(2, 3 - 0.8 * stop attractiveness) * 6`, and the ticket of the line unless one for that kind of transport is already
  counted. A change leads to every stretch that leaves from close by, also of the same line, save the one that goes straight on
  (`FUN_10119290`). The walk from the last stop is added. No time is counted for waiting. The walks are straight distances at the citizen's walking
  speed. The value `q` is *assumed* to be the mean attractiveness of the line's vehicles. A stop's attractiveness is its
  model's `$attractiveness` times `1.167 - 0.2 / (upkeep level * 0.01 + 0.2)` (`player.script`).
- **Patience**: 256 ticks of about a second, plus the lowest byte of the citizen's number, so up to 511 (the longest wait in the
  saved games is about 490 s). A citizen shows a first mood at half of it, a second at three quarters, then leaves. A stop
  shows the worst mood: 3 when at least two left angry (`FUN_101110c0`). OpenCiM forgets those who left after 20 s (*assumed*),
  and does not have people give up at once when the ticket is too dear.
- **Changing lines.** Of 4,542 passengers on their way in 13 saved games, 1,356 make a trip that no single line serves
  and that one change explains, and 84 need two. In the engine (`FUN_10118830`) a stop is linked to the stops within the
  larger catchment area of the two, so a change means a walk of at most 100 m between bus or tram stops and 150 m when a
  metro platform is one of them. OpenCiM does so, and takes three lines at most; three changes never show. 105 trips
  (2 %) have no way at all, probably because the start is only known as a building. One ticket pays for a
  kind of transport: the engine tells the vehicle that a passenger has "already paid" when the trip used a line of that kind
  before, so a bus then a metro cost two. Measured with a separate study tool on the
  citizens' start and target and the saved lines.
- Own choice of OpenCiM: one person gets on and one gets off per second.

Bus lines of the saved games, started again in OpenCiM without passengers and left to run for 15 minutes. "Before" is
OpenCiM with the measured distances and car owners always driving, "now" with the engine's choice:

| Scenario | Buses | Aboard, saved | Before | Now | Wait, saved | Before | Now |
|---|---|---|---|---|---|---|---|
| 1 | 5 | 20 | 32 | 20 | 72 s | 104 s | 59 to 80 s |
| 3 | 5 | 40 | 31 | 17 | 42 s | 61 s | 46 to 50 s |
| 8 | 8 | 70 | 79 | 47 | 101 s | 112 s | 40 to 71 s |
| 9 | 19 | 33 | 61 | 84 | 121 s | 31 s | 18 to 31 s |
| 10 | 2 | 28 | 17 | 27 | 114 s | 123 s | 141 s |
| 11 | 28 | 438 | 433 | 333 | 154 s | 87 s | 55 to 86 s |

Scenarios 8, 9 and 11 have the longest history and buses that bunch together. The numbers of OpenCiM are averages over
the last five minutes of one run, the waits those of each line since the start. Scenarios 3, 8 and 11 now carry fewer people
than the saved games, and people wait less: the engine's journey cost counts no waiting, so more trips go by car or on foot
than before. Scenario 9 still has too few people waiting.

The code of the Mac executable is encrypted by its copy protection, and OpenCiM does not break it. The Windows version's
`GSystem.dll` is not protected: the rules quoted with an engine function come from it.

## Trams

Measured on the 8 saved games with tram lines (scenarios 7 and 12, Munich 3 and 4, USA 1 to 4). OpenCiM does the same
unless noted.

- **Rails** are tiles of their own, `metro/objects/tracks/` and `addons/usa/tracks/`, with the types
  `GRID_ITEM_SMALL_TRAM`, `_LARGE_TRAM` and `_AVENUE_TRAM` (`GRID_ITEM_DOUBLE_TRACK` is the railway). Most are laid over a
  road tile at the same place. Their lanes are the `t-` nodes of the mesh, as for roads, and join only other rails.
- **Stops**: `stop_tram0N_*` and the American `stop_trolley01_*`, from the nodes flagged `GRID_PATH_STOP`, placed like bus
  stops: 3 m and 6 m to the side on small and large rails. On an avenue the rails run in the middle and the stop stands 4.5 m
  from it, not 10.5 m. All 70 saved tram stops fall within 0.5 m of a place computed so.
- **Speed**: no tram is faster than its model's `speed` times 6 cells/s, on any rails (records on small, large and avenue
  rails), where cars reach 8 on large roads and avenues.
- **Vehicles**: trams have `$type = 1`. The American trolleys have `$type = 7` but run on tram lines (line type 1) and
  rails. Their costs follow the tram's in OpenCiM (*assumed*: the game's arrays of costs have five places).
- The build menu (`game.script`) sells tram stops from 1920, 1926 and 1965, for 120.00, 200.00 and 450.00.
- **Laying rails.** The build menu's "track" tool (`GRIDMODE_LAY_TRAM_TRACK`, 20.00 in `game.script`) lays them; the engine
  picks the pieces. Each road and rail tile script has `this.connections`: 8 bits per kind of way (small, large, avenue from
  the lowest byte), one per direction 45 degrees apart, turned with the tile. `0x44` is straight, `0x50` a quarter turn,
  `0x55` a crossing, `0x4010` a large way turning into a small one.
- Measured on the same saved games: there is one rail piece per road tile, and the ends of its lanes meet the ends of the
  road's lanes, with the same spread (3 m on small roads, 9 m on large ones). On an avenue the rails run in the middle,
  with the spread of small rails. Given only which sides of a road tile the rails leave by, the piece and its place follow:
  752 of the 761 road tiles with rails get back the saved piece at the saved place. OpenCiM lays rails so.
- `small_deadend` and the other dead ends have no lanes: they are buffers, and their script shows the warning icon
  `tram-deadend.dds`. Trams do not turn round at the end of the rails: lines need loops. OpenCiM carries the rails straight
  across the first and last tile of a stretch.
- **Price of rails.** What the player pays is computed by `onHoverConstruct` in `hoverinfo.script`: each new piece at its
  price, less the price of the rails it replaces (`FUN_100f83e0` and `FUN_100f5520`: only rails go in the list, and the
  road stays under them, as in the saved games. `FUN_100f3dc0`, quoted here before, belongs to the tool for alleys). A
  piece's price is its `$price`, or else that of its type, straight or diagonal (a diagonal piece has only odd connection
  bits): small rails 20.00 / 28.00, large and avenue rails 40.00 / 28.00, small road 20.00 / 28.00, large road 80.00 /
  57.00, avenue 120.00 / 85.00. Each amount goes through the inflation of the day. The 20.00 of the build menu is
  the price of a piece on a small road. No upkeep for rails in `player.script`, only for vehicles and stops.
- Not done yet: trams and cars seeing each other where rails cross or share a road.

## Metro

Measured on the 6 saved games with metro lines (Munich 4, scenarios 4 to 7 and 12; the lines of scenario 4 are paused).
OpenCiM does the same unless noted.

- **Tracks** are tiles of their own, `metro/objects/tracks/metrou_*` (underground, `GRID_ITEM_SUBWAY_METRO`), `metrog_*`
  (ground level, `GRID_ITEM_GROUND_METRO`) and `metroe_*` (elevated, `GRID_ITEM_ELEVATED_METRO`). Their lanes are the `t-`
  nodes of the mesh, as for roads, and join only other metro tracks. The stations (`GRID_ITEM_METRO_STATION`,
  `metrou_station0`, `metrog_station0`, `metroe_station0`) are 120 m long and have lanes too: two tracks 9 m apart, with
  crossings at both ends.
- **Stops**: a line stops at the platforms `station_metrou0a` and `0b` (`GRID_ITEM_STOP`, 96 m long), which the station
  places beside its two tracks. On each track a lane flagged `GRID_PATH_STOP` ends in the middle of the station, and one
  flagged `GRID_PATH_ALTERNATIVE_STOP` comes the other way: a platform is served in both directions. The upkeep of a platform
  is its `$maintenanceCost` (5000 underground, 3750 elevated).
- **Where a train stops**: the leading unit of the standing trains (one each in Munich 4, scenarios 5 and 7) is 40.5 m past
  the middle of the station, which puts a train of about 80 m in the middle of the platform. OpenCiM stops the front of
  every train there (*assumed* for trains of other lengths).
- **Speed**: every running train goes at exactly its model's `speed` times 10 cells/s (Munich 4, scenarios 5, 6, 7 and 12),
  as cars do on express roads.
- **Trains**: `$type = 2`, a leading unit and its `$trailers`, the last one turned round (`true`). Places add up over the
  units: 60 for metro-03, 76 for metro-04, as stored in the saved lines.
- **End of a line**: `metrou_deadend` and the other dead ends have one lane in, flagged `GRID_PATH_END`, and one out on the
  other track, flagged `GRID_PATH_START`. The train turns round there. OpenCiM joins the end of the first to the start of the
  second; underground this does not show.

Metro lines of the saved games, started again in OpenCiM without passengers, after 15 minutes (average of the last five):

| Map | Trains | Aboard, saved | Aboard, OpenCiM | Wait, saved | Wait, OpenCiM |
|---|---|---|---|---|---|
| Munich 4 | 7 | 289 | 246 | 44 to 94 s | 75 to 100 s |
| Scenario 5 | 2 | 10 | 12 | 23, 29 s | 26, 45 s |
| Scenario 6 | 2 | 36 | 25 | 62, 40 s | 87, 72 s |
| Scenario 7 | 2 | 21 | 58 | 32, 50 s | 63, 98 s |
| Scenario 12 | 2 | 10 | 2 | 19 s | 24 s |

Not done yet: the entrances: people walk to the middle of the platform, not to the stairs.

## Building the metro

From the engine (`GSystem.dll`, the grid player `gsGridPlayer`), checked against every track piece and station of the
saved games: `opencim-cli metro` places them again from their connections, 801 of 801 track pieces and 399 of 399 station
parts on scenarios 4 to 7 and 12 and Munich 4.

- **Tools** (`game.script`, `toolbar.script`): ground tracks 40.00, underground 160.00, elevated 80.00 a piece (the
  button's price), the ramp `metro_subway_ground` 500.00, stations `station_metrog0` 2,000.00, `station_metrou0` 3,000.00
  and `station_metroe0` 2,500.00 (from 1946). Underground tracks and stations go on level 1, 2 or 3 (heights -2, -3, -4
  times 512 units, level 2 by default).
- **Nodes** every 4 cells (12 m). Each node has one piece, chosen by the directions it leaves by (8 bits, bit 0 towards -z,
  then clockwise seen from above; odd bits are diagonals) and by its slope (`FUN_100f4790`, model lookup `FUN_100ba260`).
  A turn of the piece turns these bits by two per quarter turn (`FUN_100e7be0`). The piece's corner follows from its
  `offsetx` and `offsetz`.
- **Path** (`FUN_100f93d0`): from node to node, diagonally while the two distances left are equal, else along the longer
  one; a turn is 45 degrees at most. A new track joins the piece already at a node (same height underground or elevated;
  ground and elevated pieces mix; slopes never join).
- **Height**: underground, the level. Elevated: the highest ground under the piece plus 0x240, rounded down to 128 units,
  at least 0x200 over water, and 0x100 above anything it crosses; then smoothed so that it changes by 128 at most from one
  node to the next. Slopes (`FUN_100f2550`) are put where the height changes, `SLOPE_1p8`.
- **What is in the way** (`FUN_100ba2e0`): items in 3D overlap refuse the track, except optional items (trees, lamps):
  those are hidden and are not counted as replaced, so they cost nothing. Ground tracks need half of their cells off water
  and the ground within 5 steps of 128 units; elevated tracks may stand up to 0xa00 above the ground.
- **Stations** bring their children from the script's `onPlace`: platforms, stairs, tracks at both ends, pillars. Their
  tracks always end on nodes.
- **Price** (`hoverinfo.script`, `getPrice`): each new item at its `$price` or the price of its type (ground 40.00 / 57.00
  diagonal, underground 160.00 / 226.00, elevated 80.00 / 113.00, stations themselves 0), less each replaced item. The
  platforms cost 1,500.00 underground, 1,250.00 elevated and 1,000.00 at ground level, and are the stops of the lines.
  Each amount goes through the inflation of the day.
- *Assumed*: the height range of an item is its `height` and `negHeight` in cells times 256; ground tracks follow the
  rounded average ground without levelling it; stairs are placed with the station's corner cell.
- Demolishing (`FUN_100fa330`): a part stands for its parent, and what hangs on that goes too. The tracks next to it lose
  their connection: another piece takes their place, or they go as well when none fits. A slope becomes flat at the end
  that stays.
- Not done yet: joining a new track to a parallel one beside it, and some special cases of the overlap test
  (`FUN_100ea530`).

### Tokyo's monorail

From the Tokyo add-on's scripts (`addons/tokyo/tracks`, `scripts/game.script`):

- Its tracks `mono_*` are elevated metro pieces (`GRID_ITEM_ELEVATED_METRO`) of **variation 1** (`this.variation`); the
  build button calls `selectTool(GRIDMODE_LAY_TRACK, GRIDMETRO_ELEVATED, 1)`, and `toolbar.script` keeps that variation in
  `$player.toolType`. The engine picks models by type and variation, so the metro's viaducts and the monorail never take
  each other's pieces, and their tracks never join. They are laid as elevated tracks otherwise.
- Its station `station_mono` (500.00, from its two platforms at 250.00) and passing place `mono_passing` (150.00) are
  `GRID_ITEM_SMALL_TRAM` of variation 1, 16 by 2 cells. Their `onPlace` brings two track ends written
  `GRID_ITEM_ELEVATED_METRO | (1 << 16)`: the variation in the bits from 16. The platforms `platform_monoa` and `_b`
  (`GRID_ITEM_STOP`) are the stops.
- Every lane is a tram lane (`GRID_PATH_TRAM_TRACK`), and the trains (`$type 6`) become trams (`$type 1`) in
  `game.script`: the monorail is a tram service on its own tracks.
- The station splits the track in two for 36 m. On each side a lane flagged `GRID_PATH_STOP | GRID_PATH_FIND_ALTERNATIVE`
  goes one way over the platform, and one flagged `GRID_PATH_ALTERNATIVE_STOP` comes back over the same stretch. The
  dead ends have no lanes at all: *assumed*, the trains turn round at the station, from one of these lanes to the other.
- **Speed** (`FUN_100ebb20`): the engine limits a lane by its kind of path (`flags & 0x1000ff00`): 8 cells/s on large
  roads (`GRID_PATH_ROAD_LARGE`), 10 on express roads, train and metro track, 3 or 6 on runways, 6 on everything else,
  tram track included. Monorail lanes are tram track: 6 cells/s times the train's `speed`, 60 km/h for `mono-01` (0.92)
  and 65 km/h for `mono-02` (1.0).
- *Assumed*: a train stands with its front 14 m past the platform's flag (half a four-car train).

## Building roads

The map editor's traffic menu lays roads, alleys, the railway, bridges and tunnels with the same grid player as the metro
(`GSystem.dll`, `gsGridPlayer`). Checked with `opencim-cli roads`, which places every road, alley, track, bridge and tunnel
piece of the maps again from its connections: 507,610 of 507,706 pieces on all the maps of the game and its add-ons. The
pieces left are San Francisco's express bridges, which mix `rexpress` and `rexpress2`.

- **Tools** (`editor.script`, `toolbar.script`): `GRIDMODE_LAY_ROAD` with toolMode `GRIDROAD_SMALL`, `GRIDRAMP_GROUND`,
  `GRIDRAMP_ELEVATED`, `GRIDROAD_LARGE`, `_AVENUE` or `_EXPRESS`; `GRIDMODE_LAY_TRACK` with `GRIDTRACK_DOUBLE` for the
  railway; `GRIDMODE_LAY_ALLEY`; `GRIDMODE_LAY_BRIDGE` and `GRIDMODE_LAY_TUNNEL` with the road they carry. toolType is the
  variation (1: the zebra crossing tool, for bridges which bridge), toolSize the look of the road (texture variation 0 to 2,
  kept in the item's flags & 3). The tool's pointer is `FUN_100fb460`: case 5 roads (`FUN_100f7a70`), 6 tracks
  (`FUN_100f93d0`), 0x12 alleys (`FUN_100f9d80`), 0xb and 0xc bridges and tunnels.
- **Pieces**: one a node, chosen by type, variation, the connections, `connections2` and the flags `0xcf0f0` (slope, level
  crossing, stop, bridge, tunnel, the two special flags) through the model lookup `FUN_100ba260`; a quarter turn turns each
  byte of the connections by two bits (`FUN_100e7be0`). One byte a class: small roads and alleys, large roads, avenues,
  express roads and double tracks; bit 0 towards -z, then clockwise. When no piece fits, `FUN_100f1270` falls back on a
  simpler one, and marks the error flag 0x200 when it finds none.
- **Nodes**: alleys every cell, roads and tracks every 4 cells. Large roads, avenues and express roads keep to the nodes
  where x / 4 + z / 4 is even; they go 8 cells along an axis, 4 on the diagonal; avenues only go straight and may reach
  the next node beyond the pointer, as in the game.
- **Joins** (`FUN_100f2e60` roads, `FUN_100f3dc0` alleys, `FUN_100f4790` tracks): a new piece takes the connections of the
  piece already at its node, and the pieces next to it take the way back; a narrower road meeting a wider one makes a
  side junction of the wide one. A road over a track becomes a level crossing (key flag 0x1000), and so does a track over a
  small road. A road at the edge of the map gets its port piece (`road_small_port`).
- **Height**: the rounded average of the ground under the piece, by 128 units. Slopes (`FUN_100f2550`) go where the height
  changes and a sloped piece exists: a rise of 0x100 for roads, 0x80 for alleys and tracks.
- **Bridges and tunnels**: straight, from one end to the other, 4 or 8 cells a piece; when the gap is longer than a
  piece, the bridge puts gaps of its own between. The whole way has one height: for a bridge the highest of its ground
  and 0x100 over what stands under its gaps, for a tunnel the lowest, under what stands over it. A tunnel needs the
  ground over its middle pieces ("Too close to the surface" otherwise), a bridge must not go below the ground nor more
  than 0xa00 above it (`FUN_100ba2e0`).
- **Demolishing**: as for the metro (`FUN_100fa330`). The neighbours lose the way to the piece taken: another piece takes
  their place, or they go too when none fits. OpenCiM allows road removal in both modes. City railway tracks remain
  editor-only. In game, removing an integrated tram track restores the street before the player can remove it.
- *Assumed*: the elevated ramp's heights follow a simpler pass than the engine's.

### Bulldozer script rules

Verified by reading the installed `metro/scripts/game.script`, `metro/scripts/editor.script`
and `metro/ui/hoverinfo/hoverinfo.script`; native selection details are not established by those scripts.

- The game selects removal mode 1; the editor selects mode 0.
- Hovering with the button held applies removal again for small objects. Buildings and other large
  structures require a fresh click rather than being removed by moving the held pointer over them.
- During a scenario, large structures with a display name require confirmation.
- A stop referenced by a line cannot be demolished. Its line must release it first.
- The hover script calculates the price and reputation change from the replaced items. Ordinary city
  objects cost one quarter of their price; player transport structures use the campaign's demolition
  percentage. The scripts handle payment, refunds, sounds and particles.

OpenCiM integration tests cover paid road removal in mode 1, editor removal in mode 0, removal of a second
road while the button stays held, and stopping that stroke on release. They also cover editor building
removal, junction reconstruction and the protection of served metro stations. Layout tests remove
bridge and tunnel sections, railway tracks, alleys and several street widths.

Before charging for a road or tram track, OpenCiM checks whether replacement tiles still offer
a boarding site within two metres of each affected active stop. This prevents a neighbouring
dead end from invalidating the stop. Traffic and building access are refreshed after street removal.
Pixel-level selection parity with the original executable remains unverified.

## Boats

No saved game has a boat line. The rules come from the engine (`GSystem.dll`) and the scripts. OpenCiM does the same
unless noted.

- **Waterways** (`FUN_100c1840`): the engine lays them itself over the water, in blocks of 4 x 4 cells. A block gets lanes
  when its 16 cells are water (attribute bit 13) and so is the row or column of cells along each side in the neighbouring
  blocks. Each such block has a lane along z through its middle and one along x, each 4 cells long. The lanes along z go
  towards +z in columns 0 and 1, towards -z in columns 2 and 3, and so on by pairs; the lanes along x likewise by pairs of
  rows. On every other block (where the column and row numbers have the same parity) two diagonal lanes join the corners,
  their way also alternating by pairs. Turning lanes go from the start of one lane of the block to the end of another:
  always between the two straight lanes (flagged as lane changes), and between a straight lane and a diagonal when their
  ways agree. Lanes are `GRID_PATH_WATER`, lie 1.25 cells below the zero of heights (-3.75 m), and lanes at the edge of the
  map lead in or out of it (`GRID_PATH_START`, `_END`).
- Since the ways go one way by pairs of rows and columns, an island or a narrow canal can leave some docks out of reach
  of others. Within two blocks of the edge of the map, the lanes only lead out.
- **Speed**: the waterways allow 6 cells/s (the lane's limit, as 6, 8 or 10 on roads), times the boat's `speed`:
  `waterbus-01` 0.5, `-02` 0.75, `-03` 1.0.
- **Docks** (`dock.script`, 2 x 6 cells, `GRID_ITEM_ALIGN_4`): the build menu sells them always, for 0 (the platform has
  the price, 1,000.00). Its `onPlace` adds stairs and the platform `dock-platform` (3 x 6 cells, `GRID_ITEM_STOP`, upkeep
  3000, attractiveness 0.98) 6 cells out: 3 cells down if the dock stands higher than 1.5 cells, else 2 cells down with
  the short stairs. The platform's lanes end on points of the waterways' grid: its lane flagged `GRID_PATH_STOP` is a stretch
  of a waterway, its other lanes join the nearby lanes. At ground level (512) the platform's lanes are at -3.75 m, exactly
  the height of the waterways.
- *Assumed*: a dock stands on land and its platform on water; OpenCiM places it where at least two of the platform's lanes
  meet a waterway, the nearest such place to the cursor, as the 4-cell alignment and the script's `offsetz = -1` do. A boat
  stands with its front 5.8 m past the middle of the platform.

### Water traffic reservations: engine audit (21 December 2026)

The unprotected Windows `GSystem.dll` was examined through the existing local
Ghidra export. These are behavioural notes, not original source code.

| Engine function | Verified responsibility |
|---|---|
| `FUN_100e4dd0` | Inserts a path into the grid, connects compatible endpoints and records conflicting paths. Conflicts are symmetric and are built from path geometry. |
| `FUN_100e14b0` | Refuses a path already held, or a path whose conflict list contains another vehicle's held path; also honours path blocking flags. |
| `FUN_100e1530` | Boat-specific occupancy check: some conflicts are exempted when the other owner returns the same value through virtual callback `+0x128`. The exact grouping represented by this callback has not been established; OpenCiM does not assume that it means a line or a company. |
| `FUN_1010de50` | Extends the vehicle's route, acquires available paths ahead, moves it and releases the path left behind. The reservation spans the vehicle's logical length and its speed/braking anticipation. |
| `FUN_101075d0` | Computes permissible speed from path limits, remaining reserved distance and the vehicle's braking, speed and acceleration factors. |
| `FUN_1010ce70` | Creates autonomous ships only from an available entry path, finds their water route and creates the ordinary grid vehicle representation. |
| `FUN_1010f1e0` | Updates grid vehicles, including ships; an autonomous ship is removed after more than 60 seconds standing, or when its remaining path count reaches its logical length. The 60-second constant at `0x1015c174` was read directly. This removal rule concerns autonomous ships, not passenger boats assigned to lines. |

This mechanism uses the shared grid path occupancy, not a fixed circular
exclusion area around docks. OpenCiM's experimental 80 m berth clearance was
removed after this audit; it is not a vanilla rule.

OpenCiM keeps separate geometry graphs for autonomous ships and line boats
(`WorldVehicles` and `Traffic`), but now identifies identical water paths in a
shared `WaterReservations` owner table. Reservations cover occupied paths back
to the stern and paths ahead, and are released when the vessel leaves or is
removed. A junction is acquired only with a free exit. Ownership is rebuilt
from vehicle motion on loading, including paused games.

The floating-point expressions omitted by the decompiler were checked in the
machine instructions: line vehicle creation at `0x101154b3` computes
`int(sum(frontOffset + rearOffset) / 6 + 0.99)`, then takes the maximum of this
and the type's logical length. Anticipation at `0x1010df29` adds
`int(speed / (6 * braking) + 0.5) + 1` paths. The constants at `0x1015e870`,
`0x10159594` and `0x101593c0` are respectively 6, 0.99 and 0.5. OpenCiM converts
its speed in metres/second back to the engine's cells/second for anticipation.
The space needed beyond a junction uses logical length, without the extra
braking anticipation.

The rigid-hull safety checks, assumed boat beams, waiting-vessel priority and
congestion costs used to find another route are OpenCiM choices. A vessel
already inside a soft safety margin may move without reducing hull clearance;
it must not be frozen merely because another boat is alongside. Before entering
a bend, OpenCiM checks that the rigid hull can finish turning without touching
another boat, rather than stopping halfway through the manoeuvre. Stopped boats
give back unused forward claims so the vessel blocking them can leave. These
choices are not established as exact vanilla behaviour. The audit does not
establish that vanilla prevents every rendered hull contact in every turn or
saturated harbour. No installed native save contains a boat line for a direct
comparison.

## Helicopters

Measured on scenario 6, the only saved game with helicopter lines (two lines of two heliports, one `helicopter-02`
each). The flight comes from the engine.

- **Heliports** (`heliport.script`, 8 x 8 cells, `GRID_ITEM_STOP`, 1,800.00, upkeep 4500, attractiveness 0.95), sold from
  1957 (`game.script`). One lane, `t-a0`, flagged `GRID_PATH_STOP`: the helicopter comes down at its start and stands at
  its end.
- **Flight** (`FUN_10113280`): from the end of the lane it stands on to the start of the next heliport's lane, along a
  cubic Bezier curve. The second point is 50 m on along the take-off lane and 100 m up; the third 50 m before the landing
  lane and 100 m up. The curve is cut in 5 pieces plus one for every 20 m between the two ends; the speed limit of a
  piece is 6 - 5 (2t - 1)^4 cells/s at its end, from 1 at take-off and landing to 6 half way. The helicopter of scenario 6
  in flight goes at 10.79 cells/s, 6 times the `speed` of its model (1.8).
- The engine measures a helicopter line by the straight distances between its stops, other lines by their lanes.
- *Assumed*: on the heliport's own lane, 3 cells/s, the engine's limit on runway lanes (`GRID_PATH_RUNWAY`,
  `FUN_100ebb20`); a heliport stands wholly on land. In OpenCiM the flights between every two heliports are laid once,
  as lanes; the engine makes them for each departure.

## How cars move

- **Unit of speed.** Three observations agree on cells per second: the timers give 6 to 15 m/s in a straight line where the
  stored mean is about 4; a bus with `speed = 0.9` is shown as 55 km/h, and 0.9 x 6 cells/s is 58 km/h; and walkers, timed
  the same way, move at 1.3 to 1.4 m/s.
- No car is faster than its model's `speed` times 6 cells/s on small roads, 8 on large roads and avenues, 10 on express
  roads. Cars do not slow down in bends.
- Of 2,359 standing cars in 18 saved games, more than three quarters queue behind another one. Most others have just left.
- **Intersections**: 44 cars move towards a junction that a crossing car is using, 4 wait for it. Cars from the right and
  from the left are treated alike. No sign of a priority rule was found. OpenCiM lets the first to arrive go first.
- Scenarios 5, 8 and 10 are jammed in the original too: 58, 29 and 69 % of the cars stand still.

Cars on the road after 10 minutes in OpenCiM, compared with the saved games:

| Scenario | Saved | Before | Now | | Scenario | Saved | Before | Now |
|---|---|---|---|---|---|---|---|---|
| 1 | 1,019 | 747 | 993 | | 7 | 1,058 | 635 | 726 |
| 2 | 472 | 378 | 477 | | 8 | 801 | 399 | 569 |
| 3 | 398 | 246 | 272 | | 9 | 196 | 143 | 157 |
| 4 | 302 | 269 | 316 | | 10 | 1,226 | 487 | 615 |
| 5 | 1,115 | 707 | 697 | | 11 | 475 | 333 | 431 |
| 6 | 847 | 603 | 616 | | 12 | 1,003 | 641 | 682 |

"Before": car owners always drove; "now": the engine's choice between line, car and walking. The remaining difference
is not explained. With a stop with nowhere to go no longer waiting a whole cycle (December 2026), scenario 1
has 795 cars and scenario 7 has 659, 762 and 645 just before; the table was measured earlier. No factor was added to hide it.

## Small map

`renderMap(texture, width, height, mode)` draws the small map into a texture of 256 x 256 pixels, whatever size is
asked (`FUN_100b6240` counts what each pixel covers, `FUN_100b71f0` colours it). OpenCiM does the same in
`sim/MapPicture.cpp`.

- **Ground**: a noise between two greens (the C library's generator from seed 0, one draw a pixel), then fields
  (attribute `0x20`), the `0x40` surface, water (`0x2000`) and paved yards (`0x08`), each mixed by the share of the
  pixel's cells it covers. Trees count over 5 x 5 cells around them, then buildings, then roads, rails and other ways.
- **Lines**: the ways of the lines in the colour of their kind (bus, tram, metro, boat, helicopter), with a black border.
- **Data modes** (`GRID_VIEW_*`, the second byte of `mode`; bits 12-14 the kind of citizen plus one, or the kind of
  stop plus one): each building or way gets a value from 0 to 255 (`FUN_100eafd0`), shown from red through yellow to
  green (`FUN_100e7c90`):

| Mode | Value |
|---|---|
| Homes, jobs | Places for the kind (or all kinds) x 1024 / cells covered |
| Shopping, leisure (x 2048), government (x 1024) | Visitor places / cells covered; nothing for a kind kept away |
| Traffic | 255 less the traffic on the way; the engine counts it per way, OpenCiM takes the cars on its cells now (*assumed*) |
| Catchment | How far inside the reach of the best stop of the kind the building's middle is, against a quarter of its size |
| Popularity | The building's popularity x 16 |

In a data mode the main view also gets each object's colour over it, a quarter opaque (`FUN_100ec350`).

**Popularity** (`FUN_100d18f0`): each building counts the trips that start there, by line and otherwise. The 16th trip
by line makes it as popular as can be (15); the 16th other trip sets it from the share of trips by line. Both counts
then start again.

**Visitors kept away** (`preventVisitors`, `FUN_100e8610`): a building may refuse some kinds of citizens as visitors, a
bit each; they never choose it for a visit (`FUN_100d18f0`).

## Underground view

`viewMode` `GRID_VIEW_UNDERGROUND` (`0x180`) shows only the items of type flag `GRID_ITEM_TUNNEL` (`FUN_100e8250`). The
ground is cut in blocks of 16 x 16 cells; a block holds a count of the tunnel items that reach it, one cell around their
footprint (`FUN_100d4a50`). In a block with tunnels the ground is dug down to -0x800 height units (-24 m), with walls of
`earthMaterial` along the blocks without (`FUN_100d6ab0`). ui.script lowers the camera by 14 m.

### OpenCiM vehicle history extension

**Verified by format round trips and the real tram-line save/load test.** A
`0x07060210` vehicle record may contain, after its unit-name indices, an optional
`0x4f435602` chunk. Its version-1 body is 64 bytes: u32 version, f32 condition,
f64 mileage, u64 carried count, i64 earnings, i64 previous-month earnings,
u32 breakdown count, f32 maintenance level, f64 month-start mileage and f64
realistic wear. All fields are little-endian. Unknown versions are ignored;
records without this extension use the original fields. Non-finite or out-of-range
history values are rejected. This extension contains no passenger identities,
vehicle position or route state and does not imply full original-save compatibility.

### OpenCiM service-vehicle motion extension

**Verified by a tram-line save/load test and synthetic continuation tests.**
Optional vehicle chunk `0x4f435603`, version 1, preserves the path under the
vehicle, its remaining route, path/planning indices, distance on its segment,
speed, halt, waiting/stall/age/load values, reversal and turn flags, and the
line vehicle's stop/exchange/breakdown timers. Each route segment is identified
by its endpoints, endpoint tangents (twelve f32 values) and way type (f32),
rather than graph indices. A cache remaps this geometry to the rebuilt network.
A missing segment is reported and leaves the vehicle at its saved stop instead.
Pending arrival notifications are recreated when the car is halted but Transit
has not yet consumed that arrival. Crossing reservations are reacquired normally.
Unknown versions are skipped; malformed numeric states and route indices are
rejected. This extension does not contain passengers or citizen state and does
not restore the in-flight vehicle records of original-game saves.

### OpenCiM citizen identities

**Verified by format tests and the Berlin tram save/load test.** Root extension
`0x4f435701` version 1 stores a u32 version, u32 citizen count, then 12 bytes per
citizen in identifier order: u32 home map-item index, u32 work map-item index,
u8 citizen kind, u8 job duty and two reserved bytes. Missing home/work uses
`0xffffffff`. Citizen kinds must be below 7 and duties at most 10. Item references
are checked after loading the item table. Unknown versions are ignored. A known
identity table supplies the exact population count, without applying population
scaling again. Simulation translates item indices to placement/building indices.
A missing home uses the regenerated citizen's home; missing work becomes unemployment.
Version 2 appends a u32 script-facing identifier to each record. Native identifiers are retained; `0xffffffff` keeps the existing generated identifier. Both versions are readable, and duplicate effective identifiers are rejected.
This records static identity only: plans and trips are regenerated, and neither
car ownership, passengers nor queues are restored by this extension.

### OpenCiM passengers and queues

**Verified by format tests and the Berlin tram save/load/arrival test.** Root
chunk `0x4f435702`, version 1, stores aboard and queued passengers. It starts
with u32 version and count. Each record contains the citizen ID, start/target
building item indices, timer, remaining plan, line index, vehicle index (or
`0xffffffff` for a queue), stop/destination item indices, citizen kind, paid
transport masks, waiting time and up to three remaining transfer legs. Line
indices and stop item references are translated to runtime identifiers on load.
Duplicate citizen IDs, mismatched citizen kinds, invalid references, invalid
plans, nonfinite times and invalid transfer lengths are rejected. Restoration
checks both citizen and route before applying either; unresolved routes log a
warning. Paid masks and waiting duration are preserved to avoid charging twice
or resetting patience. Walking, door transitions and original-game passenger
chunks remain outside this extension.

#### Passenger extension version 2: transitions

Version 2 of root chunk `0x4f435702` keeps the version-1 passenger record and
appends transition flags, the remaining arrival delay, an optional world-space
exit point, and a list of short door/stair walks. Walks contain world-space
points, distance walked, length, speed, initial delay and the stairs flag.
Arrival records have no owning line/vehicle; their stop is also the destination
reference. A separate flag distinguishes an arrival already queued for Citizens
from one still held by Transit, even when its remaining hold is zero. Transit
releases held arrivals at its usual update phase, and `takeArrivals` consumes
them once. Version-1 records still load with no transitions.

**Verified:** native bus-door save/load integration checks paths and progression;
unit tests check delayed release, zero-delay phase preservation, consumption
once, version-1 decoding and rejection of invalid walk speed. The tram integration
also reloads both a ready and a delayed arrival and verifies final destinations.
General pedestrian journeys and original-game pedestrian state remain separate.

### OpenCiM citizen walking extension

**Verified by format, pedestrian continuation and installation tests.** Root
chunk `0x4f435703`, version 1, stores citizen walking trips. Each record carries
its citizen/trip identity and remaining plan, logical walking state (ordinary,
to a stop, or from a stop), paid masks and stop-access journey, followed by the
pedestrian model name, pose, animation phase, goal cell/direction, remaining path,
kerb wait, age, steering cache and walk serial. Optional stop-access coordinates
are preserved. Pavement cells use the map's stable row-major indices; models use
names and are resolved against the loaded pedestrian catalogue.

Active walkers, pending path searches and already queued arrivals are separate
phases. Saving finishes pending searches without applying them or advancing any
walker. The pending results are consumed by the normal pedestrian update after
loading. Malformed numeric state, out-of-map path cells, invalid trip references
and citizen IDs duplicated across walking/transit records are rejected. A missing
model or an unusable reconstructed path is logged and leaves the citizen idle.
Decorative strollers, private driving trips and original-game walking blocks
are not part of this extension.

### OpenCiM citizen driving extension

Root chunk `0x4f435704`, version 1, stores citizen driving trips. It contains
the citizen trip record, vehicle and owned model names, RGB tint and a flag
indicating whether a vehicle motion chunk follows. A record without a motion
chunk is an arrival already queued for Citizens. Motion uses the existing
geometry-based vehicle extension and restores a non-service car with its
citizen ID. Road reservations are reacquired during simulation. Citizen IDs
must be unique across driving, walking and transit records.

Verified through a Berlin save/load round trip including private vehicle
routes, model identity, speed and tint, and a synthetic driver arrival test.
Parking, idle plans, autonomous services and original-game traffic records
remain separate.

### OpenCiM citizen schedules

Root chunk `0x4f435705`, version 1, contains the number of citizens and
drivers, followed by one record per citizen identifier. It preserves the
current/target building references, departure timer, remaining plan, vehicle
model names, driving preference, logical state and optional parking position
and yaw. Active journeys are restored through their respective motion records,
before applying vehicle ownership and parking. Idle citizens resume their
saved plan. Parking places are matched by geometry and assigned once.

The Berlin round trip verifies idle plans, ownership, driving preferences and
parking across 30,255 citizens. Legacy saves without this table retain their
existing initialization. Missing parking geometry is reported in the log.

### OpenCiM autonomous vehicles and strollers

Root chunk `0x4f435706`, version 1, preserves the autonomous vehicle generator
state, next ID, enabled flag, model compositions and active vehicle records.
Routes use segment endpoints, tangents and way type. Each active vehicle keeps
its model names (including reversal markers), route, motion/phase, planned
station stops, dwell and flight heights. Routes and model names are resolved
against the rebuilt city; unresolved entries are reported.

Root chunk `0x4f435707`, version 1, contains the pedestrian generator state and
decorative walkers, using the existing walker pose record with no citizen
identity. A present empty list means no strollers. Legacy files regenerate them.

Verified by London save/load integration, comparing unit positions, route and
composition state, and decorative walkers. Emergency/service traffic persists
separately from these autonomous rail, air and water vehicles.

### OpenCiM service vehicles and simulation runtime

Root chunk `0x4f435708` starts with a version number. Version 1 preserves
the elapsed simulation time (f64), fire and service dispatch timers, next fire
ID, both random generator states (u64), the forced-fire flag, and active
service vehicles. Vehicle records contain the model name, original local ID,
tint, emergency flag and the existing versioned vehicle-motion chunk.
Calls reference a vehicle ID and the saved base and target items. Fires
reference their building, position, timers, dispatch station and waiting
segments, and assigned fire engines. Returning engines have their own ID list.
Vehicle IDs are remapped when loading and road segments are resolved by geometry.

Version 2 appends the simulation hour and the citizen, road traffic and transit
random generator states. Version 3 also records the citizen clock mode, date
and day duration so that a restored realistic-time schedule retains its timers.
Versions 1 and 2 continue to be readable.

Root chunk `0x4f435709`, version 1, stores a u32 flag indicating whether
the road network includes garage and road access lanes. This preserves the
same road and pavement layout after reloading, even when the number of active
drivers changes. Files without this chunk retain the previous inference from
original vehicle records or saved drivers.

Line child chunk `0x4f435302`, version 1, stores the closed and service-open
flags, whether the fare is explicitly set, u64 passenger and transfer counts,
f64 cumulative waiting time, then per-stop counts and waiting time. Each stop
is referenced by its saved item index. The line's existing fare field holds
the explicit price, including zero. Older line records retain their original
loading behaviour.

### OpenCiM water profiles

Root chunk `0x4f43570b`, version 1, follows the cell table. Its payload is u32
version, u32 record count, then pairs of u32 cell index (`z * width + x`) and
u32 profile. Only nondefault cells are stored: 1 is Lake, 2 is Sea. Omitted
cells and files without this extension use River (0). Original water flags
remain in the cell table. Invalid indices, duplicate records, invalid profiles
and mismatched lengths are rejected; unknown versions are skipped. The transient
wave field is not saved. Verified by synthetic grid round trips and native
editor save tests. This is an OpenCiM format addition, not an original-game field.
