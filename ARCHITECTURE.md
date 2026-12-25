# Architecture

```
opencim (window)        opencim-cli (terminal)
   app  ->  render            |
     \        |               |
      +-------+---- opencim_engine ----+
                    ui        opencim_audio
                    script
                    sim
                    game
                    formats
                    vfs      steam
                    core
```

`opencim_engine` is a static library without any graphics dependency, so the tools and the tests use the same code
as the application. Each layer only uses the ones below it.

| Folder | Role |
|---|---|
| `src/core` | Byte reader, errors, log, paths, vectors and matrices |
| `src/steam` | Valve's text format, search for the game, validation of a folder |
| `src/vfs` | GS archives and the merged file tree |
| `src/formats` | Parsers: images, meshes, materials, maps. Bytes in, plain structures out |
| `src/game` | Meaning of the data: object catalogue, city assembly, citizen rules, light, map names, integrity check |
| `src/sim` | What moves: road network, traffic, citizens, pedestrians, lines of every kind, metro and rails, the city's own trains, planes and boats, animals, the company |
| `src/script` | Interpreter for the game's own script language: parser, compiler, values, state machines, built-in functions |
| `src/ui` | The objects the game's scripts drive: controls, fonts, sounds, the grid and the player's tools, and OpenCiM's additions to the scripts |
| `src/audio` | Mixer with fades and loops; produces samples, knows no sound card |
| `src/render` | OpenGL 4.1: city renderer, shadows, texture cache, camera, the game's interface |
| `src/app` | Window, input, OpenCiM's own viewer, asset explorer |
| `src/cli` | Command-line tool |
| `tests` | Synthetic unit tests, and checks on a real installation |

## From files to a city

1. `SteamLocator` finds the folder that holds `metro.gs`, or the user gives it.
2. `Vfs` mounts every archive. Paths ignore case, and the last mount wins.
   Then OpenCiM's own content, `content/` (or `OPENCIM_CONTENT`), laid out as the game's `addons` folder and mounted
   last on every game: Line Statistics Plus (with a French translation), the Mainline-station, metro-mainline and
   terminalcovers stations, the Rychu skyscrapers, the Buildings pack and Besuchermagnet. The game's own scripts load
   them as add-ons. `content/tokyo` (with a `patch.txt`, so only when Tokyo is installed) changes the Tokyo add-on: the
   monorail and Tokyo's buildings in every city, a monorail tab beside the trams, trams in Tokyo.
3. `GridMap` reads the map: ground, and a list of named objects.
4. `ObjectCatalog` reads the environment scripts that turn those names into mesh files. It only scans for calls with
   literal arguments, so that maps can be viewed without running the game's scripts.
5. `City` computes the position of each object.
6. `CityRenderer` loads meshes and textures, and draws each mesh once per frame for all its copies (instancing).
   The shadows of the map are kept between frames: they are drawn again when the camera leaves the area they cover, when the
   sun moves by half a degree or when an object goes. The city is drawn off-screen, which is how antialiasing and
   resolution can change at any time, then copied to the window.

## From a city to its traffic

1. `RoadNetwork` joins the lanes of all road tiles. A lane is cut where the tile's script starts an intersection.
2. `CitizenRules` reads cars, reasons for trips and pauses from the game's scripts.
3. `Citizens` gives everyone a home, perhaps a job and a car, and a plan of places to visit. Each trip is made on foot, by car or by bus.
4. `Traffic` moves the cars: distance to the car ahead, merging in turn, and reservation of crossing lanes. A car enters an
   intersection only when it can leave it. After 20 s of waiting it goes anyway, and after 150 s the trip ends.
5. `Transit` holds the stops, the lines, their vehicles and who waits or rides. It tells `Citizens` which line leads to a place, and
   `Traffic` where each bus goes next. A bus is a car that stays at the end of its route until it is sent on.
6. `Pedestrians` finds ways over pavements and open ground. People wait at the kerb while a car is close. Queued passengers use separate original idle clips, loaded on first use and sampled at up to 25 frames per second. Their phase follows the saved simulation clock with a deterministic citizen offset. The renderer distinguishes animation names and sampling counts in its mesh cache.
7. `Simulation::updateAnimals` advances local animal targets and pauses, retaining each animal's origin, animation phase and random state. `WalkCycle` reads the original walk/flight and idle clips; the renderer caches the clips separately. Maps without native animal records spawn animals at their animal markers. Ground animals finish their decoded native walking route before local roaming. Roaming and future heights on layered walking surfaces remain approximate; native animation progress and bird flight behaviour are not decoded.

Steps last at most 0.05 s. The same seed always gives the same traffic. On loading, 125 s are simulated, as the game does.

## The game's interface

1. `UiEngine` runs the game's own scripts (`metro/scripts`, `metro/ui`) in the `script` interpreter, from `metro.gs`
   onwards: the main menu, the loading screen, the in-game panels and the map editor are those of the original.
2. The scripts create controls (`Controls`, `Text`, `Font`) and reach the city through `Grid` and its player
   (`GridPlayer`), which hand their calls to `Simulation`: building, demolishing, lines, vehicles, the timeline.
3. `UiRenderer` draws the controls over the city, and the scenes the scripts ask for (the secondary view, the small map).
4. OpenCiM's additions (free camera, General settings, camera following, update bar) are written in the game's own
   language and added to its scripts as they are read, so the menus stay moddable.

## Decisions

- **The installation is read-only.** OpenCiM writes only in its own user folder: the log, the game folder it was given, and what the
  original keeps in `userdata`. `GraphicsSettings` shares its `settings.script` with the game's graphics menu.
- **Damaged data is an error, not a crash.** All reads are bounds-checked.
- **Rendering is separate from the simulation.** `Simulation` gives a list of agents (model, position, colour); the renderer
  only reads it. The terminal tool runs the same simulation with `simulate`.
- **OpenGL 4.1** is the newest version that macOS offers, and it runs on all target systems.

## Saves and modding

Original saved game packages are read through the VFS and their citizen and vehicle states are imported by `Simulation`. OpenCiM's own saves are
written by `Simulation::saveMap` (`GridMap::write`) and `writeGsArchive`, and read back through the `Vfs` like any map.
Versioned grid extensions preserve ongoing journeys and simulation state. The animal runtime extension
(`0x4f43570c`, version 3) retains targets, pauses, animation phases, random states and remaining native
walking waypoints. Versions 1 and 2 remain readable. Native citizen and stroller walking routes use
walking extension version 3 and stroller extension version 2; earlier versions remain readable. See the [grid format notes](docs/formats/grid.md) for the layouts.

Script exports preserve native `Vector` and `Quat` values through their `Object::source()` implementations,
so saved scenario positions and rotations reload with their types.

[Content API v1](docs/MODDING.md) defines the supported content contract. Full original-save interoperability
and wider mod compatibility remain on the [roadmap](ROADMAP.md).

## Campaign validation

The installed-game tests use `tests/CampaignFixture.h` to start isolated objectives through the original
interface and scripts. Construction costs, vehicle purchases, policies and loans follow the original
script operations. `tests/test_campaign.cpp` covers legal continuous tram routes,
mode-specific arrivals, monthly coverage and consecutive operating profits. Passenger
objectives complete through actual arrival events. The
[campaign tracker](docs/CAMPAIGN-VALIDATION.md) records all 49 completed targeted objective IDs and explains
why these targeted tests do not establish complete chronological campaign coverage.
