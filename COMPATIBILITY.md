# Compatibility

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
| Secondary view | Operational | The selected building or vehicle filmed by the game's floating camera, through its mask. Shadows are those of the main view. Walkers and private cars are selected as in the original, with their citizen's details |
| Small map | Operational | Picture of the map, pins, outline of the view, blinking routes of the lines and the data modes (homes, jobs, popularity...), which also colour the main view |
| Mouse control | Operational | Tested with simulated events |
| Keyboard control | Experimental | Not tested |
| Pause, speed, sound and light settings | Operational | Tested with simulated clicks |
| Asset explorer | Partial | Texture preview tested; other previews hardly tested |
| Shadows | Operational | Own method, the look was not compared with the original |
| Graphics settings | Operational | Shadows, antialiasing, anisotropic filtering and vertical synchronisation, from the game's menu or OpenCiM's; HDR lighting and saturation have no effect yet; OpenCiM adds the distance up to which vehicles and pedestrians are drawn (100 % as the original, up to 400 %) |
| Light of each place | Partial | Hour, colours and fog from the game; overall brightness chosen by eye |
| Day and night cycle | Partial | Optional in Settings, General. Seasonal solar angles by geographic latitude; original night atlases in New York and Tokyo; inferred window, vehicle and streetlamp lighting elsewhere. All 19 new maps rendered at noon and 23:00 |
| Realistic time | Partial | OpenCiM's option, sandbox only: one clock for the date and the light, weekday and hour shown, rush hours, weekends, holidays and opening days by country and year. Schedule hours, shares and trip limits are OpenCiM's; vehicles move in real time, so trips longer than an hour and a half of the day end at once |
| Eiffel Tower at night | Partial | Golden lighting from 1985 (floodlights from 1937), beacon from 1999, sparkle for five minutes each hour from 2000, with the day and night cycle. Drawn by OpenCiM; the original has no night in Paris |
| Seasons and weather | Partial | Temperature and precipitation profiles for the Collection cities; 3D precipitation, snow cover and wet surfaces. Lighting and weather remain approximations |
| Skeletons and animations | Partial | Only the walk of pedestrians is used |
| Music and background sound | Partial | Choice by era and area as in the game; areas are estimated. Samples checked, not listened to |
| Sounds of vehicles and buildings | Not implemented | |
| Road traffic | Partial | Homes, jobs, plans, destinations, cars, speeds and trips for work follow the game's data. Fewer cars than in the saved games, see below |
| Pedestrians | Partial | Plans, jobs and choice of a place follow the engine; looks follow the years. Citizens walk to places up to 250 m away and cross streets. Walkers and cars can be clicked: the secondary view shows and follows their citizen. The walk to and from a parked car is missing; half of the people only stroll |
| Traffic lights, accidents, trains, planes | Not implemented | |
| Scripts | Partial | The interpreter runs the game's interface scripts: all menus and the loading screen work (`--original-ui`). A sandbox game loads and runs at the chosen speed under the game's panels, with working graphs. Bus and tram stops, lines, vehicles, tickets, repairs and the labels over the city follow the game's scripts. Rails, metro tracks, stations and stops are built and things demolished with the toolbar's tools, at the game's prices. The underground view shows tunnels in dug earth. Games are saved and loaded from the game's menus. Roads cannot be built yet: the original builds them only in the map editor |
| Bus lines | Partial | Stops, lines, vehicles of the year and passengers, with the original models and names. Built by simulated clicks. Cars wait behind a stopped bus |
| Passengers | Partial | Walking distances, choice between walking, car and line, and cost of a journey follow the engine. Up to two changes of line per journey, with a single ticket. Fewer passengers on board than in the saved games in scenarios 8 and 11. Patience (480 s) and boarding time (1 s per person) are OpenCiM's own |
| Boats, helicopters | Partial | Waterways and flights as the engine draws them; docks and heliports can be built, new lines opened; the helicopter lines of scenario 6 run. No saved game has a boat line to compare with. Rotors do not turn |
| Trams and trolleys | Partial | Saved tram lines run on the map's rails, new tram lines can use them; stops placed and speed limited as in the saved games. Rails can be laid along roads. Trams and cars ignore each other |
| Metro | Partial | Saved metro lines run through the map's tracks and stations, underground, at ground level or elevated; new metro lines can use the stations of the map. Speed, place of the train at the platform and turning at the end of the line as in the saved games. Tracks can be laid and stations built at the three levels, at the game's prices, and demolished as the engine does it. Joining a parallel track nearby is missing |
| Money, tickets, wear, staff | Partial | Calendar, prices, purchases, tickets, fines, upkeep, energy, wages and wear follow the game's scripts. Running costs equal to the cent in the saved companies, see [docs/formats/economy.md](docs/formats/economy.md). Loans, repairs and the depot follow the scripts too; when a vehicle breaks down is OpenCiM's own rule. The ticket price weighs on the choice of transport as in the engine. Windows not checked on screen |
| Scenarios and campaigns | Partial | A single scenario and the campaign start from the game's menus, with their briefing; the end of scenario 1 (forced by a script call) leads to scenario 2. In all 12 scenarios, each of the 194 tasks starts, and the 173 that become objectives are checked while the game runs, without a script error. The markers the tasks look for are all found, some brought by the timeline during the game. No objective has been reached by playing yet |
| City growth (`.timeline`) | Partial | Applied up to the start of a game and day after day during it, as the engine does: roads, rails, buildings and labels come and go; the player's stops on what goes are demolished with the game's news. During the game the ground brush and texture flags are left out, and new buildings get their residents only when the game is loaded again |
| Original saved games | Not implemented | The lines stored in scenario maps are started again, without their passengers. OpenCiM's own saves use the game's archive and map formats, but keep neither the traffic nor the citizens, so the original game probably cannot read them |
| Map editor, mods | Not implemented | Loose files in `addons` are read |

Known gap: 4 objects of the Rivercity map (`deko-tug-01-*`) have no definition in this installation.

Known gap: in most scenarios OpenCiM has 60 to 90 % of the cars of the saved state, and 40 to 50 % in scenarios 8 and 10,
which are jammed in the original. [docs/formats/grid.md](docs/formats/grid.md) has the table.

## Add-ons

Only add-ons that are installed are used.

| Content | State |
|---|---|
| USA | Viewable, with its music |
| Munich | Viewable |
| Map pack (Bucharest, Kapalla, Rivercity) | Viewable |
| London, Paris, St Petersburg, Tokyo, Ulm | Sandbox games and all 14 additional scenario maps load; day/night rendering checked |
| Tokyo's monorail | Tracks, stations and passing places built and run as tram lines; in every city with a tab of its own beside the trams, and trams in Tokyo (after the Combined Mod) |
| Vehicle packs 01–05 | All 25 vehicle types and their mesh units available in the simulation; Remastered lighting supported |
| Station pack 01 | Files read; placement not tested |

## Systems

| System | State |
|---|---|
| macOS, Apple Silicon | Operational |
| macOS, Intel | Not tested |
| Windows 10/11 | Not tested |
| Linux, SteamOS, Steam Deck | Not tested |
