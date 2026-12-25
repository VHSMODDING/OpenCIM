# Compatibility

OpenCiM 1.0.0 includes [Content API v1](docs/MODDING.md). See the [validation record](docs/RELEASE-1.0.0.md) for platform coverage.

Current development work after **1.0.5** completes all 49 targeted campaign objective
validations and adds animated, locally roaming animals. Chronological campaign
validation remains incomplete; see the [campaign tracker](docs/CAMPAIGN-VALIDATION.md).
The additions below describe the working tree; versioned release records retain
the results of their respective builds.

Reference: Steam build 302439 for macOS, with installed Collection DLC archives, tested on macOS (Apple M1 Pro).

- **Operational**: tested, works
- **Partial**: works with known gaps
- **Experimental**: written, hardly tested
- **Not implemented**

## Features

| Feature | State | Notes |
|---|---|---|
| Steam detection | Operational | Tested on macOS only |
| Asking for the game folder | Operational | The system's own folder dialog has not been tested |
| GS archives | Operational | All 20,698 files in 22 mounted archives |
| Maps (`.grid`) | Partial | 48 maps available; all 19 additional maps from London, Paris, St Petersburg, Tokyo and Ulm loaded without missing objects or meshes |
| Meshes (`.object`) | Partial | 2,736 files read; secondary meshes used for distant objects |
| Materials | Partial | Colour, transparency, occlusion, relief, reflections and lit windows; some flags unknown |
| Textures (`.dds`, `.bmp`) | Operational | All files of the installation |
| Terrain and water | Partial | Surface blending is approximate |
| Buildings, roads, trees | Partial | Colour tints are picked differently from the original |
| Classic camera limits | Partial | Values from the game's script, not compared side by side |
| Free camera | Operational | Addition of OpenCiM, off by default: Settings, General. Right mouse button to turn to any angle and tilt. Tested with simulated clicks and a game in the window |
| Secondary view | Operational | The selected building or vehicle filmed by the game's floating camera, through its mask. Shadows are those of the main view. Walkers and private cars are selected as in the original, with their citizen's details. OpenCiM additions: a click on the picture makes the main camera follow, a right click on the city lets go of the selection |
| Small map | Operational | Picture of the map, pins, outline of the view, blinking routes of the lines and the data modes (homes, jobs, popularity...), which also colour the main view |
| Mouse control | Operational | Tested with simulated events |
| Window and full screen | Operational | Confirming graphics settings switches the window mode and size immediately. Full screen uses the desktop resolution. Windowed mode fits the available screen area. |
| Update check | Operational | The main menu's bottom bar tells whether a newer release is on GitHub; works the same without a network |
| Keyboard control | Experimental | Not tested |
| Pause, speed, sound and light settings | Operational | Tested with simulated clicks |
| Asset explorer | Partial | Texture preview tested; other previews hardly tested |
| Shadows | Operational | Own method, the look was not compared with the original |
| Graphics settings | Operational | Shadows, antialiasing, anisotropic filtering and vertical synchronisation, from the game's menu or OpenCiM's; HDR lighting and saturation have no effect yet; OpenCiM adds the distance up to which vehicles and pedestrians are drawn (100 % as the original, up to 400 %) |
| Light of each place | Partial | Hour, colours and fog from the game; overall brightness chosen by eye |
| Day and night cycle | Partial | Optional in Settings, General. Seasonal solar angles by geographic latitude; original night atlases in New York and Tokyo; inferred window, vehicle and streetlamp lighting elsewhere. All 19 new maps rendered at noon and 23:00 |
| Realistic time | Partial | OpenCiM's option, sandbox only: one clock for the date and the light, weekday and hour shown, rush hours, weekends, holidays and opening days by country and year. Schedule hours, shares and trip limits are OpenCiM's; vehicles move in real time, so trips longer than an hour and a half of the day end at once |
| Eiffel Tower at night | Partial | Golden lighting from 1985 (floodlights from 1937), beacon from 1999, sparkle for five minutes each hour from 2000, with the day and night cycle. Drawn by OpenCiM; the original has no night in Paris |
| London landmarks at night | Partial | With the day and night cycle: warm white Westminster and Big Ben, changing to pink/violet only at New Year; Buckingham Palace windows lit from the glazing atlas; aimed white/blue spots on Tower Bridge. Projectors use mesh shadow maps, beam and distance falloff and normal maps. New Year fireworks run on 1 January from 00:00 to 01:00. Artistic lighting drawn by OpenCiM; local shadows cover the landmark itself |
| Seasons and weather | Partial | Temperature and precipitation profiles for the Collection cities; 3D precipitation, snow cover and wet surfaces. Lighting and weather remain approximations |
| Skeletons and animations | Partial | Pedestrian walking and waiting idle clips, plus animal walk/flight and idle clips, are supported; original saved animation progress is not decoded |
| Music and background sound | Partial | Choice by era and area as in the game; areas are estimated. Samples checked, not listened to |
| Sounds of vehicles and buildings | Partial | Vehicle engines, wheels, doors, bells, horns, fires and ticket payments are spatial. The followed vehicle is audible in the secondary camera. Emergency vehicles use synthesized regional sirens while responding. Buildings with a configured engine loop use spatial ambience above ground. Event-specific building sounds still need verification |
| Road traffic | Partial | Homes, jobs, plans, destinations, cars, speeds and trips for work follow the game's data. Fewer cars than in the saved games, see below |
| Pedestrians | Partial | Plans, jobs and choice of a place follow the engine; looks follow the years. Citizens walk to places up to 250 m away and cross streets. Walkers and cars can be clicked: the secondary view shows and follows their citizen. Native walks to and from parked cars are resumed. Waiting passengers use the original idle clips, with independent citizen phases and paused/save-reload continuity. Decorative passers-by stroll |
| The city's trains, planes and boats | Partial | Trains into the stations and terminals, planes at the airports and boats between the map's edges, by the engine's rules and with the models of each era; nobody rides them, as in the engine. Standing times, climb and descent are OpenCiM's own; the random colour of each unit is missing. Cargo ships avoid routes under low bridges. Trains and cars take level crossings in turn, behind gates that close and a bell that rings as in the engine. Boat collision checks use the displayed rigid hulls, including stern movement in bends; boats cannot launch or change direction into an occupied berth. Autonomous and line boats now share water-path ownership, including junction exits and release behind the stern. Routes account for occupied and conflicting paths; a boat checks room to complete a turn before entering it. The Amsterdam stress test passes with twelve boats on three lines: no sampled contacts and every boat over 1,000 m in 600 seconds, then again over 600 seconds after saving and loading. The experimental 80 m docking clearance was removed after checking the engine. Hull safety margins and congestion handling remain OpenCiM approximations; exact vanilla parity is unverified |
| Animals | Partial | Native models, poses and bird altitude restored; original walk/flight and idle clips, local roaming and marker spawning supported. OpenCiM saves retain targets, pauses, animation phases and random states and can read the earlier pose-only extension. Ground animals follow their imported native planar path before local roaming. Native animation progress, bird flight behaviour and layered walking heights remain incomplete; roaming and ground clearance remain approximate |
| Accidents | Partial | The original's rule, chances and times: a driver who no longer brakes, wrecks that slide and smoke, debris closing the street for 60 s, at times a police car, the news and the yearly count. With the services traffic option (OpenCiM's), police, ambulance and fire brigade drive there. Accidents under way are saved and go on after loading (OpenCiM's, in a chunk the original ignores) |
| Traffic lights | As the original | Decoration: they do not rule the traffic there either |
| Scripts | Partial | The interpreter runs the game's interface scripts: all menus and the loading screen work (`--original-ui`). A sandbox game loads and runs at the chosen speed under the game's panels, with working graphs. Bus and tram stops, lines, vehicles, tickets, repairs and the labels over the city follow the game's scripts. Rails, metro tracks, stations and stops are built and things demolished with the toolbar's tools, at the game's prices. The underground view shows tunnels in dug earth. Games are saved and loaded from the game's menus. Roads cannot be built yet: the original builds them only in the map editor |
| Bus lines | Partial | Stops, lines, vehicles of the year and passengers, with the original models and names. Built by simulated clicks. Cars wait behind a stopped bus |
| Passengers | Partial | Walking distances, choice between walking, car and line, and cost of a journey follow the engine. Up to two changes of line per journey, with a single ticket. Fewer passengers on board than in the saved games in scenarios 8 and 11. Patience (480 s) and boarding time (1 s per person) are OpenCiM's own |
| Boats, helicopters | Partial | Waterways and flights as the engine draws them; docks and heliports can be built, new lines opened; the helicopter lines of scenario 6 run. No saved game has a boat line to compare with. The twelve-boat shared-dock circulation regression passes (see city traffic above). Both rotors turn on models with compatible material parameters and vertex groups. Eight installed models passed geometry checks. Rotation speeds are approximate |
| Trams and trolleys | Partial | Saved tram lines run on the map's rails, new tram lines can use them; stops placed and speed limited as in the saved games. Rails can be laid along roads. Trams and cars keep out of each other's way, along a street and where they cross. The Berlin terminus fix after 0.9.5 passes the [24-tram stress test](docs/STABILIZATION.md#tramways-aux-terminus-de-berlin) with the original distance, collision and traffic thresholds |
| Metro | Partial | Saved metro lines run through the map's tracks and stations, underground, at ground level or elevated; new metro lines can use the stations of the map. Speed, place of the train at the platform and turning at the end of the line as in the saved games. Tracks can be laid and stations built at the three levels, at the game's prices, and demolished as the engine does it. Tunnels leave a station's end as the engine turns them (45 degrees at most) and change depth by slopes; the track tool points at underground items as the engine does. Adjacent end nodes join automatically when their directions and heights are compatible. Newly built subway lines retain their train position, speed and cab direction after saving and reloading |
| Money, tickets, wear, staff | Partial | Calendar, prices, purchases, tickets, fines, upkeep, energy, wages and wear follow the game's scripts. Running costs equal to the cent in the saved companies, see [docs/formats/economy.md](docs/formats/economy.md). Loans, repairs and the depot follow the scripts too; when a vehicle breaks down is OpenCiM's own rule. The ticket price weighs on the choice of transport as in the engine. Windows not checked on screen |
| Scenarios and campaigns | Partial | All 194 tasks start across the twelve scenarios, and 173 initially offered objectives are checked without script errors. The general test completes 51 route-objective instances, seven general line-count instances, one additional mode-specific line-count objective, ten cash-balance objectives and three model-specific purchases. Berlin’s final passenger-and-cash objective survives saving and resumption and leads to scenario 2. Targeted tests complete all 49 objective IDs in the initial validation list through construction, original purchases and policies, bank loans and actual passenger arrivals. Vienna’s shelter counter accepts translated model names and respects transport masks. The initial targeted list is closed; the [campaign tracker](docs/CAMPAIGN-VALIDATION.md) records the scope and limits. Complete chronological progression, failures and rewards still need validation |
| City growth (`.timeline`) | Partial | Applied up to the start of a game and day after day during it, as the engine does: roads, rails, buildings and labels come and go; what is new takes the place of what stood there, the player's own things too; the player's stops on what goes are demolished with the game's news. During the game the ground brush and texture flags are left out, and new buildings get their residents only when the game is loaded again |
| Line operating hours and statistics | Supported | Per-line service profiles include 24-hour and overnight operation. Vehicles finish at the next stop at closing time and resume when service opens. Hours and line statistics survive OpenCiM save/reload. Installed Line Statistics Plus can be enabled in Settings. |
| Original saved games | Partial | All 32 installed native save packages load through the game menu. Native citizen identifiers, categories, homes, workplaces, idle plans and timers, connected road vehicle positions, line vehicles, aboard and queued passengers and pedestrian poses are imported from the original records. Original quarter-cell walking directions and repeat cursors are imported where a current waypoint is available; unresolved paths are reconstructed. Unsupported or unresolved states resume through the normal simulation. OpenCiM's own saves use the game's archive and map formats, with versioned vehicle history and motion extensions for its line vehicles. Static citizen identities, aboard passengers and stop queues are retained by OpenCiM extensions. Boarding/alighting animations and pending arrival notifications are retained as well. Citizen walks, stop-access walks, pending path searches and pedestrian arrivals are retained. Citizen driving trips and pending road arrivals are now retained. Idle schedules, vehicle ownership and parking are retained. Decorative strollers and autonomous trains, planes and boats are retained. New OpenCiM saves preserve the road access layout, including all 1,233 decorative walkers in the London round-trip test. Emergency/service vehicles, active fires, dispatch timers, line statistics, simulation hour and random states are retained. Native owned model choices, character choices, parking references and articulated private vehicle compositions are now read. Walks to and from cars and queued waiting times are resumed. Native water routes and dynamic flight geometry are decoded, with all 407 native trains, all 301 boats, all 51 aircraft, all 25,631 moving private drivers and 30 parked drivers completing their trips on foot and all 16,411 parked vehicles restored in direct tests of the 32 installed maps. Both original scenario 6 helicopters resume in flight and retain their motion in OpenCiM saves. All 407 train routes match every recorded forward reference, including three station exits joined through the actual intermediate rail segments. Native animals retain their models, positions and bird altitude. Original walk/flight and idle clips are used; animals roam locally and plain maps spawn animals at their animal markers. Targets, pauses, animation phases and random states survive OpenCiM saves. Ground animals first finish their native planar walking route. Citizen, stroller and animal routes survive OpenCiM saves. Future heights on layered walking surfaces, native animal animation progress and bird flight behaviour remain incomplete; traffic reservations are reacquired and can change waiting times. Exact interoperability remains incomplete; see the [native save report](docs/NATIVE-SAVE-VALIDATION.md) |
| Map editor, mods | Partial | The game's map editor opens from the main menu: a new map of the size and location chosen, buildings, props and markers placed and turned (odd turns take the "b" model), the bulldozer, renaming with the names shown over the objects, saving the map with its picture and `.scenario`, loading it again and Save & play. The terrain menu (raise, level, soften, pavements, fields, ruins, water, trees) and the traffic menu (roads of every size, crossings, alleys, the railway, bridges, tunnels) work by the engine's rules. Each action is recorded in the timeline: undo takes the last one back, the time bar (with `$debug`) lists and removes them, and the map's `.timeline` is saved with them. The texture variation tool of the debug menu is still missing. Loose files in `addons` are read |

Known gap: 4 objects of the Rivercity map (`deko-tug-01-*`) have no definition in this installation.

All 25,661 native driving-state records are restored: 25,631 vehicles in motion and 30 vehicles already parked with a pending final walk. [docs/formats/grid.md](docs/formats/grid.md) documents their native references.

## Add-ons

Only add-ons that are installed are used.

| Content | State |
|---|---|
| USA | Viewable, with its music |
| Munich | Viewable |
| Map pack (Bucharest, Kapalla, Rivercity) | Viewable |
| London, Paris, St Petersburg, Tokyo, Ulm | Sandbox games and all 14 additional scenario maps load; day/night rendering checked |
| Tokyo's monorail | Tracks, stations and passing places built and run as tram lines; in every city with a tab of its own beside the trams, and trams in Tokyo (after the Combined Mod) |
| Vehicle packs 01 to 05 | All 25 vehicle types and their mesh units available in the simulation; Remastered lighting supported |
| Station pack 01 | Files read; placement not tested |

## Systems

| System | State |
|---|---|
| macOS, Apple Silicon | Operational |
| macOS, Intel | x86-64 build, unit and selected installation tests, London rendering verified under Rosetta; physical Intel Mac pending |
| Windows 10/11 | Application, CLI and tests cross-compiled as x86-64 PE; Windows runtime pending |
| Linux, SteamOS, Steam Deck | Not tested |
