# OpenCiM project journal

This file records each completed step and the actual state of the project. The latest entry is at the bottom.
A feature is marked "done" only after it has been tested.

## Current status

See the latest journal entry.

## Journal

### 2026-12-16 - Analysis of the original files

- Game located through Steam: build 302439, macOS version, 11 `.gs` archives, DLC 73188 installed.
- GS archive format understood and verified: 13,708 of 13,708 files decompressed, with exact sizes.
- Internal formats understood: `.object` (models), `.material`, `.grid` (maps), `.dds`.
- Map scale: 3 m cell, 256 height units = 3 m, flat ground at 512, water at -302.
- Object placement rule (rotation, anchoring, 45-degree variants) verified on the original maps.
- No game executable had been disassembled: only the data files were studied.

### 2026-12-16 - Base engine (versions 0.0.1 and 0.0.2)

- Steam and game detection, archive validation, logging.
- Archive reading, virtual filesystem, format parsers.
- Command-line tool `opencim-cli`, tested against the actual installation.
- `check` command: all 13,708 files are read without errors.
- `city` command: all 29 maps load, with no missing meshes.

### 2026-12-16 - Graphical application

- SDL3 and Dear ImGui window, OpenGL 4.1 rendering, terrain, water, instanced objects, camera, asset explorer.
- Cities displayed from the original files and checked through screenshots: Berlin, Vienna, Helsinki, Amsterdam, New York, San Francisco.
- Building and tree tints read from the original palettes. The game's exact colour selection remains unknown.

### 2026-12-16 - Fixing object placement

- Problem: entire road tiles were hidden under grass in San Francisco.
- Cause: the script values `offsetx` and `offsetz` were added to the position. They should not be.
- Verification in Berlin, Vienna and Amsterdam: without these offsets, the number of road cells outside the terrain mask falls from 22,689 to 10,129, from 17,312 to 6,821 and from 4,233 to 1,742. The proportion of lane points shared between tiles also increases (roughly 64% to 67%).
- Some road cells remain uncovered; the reason is still unexplained.
- Full check rerun: 13,708 files read, zero failures.

### 2026-12-16 - Asking for the game location at startup

- On first launch, OpenCiM asks where the Cities in Motion files are located.
- If the game is installed through Steam, its folder is suggested and a single click is enough. Otherwise, the folder is selected manually.
- A folder without the game files is rejected with a clear message.
- The choice is remembered, so the question is not repeated at subsequent launches. The City menu allows the folder to be changed.
- Tested on macOS in an isolated profile: game absent, game suggested, click, second launch, valid and invalid folder. The system selection dialog was not tested.

### 2026-12-16 - Completion of version 0.0.2

- "Choose a city" screen with the actual city names read from the game text. Scenario maps are in a submenu.
- The asset explorer no longer opens automatically; it is available from the Windows menu.
- Interface tested with simulated mouse clicks and movements: selecting a city, zooming, moving the camera, previewing a texture.
- Automated tests: synthetic data throughout, and checks against the actual game when installed. They pass, including with memory error detectors.
- All 29 maps display without errors. Screenshots of all 11 cities were checked, but the 18 scenario maps were not.
- Build from a clean copy of the repository: successful on macOS.
- Documentation, build scripts and continuous integration written. The Windows script and continuous integration had never been run.
- Untested: keyboard, system folder selection dialog, Windows, Linux, Intel Mac.

### 2026-12-16 - Study of the game's traffic

- First traffic implementation abandoned: it was based on arbitrary settings and eventually caused traffic jams.
- Instead, the game files were examined: lane flags, car tables by citizen type and era, trip purposes, pauses of 300 to 600 s, residential capacity of buildings.
- Traffic state stored in scenario maps partially decoded: model, position, speed and segment of each vehicle.
- Measurements from these saves: maximum speed of 6, 8 or 10 m/s depending on the road, 6 to 13% of cars stopped, queues spaced roughly 6 m apart.
- Strong cross-check: the sum of Berlin's residential capacity gives exactly the 30,255 residents recorded in scenario 1.
- Intersection priority rules are not present in any data file. OpenCiM uses its own rules.

### 2026-12-16 - Version 0.2: living city

- Road network built from tile lanes: over 99% of lanes are connected.
- Drivers with homes, destinations, parking and pauses. Articulated trucks. Cars parked in the actual parking spaces.
- Pedestrians animated using the game's skeletons. They wander aimlessly and do not yet cross streets.
- Clock, pause, 1x, 2x and 4x speeds, adjustable driver count.
- Comparison with saves: about 900 cars instead of 1,019 (scenario 1), 450 instead of 425 (scenario 3), 770 instead of 481 (scenario 2), 900 instead of 320 (scenario 4, unexplained difference).
- All 29 maps were simulated for 5 minutes: none became stuck. Longer queues than in the original remain in Amsterdam, Helsinki and scenarios 5 and 10.

### 2026-12-16 - Version 0.1: visual and audio fidelity

- Shadows, material relief and reflections, lit windows. Each city's lighting, time and fog are read from the game. New York is at night, as in the original.
- Optional day/night cycle in enhanced mode. It does not exist in the original and is disabled by default.
- Music by era and ambient sound by district, with fades. The decoded samples were checked through measurements, though no one had listened to them yet.
- Bug fixed: screenshots retained texture transparency, producing black patches.
- Bug fixed: invalid conversion of a large value read from a script, found by memory error detectors.
- Checks: 37 tests passed, including with memory error detectors. 13,708 files read, zero failures. Settings tested with simulated clicks. Around 120 frames/s up close and 43 at 900 m on an M1 Pro.
- Build from a clean copy, with warnings treated as errors: successful on macOS.
- Format documentation extended: skeletons, animations, lanes, stored traffic, citizen rules.
- Version 0.1 still needs confirmation on Windows, Linux and Steam Deck; that cannot be done from this Mac.

### 2026-12-16 - Actual citizen and traffic rules

- Citizen records in scenario maps decoded: home, workplace, location, destination, timer, car and outing schedule. Destination selection is therefore no longer unknown.
- Replaced with measured rules: a schedule of one to three outings followed by a return home, destination selection based on capacity and distance, walking up to 250 m and driving beyond that, timer started on departure.
- Rounds (factories, deliveries, firefighters, police, military) follow the jobs and probabilities written in the scripts. The fixed 15% share has been removed.
- Unit error fixed: stored speed is measured in 3 m cells per second, not metres per second. Cars were driving three times too slowly. Three independent checks agree.
- Slowing down on bends removed: the game does not do this.
- Intersection priority: across 18 saved games, no evidence of a priority rule. OpenCiM retains "first come, first served".
- Traffic jams in scenarios 5 and 10 also occur in the game: 58% and 69% of cars are stopped in its own saves.
- Pedestrians have destinations and cross streets. They wait at the kerb if a car is approaching.
- Comparison against all 18 games: scenario 4, 269 cars versus 302 (roughly 900 before). Generally 60 to 90% of the game's count. The remaining difference is unexplained.

### 2026-12-16 - Version 0.3: first bus lines

Study of saved games:

- Lines stored in scenario maps decoded: stops, vehicles, ticket prices, passengers on board, waiting times.
- Rules measured on 279 stops and roughly 2,000 passengers: exact shelter position, front of the bus 5 m past the centre of the tile, 3 s stop after the last passenger, walking at most 140 m to a stop and 200 m afterwards.

Implemented:

- Stops, lines, buses and passengers. Buses, their capacities, names and sale dates come from the game files. Articulated buses work.
- Residents without cars take the line if it is useful: walk, wait, ride, walk. They give up after 480 s.
- "Lines" window: create a line, click on the street to place stops, add buses, pause, delete. The route is drawn over the city.
- Scenario bus lines restart automatically with their original stops.
- `opencim-cli line` command to build and measure a line without a window.

Checks:

- 48 tests passed, including with memory error detectors. All 29 maps simulated for 2 minutes without errors.
- No residents lost over 30 simulated minutes, even when changing and deleting lines along the way.
- Interface tested with simulated clicks in Berlin. Buses and queues checked on screenshots in scenario 11.
- Comparison with saves: average wait of 104 s instead of 72 (scenario 1), 123 instead of 114 (scenario 10), 42 instead of 101 (scenario 8), 49 instead of 154 (scenario 11). Full table in `docs/formats/grid.md`.

Missing or still assumed:

- No money, tickets, breakdowns or staff. No transfers between lines.
- Buses only: scenario tram, trolleybus, metro and helicopter lines are ignored.
- Cars wait behind a stopped bus even when there is another lane.
- Boarding time (1 s per person) and choice between car and bus: OpenCiM values, not measured.
- Several buses added together depart from the same stop and follow one another.

### 2026-12-16 - Version 0.5, part one: finances

Study of the game scripts:

- Amounts are in cents. A 1920 bus costs 200.00, a bus ticket 3.80, a basic stop 50.00.
- The game calendar runs 10,000 times faster than real time: a day lasts 8.64 s, a month about 4 min 30 s. The distances travelled by buses in scenario 1 then give an average of 12 to 16 km/h, confirming this.
- All formulas are in the scripts: prices with inflation, tickets, fare evasion and fines, vehicle and stop maintenance, fuel, electricity, salaries for four employee categories, vehicle wear, economic cycle. Details in `docs/formats/economy.md`.

Implemented:

- Company: cash balance, date, accounts for the current and previous month. Unlimited money on sandbox maps, saved balance and date on campaign maps.
- Purchase of stops and buses, rejected when funds are insufficient. Bus resale based on condition, half the price refunded for a demolished stop.
- Each passenger pays their ticket on boarding or evades payment, with a chance of being caught.
- End of month: maintenance, energy and salaries paid, bus wear, economic changes and staff morale.
- "Company" window: accounts, ticket prices, salaries, maintenance levels. Price, condition and revenue of each bus in the lines window.
- Campaign maps can be opened from the welcome screen, with their company.
- `opencim-cli economy` command: compares calculated costs with the accounts recorded in campaign maps.

Checks:

- 14 saved companies have accounts. Salaries, vehicle maintenance and energy: identical to the cent for all 14. Stop maintenance: identical for 11. In the other 3, stops were built or demolished after month-end.
- 59 tests passed. Scenario 1 simulated for 46 days: two month-ends, salaries of 169.00 and maintenance of 25.00, as in the save.

Missing or still assumed:

- The interface had not been visually checked: screenshots from this Mac do not show the application window.
- No loans, breakdowns, depots or advertising.
- Ticket prices do not discourage anyone yet: the engine's formula is unknown.
- Unlimited money never decreases. In the game, the end of the month reduces it slightly.

### 2026-12-16 - Adding version 0.6 to the roadmap

- New version 0.6 "Original Interface" in `ROADMAP.md`, placed after 0.5: restore the actual menus and in-game interface, drawn from the game files.
- Three parts: main menu, settings, map and campaign selection, loading screen; toolbars, information panels, line and company windows; original interface fonts, icons, cursors and sounds.
- Nothing had been implemented for this version yet. The original interface files had not been studied.

### 2026-12-16 - Version 0.5, part two: loans, breakdowns, depot, transfers

Verification of part one (finances):

- The code is wired up correctly: purchases, tickets and fines on each boarding, month-end, wear. Tests pass and `opencim-cli economy` still reproduces the saved accounts to the cent.
- One discrepancy found and fixed: in the game, unlimited money actually decreases at month-end. It is only unlimited while the value is exactly 2,000,000,000, and revenue brings it back up to that amount.

Study of the game scripts (`banks.script`, `hqpanel.script`, `economy.script`, `player.script`, `linepanel.script`, `vehiclepanel.script`, `linevehicles.script`):

- Loans: banks depend on the map's country and difficulty. Interest rates depend on the economy, loans come in increments of 250.00, with at most 80 increments and 14 loans, and amounts limited by company value. Fixed monthly instalments, with the month's interest paid first.
- Breakdowns: repair costs 10% of the vehicle price depending on its condition, and the vehicle remains stationary for 120 s minus 100 times technician morale. When a vehicle breaks down is decided by the engine and remains unknown.
- Depot: 6 spaces per transport type. A vehicle in the depot costs nothing and does not wear out. Deleting a line sends its vehicles to the depot.
- Transfers: the engine tells a vehicle that a passenger has "already paid": one ticket per journey.
- In saved maps, each vehicle retains its attractiveness (model attractiveness multiplied by its condition) and distance travelled. Verified: condition calculated this way matches that of `gamedata.script` for the 19 buses in scenario 9 and the 28 in scenario 11.

Implemented:

- Loans: list of banks with their rates, borrowing, instalments paid at month-end, early repayment. Company value. "Banks" section in the "Company" window, instalments in the accounts.
- Breakdowns: a broken vehicle stops on the road, those behind it wait, repairs are paid for. Displayed in the lines window.
- Saved buses retain their condition and distance instead of starting as new.
- Depot: buy into the depot, send a vehicle from the depot to a line, bring it back, sell it. In the lines window.
- Transfers: a journey can take two lines, at the same stop or a stop less than 50 m away, with one ticket. The `simulate` command counts passengers arriving from another line.

Checks:

- 71 tests passed, including memory error detectors for the new tests.
- Scenario 9 (26 buses with average condition of 86%): 6 breakdowns in 69 days, vehicles stopped and then repaired.
- Over 15 minutes, 84, 99 and 198 passengers change lines in scenarios 8, 9 and 11. Differences with saves decrease: scenario 11, 317 passengers aboard instead of 218 (save: 438), 110 s wait instead of 49 (save: 154). Scenario 8: 67 aboard (save: 70), 83 s wait (save: 101).

Missing or still assumed:

- When a vehicle breaks down: OpenCiM rule, daily probability of `(1 - condition) * (1.2 - reliability) * 0.05`.
- 50 m transfer distance and an apparent cost of 30 s per change: OpenCiM choices. Only one transfer per journey.
- No loans in the saves: formulas verified by hand only.
- Smoke from broken vehicles, advertising, subsidies: not implemented yet.
- The windows had still not been visually checked.
- No tram, trolleybus, metro, boat or helicopter yet.

### 2026-12-16 - The actual game rules first

Decision: OpenCiM follows the game's actual choices wherever they can be found. Changes and interpretations will come later.

- The game executable was examined with permission: it retains its function names (`gsTransportLines::calculatePath`, `gsGridCitizen::tickTransport`...), but all its code is encrypted by the copy protection. Decrypting it would mean breaking that protection, so this was not done. Engine rules are therefore measured from the saves.
- Transfers measured on 4,542 travelling passengers in 13 saves: 1,356 have journeys that cannot be made on a single line and can be explained by one change, 84 must have changed twice. Between two lines, they walk at most 130 to 140 m. Never three changes.
- OpenCiM now follows this rule: up to three lines per journey, 140 m walking between two lines, one ticket. The earlier choices (50 m, one change, 30 s penalty) have been removed.
- Result over 15 minutes: scenario 11, 433 passengers aboard (save: 438); scenario 8, 79 (save: 70). Scenario 9 still has too little waiting.
- 72 tests passed, including a journey with two changes.

Some rules still cannot be read or measured: when a vehicle breaks down (no evidence in the saves), passenger boarding time, the effect of ticket prices. They remain marked as assumptions.

### 2026-12-16 - Version 0.5: first trams

Study of maps (8 saves with tram lines):

- Rails are separate tiles (`GRID_ITEM_SMALL_TRAM`, `_LARGE_TRAM`, `_AVENUE_TRAM`), almost always laid over a road. Their paths are read in the same way as road lanes.
- Tram stops are placed like bus stops, except on avenues: 4.5 m from the centre instead of 10.5 m. All 70 saved tram stops are within 0.5 m of the calculated positions.
- Speed: no tram exceeds 6 cells per second multiplied by its model speed, on any rails.
- American "trolleys" (`$type = 7`) run on tram lines and rails, with their own stops.
- Tram stops go on sale in 1920, 1926 and 1965 (`game.script`).

Implemented:

- Rails are part of the network, reserved for trams. Cars never use them.
- Saved tram and trolley lines restart: Munich 3 and 4, scenarios 7 and 12, USA maps.
- Lines window: "New tram line", stops placed only on rails, trams only on tram lines. A bus rejected from a tram line costs nothing.
- Tram stops: original prices, maintenance and models.

Checks:

- 74 tests passed, including the tram lines of Munich 3 and scenario 12, and a player-created tram line.
- Munich 3: the two tram lines each carry around 280 passengers in 300 s.

Missing or still assumed:

- Laying rails. Trams and cars ignore each other where they share the road.
- Trolley costs calculated like tram costs: to be verified.
- Not visually checked.
- Metro, boats and helicopters remain.

### 2026-12-16 - Laying tram rails

Study (8 saves with trams, `opencim-cli rails` command):

- Rail piece selection is handled by the encrypted engine. The scripts provide `this.connections`: an 8-direction mask for each road type (small, large, avenue). The engine selects the piece whose mask matches the route.
- There is one rail piece per road tile. The endpoints of the piece's paths coincide with those of the road, with the same spacing (3 m on small roads, 9 m on large roads). On avenues, rails run down the centre.
- Using only the sides through which rails leave each road tile, the saved piece and position can be recovered for 752 of 761 tiles.
- The "deadend" pieces have no paths: they are buffers, with the warning icon `tram-deadend.dds`. A tram cannot turn around at the end of the rails: lines require loops.
- No maintenance for rails in `player.script`, only for vehicles and stops.

Implemented:

- Lines window: "Lay tram rails" button. One click at the start, one at the end: rails follow the roads, the route and price appear before construction. The next section starts at the end of the previous one. Escape cancels.
- Pieces are selected as in the game, including bends and intersections. Crossing or extending existing rails replaces the piece (for example, a straight section with an intersection), unless a stop is present.
- New rails enter the network: tram stops can be placed on them and trams run on them.
- Application option `--rails` to lay rails before taking a screenshot.

Checks:

- 76 tests passed, including: all 261 rail pieces from scenario 12 and Munich 3 recovered from their exits, and in Berlin a loop around a city block (24 pieces) travelled by a new tram, covering 3.5 km in 400 s.
- Visually checked up close: the laid rails appear in the road like the original rails.

Missing or still assumed:

- Price: 20.00 per piece, chosen by OpenCiM. The game specifies 20.00 without stating the length.
- Original map rails remain as they are: they cannot yet be extended or used as the starting point of an intersection.
- No buffers or icons at rail ends, no rail demolition.
- Suspected rendering defect: beyond about 60 m, the rails no longer appeared. Later verified that it was not a defect (see below).
- Trams and cars still ignore one another where they share the road.

### 2026-12-16 - Rails viewed from afar: no defect

The defect noted above (rails invisible beyond about 60 m) is not a defect. Checks:

- The same view rendered with and without rail pieces, then compared pixel by pixel. Rails are drawn at all tested distances: Berlin (laid rails) at 45, 80, 140 and 250 m, Munich 3 (original rails) at 150, 300 and 600 m.
- The old Berlin screenshots at 80 and 140 m are pixel-identical to today's screenshots and already contain the rails.
- What fooled the eye: these screenshots were 800x500 pixels. At 80 m, a rail is then less than a pixel wide. Texture filtering blends it into the track strip, which remains visible as a lighter roadway. At 2560x1600 and 140 m, the rails and sleepers are clearly visible.
- Also ruled out: depth conflicts with the road (a depth offset makes no difference) and reduced texture levels (`tram.dds` contains them, and they preserve the rail strip down to 16x16).

No code changes.

### 2026-12-16 - Version 0.5: first metro

Study of saves (6 with metro lines: Munich 4, scenarios 4 to 7 and 12):

- Metro tracks are separate pieces: underground (`metrou_*`), ground-level (`metrog_*`) and elevated (`metroe_*`). Stations are 120 m long and have their own tracks: two tracks 9 m apart, with switches at both ends.
- A line stops at platforms (`station_metrou0a` and `0b`), one per track. Each track has one direction marked `GRID_PATH_STOP` and the other marked `GRID_PATH_ALTERNATIVE_STOP`: a platform serves both directions.
- Speed: every moving train travels at exactly 10 cells per second multiplied by its model speed, like cars on fast roads.
- Stop: the leading unit of trains at a platform is 40.5 m from the station centre, centring an 80 m train on the 96 m platform.
- End of line: `deadend` pieces have an incoming path (`GRID_PATH_END`) and an outgoing path on the other track (`GRID_PATH_START`). The train reverses, explaining the reversed powered unit at the rear of each train.
- Capacity: units are added together, 60 for metro-03 and 76 for metro-04, as in the saves.

Implemented:

- Metro tracks and stations are part of the network, reserved for trains. The path type (road, rails, metro) replaces the old "rails" flag.
- Saved metro lines restart, with their trains, and reverse at the end of the line.
- A train chooses the platform side matching its direction.
- Lines window: "New metro line", using map stations. A station remains when no lines serve it.
- Platform maintenance according to their script (5000 underground, 3750 elevated).

Checks:

- 79 tests passed, including three new ones: a station (one position per track, two directions, train front at 40.5 m), reversing at the end of a line, and metro lines from three saves running and carrying passengers.
- Over 15 minutes, passengers aboard trains: 343 in OpenCiM versus 366 in the saves, across all lines. Differences remain considerable for individual lines (scenario 7: 58 versus 21; scenario 12: 2 versus 10).
- Visually checked: a train on the viaduct in scenario 7.

Missing or still assumed:

- Laying tracks and building stations. The scripts give platform prices: 150,000 underground, 125,000 elevated.
- Passengers walk to the centre of the platform, not to the stairs.
- Stopping position measured on trains around 80 m long; assumed to be the same for others.
- Reversing takes place from one track to the other at the end of the line: invisible underground, visible on elevated tracks.
- Boats and helicopters remain.

### 2026-12-17 - Metro construction and study of the Windows engine

The Mac version's engine is encrypted. The Windows version is not: its `GSystem.dll` was disassembled and decompiled with Ghidra for the first time in this project. Its rules are studied and then reimplemented here using our own code (no engine code is copied); each rule cites the engine function it comes from.

Actual metro rules, read from the engine:

- Tracks pass through nodes every 4 cells (12 m). Each node holds a piece selected by its directions (8 bits, one every 45 degrees) and its slope (`FUN_100f4790`, `FUN_100ba260`).
- Route between nodes diagonally while both remaining distances are equal, otherwise along the greater distance; turns of at most 45 degrees (`FUN_100f93d0`).
- Height: underground at the selected level (1, 2 or 3); elevated above the highest ground plus 0x240, 0x100 above anything it crosses, smoothed at 128 units per node, slopes placed where height changes (`FUN_100f2550`).
- Obstructions (`FUN_100ba2e0`): any object overlapping in 3D prevents track placement, except optional objects (trees, streetlights), which are hidden without counting as replaced and cost nothing.
- Stations place their children according to their script (platforms, stairs, tracks at both ends, pillars).
- Price (`hoverinfo.script`): each new object at its own or its type's price, minus each replaced object, each amount adjusted for current inflation.

Implemented:

- Ground-level, underground and elevated tracks, ground-level, underground and elevated stations (from 1946), ramps between tunnels and ground level. Lines window: "Lay metro tracks" and "Build a station", choice of level, R to rotate the station, route and price displayed before clicking, reason for rejection otherwise. Built platforms become stops.
- The names of obstructing objects are those of the game ("Villa" instead of "$building_villa01").
- `--metro` option to build from the command line, `opencim-cli metro` command to reconstruct pieces from saves.
- Tram rail prices corrected according to the actual rule: new piece minus replaced road. Rails therefore cost 0 on a small road and return money on a large road or avenue, as in the game. The 20.00 in the menu was merely the button label.

Invented or inferred values checked against the engine:

- Walking to a stop: 100 m for buses and trams, 150 m for metro, boats and helicopters (`FUN_10119070`), instead of the measured 140 m. From the last stop: within a 50-cell (150 m) square around the destination, instead of a 200 m circle. Transfer: within the larger of the two areas (`FUN_10118830`), instead of 140 m. Applied.
- Optional objects removed by construction: free, as assumed.
- Choice between walking, driving and taking a line (`FUN_100d18f0`) and journey cost on a line (`FUN_1011a200`): decoded and described in `docs/formats/grid.md`. Driving is considered only beyond 100 s of walking; fare counts above 2.00; waiting time is not included in the calculation. Not applied yet.
- Visible walking up to 250 m: confirmed by the engine.
- Breakdowns: the engine triggers `onBroken` in `FUN_100a7ca0`, but the code that determines a breakdown has not been found (virtual calls only). OpenCiM's rule remains an assumption.

Checks:

- `opencim-cli metro` on scenarios 4 to 7 and 12 and Munich 4: recovered 801 of 801 track pieces and 399 of 399 station parts.
- 81 tests passed (78,776 checks), including two new ones: metro pieces from saves recovered from their connections, and two new underground stations connected by new track carrying a metro line. The rail test now checks the actual price.
- Visually checked: viaduct with pillars above the riverbank and park in Berlin; ground-level track, ramp and ground-level station in the forest, with obstructing trees removed.

Missing or still assumed:

- Height occupied by an object: `height` and `negHeight` in cells multiplied by 256 (assumed). Ground-level track at the average ground height, without levelling the terrain (assumed).
- Not yet implemented: demolition, automatic connection to a nearby parallel track, some special cases of the overlap test (`FUN_100ea530`).
- Measurements from saves suggested walks of up to 140 m to a bus stop, beyond the engine's 100 m: to be revisited with the analysis tool (building or stop positions).
- Transport mode selection according to the engine still needs implementation, as do patience time (480 s) and boarding one person per second, which remain OpenCiM choices.

### 2026-12-17 - Transport mode selection according to the engine

First, the discrepancy. The saves seemed to show walks of up to 140 m to a bus stop, beyond the engine's 100 m. New tool `opencim-cli walks`: examines each travelling citizen in the 18 saves with lines and checks whether their journey is possible.

- Engine rules: 5,101 possible journeys out of 5,127. Previously measured distances: 4,990.
- The 140 m walks were to metro platforms, whose area is 150 m. The remaining 26 cases are unexplained.
- The idea of using a building centre without its rotation was tested and rejected (only 4,712).

Discrepancy resolved: the engine distances are correct.

Actual rule applied (`FUN_100d18f0`, `FUN_1011a200`):

- Three costs in seconds: walking (straight-line distance divided by the citizen model's speed, 1.4 to 1.72 m/s according to character scripts); car, only beyond 100 s of walking (road travel time plus one tenth of that time multiplied by price significance, plus the walk to the road); public transport, the best journey.
- A public transport journey counts walking, a randomly selected penalty at each boarding depending on stop attractiveness, each leg multiplied by a factor drawn between 1 and 2 minus 0.8 times line quality, 5 s per stop passed, and the fare: max(1, price - 200) multiplied by price significance. Waiting is not counted.
- The citizen takes the line if it costs less than both driving and walking, otherwise drives if that costs less than walking, otherwise walks. Beyond 250 m, walking is not shown: the citizen arrives immediately.
- Price significance by category (`setPriceSignificance`, 0.03 to 0.20) multiplied by 1.7 - 0.14 times the economy seven months ago (`economy.script`). Stop attractiveness: model attractiveness multiplied by 1.167 - 0.2 / (maintenance x 0.01 + 0.2) (`player.script`).

Implemented:

- Citizens choose between public transport, driving and walking accordingly. The assumed rule "anyone with a car uses it" has been removed.
- Traffic calculates a route and its time without spawning the car, then spawns it on that route.
- Stops and vehicles retain their model attractiveness; ticket prices and stop maintenance are passed to the lines.

Checks:

- 82 tests passed, including a new one: the fare affects journey cost exactly as the engine calculates it (18 s for a bus fare of 3.80 and a weight of 0.1).
- Cars on the roads after 10 minutes, closer to saved games in 11 of 12 scenarios: scenario 1, 993 (save 1,019, previously 747), scenario 2, 477 (472, previously 378), scenario 8, 569 (801, previously 399), scenario 11, 431 (475, previously 333). Scenarios 5 and 6 almost unchanged.
- Buses: fewer passengers aboard than before in scenarios 8 and 11 (43 and 280, versus 70 and 438 in saves), closer in scenarios 1 and 10. Waiting time shorter than before.

Still assumed:

- Line quality in the engine calculation is not exposed by the scripts: taken as the average attractiveness of its vehicles.
- Car route time is OpenCiM's calculation (lengths divided by speed limits).
- In the decompiled code, walking at the end and during transfers uses variables that Ghidra has mixed up: interpreted as distance divided by walking speed, its obvious meaning.
- Patience of 480 s and boarding one person per second are still OpenCiM choices.

### 2026-12-17 - Boats and helicopters

No save has boat lines; only scenario 6 has two helicopter lines. The rules therefore come from the Windows engine (`GSystem.dll`) and the scripts.

Read from the engine:

- Waterways (`FUN_100c1840`): the engine lays them itself on water, in 4 x 4 cell blocks. A block contains waterways if all 16 cells are water, along with the neighbouring row of cells on each side. One path along z and one along x pass through each block's centre; their direction alternates in pairs of columns and rows. Every other block also has two diagonals. Turning paths connect the beginning of one path in the block to the end of another. Height: -3.75 m, exactly that of the paths on a dock's pontoon placed on normal ground.
- Speed on water: 6 cells/s multiplied by boat speed (the path limit, like 6, 8 or 10 on roads, read from `FUN_100ebb20`).
- Helicopter flight (`FUN_10113280`): a Bézier curve from the end of the departure path to the start of the arrival path, with control points 100 m high and 50 m ahead of departure or behind arrival. Split into 5 segments plus one every 20 m; speed limit 6 - 5 (2t - 1)^4 cells/s, from 1 at take-off and landing to 6 halfway through. The flying helicopter in scenario 6 travels at 10.79 cells/s, six times its model speed.
- Docks (`dock.script`): always on sale, pontoon costs 1,000.00 and 3,000 maintenance; long stairs and pontoon 3 cells lower if the dock is more than 1.5 cells high, otherwise 2. Heliports: 1,800.00, maintenance 4,500, available from 1957 (`game.script`).

Implemented:

- Network: waterways and flights between heliports, stopping positions at pontoons and heliports.
- Boat and helicopter lines, vehicles of both types, restored helicopter lines from scenario 6.
- Construction of docks (with stairs and pontoon) and heliports, paid at the current price; maintenance accounted for.
- Lines window: "Build a dock or heliport" button, new boat and helicopter lines.

Checks:

- 85 tests passed (80,018 checks), including three new ones:
  - waterways on a synthetic map: a small island closes its block and the two neighbouring blocks whose edges the engine checks; on open water, any path leads to any other path away from the edges;
  - Amsterdam: 8 docks placed at the correct price, a boat line between two of them, the water bus travels 4.8 km in 10 minutes;
  - scenario 6: both helicopter lines fly, 11.8 km in 400 s, reaching 82 m altitude.
- Waterways at map edges lead outside the map: the connected-path measurement now counts only roads and rails.

Missing or still assumed:

- A dock on solid ground and a heliport entirely on land: assumed. A dock is placed where at least two pontoon paths connect to a waterway, as close as possible to the cursor.
- The boat stops with its bow 5.8 m past the pontoon centre; on the heliport path, 3 cells/s (engine runway limit): assumed.
- Flight paths are calculated once for each pair of heliports; the engine calculates them at each departure.
- No animated rotor.

### 2026-12-17 - Version 0.6: original interface, menus and loading

The game's interface is written in its own scripts (`metro/scripts`, `metro/ui`). Instead of rewriting it, OpenCiM executes these scripts, using an interpreter for the scripting language and the engine functions they call. A new menu is therefore made as in the game, with a script file.

Read from the engine (`GSystem.dll`):

- Names of functions and members exposed to scripts by the engine (string table): controls, window, sounds, clocks, state machines, files.
- Format of the `.states` state machines (states, transitions, conditions, code), read from the game's three files.
- Constant values, recorded where each name is registered (`gsInitialize`, `registerFunction`): 167 constants, including `ALIGN_*` (top 1, middle 2, bottom 4, left 8, centre 16, right 32), `BLEND_*` (1, 2, 4), `GRIDMODE_*`, `GRID_ITEM_*`, `GRID_VIEW_*`, `GRID_PATH_*`, `MATERIAL_*`, `TRANSPORTLINE_*`. Those already known (metro 7, 8, 9, tram 10, building 20) match.
- Keys: the engine's table of names (`Esc`, `Enter`, `PageUp`, `Numpad0`, `Shift`, `Control`...).
- Display modes: members `width`, `height`, `bits`, `freq`.

Implemented:

- Script interpreter: parsing all game scripts, functions, macros, threads (`thread`, `wait`, `pause`), events, `with`, `@` references, undefined values, `load`, `global`, writable `current` in a `foreach`, UTF-16 files (German).
- Engine library: strings, lists, maths, files (`userdata/` in the user's folder), `expandPattern` (number patterns `%it,d.20`), clocks and dates, sounds and music through the mixer, state machines.
- Controls: display tree, images, clipping, borders, text with the game's bitmap fonts (Windows-1252 for quotes and apostrophes), fades, mouse, keyboard, input fields.
- Rendering in the application: `opencim --original-ui` opens the game's interface directly; the "City > Original interface" menu opens it from OpenCiM. Display modes come from the display itself.
- Working menus: language selection, main menu, new game (tutorial, campaign, sandbox, scenarios), load game, map editor, settings (graphics, audio, controls), achievements, credits, quit.
- Starting a game: loading screen appears (title, image, tip, progress bar) and game scripts (engine, environment, economy, player, interface, game, level) execute.
- Tools: `opencim-cli ui-run` runs the interface without a window and lists what appears; `opencim --original-ui --screenshot` with `--ui-actions` takes a screenshot after clicks.

Checks:

- 93 tests passed (82,241 checks), including scripts (calculations, loops, events, threads, loading, `global`, `current`) and the game's three state machines.
- All 2,134 game scripts parse without errors.
- Screenshots compared with the original: main menu, submenus, sandbox (map list, preview, logos, colours), campaign, scenarios, graphics, controls, achievements, credits, tutorial loading screen. No script errors in the menus.

Missing or still assumed:

- Vehicles, construction tools, secondary cameras, effects and map materials are still placeholder objects (counted by `ui-run`).
- Assumed: transition code runs between state exit and entry; hover does not propagate to parents; keys go to the window, then the active control and its parents; text wraps at the control width; only scrollable areas clip their contents; `PLATFORM` is "windows"; the window retains the size selected in OpenCiM.
- No 3D rendering in menus (main menu trams) or render targets.

### 2026-12-17 - Version 0.6: the city in the original interface

`new_grid` is now a real city: `loadFromFile` loads the map and starts OpenCiM's simulation, the scripts' main view (`MAIN.$camera`) positions the camera, and the application renders the city beneath the game's panels.

Implemented:

- A sandbox game (Amsterdam) completes loading, opens with "PLAY", and the date advances. Toolbars, minimap, money, reputation and lines window appear.
- `getEffectTimer`: the effects clock used by achievements. This was the only error when starting a game.
- README and COMPATIBILITY updated: metro, boats, helicopters and the interpreter were still listed as missing.

### 2026-12-17 - Version 0.6: game time, counters and graphs

When playing through the original interface, the date advanced but the city remained frozen in tests, the cars in 1980 were models from the 1930s and three scripts stopped with errors.

Read from the engine and scripts:

- Game speed: `minimap.script` assigns 0, 1, 4 or 10 to `$grid.timeSpeed`; the city runs when the scene is active (`$scene.enabled`). `presimulate.script` runs it for 125 s during loading (`$scene.tick(1.0)`), without events (`$grid.disableEvents`).
- Model years: `$grid.citizens.modelMask`, set by `game.script` according to the game date. The model is selected according to its weight (`FUN_100ce250`), and redrawn once in 32 at the start of a journey (`FUN_100d18f0`).
- Journey counters (`FUN_100d18f0`): per class, at the time of selection. A citizen "could take a line" as soon as a route exists, regardless of cost; the price is "too high" if the route would have been selected without fares (one ticket per line type).
- Unemployment: share of unemployed citizens among the requested classes.
- Graphs (`FUN_100ab730`, `FUN_100ac4d0`, `FUN_100adb50`): circular buffer, values over 80% of height, scale following values, grid with steps in powers of the number of lines, zero and limits on the left.
- Missing constants, read where each name is registered: `GRID_VISIT_HOME` 1, `GRID_ITEM_SLOPE_1p2` 128, `1p4` 64, `1p8` 32, `1p16` 16, `TRANSPORTLINE_MASK_BUS` 1, `TRAM` 2, `BOAT` 8, `HELICOPTER` 16.

Implemented:

- The city follows selected speed, pause and menus. Cars and pedestrians match the game year.
- Complete graphs panel, counters and unemployment exposed to scripts.

Checks:

- All tests passed, including a new graph test; journey fare verified (18 s).
- Amsterdam game in 1980: company, vehicles, lines, graphs, list and settings panels opened without script errors; economic curve and 1980 cars visually checked.

Missing or still assumed:

- Unemployment and pedestrian models: addressed in the next step.
- Position of the last graph value (on the right): assumed. `automaticUpdate` is not implemented; no game script uses it.
- Script finances (`player.script`) are not yet connected to OpenCiM's passengers and vehicles.

### 2026-12-17 - Version 0.6: jobs, schedules and pedestrians matching the year

The two points to monitor from the previous step.

Read from the engine:

- Employment (`FUN_100ce420`): 32 draws among vacant jobs, accepted with probability 131072 / (131072 + d²), where d is the distance in cells from home. Before each schedule (`FUN_100d18f0`), the job is lost with probability `joblessRate`%; otherwise an unemployed citizen looks for one.
- Daily schedule (`FUN_100cbd50`, `FUN_100cbdf0`): three draws using the probabilities in `setReasonProbability`, duplicates removed. Destinations (`FUN_100ce5d0`): same distance rule, measured from home rather than the current location.

Implemented:

- These rules replace proportions and distances previously measured from saves. `joblessRate` follows OpenCiM's economy.
- Pedestrians use models from the current year, like cars.
- `opencim-cli jobs` compares unemployment in saves with OpenCiM's figures.

Checks:

- The concern over 37% unemployment was unfounded: Amsterdam lacks jobs, and the save gives the same figures (30.6, 53.3, 6.1 and 32.7% by class; OpenCiM 30.6, 53.3, 2.4 and 32.7%).
- All tests passed, including a new pedestrian test; Amsterdam game without script errors.
- Passengers aboard after 600 s, before and after (save): scenario 11, 248 then 353 (438); scenario 8, 40 then 39 (70); scenario 3, 25 then 25 (40). One run each.

Missing or still assumed:

- Class 2 in scenario 8: 16.0% unemployed in the save, 3.7% in OpenCiM. Unexplained.
- The engine changes a citizen's appearance once in 32; OpenCiM changes it on the next journey.
- Each citizen's position in their schedule at startup: assumed.

### 2026-12-17 - Version 0.6: vehicles and lines in the original interface

The game's panels now control OpenCiM's actual stops, lines, vehicles and citizens. The original game scripts handle the accounts.

Read from the engine:

- Building a line (`FUN_10119660`, `FUN_10119980`, `FUN_10119b90`): it starts open, selecting the first stop again closes it, a new stop on a closed line goes where the detour is shortest. Nothing runs on an open line.
- Stops and breakdowns (`FUN_101152a0`): stopping time of 4 to 15 s; a breakdown is drawn while driving and occurs at the next stop, for 60 s unless the script specifies otherwise.
- Patience: 256 to 511 s depending on the citizen, with two moods before departure. Stop mood: `FUN_101110c0`.
- Stop names (`FUN_100c62b0`): surrounding streets, places and building types.
- Transfers (`FUN_1011a200`, `FUN_10119290`): one ticket per transport type. A passenger can change to any leg departing from a nearby stop, except the direct continuation of the leg they are leaving.

Implemented:

- Script objects for lines, vehicles, stops, places and citizens, with their events (boarding, breakdown, repair, mood, arrival, blockage).
- Tools to select, create a stop and add it to a line; stop and vehicle labels, markers on the minimap.
- Vehicle purchase and sale, ticket prices, revenue and breakdown costs go through the game scripts.
- Scripts alongside models are read: they specify the stop type and price.
- Interpreter: `delete .$x` and `echo .$x` were interpreted incorrectly.
- Two journey search bugs fixed: a fare was counted at every transfer, and a passenger could get off and immediately board the same line at the same stop.

Checks:

- All tests passed (106), including seven new ones covering lines, journeys, the interpreter and a complete workflow through the scripts.
- Sandbox, Amsterdam in 1980: 5 stops placed with the mouse, line closed, 2 buses bought and put into service, 236 passengers transported in around 2000 s, money increased, breakdown charged at 56.50. Stop moved, stop removed from line, bus sold, line deleted. No script errors. Some actions directly called panel functions. This test predates the journey corrections.
- Scenarios 1, 8 and 11 started through the menu: their lines and vehicles are present (3 and 5, 3 and 8, 4 and 28), no script errors in about 100 s of gameplay.
- Average passengers aboard between 10 and 15 min, one run, saved figure in parentheses: scenario 1, 20 (20); 3, 17 (40); 8, 47 (70); 9, 84 (33); 10, 27 (28); 11, 333 (438).
- One test threshold changed from "more than 10" to "at least 5" passengers per line in 400 s: one line in scenario 1 carries 10 since the correction.

Missing or still assumed:

- Vehicles do not space themselves along the line: stops always last 4 s, because the desired interval's origin is unknown.
- No one refuses to board at the time because the fare is too high.
- Assumed: 20 s to forget those who left angry, one boarding per second, line attractiveness (average of its vehicles), 15 m range for the stop tool, how an object is selected with the mouse, at most three lines per journey.
- Unexplained differences with saves: scenario 3 too low, scenario 9 too high.
- On screen: minimap marker numbers, line routes on that map, overlapping labels, clipped news text.
- Pedestrians are not yet script objects. Tram stops placed with the mouse: not tried. Demolition: not implemented.

### 2026-12-17 - Performance and graphics settings

Problem: rendering the entire city ran at around 30 frames per second. Measured on a MacBook Pro M1 Pro at 3024 x 1890.

Cause: shadows were redrawn every frame (up to 15 million triangles), and distant objects retained their full models, especially trees.

Read from the engine:

- The second mesh of models is used at a distance (`FUN_100d6ab0`). Small `GRID_ITEM_HIDE_LOD` objects are not rendered there. Thresholds: 300 and 400 m.
- The original camera stops at 310 m and rendering at 600 m: the game never showed the whole city.

Implemented:

- Map shadows retained between frames, redrawn if the camera leaves the area, if the sun rotates by half a degree or if an object disappears. In a top-down view, a single map covers the city. Shadows of moving objects are added on top.
- Simplified models from 300 m, enabled by default as in the original.
- Settings: shadows, antialiasing, filtering, vertical synchronisation, city rendering resolution, simplified models. Available in the View window and the game's Graphics menu, using the same `settings.script` file, and applied immediately.
- `opencim --map MAP --benchmark` measures rendering at five heights; `--graphics` selects settings.
- Interpreter: objects of the same class shared the same key in an array. Only one checkbox at a time appeared checked in the menus.

Time per frame, maximum settings:

| City | 800 m | 1500 m | 3000 m |
|---|---|---|---|
| Amsterdam | 19.8 then 9.3 ms | 23.5 then 10.7 ms | 19.1 then 8.2 ms |
| Vienna 1971 | 27.7 then 9.9 ms | 34.1 then 13.8 ms | 31.1 then 11.3 ms |
| New York 2010 | 23.0 then 10.4 ms | 29.5 then 14.7 ms | 28.1 then 14.7 ms |

Checks:

- All tests passed, including four new ones; one opens the game's Graphics menu, unticks the checkbox and saves.
- Screenshots compared before and after in Vienna: visually identical up close. At a distance, the tint of some houses changes with their simplified model.
- Changing all settings and restoring them produces exactly the same image.

Missing or still assumed:

- Up close (150 m), the gain is small, and nonexistent in New York (7.5 then 7.9 ms).
- Assumed: the 300 m threshold for switching models, applied per object rather than per sector.
- Vehicles and pedestrians no longer cast shadows when those would be only a few pixels wide.
- HDR lighting and saturation in the game's menu: no effect.
- The View window had not been tested with the mouse. Windows and Linux: not tested.

### 2026-12-17 - Version 0.6: building, demolition, underground view, saving

The game's toolbar construction tools work with the mouse, the underground view is rendered, and games can be saved and loaded through the game's menus.

Read from the engine:

- Demolition (`FUN_100fa330`): an object that is part of another (flag `0x2000000`, such as bridge piers) points to its parent, and everything dependent on it is removed with it. Neighbouring paths lose their connection: another piece replaces them, or they are also removed if no piece fits. Slopes become flat at the retained end.
- Correction: the rail price rule noted above ("new piece minus replaced road") came from the alley tool (`FUN_100f3dc0`). Rails go through `FUN_100f83e0` and `FUN_100f5520`: each new piece at its class price, minus the rails it replaces. The road remains beneath the rails, as in saves. Rails therefore no longer return money.
- Underground view (`GRID_VIEW_UNDERGROUND`, `FUN_100e8250`, `FUN_100d6ab0`, `FUN_100d4a50`): only `GRID_ITEM_TUNNEL` objects remain. The ground is excavated in 16 x 16 cell squares where a tunnel passes, with a one-cell margin, down to -0x800 units (-24 m), and earth walls (`earthMaterial`) border the excavated squares.

Implemented:

- Toolbar tools: lay tram rails, ground-level, underground and elevated metro tracks, stations, docks and stops; demolish. Price appears on hover, and what would be demolished or cannot be built is shown in red. While a game dialog waits for a response, the construction plan stays fixed.
- Demolition of buildings (after confirmation, residents and jobs are removed; assumed: residents are rehoused or become unemployed), trees, rails, tracks, stops. A stop used by a line is rejected (not yet tested with the mouse).
- Ground updates beneath construction and demolition.
- Underground rendering: earth, walls, water and objects hidden above excavated squares. No underground shadows (assumed).
- Saving: `writePackage` writes a GS10 archive like the game's; `$grid.saveToFile` writes the map in the original format with built and demolished objects, stop names, lines and their vehicles; rails are children of the road beneath them. The timeline is copied as it was read.
- Loading: `userdata/saves/NAME.gs` is read like the folder `userdata/saves/NAME/` and appears in the saved game list. A save's minimap uses its city's image (`$cityID`).
- Interpreter: `@$variable` on a function variable was a copy; it is now a true reference, even after a wait. This is how the loading dialog returns the selected name. `defined .$membre` is understood. `exportVariablesTo` starts from the object's script (including functions) instead of an empty file (assumed, but otherwise a loaded game loses its scenario functions).

Checks:

- All tests passed (114), including four new ones: archive and map written and read back, `@` reference after a wait, `exportVariablesTo`. The Berlin rail test saves the game, loads it as a game save and verifies that the tram line, its stops and tram return and that the tram still runs.
- Amsterdam in 1980, using the mouse: tree and building demolished and paid for, rails laid and resold (21.50), tram stop created, elevated metro track with its piers, rejected station shown in red with its price, underground view with a tunnel laid.
- Game saved through `saveGameData`, found in "Load game", loaded with OK: date, money, rails, stop and minimap restored, no script errors.

Missing or still assumed:

- Roads cannot yet be built. Boat docks, heliports, successful station placement and right-click rotation: not tested with the mouse.
- On bridges, rails are almost hidden by the deck: probably a material depth offset unknown to the reader.
- The save does not retain traffic, pedestrians or citizens: the city fills up again on loading. Vehicles depart from their last stop. The original game probably could not read these saves because the missing parts of the map are absent.
- The city's timeline is still not applied.
- Minimap: line routes, view outline, marker numbers and data modes are not implemented. Overlapping labels, clipped news text.

### 2026-12-17 - Interface fixes and start of version 0.8

Three issues reported while playing: after changing graphics settings, the "restart" message returned endlessly; animation of the main menu trams did not work; uncertainty about whether cars change across eras.

Read from the game files:

- `main.states`: returning (`back`) from Settings returns to the state it came from. After Graphics, OK, the message, then OK, the "previous" state of Settings was the message itself: every Back reopened it.
- `animation.script`: the menu draws two trams (`menu-tram.object`) in a small 3D scene, through a viewport placed in layer 4 of the background. They therefore pass in front of layers 8 to 4 and behind layers 3 to 1. Their colour is drawn randomly on each pass (`colorize`). Their texture is alpha-tested (all-or-nothing transparency), without a colour mask.
- `game.script`: `updateERA` supplies era models on loading and at each year change. The game itself mixes neighbouring eras: era3 models after 1993, an era3 taxi for retirees in era 2.
- `scenario.script`: `callFunction` asks each part of the scenario (level, city, default rules) for its own function through `getFunction`.

Implemented:

- State history: returning to a state already visited forgets those opened after it. Settings, Back leads to the menu it came from and never back to the message.
- Keys: a handler added while processing a key does not receive that same key. Escape in a game opened the pause menu, whose own Escape immediately closed it: it now stays open.
- Main menu trams: objects and camera in the small scene retain their model, position, orientation and colour. They are rendered when the interface reaches the viewport, over what has already been painted.
- `getFunction` returns only functions in the object's own script. Previously, a script loaded by another script returned those of its parent: scenario completion called `scenarioCompleted` on the wrong object and stopped with an error.
- Campaign: scenario 1 completed (ending forced by script), completion message, then "Finish" loads the screen for scenario 2 (Amsterdam). Single scenarios and campaign start up to the briefing without errors.

Checks:

- All tests passed, including five new ones: restart message then Back in the actual menus, key and handler added during its processing, function called on a script object, `getFunction`, cars from the four eras in Berlin (about 1,200 vehicles each time, different models from era to era, no era1 model in era 4 and vice versa).
- Game in a window, in French: Escape opens the pause menu, Settings, Graphics, HDR lighting unticked, OK, message, OK, back to the menu.
- Main menu screenshots: a green tram close by on the rails, another in the distance behind the traffic light pole.

Missing or still assumed:

- Menu trams: light direction and strength selected by eye (the script only gives colours, 6 a.m. and an intensity of 3). Rendered at screen size instead of into the script's 256 x 128 texture, without the slight blur of the `anim` shader.
- After "Finish", the petition panel is already deleted when its code continues: a harmless script error (`petitionpanel.script:108`).
- Scenario objectives: the functions they query exist, but no scenario has been played to completion without forcing the ending.

### 2026-12-17 - Traffic compared with the engine, free camera

Reported while playing: few cars in New York in sandbox mode in 1980, and a request for a free camera that can be enabled in settings.

Read from the engine (Windows version's `GSystem.dll`) and game scripts:

- `FUN_100d18f0`: when a step's destination is missing or is the place the citizen is already in, `FUN_100cc6c0` ends the step without restarting the 300 to 600 s cycle. The next step is attempted on the next pass, one second later. OpenCiM made the citizen wait a whole cycle: fixed.
- `FUN_100cbdf0` and `FUN_100cbd50`: the daily schedule (three reasons, work with its optional mission, then home) already matches OpenCiM's.
- `FUN_100ce250`: the car is drawn with probability `carMultiplier`, then among models of the era, which include a "no car" entry with weight 72. OpenCiM arrives at the same product.
- `economy.script`: `carMultiplier` decreases with city size, `9000 / (n - 1300) + 0.24` above 18,000 residents, multiplied by the game's "private cars" setting. In New York (32,118 residents), it is 0.53 times that setting. At 80%, the normal value, around 3,000 drivers: the original game's city also has few cars for its size.
- `sandbox.script` and `difficulty.script`: in sandbox mode, the "Custom" difficulty has a private car slider from 20 to 100% (60, 80 and 100% for Easy, Normal and Hard).
- `FUN_100d18f0`, end: for visits of type 3 to 5 to a building with opening hours (`+0x3c0`), waiting follows those hours (at least 10 s). OpenCiM does not implement this yet; few buildings have them.
- `ui.script`: the original camera rotates in 45-degree steps and its tilt follows the zoom (`0.6 + zoom x 0.0017`). The game has a screenshot mode with free tilt, and a flying camera left commented out.

Implemented:

- Citizens: a step without a destination no longer causes a whole cycle of waiting. After 10 minutes: scenario 1, 795 cars compared with 762 previously; scenario 7, 659 compared with 645; New York, 873.
- Free camera, "Free camera (right click)" checkbox in Settings, Controls, Camera tab, saved in `settings.script` (`$freeCamera`), disabled by default. It is written in the game's language and added to `ui.script` on loading, like OpenCiM's graphics settings: holding the right mouse button allows the mouse to rotate the view to any angle and tilt it; the up and down arrows also tilt it; zoom no longer changes tilt. Rotation keys still rotate by 45 degrees. Unticking the checkbox returns to the nearest original direction.

Checks:

- All tests passed, including a new one: the checkbox in the Controls menu writes `$freeCamera = true;` and `ui.script` receives the free camera.
- Game in a window in Helsinki: free camera enabled, dragging with the right mouse button rotates the view by a quarter turn and makes it almost vertical.

Missing or still assumed:

- The difference with car counts in saves remains unexplained (scenario 1: 1,019 in the save, 795 in OpenCiM).
- Free camera mouse sensitivity selected by eye.

### 2026-12-18 - Version 0.6: secondary view, minimap, selection

While playing: headquarters, lines and schedule panels appear correctly; the bottom-right view remained black and the minimap had neither view outline nor line routes. Clicking a building selected nothing.

Read from the game scripts:

- Roads: `editor.script` is the only script offering tools for roads, alleys, bridges and tunnels. During a game (`game.script`), the construction toolbar offers only stops, rails, metro, docks and heliports. Roads therefore belong with the map editor in version 0.8.
- `secondaryview.script`: a floating camera (`new_floatingCamera`) follows the selected object, at 200 m, tilted by 1 radian and rotated by 0.2, with a narrow field of view (4 to 7 degrees for a vehicle, depending on size for a building). Its viewport renders into a 512 x 256 target (`new_textureTarget`), displayed through `viewport.shader`: colour x green mask + 0.227 x blue mask, opacity from red mask. Without a target, the almost black image `empty-viewport.dds` is shown.
- `player.script`, `game.script`: nothing sets the tool at the beginning of the game, while the "?" button (selection) is the default tool: the engine player starts in selection mode (1).
- `minimap.script`: `new_mapViewport` shows the main view, `new_mapRoute` the route of a selected line. `route.vertex` gives the route the colour of the line's path (`pathMaterial.diffuse`, blue for bus, red for tram, green for metro...) and makes it flash: opacity x (0.5 + 0.5 sin(6t)).
- `sandbox.scenario`: the "Save The Children" mission uses a character's portraits (`citizens.getCharacter`).
- Map labels: blocks always begin on a 4-byte boundary; label reading was correct. The scenario 1 map has none: its stops have no names and the game only searches for names (`findNames`) when building a stop.

Implemented:

- Render targets: `new_textureTarget` provides an image filled by the viewport receiving it through `addEffect`. The city is rendered from that viewport's camera, in the bottom-left corner, as in the engine.
- Interface rendering applies the `viewport.shader` mask: rounded corners and darkened strip under the quick information, including for the empty image.
- Script cameras: position relative to the tracked target, distance, orientation, field of view and view distance, read as for the main camera.
- Selection active from the start of the game: clicking a building or vehicle shows it in the secondary view, with an arrow above it and a pin on the minimap.
- Minimap: outline of the ground seen by the main view (corners pointing into the sky use ground at height 0, assumed); selected line route along its paths, flashing in its own colour.
- `citizens.getCharacter(type)` returns a character model of that type from the current years, with its portraits.

Checks:

- All tests passed, including a new one: sandbox game in Helsinki, selection tool active at startup, click on a building, secondary view lit up, character portraits, view outline on the minimap, no script errors.
- Screenshots in French: a Helsinki building filmed in the secondary view; "Berlin Foundations", line 2 selected: its blue route on the minimap along its seven stops, and the view outline.

Missing or still assumed:

- Secondary view: shadows are those of the main view, bloom effect not implemented. Pedestrians cannot yet be selected.
- Minimap: data modes (density, etc.) still show the map image. The view outline colour (white) is assumed.
- Docks and heliports: not yet built using the mouse.

### 2026-12-18 - Version 0.6 completed: minimap modes, docks, heliports, panels

Read from the engine (`GSystem.dll`) and game scripts:

- `renderMap`: the engine renders the minimap at 256 x 256 pixels regardless of requested size. `FUN_100b6240` counts what each pixel covers (ground, fields, water, paved yards, trees over 5 x 5 cells, buildings, paths, line routes), `FUN_100b71f0` colours it, with noise drawn from the C library's generator starting at 0.
- Data modes (`GRID_VIEW_*`): `FUN_100eafd0` gives each building or path a value from 0 to 255 (housing, jobs, shops, leisure, administration, traffic, coverage, popularity), `FUN_100e7c90` colours it from red through yellow to green, `FUN_100ec350` applies that colour to the main view at quarter opacity.
- Popularity (`FUN_100d18f0`): each building counts trips departing from it, by public transport and otherwise. The 16th public transport trip gives it maximum popularity (15), the 16th other trip sets it according to the share of public transport trips; both counters reset.
- `preventVisitors` (`FUN_100e8610`): a building can refuse certain citizen types as visitors, one bit each.

Implemented:

- Minimap rendered like the engine, with data modes that also colour the main view.
- Building popularity and refused visitors according to the engine.
- Docks and heliports can be placed with the mouse from the construction toolbar.
- Panels checked during gameplay (Helsinki sandbox and scenario 1): headquarters and budget, lines, graphs, schedule. Scenario 1 stops have no names, as in its data; the eye at the top of the lines panel is the button that shows or hides all lines, as in the game.

Checks:

- All tests passed, including two new ones: dock and heliport placed with the mouse during a game; minimap in housing mode, coloured from red to green, and main view coloured and rendered.

Missing or still assumed:

- Traffic mode: the engine counts traffic passing along each path, OpenCiM uses cars present in its cells (assumed).

### 2026-12-18 - Version 0.8: scenario markers and city growth

Finding: several scenario objectives look for a location by its label (`findItem("$college")`) and do not start if it is missing. Ten of these labels did not exist in the maps: they arrive through the city's timeline (`.timeline`), which the game applies at startup and each day of the game.

Read from the engine and game scripts:

- `findItem` (`FUN_100b9e80`): with an object type, the first object of that type; with a string, the object bearing that label; with an additional position, only within 1 m.
- `getRandomItem` (`FUN_100b6060`): with a type, a randomly selected cell in the object grid and the first object of that type in it (at most 4096 attempts); with four arguments, a building whose housing, jobs or visitor capacity for a citizen type fall within the range.
- `setClusterData` (`FUN_100ce8d0`): an image of the map, one pixel per cell, of which the engine retains the first channel. Choice of a job (`FUN_100ce420`) and visit destination (`FUN_100ce5d0`) requires the same value at home and at the selected location. In scenario 4, the image traces the Berlin Wall: 1,023 of its 1,130 pieces lie on the boundary.
- `ignoreCitizens`: on the next load, the map's citizen, car and pedestrian blocks are skipped.
- Labels: 7 scenario maps have a `0x07020300` block, one null-terminated label per object, without padding. It had been thought that there were fewer labels than objects.
- Timeline (`.timeline`): list of days since 1 January 1920, each with groups of actions: add an object, add it attached to another, remove it, terrain brush stroke, water, label (Latin-1 or UTF-8), flags. `FUN_10105560` (`applyChanges`) applies each day's groups from last to first, and each group's actions from last to first. Each action's functions were found through their table: addition `FUN_10105a50`, removal `FUN_10103b30`, terrain `FUN_10101800`, water `FUN_10101020`, label `FUN_10103fc0`, flags `FUN_101041e0`. With a third argument (182 days), the engine also marks what will change and, with a fourth, returns where these projects affect the player's network: `game.script` announces this as an urban planning conflict, and `forcedDemolish` follows on the appropriate day.
- `level.script` applies the timeline from the saved date through the day before the start; `game.script` applies it each day (`onDay`); `main.script` saves it with the game.

Implemented:

- `findItem` and `getRandomItem` according to the engine, including editor markers (objects that are never shown).
- Citizen groups (`setClusterData`): jobs and visits remain in the home's group.
- Reading the `0x07020300` label block.
- Timeline format read and documented (`docs/formats/timeline.md`). Command `opencim-cli timeline [MAP] [YEAR]`.
- At the start of a game, the city loads as it exists on that date.
- During gameplay, every new day is applied to the city: additions are placed like player constructions, without payment (roads and rails can be used, buildings are visible); removals are demolished as with the bulldozer, including any player stops there, with the `forcedDemolish` event; new labels serve objectives and are retained in saves. Conflicts over the next 182 days are reported once each.

Checks:

- All tests passed (124, 81,691 checks), including one new and one extended test:
  - the 280 markers sought by the 20 scenarios exist; 10 arrive through the timeline during gameplay and remain in a saved game;
  - in the 12 scenarios launched through menus, all 194 tasks start, and the 173 that become objectives are checked over 30 seconds of gameplay, without any script errors.
- Timeline counts applied during gameplay match those applied on loading: scenario 9, around 2,000 missing removals in both cases, almost all trees since redrawn on the map.
- Scenario 1 played by advancing the date to 30 April 1924: 27 objects added and 5 removed that day.

Missing or still assumed:

- During gameplay: terrain brush strokes, water and object flags are not applied; new buildings have no residents or jobs until the game is reloaded; player-laid rails on removed roads remain.
- Removing an object removes those attached to it (assumed). Urban planning conflicts consider only removals (assumed).
- `getRandomItem` with a type: each object has an equal chance here; the engine draws a cell.
- `$golfCourse` (scenario 2) does not exist in any map or timeline: the script skips the task, as in the game.
- No objective has yet been achieved through actual gameplay.
- `ui.script:473` errors ("passengerCount" of a null stop) in the scenario 1 window, already present before this work.

### 2026-12-18 - Remastered lighting and Collection DLC compatibility

- Added the Remastered settings for the free camera, day/night cycle, seasons and dynamic weather. Streetlamp illumination is evaluated in world space from the placed models, and window and vehicle lighting prefers the original illumination textures where available. Older car materials use the original era palettes, with inferred paint masks only where appropriate.
- Corrected the starting vehicle era of timeline-expanded cities. Berlin in 1960 started with 506 moving cars and 648 parked cars in a dedicated simulation test.
- The installation now contains 22 archives and 20,698 readable files, including the Collection DLCs. All 3,253 scripts parsed successfully.
- Paris, London, St Petersburg, Tokyo and Ulm have regional climate profiles and seasonal solar angles. Tokyo's original night materials use their authored illumination maps; daytime glass is adjusted by the same mechanism as New York. Japanese kei cars and SUVs use their declared colour palettes.
- The five vehicle packs supply 25 registered vehicle types; all of their units were checked. Land vehicles without a native illumination atlas use a conservative lens and passenger-side window approximation, leaving the driver's windscreen dark. Native maps remain authoritative, including for boats and helicopters.
- All 19 additional sandbox and scenario maps loaded without missing meshes or object names and rendered at noon and 23:00 (38 captures). All five sandbox starts through the original interface completed without script errors. Additional city and vehicle previews rendered successfully, including all 25 main vehicle models at both hours. Lighting remains approximate for assets without authored night textures; individual DLC scenario objectives and station pack placement were not tested in this pass.

### 2026-12-18 - Realistic capacities, boarding by every door, built-in content

- Remastered menu, "Game" section, from the next city loaded (FR, EN, DE, ES):
  - Realistic vehicle capacities (`src/game/VehicleCapacity.cpp`), OpenCiM's own rule: the floor of each unit (length from its front and rear offsets, or the mesh for boats; width from the mesh, without the mirrors) times the places per m2 that operators plan for: 2.8 for a bus or trolleybus, 3.5 for a double-decker (mesh higher than 3.8 m), 2.9 for a tram or monorail, 3.2 for a metro, 1.6 of deck for a boat. Helicopters keep the original's seats, already real ones. A Routemaster holds 63 (64 seated in reality), a 12 m bus 83, the Citadis 205, four cars of the Berlin A-I 388.
  - Boarding through every door: the doors of a vehicle are its `doorR0-enter`, `doorR1-exit`... paths, each counted once; with the option, as many people get on (and off) at a time as the units have doors. Without it, one at a time as before.
  - `opencim-cli vehicles MAP` lists every vehicle on sale: units, length, mesh size, places, realistic places, doors.
- Built-in content: the project's `content/` folder is mounted on every game after the add-ons, laid out as the game's `addons` folder. It holds Line Statistics Plus 5.7 (with a new French translation, beside its English and Japanese), Mainline-station, metro-mainline and terminalcovers (CiMx birthday pack), Rychu skyscrapers, the Buildings pack and Besuchermagnet. Their objects are in every map's catalogue; the stations and buildings are map editor objects, as in the original.
- What the engine needed for them, found from how they worked in the original:
  - An add-on archive without a location chunk mounts in `addons/<name>/`.
  - An archive whose data chunk is declared short (Line Statistics Plus, 16 bytes) is read when its entries stay in the root.
  - A plain `load file` puts the script's threads in no group, not in the loader's: `loading.script` pauses "loading" after each script, and Line Statistics Plus waits with `skip_frame` for the desktop.
  - `load ($path)` with parentheses is the operator; `extractFileDir`; the `scriptFilename` of an object type.
  - Only the `scripts` folder at the top of each add-on is read, as `addons.script` does (the game's add-ons have no other).

Checks:

- New tests: realistic capacities of known vehicles and doors of the vehicle types; add-on archives without a folder and the content folder; top add-on scripts only. They pass.
- The Remastered menu shows, checks and saves both options in French without a script error.
- A Helsinki sandbox in French: every add-on loads without a script error, the Line Statistics Plus button shows in the side bar and its panel opens as "STATISTIQUES DES LIGNES"; its texts are found in Japanese and English too. The magnet, Rychu tower and Mainline City Station objects exist in the game.
- 3,426 scripts, 3,425 parsed: the one failure is `metro-mainline/station-platform-b.script` (a missing `;` after `echo`), which no script uses.
- Full suite: 132 of 135 passed (86,637 checks). Three failures, already there before this work: the saved company accounts (21 companies with the Collection, stop upkeep equal in 17, the test allows 3 differences), the free camera test that looks for its box in the Controls menu (it moved to Remastered), and the dock placement test.

Missing or still assumed:

- The realistic places per m2 are OpenCiM's choice; the original has no such rule.
- The stations and buildings can be placed only once the map editor exists; maps that use them already show them.
- Next: Tokyo's monorail in the simulation, then the Combined Mod's behaviour in the engine (monorail in every map, trams in Tokyo): done in the next entry.

### 2026-12-18 - Tokyo's monorail, in every city beside the trams

- The monorail is built and runs, by the Tokyo add-on's own rules (docs/formats/grid.md, "Tokyo's monorail"):
  - Objects have their `this.variation`, and track children their `type | (variation << 16)`. Elevated tracks of variation 1 are a kind of their own (`MetroLayout::Kind::Mono`): their own models, laid as elevated tracks, never joined to the metro's.
  - The build tool keeps the variation in `$player.toolType`, as `toolbar.script` does: `selectTool(GRIDMODE_LAY_TRACK, GRIDMETRO_ELEVATED, 1)` lays monorail track.
  - The station and the passing place (`GRID_ITEM_SMALL_TRAM`, variation 1) bring their track ends, platforms, stairs and pillars. Their lanes are tram lanes; the platforms are the stops.
  - The trains (`$type 6`) are tram-line vehicles, as Tokyo's `game.script` makes them.
  - The station's lanes flag the same stretch both ways (`GRID_PATH_STOP | GRID_PATH_FIND_ALTERNATIVE`, then `GRID_PATH_ALTERNATIVE_STOP`) and the dead ends have no lanes: the trains turn round at the platform.
- After the Combined Mod 1.3, rewritten as OpenCiM content (`content/tokyo`, used only when Tokyo is installed, see its `patch.txt`):
  - The monorail (tracks, station, passing place, both trains) in every city, with a tab of its own in the build menu beside the trams. Monorail trains and trams are both tram lines, as with the mod.
  - Trams in Tokyo: the default cities' tracks, stops and seven trams, from an extra envset in Tokyo's location.
  - Tokyo's buildings and props in every catalogue, renamed `tokyo_*` so that they never replace a city's own (the railway station, whose parts would clash, is left out).
  - Tokyo's night lights on the vehicles, its ambience, music and lorry stay in Tokyo (the mod had them everywhere); the news texts keep the trams' wording.
  - A content folder with a `patch.txt` is left out when the add-on of its name is not installed.

Checks:

- New tests: the monorail, trams and renamed buildings are in the catalogues of Helsinki and Tokyo; on Tokyo 2004-2008, metro viaducts never take monorail pieces, two monorail stations joined by a monorail track carry a line whose train runs 8.5 km in ten minutes and carries its first passengers. They pass.
- French sandboxes, without a script error: in Helsinki the build menu has six tabs, the monorail's with its three buttons, and trams and monorail trains are both type 1; in Tokyo the tram tab (four buttons) and the monorail tab stand side by side, Tokyo's music plays, and the track button sets the variation 1.
- 3,427 scripts, 3,426 parsed (the same unused metro-mainline script fails).
- Full suite: 134 of 137 passed (86,790 checks); the same three failures as before.

Missing or still assumed:

- Where a train stands at the platform is assumed; so is the turn at the station. (Speed: see the next entry.)
- The mod's heliport on buildings is an editor change and is not taken.

### 2026-12-18 - Monorail speed, draw distance, shadows, realistic city

- Monorail speed, from the engine: the speed limit of a lane (`FUN_100ebb20` in `GSystem.dll`) depends only on its path flags: 8 cells/s on a large road, 10 on an express road, a train track or a metro track, 3 on a runway (6 without traffic), 6 on everything else, tram tracks included. The monorail's lanes are tram lanes, so its trains run at 6 cells/s times their `speed`: mono-01 (0.92) about 60 km/h, mono-02 (1.0) about 65 km/h. OpenCiM had given them the metro's 10; now 6 (docs/formats/grid.md, "Tokyo's monorail").
- Draw distance of vehicles and pedestrians: a new setting in the game's Graphics menu (middle column, FR, EN, DE, ES) and OpenCiM's own window, `$agentDistance` in `settings.script`, 100 % (the original's) to 400 % in steps of 25. The renderer divides the smallest size an agent is drawn at by it, shadows included; in the overview the agents' share of that size is lower than before.
- Shadows: the shadow map is redrawn as soon as the sun has turned by a tenth of a degree (it waited for about half a degree, so shadows jumped). At night the moon stands opposite the sun and moves with it, instead of a fixed light.
- Realistic city, an option of the Remastered menu ("Game" section, from the next city loaded, FR, EN, DE, ES), OpenCiM's own rule (`src/game/RealisticCity.h`, docs/formats/grid.md, "How citizens behave"):
  - Each building holds its floor area (mesh footprint times 85 %, times storeys of 3.3 m) divided by the room of a place: 45 m2 a home (35 a hotel bed), 45 m2 a blue collar job, 18 white collar, 15 business, 10 a school place, 30 others. One factor per building, never below 1, keeps the original's mix; visitor places and work trips follow.
  - The saved population of the city is scaled by the same ratio.
  - The size shrink of `carMultiplier` (`economy.script`: smaller for bigger cities) is divided out: the share of drivers is the city's `privateCars`.
  - Walks of up to 800 m are shown (250 m otherwise), so many more people are on the pavements.
  - To keep the larger city fast: route searches reuse their arrays, the car search is weighted (A* weight 2), long walks are searched with a weight of 1.5, a detour limit and a budget, a route kept while the road is full is not searched again, and a car search is skipped when walking always wins.
  - `opencim-cli simulate MAP SEC realistic` prints homes, jobs, load time and the work per simulated second.

Checks:

- Helsinki: 10,286 homes become 32,881, 8,796 jobs 68,518; after the simulation settles, 6,023 drivers, 1,159 cars on the road and 2,409 people on foot (349 cars before). 21 ms of work per simulated second, loaded in 1.7 s. The normal city went from 5.3 to 3.0 ms per simulated second with the faster searches.
- Tokyo 2004-2008: 42,000 homes become 143,941, 89,447 jobs 524,103; 6,326 cars on the road and 7,537 on foot (794 and 1,257 before). 192 ms per simulated second (568 before the faster searches), loaded in 13.2 s.
- New tests: the floor area and places of a building; `$agentDistance` is read and written. They pass.
- French menus without a script error: the Graphics menu shows the new slider beside the others without overlap; the Remastered menu shows and saves the realistic city. A Helsinki sandbox with it loads (32,881 homes in 1920, 39,689 in 1980) without a script error.
- Full suite: 135 of 138 passed (87,760 checks); the same three failures as before (company accounts, the free camera box, dock placement). The monorail line test still passes at the engine's speed.

Missing or still assumed:

- The m2 per place, the storey height and the built share are OpenCiM's choice; the original has no such rule.
- The 800 m walk, the route weights 2 and 1.5 and the search budget are OpenCiM's.
- Where a monorail train stops at its platform is still assumed.
- Realistic Tokyo needs about a fifth of a second of work per simulated second: playable at normal speed, slow at the highest.

### 2026-12-18 - Buildings measured on their geometry, General settings, saving checked

- Realistic city, corrected after looking at the buildings in the game: the first measure took the bounding box of the whole mesh. Seen in screenshots of Helsinki, that box is the lot: a detached house (`detached02`, a house of about 9 x 8 m with an attic) counted its garden, sandbox and kennel and became three storeys of 15 x 18 m (15 people instead of 6); the church counted its 66 m tower as 19 storeys (965 jobs); a warehouse hall of 12.5 m counted 3 floors and its container yard.
  - Now the floor is measured on the geometry (`RealisticCity::floorArea`): the top of the mesh over each square metre, where it stands at least 2.5 m high, in storeys of 3.3 m there (an attic counts where it is high enough). Gardens, yards, forecourts and low props stay out.
  - Halls have one floor however high they are: buildings without homes of the categories industry, harbour, railway, airport, farm, armybase, leisure, park and market.
  - 85 % of the floor is usable (walls, stairs), then the same m2 per place as before.
  - Results in Helsinki: the detached house keeps its 6 (122 m2 built, 2 storeys on average), `blockhouse03` (6 storeys, 286 m2 built) 9 to 36 people, `tenement02` 31 to 38, the church 25 to 35 jobs, the hospital 120 to 664, a hotel 40 to 112 beds.
  - `opencim-cli buildings MAP` lists each building of a map: lot, mesh size, storeys, built and usable floor, original and realistic places by kind.
- Settings menu redone: the Remastered menu becomes GENERAL (GÉNÉRAL, ALLGEMEIN), the first button of the settings, in three sections with the game's header font: Interface (language, free camera), World (day and night, length of a day, seasons, weather), Simulation, from the next city loaded (realistic capacities, boarding by every door, services traffic, realistic city). FR, EN, DE, ES. The saved settings keep their names.

Checks:

- Helsinki realistic: 10,286 homes become 17,643 (32,881 with the old measure), 8,796 jobs 18,914; after 180 s, 746 cars on the road and 1,725 people on foot; 10 ms of work per simulated second (21 before), ready in 1.0 s. Tokyo 2004-2008: 42,000 homes become 93,795, 89,447 jobs 252,494; about 100 ms per simulated second (192 before), ready in 8.4 s.
- Screenshot of the GENERAL menu in French: the three sections stand apart, nothing overlaps, no script error. The settings list GÉNÉRAL, GRAPHISMES, AUDIO, COMMANDES, RETOUR.
- Saving and loading in the French interface with the realistic city on: a Helsinki sandbox saved as `essai2` (833 KB archive), found in "Charger une partie" (with the real date of the save, as the original shows it), loaded with OK: same game date, same 29,385 objects, same 21,005 homes (the population is computed again from the homes and never compounds), no script error.
- Tests: the floor of a mesh (garden at the ground, roof at 16.5 m, as a building and as a hall); the menu tests now open GENERAL. The free camera test, which failed since the box left the Controls menu, passes again.
- Full suite: 136 of 138 passed (87,762 checks). Two failures remain, both there before: the saved company accounts and the dock placement test.

Missing or still assumed:

- The hall categories, the 2.5 m threshold and the storey height are OpenCiM's choice.
- Japanese shows as "???" in the language list: the game's font has no such glyphs.
- A save keeps the date, money, what was built, lines and vehicles, not the traffic, pedestrians and trips in progress: the city fills up again on loading (as noted when saving was added).

### 2026-12-18 - Study: time of day, week, holidays, Eiffel Tower lights

Asked: traffic that follows the hour, weekdays, weekends and holidays; the weekday shown in the date; the Eiffel Tower sparkling at night; whether days should be slower.

Read from the game and the engine:

- At normal speed `mainClock.speed = 10000`: a game day lasts 8.64 s, a month 4.4 min. Vehicles and people move in real time. A citizen sets out again every 300 to 600 s, that is every 35 to 70 game days.
- The original has no time of day: its light never changes, and the only cycle in the citizens' rules is `addVisitPlaces(kind, count, open, period)`, read in `FUN_100d18f0` and `FUN_100ce5d0`. It counts in game days (units of 8.64 s): a theatre plays 10 days in 50, a stadium 10 in 60, the church 15 in 45, each at its own phase. Corrected in docs/formats/grid.md (it was noted as opening hours).
- The weekday is known to the original: `$map_date_weekdays` in every language, shown in the tooltip of the date (`minimap.script`, weekday `(date + 5) % 7`).
- OpenCiM's day and night cycle runs on its own clock (24 real minutes a day by default): meanwhile the calendar moves about 167 days.
- The Eiffel Tower (`addons/paris/buildings/eiffel-tower`) has a colour, specular and normal map, no night map or light of its own; Paris has no night in the original.

Conclusion: hours, weekdays and holidays only make sense if the calendar and the day and night cycle are one clock. Proposed as an option, waiting for the user's choice; nothing is built yet.

### 2026-12-18 - Realistic time, opening days, Eiffel Tower lights

Built as proposed in the study above, after the user's go.

- **Realistic time** (Settings, General, Simulation; sandbox only, from the next game; off by default, the original's time otherwise). The date and the day and night cycle become one clock: a day lasts the "length of a day" of the World section (24 min by default). The game clock is slowed by `timeScale` (`86400 / length / 10000`, 0.006 at 24 min); the speed buttons still multiply it.
  - Date at the bottom: weekday, day, month, year and hour ("Mar. 1 Janvier 1980", "08:42"), in French, English, German and Spanish; the tooltip adds the holiday ("Jour de l'An").
  - Calendar (`src/game/Calendar.h`): weekday as the game counts it; public holidays of each region with the years they existed (Finland, Germany, Austria, Netherlands, England, France, Russia and the Soviet Union, Japan, the United States, a common set elsewhere; Easter computed); Saturday still a working day before the five-day week; Saturday and Christmas Eve shops closing at 14; Sunday shopping only in the United States, Japan, England from 1994 and Russia from 1992; school holidays; Christmas shopping in December, Black Friday, New Year's Eve.
  - Citizens (`Citizens::planDay`, `onTime`, `stay`): the original's reasons and proportions are kept, then ordered over a day: work on working days (a share of each class works on days off), school for pupils, then errands, shops and going out. Work starts between 6 and 9 h by class with a personal spread; offices 8 to 15:30, shops 9 h to closing, going out 10 to 23 h (after 17:30 for workers). Nobody sets out between midnight and 5:30; each one sleeps until a personal hour between 5:30 and 9.
  - Accounts keep the original's pace: `player.script` (money, loans, wear, monthly history) and `annualreport.script` are served with `onMonth`/`onYear` renamed `onAccountsMonth`/`onAccountsYear`, which the clock fires every 30.44 original days (4.4 min at normal speed). Without the option they fire with the calendar as before.
  - The light of the day and night cycle and the share of lit windows follow the clock's hour and the kind of day.
  - `opencim-cli rhythm MAP [YYYY-MM-DD] [MINUTES]` simulates a day and prints traffic hour by hour.
- **Opening days** (both modes): `addVisitPlaces(kind, count, open, period)` read from the objects (`FUN_100e8500`); a building takes visitors only while `(date + x + z) % period < open` and a visit lasts to the end of that window (`FUN_100ce5d0`, `FUN_100d18f0`): a theatre plays 10 days in 50, a stadium 10 in 60, the church 15 in 45.
- **Eiffel Tower at night** (with the day and night cycle, lit from 17 h to 1 h): floodlights from 1937, golden lighting of the iron from 1985, the summit beacon (four beams turning once a minute) from 1999, and from 2000 the sparkle during the first five minutes of each hour. Only the tower itself is lit, not the ground around it.

Checks:

- General menu in French: the "Temps réaliste" box sits under the realistic city, nothing overlaps.
- Helsinki sandbox with realistic time: log "realistic time, a day lasts 24 min", clock scale 0.006, the bottom bar shows "Mar. 1 Janvier 1980" and the hour without overlap (1 January 1980 was a Tuesday), dark at 08:42 as a January morning in Helsinki is; holiday "Jour de l'An" in the tooltip; no script error. A scenario keeps the original clock (the option is read only for the sandbox).
- Accounts in a realistic Helsinki sandbox: the monthly history of `player.script` goes from 0 to 1 entry within 290 s of play (one every 263 s expected) while the calendar stays on the same day (1 January, 13:26): money and wear keep the original's monthly pace.
- `rhythm` on Helsinki, Tuesday 15 January 1980, 24 min a day, car departures per hour: 110 at 5-6 h, 466 at 7-8 h (morning peak), 150 to 200 through the day, 549 at 18-19 h and 716 at 19-20 h, 85 at 1-2 h, 42 at 3-4 h. People on foot: 2,134 departures at 7-8 h, 3,400 to 3,900 in the evening, under 200 at night.
- Eiffel Tower on `paris03` at 23:00: golden iron, summit light and sparkle; the ground stays dark.
- Tests: the calendar (weekdays, holidays and their years in several countries, Easter, Saturdays, Christmas shopping); a fix so that a grid without a game clock (as in the script tests) does not read one.
- Full suite: 137 of 139 passed (90,270 checks). The two failures were there before: the saved company accounts and the dock placement test.

Missing or still assumed:

- Schedule hours, the shares working on days off or going out after work, the length of a stay and the window profile are OpenCiM's: the original has no time of day.
- Vehicles and people still move in real time while one second is a game minute: a trip across town takes hours of game time, so the evening peak is stronger than the morning one and jams last into the night. Lowering the after-work shares did not change this.
- The holiday tables and the five-day week years are taken from general knowledge, not from the game.
- The Eiffel Tower years (1937, 1985, 1999, 2000) follow its history; the beacon has no visible beam cone.
- The annual report's title shows the calendar year, which can repeat when an accounts year is shorter than a calendar year at slow days. The new-vehicle news of `game.script` still runs on calendar days.

### 2026-12-18 - Smoother walk, frame measure

Reported: people walk oddly, as if they froze, not smoothly; and whether they could be clicked before.

- Measured first (`opencim-cli frames MAP SEC [realistic]`, new: the simulation's work at 60 frames a second, the share of walkers who did not move in a frame and of those waiting at the kerb). Helsinki realistic: 0.3 ms a frame, worst 6.8 ms, no frame over 16 ms; 0.4 % of the walkers still in a frame, 0.1 % at the kerb. Without the option 0.13 ms. The walkers move every frame: the simulation is not the cause.
- Cause: the walk was baked as 12 still poses a step (about 11 a second for a 1.1 s cycle) while the body glides every frame, so the legs jumped from pose to pose. The engine poses its skeleton every frame. Now 30 poses a step (about 27 a second).
- Cost, Helsinki at 1440 x 900 after 60 s: median 7.7 to 9.0 ms a frame at every height, as before (5.6 to 10.0 ms); at 150 m 269 draw calls instead of 237.
- Clicking people and private cars: never done in OpenCiM (lines' vehicles, stops and buildings can be clicked). In the original, the query tool on a walker or a car opens the secondary view on the citizen (`secondaryview.script`, `citizentarget.script`): portrait, name, group, home, occupation, workplace, car, origin, destination, way of travel, pins on the map, camera following them, saving a customer profile. Not built yet.
- Tests: the pedestrian and walk tests pass.

### 2026-12-18 - Version 0.9 begins: people and cars can be clicked, realistic trips

New version 0.9, "Living city" (ROADMAP.md): the citizens as the player sees and follows them.

- **Clicking people and cars**, as in the original: with the query tool, a walker or a car on the road opens the secondary view on its citizen. The game's own scripts do the rest (`secondaryview.script`, `citizentarget.script`, `bubbletarget.script`, `profiles.script`): portrait, name, group, home, occupation, workplace, car, origin, destination, way of travel, pins on the map, the camera following the person, saving a customer profile.
  - New objects for the scripts: `GridCar` (a citizen's car on the road, `isVehicle`, `getCitizen`, `getID`, `getModel`) and `GridCharacter` (someone walking, `isCharacter`, `getCitizen`, `getID`, `getModel`); passers-by have no citizen and show their model only. Each walk has a number of its own (`Pedestrians::Person::serial`) so that its object stays the same while it lasts.
  - `citizen.getCharacter()` and `getVehicle()` now give the walk and the car; the citizens the scripts hold hear `onSpawnCharacter`, `onSpawnVehicle` and `onIdle` when what carries them changes; a car or a walk ends with `onDestroy`, and the camera lets it go.
  - The pointer picks the closest thing on the screen among the lines' vehicles, the cars, the walkers and the stops (OpenCiM's own way, as before; the engine asks its renderer).
- **Realistic time, trips** (OpenCiM's option only; the original's time is unchanged): a second of play is about a minute of the day while vehicles move in real time, so a jam lasted hours.
  - A trip is seen for at most an hour and a half of the day (2 min 15 s at 24 min a day), then ends at once, as the original ends the walks it does not show; a driver standing a minute of play leaves the car (150 s otherwise, as before).
  - People leave for work a quarter of an hour plus their trip ahead of the start: a straight line 30 % longer, at 1.5 m/s on foot, 9 by car, 7 by line (assumed paces).
  - Shifts end within an hour either side of their length; workers go out between 18 and 22 h.

Checks:

- `rhythm` on Helsinki, Tuesday 15 January 1980, 24 min a day: cars on the road at 3-4 h 12 (744 before), standing at night 0 (353 to 622 before); car departures 483 at 7-8 h, 192 at 8-9 h, 120 to 170 in the morning, rising from 13 h to 614 at 18-19 h and 693 at 19-20 h, 56 at 2-3 h. The evening stays busier than the morning: going home, the shops and going out add up.
- In a Helsinki sandbox through the game's scripts: a walker selected shows "Simo Sointu", on foot, home "Immeuble d'appartements"; a driver "Mika Miekkasalmi", hatchback, works at the hospital; no script error.
- New test: in a sandbox, the query tool and real mouse clicks on a walker and on a car on the screen; the secondary view takes their citizen (name, home, car), follows the car as it drives; no script error.
- Full suite: 139 of 141 passed (90,317 checks). The two failures were there before: the saved company accounts and the dock placement test.

Missing or still assumed:

- The trip limit, the minute of standing and the paces are OpenCiM's: the original has no time of day.
- A car whose trip ends early vanishes where it is, as the walks over 250 m do in the original.
- The mood icon over a selected person (`getCharacterMoodTracer`) is not shown yet.

### 2026-12-18 - Study: what the map editor still needs

Asked: finish the map editor (version 0.8). Measured with `opencim-cli ui-run` in the French interface.

Works today:

- Main menu, Map editor: New map opens "Caractéristiques de la carte" (name, location, first year, size, description); OK loads the editor on an empty 768 x 768 map with the game's toolbars, no script error. Load a map lists `userdata/maps/*.grid`, as the original (empty until a map is saved).
- Tools already built for games and shared by the editor: selection, metro tracks and stations, tram rails, bus and tram stops, docks, heliports, bulldozer (on what the player built).

Missing (`editor.script`, `main.script`):

- Terrain: raise and lower, level, soften (GRIDMODE 2, 3, 4) with the size and level bars; water on and off (13); pavements (15), fields (16), ruins (19); trees one by one and by brush (14).
- Roads (5, 18, 11, 12): alleys, small and large roads, avenues, expressways and ramps, crossings, bridges and tunnels, railway tracks; each piece chosen from its neighbours (straight, turns, junctions, diagonals, slopes, dead ends), then the road network rebuilt so that traffic takes them.
- Objects: buildings, props and markers from the object menus (7), renaming (20), variations (21); the bulldozer on everything of the map.
- Saving: the map (`userdata/maps/NAME.grid`), its `.scenario` (location, first date, description) and its `.timeline`; the map settings of a loaded map; Play this map.
- Timeline: each action is kept with the date of the time bar (that is how the original's maps grow by year), undo (`removeLastAction` then the map loaded again with the actions so far), the time bar's days. Reading timelines exists; writing new actions does not.

Proposed order: 1. objects, bulldozer, renaming, saving, loading and playing a map; 2. terrain, water, pavements, fields, ruins, trees; 3. roads, bridges, tunnels, railways and the network; 4. timeline and undo. Each tool follows the engine's rules, read in GSystem.dll first.

### 2026-12-18 - Map editor, stage 1: objects, bulldozer, names, saving and playing a map

Asked: stage 1 of the map editor (objects, bulldozer, renaming, saving, loading and playing a map).

- **New map**: `grid.setSize` (level.script) makes an empty, flat map of the cells chosen in "Map attributes" (16 to 2048), with the objects of the location chosen (`City::empty`, `ObjectCatalog::forLocation`).
- **Objects**: the building, prop and marker menus place any object of the catalog through the same planner as the stations (ground height, what stands in the way). Right click turns it; when the object has a second model ("cornerhouse05b"), odd turns take that model and the turn is `toolMode >> 1`, otherwise `toolMode & 3` (GSystem.dll FUN_100f7060). What the tools place is drawn, buildings and props of the editor included.
- **Markers**: the editor sets `grid.showMarkers` before the map loads; the markers of the map then become objects that can be seen, named and taken away, and those placed are drawn. The game still leaves them out.
- **Renaming** (GRIDMODE_RENAME 20): the pointer picks a building, a prop, a road or a rail and tells `onHoverRename`; hoverinfo.script asks the name and applies the tool; the grid then tells `objectRenamed` and editor.script shows the name over the object. A map loaded tells it for each named object, so their names show at once (assumed: the engine does so as it loads them).
- **Bulldozer**: takes what the map had as well as what was placed.
- **Saving** (`saveMapData`): the map with its names (`userdata/maps/NAME.grid`), the small map's picture (`texture.saveToFile`, written as an uncompressed 32-bit DDS) and the `.scenario`. Loading lists the maps saved; Save & play asks the name, confirms overwriting and starts a sandbox on the map.
- **Panning the view** with the middle button now works, in the editor and in games: ui.script asks `.getWorldPosition(x, y)` (a method of the grid player, GSystem.dll registers it with 2 arguments) and reads and sets the camera's `currentPosition`. A script without the method lets the object whose event is being handled answer (assumed rule: the two calls are made while handling MAIN.$player's keys and mouse moves). The view is worked out again when the camera moved within a frame.
- **Dialogs**: reading `destroyed` of an object deleted since gives true instead of an error (ui.script checks it a quarter of a second after a click in a list, when OK may have closed the dialog).

Checks:

- In the editor through the game's scripts: a villa placed at the middle of the screen, named "Villa Test", saved as "essai" (grid 2.36 MB with "villa01" and its name, picture 262 KB, scenario with location germany and cell size 768); loaded again: one object, its name shown over it; bulldozed and saved: 0 objects; Save & play: a sandbox on `userdata/maps/essai.grid`.
- "cornerhouse05": turn 7 gives "cornerhouse05b", turn 6 "cornerhouse05"; a marker of area 2 saved and loaded again.
- Panning: a drag of 100 pixels moves the camera 12 m at the starting zoom, the ground staying under the pointer.
- New test, in English: new map, corner house turned, named, a marker, saved; exit to the main menu, map loaded (2 objects, the name read back); house bulldozed, Save & play with overwriting: the game starts with the marker alone in the map (and hidden); no script error (39 checks).

Missing or still assumed:

- Variations (GRIDMODE_SET_VARIATION 21), the price shown for markers (the engine's table gives them 20,000,000 so that the game cannot buy them; the editor pays nothing).
- Names of roads in a loaded map are not shown yet (stage 3 builds the roads).
- Terrain, water, pavements, fields, ruins and trees (stage 2), roads (stage 3), timeline and undo (stage 4).

### 2026-12-18 - Smooth fast speeds, camera following, moods over people

Reported: at fast speed the game is very slow; finish clicking people, cars and vehicles; in the original a click on the camera made the view follow what was clicked, and the right button let it go.

**Fast speeds.** Measured first in the real game (`--ui-actions` gets `frames:N`: N frames timed as the window runs them; `opencim-cli frames` gets `xSPEED`). Helsinki sandbox with the realistic city and time options, 1440 x 900: at x10 the update took 22 to 25 ms a frame (0.7 ms at x1), drawing 12 ms. A profile showed 77 % of the simulation in the search for ways on foot (`Pavements::path`) and most of the rest in car routes: at x10 ten times as many trips set out each frame, and the realistic city shows walks up to 800 m.

- The search keeps what it knows of a cell in one place and takes cells from buckets instead of a heap; cells that nothing joins (areas worked out once from the pavements) fail at once. Same rules, same ways: a day of Helsinki spends 4.0 s in it instead of 12.
- Walks whose citizen is there at once when no way is found (on foot to a building, from a stop, between two stops) have their way searched on the other cores (up to 6) and set out at the next step of the simulation, 0.05 s later; in the order asked for, so the simulation stays the same from one run to the next. The walk to the first stop still waits for its answer: without a way the citizen takes another way of travel.
- Tried and left: landmarks to guide the search (fewer cells, but each dearer, and wrong failures with the greedy search); a tighter route search for cars (no gain).
- Result at x10: update 5.8 to 6.6 ms a frame instead of 22 to 25, drawing 8.2 to 8.8 ms; x4 2.5 ms instead of 6.8.

**Camera following.** In the original a click on the secondary view's picture centres the main view on what it shows, once (`secondaryview.script`). Now, as asked, the view then goes along with it: vehicle, car, walker, stop or building, and the next carrier of a followed citizen (walk, car, line). The right button stops it, so does moving the view by hand (keys, screen edges, middle button, small map, a panel's button) or picking something else. Zoom and turning keep following. Added to the game's scripts (`ui/CameraFollow.cpp`).

**Moods over people** (GSystem.dll `FUN_100cc990`, citizen method `getMood`): someone waiting at a stop is impatient from half their patience (mood 1), annoyed from three quarters (2); when it runs out they walk away angry (3) back where they came from. ui.script shows the mood over the person (`metro/ui/moods.dds`) and lowers the customers' happiness for each angry one; OpenCiM never told it before, so that rule of the game did not apply.

- New for the scripts: `citizens.onCitizenMood`, `citizen.getMood()`, someone standing in a queue is a character (the secondary view and the moods show over them), `tracerControl.enableFade` (seen between 10 and 300 m from the camera, as ui.script asks).

Checks:

- New tests: walks searched on the other cores (order, failure as an arrival); in a sandbox, a click on the secondary view follows a car at 0 m while it drives 12 m, the right button stops it and the view stays; scenario 1 at x10: 39 impatient waits seen, 21 waits pushed past the patience walk away angry, customers' happiness 0.5 to 0.40, no script error.
- The simulation gives the same day twice (`rhythm`, identical output).
- Full suite: 143 of 145 passed (89,915 checks); the two failures were there before (saved company accounts, dock placement).

Missing or still assumed:

- Car routes still cost about 1 ms a frame at x10; drawing grows with the people on screen (4,000 at x10 against 900 at x1).
- In the original the citizen's flags hold the mood until the next trip; here it goes with the wait or the walk. Someone without a way home after giving up is back at once and their mood is not shown.

### 2026-12-19 - Map editor stage 2: the ground tools

The editor's terrain menu now works by the engine's rules (GSystem.dll: the gridPlayer's pointer `FUN_100fb460`, the timeline actions `FUN_10101800`, softening `FUN_100f18d0`), in `game/Terrain.cpp`. The brush of size r (toolbar.script: 1 to 51 corners) is centred on the middle of the cell under the pointer.

- **Weight of the brush**: (sin((d2 / r2 + 0.5) pi) + 1) / 2, read from the engine's constants (0.5, pi, 1.0); full in the middle, nothing at the edge. Corners with attribute `0x1000` (ground locked under objects) stay.
- **Raise and lower**: the strength comes from dragging up or down from where the button went down: 16.384 height units a pixel plus 64, cut to steps of 128 (1.5 m). The stroke is done again from the ground as it was at each move. Never below -0x600.
- **Level**: the level is the height under the pointer before the button goes down, to the nearest step of 128; each new cell brings the brush towards it by its weight.
- **Soften**: each corner of the brush becomes the mean of itself and its four neighbours as they were.
- **Pavements** (8 kinds) and **fields** (4): a square brush; the right button takes them away. **Ruin**: the wear of the grass grows by (68 + random 0-31) x strength x weight / 10,000, up to 7, as the strength of raising.
- **Water**: a click toggles the water of a cell with a corner deeper than -0x140; after the ground moves, corners with water whose own and +x, +z neighbours' heights are no longer deep lose it (from the timeline's replay).
- **Trees**: dragging up plants the chosen tree around where the button went down, down fells them: a chance out of 16,384 (1,024 to fell) by (sin((d2 / r2 + 0.4) pi) + 1) / 2 x strength, never on fields, yards or water, never next to another tree (3 by 3 cells one time in eight, otherwise 5 by 5), with a random turn.
- **The brush shows** under the pointer: the engine marks its corners with attribute `0x4000`, cleared when it moves away; no original map has it saved, and OpenCiM does not write it either. Drawn as a light yellow tint (the engine's look of it is assumed).
- The view now draws the heights again where the ground changed (height texture and the bounds of the terrain blocks), not only the surfaces.
- After a stroke the scripts apply the tool (hoverinfo.script's onTryApplyTool), which costs nothing in the editor.

Checks:

- New test of the rules: weight, strengths, raise, the lowest height, level, soften, pavements, fields, ruin, water and draining (27 checks).
- New test in the editor through the game's scripts: a new map, raised by 39 pixels (640 units in the middle of the size-5 brush), softened, levelled, paved, sown and cleared with the right button, worn, a pit flooded, trees planted (6), saved: heights, water and trees read back, no brush in the file, no script error (33 checks).
- Full suite: 145 of 147 passed; the two failures were there before (saved company accounts, dock placement).

Missing or still assumed:

- The editor's own objects do not lock the ground under them yet (`0x1000`, set by the engine around buildings and roads): the tools can move the ground under a placed object.
- Strokes are not written to the timeline yet (stage 4), so undo does not take them back.

### 2026-12-19 - The city's own trains and planes

The trains that come into the railway stations and the aircraft of the airports now run, in `sim/WorldVehicles.cpp`, by the engine's rules (GSystem.dll: the per-frame update `FUN_1010f1e0`, a train `FUN_1010ae20`, a landing `FUN_1010b430`, a take-off `FUN_1010c190`, the node lists `FUN_100e4dd0`, the speeds `FUN_100ebb20`).

**Do they bring and take people?** No. The engine's spawning touches no citizen: these are the city's own vehicles, nobody rides them. The railway stations, terminals and airports are places where citizens work and visit, and that part was already there.

- **The network**: main line tracks (every lane of a `GRID_ITEM_DOUBLE_TRACK` piece, and the lanes flagged `GRID_PATH_TRAIN_TRACK` in the stations, terminals and level crossings) at 10 cells/s times the model's speed; runways at 6 cells/s where `GRID_PATH_IGNORE_TRAFFIC` is set and 3 elsewhere (the taxiways). The flags of each node are now kept, also those of the last node of a lane (where an edge portal ends), and read whole: `GRID_PATH_STOP` no longer matches the tail of `GRID_PATH_ALTERNATIVE_STOP`.
- **The lists**: passenger trains start and end anywhere but in a siding (`GRID_PATH_PARK`): the map's edge portals and the terminus platforms. Cargo trains anywhere but at a platform (`GRID_PATH_STOP`): the portals and the dead ends. Planes land from a runway's start to a gate (`END | STOP`) and take off from a gate (`START | STOP`, the platforms and the large terminal) to a runway's end.
- **How many**: trains while there are fewer than a quarter of the start nodes (passenger and cargo together); a coin chooses passenger or cargo, then a start and an end at random. Planes while there are fewer than the runways' starts, two at most; landing or take-off on a coin.
- **The way is held**: a new vehicle does not come while any segment of its route is held by one on its way (the engine's path reservation `FUN_100e14b0`).
- **Models**: `$grid.vehicles.setPassengerTrains`, `setCargoTrains`, `setAirplanes` and `setBoats` add compositions, called with nothing they clear the kind, as game.script's `updateERA` uses them for each era; `"!name"` is a unit turned round (the electric train's rear engine). `$grid.vehicles.enabled` lets them come, `unspawnVehicles` takes them all away. Each unit is drawn with its script's bumpers.
- **In the air**: the flight starts or ends 150 to 200 m up (the engine's random height), on the line of the runway.
- A train from beyond the map's edge comes in from there and leaves over the edge until its last car is out (the engine hands it over at `GRID_PATH_EXTERNAL`).

Measured on the maps (`opencim-cli world MAP`): London 100 passenger starts, 16 cargo, 4 runway starts and 2 arrival gates, up to 23 trains and 2 planes; Amsterdam 16 and 3, Vienna 17 and 8, Berlin 46 and 11, Helsinki 16 and 8. Berlin and Helsinki have small airports whose platforms only have departure gates: their planes only take off, as the engine's lists give.

Checks:

- New unit tests: path flags read whole and kept on a lane's last node; one train at a time with four start nodes, coming in and leaving over the edge; a passenger train standing at its terminus; a plane landing from the air down to its gate, standing there and going.
- New installation test on London through `$grid.vehicles` with the 1990 models of game.script: the compositions, the turned-round engine, the bumpers from the scripts, the lists, up to 23 trains and 2 planes in ten minutes, never more than two planes, drawn as their models, nothing left after `unspawnVehicles`, no script error.
- The Helsinki sandbox game started from the main menu: game.script's `updateERA` enables them and they are on their way.
- Full suite: 149 of 151 passed (unit 111 of 111, installation 38 of 40); the two failures were there before (saved company accounts, dock placement).

Missing or still assumed:

- How long a train stands at a station and a plane at its gate was not found in the engine: 20 seconds (*assumed*). Passenger trains stand at the stations on their way with their middle at the flagged node, and at a terminus before leaving and after arriving (*assumed*); a train ending at a terminus or a dead end goes away there after standing (*assumed*).
- The length of the climb and of the descent, 1,500 m (*assumed*), and the speed in the air, that of a runway (*assumed*). The engine also reads two fields before its landing or take-off coin whose meaning is not known.
- The random colour each unit gets (`rand & 0xffff`) is not used yet.
- Boats: their models are kept, but they do not sail yet (the engine marks the waterways at the map's edges as starts and ends).

### 2026-12-19 - The city's own boats

Ships and tugs now cross the water from one edge of the map to another, as the engine brings them (GSystem.dll: the per-frame update `FUN_1010f1e0`, a boat `FUN_1010ce70`, the waterways `FUN_100c1840`), in `sim/WorldVehicles.cpp`. Like the trains and planes, they carry nobody.

- **Where they come and go**: on the blocks of water at the map's edges, the waterway across the edge is marked as a start (`GRID_PATH_START`) when it leads away from the edge and as an end (`GRID_PATH_END`) when it leads to it. OpenCiM's waterways now keep these marks.
- **How many**: boats while there are fewer than the square root of the starts, cut to a whole number (the engine's `sqrt`, then its float to integer conversion).
- **Which way**: a start at random that no boat holds (the engine's reservation, on that start only), an end at random at least 200 m away (the engine compares the square of the distance with 40,000), and a way over the water between them. 6 cells/s times the model's speed, the speed of the waterways.
- **Models**: `setBoats` from game.script's `updateERA`: the two cargo ships, the tug alone, and the tug with its second hull.

Measured (`opencim-cli world MAP`): Amsterdam 59 starts and 61 ends, Helsinki 220 and 220, London 12 and 14, St. Petersburg 94 and 94.

Checks:

- New unit test on 64 x 64 cells of open water: 32 starts and 32 ends, all at the edges; never more than 5 boats; every route goes at least 200 m away.
- The London installation test now also brings boats with the four compositions of game.script: up to 3 on the Thames, never more than the square root of its starts.
- Full suite: 150 of 152 passed (unit 112 of 112, installation 38 of 40); the two failures were there before (saved company accounts, dock placement).

Missing or still assumed:

- A boat of more than one hull is refused in the engine when its way passes under something at -8.5 to 10.5 m (a low bridge, it seems); OpenCiM does not check it yet.
- A boat sails out over the edge until its stern is gone (*assumed*: how the engine ends a route there was not read).
- Boats on the same way do not keep their distance; they all sail at the same speed, so they rarely meet.

### Current project status

| Version | Status |
|---|---|
| 0.0.1, 0.0.2 | Completed |
| 0.1 | Done on macOS, to be confirmed on Windows, Linux and Steam Deck |
| 0.2 | Completed |
| 0.3 | Completed on macOS |
| 0.5 | Completed: finances, loans, breakdowns, depot, transfers, transport mode choice, trams, rails, metro, boats, helicopters, Tokyo's monorail, realistic city and realistic time options |
| 0.6 | Completed: interpreter, menus, gameplay, graphics, vehicles and lines, construction and demolition tools, docks and heliports, underground view, saving, secondary view, minimap and its data modes, panels (roads move to the editor in 0.8) |
| 0.8 | In progress: scenarios and campaign launch, completing a scenario leads to the next, cities grow with their timelines, every scenario task starts and checks without errors, the map editor (objects, bulldozer, names, terrain, water, trees, roads, alleys, the railway, bridges, tunnels, the timeline and undo, saving, loading, save and play); remaining work includes objectives achieved through gameplay and complete original saves (passengers, citizens, vehicles in transit) |
| 0.9 | In progress: walkers and cars can be clicked with their citizen's details, the camera follows what is clicked, moods over waiting and angry people, smooth fast speeds, realistic time without endless jams, the city's own trains, planes and boats |
| 1.0 | Not started |

### Next step

Version 0.8: reaching the scenarios' objectives by playing, then complete original saved games.


### 2026-12-19 - Eiffel Tower lighting and New Year show

- Replaced the procedural gold surface overlay with upward-facing local projectors. Their cone, distance, surface normal and the material occlusion determine the light on the painted iron. Bright hotspots are compressed to preserve the lattice detail.
- White flash points follow the actual mesh; the summit has four turning, feathered light shafts and an optical glow from visible highlights. The depth buffer keeps the tower and neighbouring buildings in front of the lights.
- The hourly show follows the rendered game clock. At a 24-minute day it remains visible for 10 real seconds; accelerated clocks cap the show at 40% of an hour to retain a clear interval. With uncompressed time it lasts the original five minutes.
- User-requested New Year display: 1 January, 00:00 inclusive to 01:00 exclusive, pink/violet projectors and ballistic fireworks with fading spark trails around the tower. The calendar and game hour select the event; the particle animation runs at real-time speed.
- Screenshot controls: `--date YYYY-MM-DD` and `--render-time SEC` make the date and animation repeatable for visual checks.
- The source for the normal golden lighting, hourly sparkle and four-projector beacon is the official page: https://www.toureiffel.paris/fr/le-monument/illuminations . The New Year display is an OpenCiM feature requested for this implementation.

### 2026-12-19 - Map editor stage 3: roads, alleys, the railway, bridges and tunnels

The editor's traffic menu now lays every way of the original by the engine's rules (GSystem.dll, the grid player: the tool's pointer `FUN_100fb460`, the walks `FUN_100f7a70` for roads, `FUN_100f9d80` for alleys, `FUN_100f93d0` for tracks, its own cases for bridges and tunnels; the pieces `FUN_100f2e60`, `FUN_100f3dc0` and `FUN_100f4790`; the model lookup `FUN_100ba260`; slopes `FUN_100f2550`), in `sim/Roads.cpp`. The rules are in docs/formats/grid.md, "Building roads".

- **Pieces**: each node gets the piece of its type, variation, connections (one byte a class: small roads and alleys, large roads, avenues, express roads and double tracks), second connections and key flags (slope, level crossing, stop, bridge, tunnel, special). The catalog now reads `connections2` and these flags from the objects' scripts.
- **Ways**: small roads every 4 cells, alleys every cell; large roads, avenues and express roads keep to the nodes where x / 4 + z / 4 is even and go 8 cells along an axis, 4 on the diagonal; avenues only straight (and, as in the game, may reach the node beyond the pointer).
- **Joins**: a new piece takes the connections of what is at its node and its neighbours take the way back; a narrower road meeting a wider one makes its side junction; road over track and track over small road make level crossings; a road reaching the map's edge gets its port piece; the zebra crossing tool turns a straight piece into its crossing.
- **Looks**: the texture of a road (toolSize, road0 to road2) is kept in the item's flags, saved and read back.
- **Bridges and tunnels**: straight, with gaps of their own over long spans, at one height for the whole way; a tunnel needs ground over its middle ("Too close to the surface" otherwise).
- **Demolishing**: the neighbours of the piece taken lose their way to it and become dead ends, or go when no piece fits. The editor's bulldozer (toolMode 0 in editor.script) takes the city's roads and railways; the game's (toolMode 1 in game.script) still leaves them.
- `opencim-cli roads MAP...` places every way piece of a map again from its connections; `opencim-cli roadplan` lays ways on an empty map for checks.

Checks:

- `opencim-cli roads` on every map of the game and its add-ons: 507,610 of 507,706 pieces found again (the 96 left are San Francisco express bridges mixing two kinds).
- New installation test through the game's scripts: a new map, a small road (dead ends, straight pieces), a junction, a zebra crossing, the railway across the road (level crossing), a large road with its second look, an avenue, an express road, an alley, a bridge, a tunnel refused on flat ground then laid through a hill, the bulldozer on the junction (three dead ends), saved and read back with every piece and the look of the large road (58 checks).

Missing or still assumed:

- The heights of the elevated ramp follow a simpler pass than the engine's (*assumed*).
- San Francisco's express bridges that mix `rexpress` and `rexpress2` are not found again by the piece lookup.

### 2026-12-19 - Map editor stage 4: the timeline and undo

The editor now records what its tools do in the map's timeline, as the engine's player does (GSystem.dll: `FUN_10102c60` opens a group, `FUN_10102350` adds an action, `FUN_101015d0` closes the group, `FUN_10102480` a stroke of the ground brush, the tools `FUN_100fd820` and `FUN_100fb460`; the timeline's functions `FUN_10103040`, `FUN_10101330`, `FUN_101013a0`, `FUN_10101400`, `FUN_10102230`, `FUN_10106320`). The rules are in docs/formats/timeline.md, "In the map editor".

- **When it records**: `level.script` brings the time bar to the day the map opens: the map is kept as `memory/base.grid` and the player gets the timeline. In the original the time bar itself only shows with `$debug`, but recording and undo always work.
- **What**: each tool opens a group named for it (`%8` roads, `%7` alleys, `%3` tracks, `%4` bridges, `%5` tunnels, `%9 <object>` placing, `%0 <object>` the bulldozer, `%1` trees, `%2` several names), with the removals, then each new item and its texture. The ground tools record strokes (paving, fields, level, raise and lower, soften, ruin), water a cell of its own, and renaming one object a label. OpenCiM finds what a tool took and brought by comparing what stands before and after.
- **Undo** (editor.script): the newest action of the day goes, `memory/base.grid` is loaded again and the day's other actions are done again on it. Saving on the first day puts the day's actions in the base, as the game does.
- **The time bar** (with `$debug`): lists the day's actions with the game's titles (the patterns `%!NN`, two digits, are now understood), removes one, all, or the removals that find nothing; days with actions are marked; going to another day keeps the base and applies the days between. Setting the clock's date or time now tells of the hour, day, month and year that changed, as the engine's clock does (`FUN_10073c40`).
- **Saving**: the map's `.timeline` is written with the recorded days, from day 0. OpenCiM now writes timelines itself: every timeline of the game comes out byte for byte as it was read (labels are padded with zeros to 4 bytes, as in all the game's files).
- Water actions of a timeline are now applied (`FUN_10101020`: the cell gets the value when a corner is deeper than -0x140).

Checks:

- New test: the 48 timelines of the game and its add-ons are written back unchanged.
- New installation test through the game's scripts: recording on from the start, two roads then undo (the second goes, the first stays), a hill raised and a pit flooded that come again when undo takes a later road away, saving on the first day empties the day, then on another day two roads, undo, the bulldozer recorded, the time bar's cross removing the oldest action, the saved `.timeline` (day 1, a bulldozer group and a road group of 3 pieces), back to the first day without them; no script error (76 checks).
- The four editor tests together: 206 of 206 checks.
- Full suite: 157 of 159 passed; the two failures were there before (saved company accounts, dock placement).

Missing or still assumed:

- The texture variation tool of the debug menu (`GRIDMODE_SET_VARIATION`) is not there yet, nor the label a placed object gets when the scripts name it as it is placed.
- `removeRedundantActions` also takes away a group left empty (*assumed*); the engine's pass over the later actions of the day (their fifth function) was not read.
- The time bar is only seen with `$debug` in the settings, as in the original.


### 2026-12-19 - Update bar in the main menu

The main menu now has a bar in the middle of the bottom of the screen. Its first line tells whether this build is the latest OpenCiM, its second reads "Open Cities In Motion by VHSModding". This is an OpenCiM addition: the original game has no such bar.

- **The check**: at every launch, while the game loads, a thread of its own asks GitHub for the latest release of the project (`api.github.com/repos/VHSMODDING/OpenCIM/releases/latest`) through `curl`, which comes with macOS, Windows 10 and later and the Linux desktops. The game never waits for it; the bar shows the answer as soon as it is there. Code in `src/ui/UpdateCheck.cpp`.
- **What it says**, in the language the player chose (`MAIN.$language`): "V0.8 à jour", "V0.8 up to date", "V0.8 aktuell", "V0.8 actualizado", "V0.8 最新版です"; or, when the release's tag is a higher version, "V1.0 disponible", "V1.0 available", "V1.0 verfügbar", "V1.0 disponible", "V1.0 が利用可能です". While it asks, "recherche de mise à jour..." and the like follow the version. Without a network only the version shows. While the project has no release yet, GitHub answers "not found" and the bar says up to date.
- **Versions**: the tag can be written `v1.0`, `V1.0`, `v.1.0` or `1.0`; numbers are compared one by one. The build's own version now comes from CMake as 0.8.0 (it still said 0.3.0).
- The bar is added to `mainmenu.script` as it is read, with the game's own fonts; on a narrow screen it stays to the right of the menu.

Checks:

- New test: versions compared, tags cleaned, the text when no check ran, and the bar and its credit line added to the menu script before the menu panel.
- The menu seen in the game at 1512x945: the bar centred at the bottom, its two lines readable. GitHub answers "not found" for the latest release today, so the bar says up to date.
- Full suite: 160 of 162 passed; the two failures were there before (saved company accounts, dock placement).

### 2026-12-19 - The game's icon on macOS

The `opencim` executable now carries the game's own macOS icon, in the Finder and in the Dock. The game's `Cities In Motion.app` in the Steam folder holds no icon; the icon is the one Steam keeps in the game's shortcut, `~/Applications/Cities in Motion.app/Contents/Resources/shortcut.icns`. It is read from the player's computer and never copied into this repository.

- **Finder**: after each build, `cmake/set-mac-icon.sh` gives the executable that icon (the CMake setting `OPENCIM_MAC_ICON` names another `.icns`). Without the shortcut, the build goes on unchanged.
- **Dock**: at launch, `src/app/MacIcon.cpp` shows the same icon as the application's icon (through the Objective-C runtime, plain C++). Elsewhere than macOS, nothing changes.

Checks: the built executable has its custom icon, and the game launched shows it in the Dock.

### 2026-12-19 - The game's window: full screen and window sizes

Two problems on macOS: in full screen, the menu bar came down when the pointer reached the top edge to scroll the map; in a window, parts of the interface were missing. The game's interface is laid out once, for the window it starts in, and the window used to be OpenCiM's own (1440x900, resizable) rather than the one the game's settings ask for.

- **As the original**: when the game's interface starts, the window follows the settings the graphics menu writes (`metro/ui/menus/graphics.script`: `$fullscreen`, `$screenwidth`, `$screenheight`; the original applies them when it starts and asks for a restart when they change). Full screen takes the desktop's own size. A window larger than the screen can show (menu bar, Dock and title bar taken away) is made as large as fits. The window then keeps its size.
- **Menu bar**: full screen is now a screen of the game's own rather than a macOS Space (`SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES` off): the menu bar and the Dock stay hidden and edge scrolling at the top works.
- **If the window changes anyway** (F11): the interface is drawn stretched to the window and the pointer is brought back to its points, so nothing is cut off.
- The log tells the size the interface was laid out for.
- **The game's window reports its real size** (still missing pieces in a window, found after): `metro/scripts/window.script` sets `$window.width` and `.height` from the settings, then lays out the viewport, the desktop and the overlays with them. In the original the window always has that size; in OpenCiM it can be smaller, when the screen cannot show it whole. Once `$window.init()` is called, the window now gives the size it really got, so the whole interface is laid out for it. In full screen it also fills the screen (1512x982) instead of the settings' 1512x945.

Checks: with the settings in full screen, the interface is laid out for 1512x982, full screen; with `$fullscreen = false` and 1512x945 asked, the window is 1512x843 to 1512x884 (with the Dock shown or hidden); the main menu drawn at 1512x884 shows its links and the update bar whole. The application builds.


### 2026-12-19 - London landmark lighting and New Year fireworks

- Added architectural lighting profiles for Westminster, its separate Big Ben mesh, Buckingham Palace and Tower Bridge, using the actual London add-on paths. Tower of London and the unrelated Rychu Tower Bridge prop are excluded.
- Upward facade projectors use local mesh bounds, cone and distance falloff, surface normals, diffuse material and authored occlusion. Westminster has pink lower facades and violet upper stonework; Buckingham has warm white lighting; Tower Bridge has neutral white masonry and cooler blue painted steel. The profiles also follow simplified models at distance.
- Extended the existing Eiffel optical glow and calendar-driven New Year fireworks to London landmarks (1 January, 00:00 inclusive to 01:00 exclusive). Launches follow each model's center and placement rotation, with sufficient height for the shorter palace and bridge. The Eiffel hourly sparkle and rotating beacon remain specific to the tower.
- These colour choices are OpenCiM artwork requested by the user, not a reconstruction of a documented historical illumination.
- Verified: build on Apple Silicon; full unit suite (117 s); landmark recognition, accelerated hourly show and New Year boundaries (3 tests, 34 assertions). OpenGL screenshots checked with the installed game data: Westminster, Buckingham, Tower Bridge with fireworks, the London map at New Year (including Big Ben), and the Eiffel New Year display.

### 2026-12-19 - Right click lets go of the selection

What the query tool picks (a vehicle, a walker, a car, a building) stayed selected until something else was picked: the secondary view, its arrows and the citizen's route stayed shown. A right click on the city now lets go of it.

- Added at the end of `metro/ui/secondaryview/secondaryview.script` (`src/ui/CameraFollow.cpp`): a right button pressed and released on the city, with the pointer moved less than 6 points, calls the script's own `setCameraTarget(null)` and stops the camera following.
- Dragging with the right button still turns the free camera without letting go. A right click on the interface panels changes nothing. Only with the query tool (`editMode` 1): the building tools are left as they were.

Checks: the application builds; unit tests 120 of 120; installation tests 42 of 45, without a script error from the game's interface. The three failures are in the simulation, not in the scripts: the saved company accounts and the dock placement were failing before, and the new bus line on a city carries exactly 20 passengers where the test asks for more than 20 (a limit case, to be looked at with the simulation changes not yet committed). Not tried yet by hand in a game.


### 2026-12-19 - London lighting revision after visual feedback

The previous perimeter wash looked like a recoloured facade. Replaced it with authored, individually aimed spotlights for Westminster, Big Ben and Tower Bridge. Each fixture now has a projection, elliptical beam, finite range, Lambert response using the material normal map, and its own depth-map tile rendered from the landmark geometry. The atlas is built once per detailed mesh and shared with its placements and distant mesh; cornices, turrets and projecting stonework cast local shadows. Coloured lighting uses a shared exposure across RGB to preserve hue instead of bleaching to white. These shadows cover the monument itself, not neighbouring buildings.

- Westminster and Big Ben use warm white light on ordinary nights. Pink/violet fixtures and fireworks are enabled only during the existing calendar New Year window (1 January, 00:00 to 01:00).
- Buckingham Palace has no facade floodlights. Its specular atlas is restricted to authored glazing regions, excluding stone, balustrades, cornices and gilded gates. Warm interior light appears only in selected windows.
- Tower Bridge uses separate spots for the stone tower faces, upper turrets, approach arch, blue steel and walkway. Its long suspended span is no longer mistaken for a rectangular facade.
- Projector shadow generation uses a position-only VAO (the instanced VAO is incomplete before first culling). It preserves framebuffer, viewport, program, VAO, array buffer, texture, depth, culling, scissor and polygon state. A complete fallback depth texture keeps inactive projector samplers valid. Lazy window-mask creation explicitly uses texture unit zero so it cannot replace the projector atlas binding.
- Verified the build and 34 landmark/calendar assertions. Inspected OpenGL captures with the installed data: Buckingham windows, Tower Bridge spots, Westminster normal/New Year, daylight, London normal/New Year and the unchanged Eiffel celebration. Final captures report no OpenGL errors.

### 2026-12-19 - README and documents brought up to date

The README still described version 0.3.0 and OpenCiM's own viewer. Brought up to date with version 0.8.0:

- **README**: version 0.8.0 in the title, the status and the platform table; quick start through the game's own interface (`--original-ui`, or *City > Original interface*); the controls of the game's interface with OpenCiM's additions (right click lets go of the selection, a click on the secondary view's picture follows it, right drag turns the free camera) apart from those of the viewer; "What works" redone (original interface complete, scenarios and campaign, the whole map editor, the city's own trains, planes and boats, OpenCiM's options); `src/script` and `src/ui` in the project layout; the roadmap summary from 0.8 to 1.0.
- **COMPATIBILITY**: the city's trains, planes and boats (were "not implemented"), the window and full screen, the update check, and the right click in the secondary view.
- **ROADMAP**: the right click under 0.9.
- **ARCHITECTURE**: the interpreter and the game's interface (`src/script`, `src/ui`, `UiRenderer`), which it said did not exist yet, and the map editor taken out of "planned".

### 2026-12-19 - Tram rails and tracks shown under the pointer, and kept in the distance

The tram rails tool and the metro tracks tool showed nothing until the button went down: only the road tools showed the piece under the pointer. Rails laid by the player also vanished when the camera went back, well before the road they lie on.

- **Piece under the pointer** (`src/ui/GridPlayer.cpp`): before the button goes down, the rails tool shows the rail piece straight across the road tile under the pointer (`RailLayout::planAt`, nothing where the tile already has rails, a refusal off the roads), and the tracks tool one length of track (4 cells) from the pointer, red where it cannot be laid. After a track is laid the piece under the pointer comes back. A click alone still lays nothing: the plan from a tile to itself is refused as before.
- **In the distance** (`src/render/CityRenderer.cpp`): what the player builds (rails, tracks, stations, stops) is drawn with the moving vehicles, and was culled and shaded as a vehicle: in the overview it went at the vehicles' size limit. These pieces are now marked as standing (`Simulation::Kind::fixed`) and culled like the map's own objects. Tram rails and metro tracks, of the map or laid, are culled like the roads (`cullKind`), so they stay as long as the road under them. Laid pieces also lose the vehicles' glossy paint, and laid buildings get their lit windows.

### 2026-12-19 - Vehicle shop: pictures inside their boxes, add-on vehicles in their own era

- **Pictures** (`src/ui/Grid.cpp`): the shop's camera (`objectlist/renderer.script`) stands back by width + length + height of the vehicle. Vehicles never set width and height, and OpenCiM gave 0 where the engine's constructor (FUN_100f04e0) gives 1 (width, height, length), 1.5 (front and rear offsets) and 2 (anchors): the vehicles filled their 128 pixel picture and spilled over the next boxes. The defaults are now the engine's.
- **Dates** (`content/vehiclepack01`, `02`, `03`, `05`): the original's packs sell their vehicles from 1920 (helicopters from 1957), so a 1995 bus or a driverless metro was on sale in 1920. Each now comes on sale in the year its description or its real model gives. These years are an OpenCiM choice, written in each pack's `scripts/environment.script`. Pack 04 already had dates. Games already saved keep the dates they were saved with.

### 2026-12-19 - Tram stops picked by their model, and tram rails laid off the roads as in the original

**Stops** (`src/ui/Grid.cpp`): with *Add stop* on, only the small marker of a stop could be clicked. A click on the shelter beside the rails picked nothing, so tram stops seemed never to join the line. The pointer on the stop model's footprint (its width and length in cells, plus 1 m, turned with the stop) now picks the stop, at ground level and at shelter height. Test: two new tram stops are both added to a new tram line, one clicked on its marker and one on its shelter.

**Tram rails off the roads**: OpenCiM laid rails only on road tiles. The original's rails tool (FUN_100f83e0, tool mode 17) walks the same 4-cell nodes as the road tools: it follows large roads and avenues where there are some and otherwise goes over open ground, as the manual says (pedestrian zones, planted medians, parks). FUN_100f5520 picks the piece from the road under each node: small tram rails (type 10) on open ground or a small road, large-road rails (type 11, connections shifted by 8 bits) and avenue rails (type 12, shifted by 16 bits), joined to the rails around.

- `MetroLayout::planRoad` gets a tram tool (`Road::Tram`): the rail walk with diagonals, turns, junctions and slopes of the `tram_small_*` pieces, joined to existing tram rails, taking the large-road and avenue families over those roads.
- Collisions (`MetroLayout::blocked`, after FUN_100ba2e0 and FUN_100ea530): a tram piece may share a node with a car road at the same height; a piece flagged `GRID_ITEM_DISABLE_TRAM` (ramps, the small double crossing) refuses it ("Trams cannot go there."); as for the ground metro, at least half the cells must be dry and the ground must not differ by more than 5 steps.
- The rails tool (`src/ui/GridPlayer.cpp`) keeps the old road-tile rails where they fit and otherwise lays the original's pieces, which carry lanes and take tram stops like any other track.
- The rails tool (`src/ui/GridPlayer.cpp`) lays the original's pieces everywhere (see the next entry).
- Tests: on Berlin, a 48-cell stretch off the roads is laid in small tram pieces (diagonal pieces on a diagonal), gives tram lanes and a stop site. The 23 rails, tram, metro, road and editor tests pass.

### 2026-12-19 - One rails tool, the original's, and stops and stations placed as in the original

**Rails** (`src/sim/Roads.cpp`, `MetroLayout::planRoad` with `Road::Tram`): OpenCiM had two rails tools, its own on the roads (`RailLayout`) and the original's off them, whose pieces did not know each other. The original has one (FUN_100f83e0), and the 261 rails pieces of the saved games (Berlin scenario 12, Munich 3) are all the pieces it gives for their connections, on its 4-cell nodes, the large-road and avenue rails all on the node of their road. The tool now does what it does, on the roads and off them:
- Its own walk: nodes 4 cells apart; on a large road or an avenue, from one of its nodes to the next (8 cells along an axis), the start and end moved onto the road's node, and the end reached within 4 cells; on a road slope or a bridge it follows the road's connections (pass 0 from the far side at the start, pass 1 on the way). The connections of each node are in the byte of the road under it (back from the road before, forward from this one).
- A node on a road that is not on that road's node, or on a road flagged `GRID_ITEM_DISABLE_TRAM`, refuses the whole drag ("Trams cannot go there."). Where a 45 degree turn (8 by 8 cells) overlaps the road of the node, the road of the node is taken.
- FUN_100f5520 for each node: small rails on the ground and on small roads, large-road and avenue rails over those roads, at the road's height, and on a road slope the rails' slope of that road, turned as the road. Rails join their neighbours only at the ends of the drag (4 cells away, 8 when either is on a wide road; on a slope or bridge only along it; off the middle of a large road, the special junctions of `0x40000` and `0x80000`); on their own node they merge with rails already there. Slopes over open ground climb 0x100 a piece, as FUN_100f83e0 passes to FUN_100f2550.
- Drawing again over rails already laid lays nothing (a piece just like the one it would replace is left out of the plan).
- The node under the pointer is the plain 4-cell node: the rails tool works out the wide roads' checkerboard move too but keeps the plain node.
- `RailLayout`'s laying, its pieces (`kRailThing`) and its price are gone; the map's rails are taken away by the bulldozer as the other ways (FUN_100fa330). Rails laid are saved with the road under them as parent, as before.
- Stops on rails or roads that are replaced move onto the new piece; one of a line is not taken away with its rails ("A line stops there.").

**Stops** (`Simulation::stopSiteAt`, after FUN_100f7520, GRIDMODE_CREATE_STOP): the stop tool took the nearest place within 15 m (an assumption). The original takes the way piece on the cell under the pointer: a road (types 2 to 6) for buses, rails (10 to 12) for trams, straight only (one byte of connections 0x44, 0x11, 0x22 or 0x88: no junction, no turn), not a stop, bridge or tunnel; the stop goes on the half of the piece under the pointer.

**Stations** (`MetroLayout::stationCorner`, after FUN_100f7030, GRIDMODE_PLACE): the corner is the cell under the pointer less half the extent; a metro station (item type 0x10) or an item flagged `GRID_ITEM_ALIGN_4` goes on the 4-cell grid shifted by its offsets, turned with it (x offset mirrored for turns 1 and 2, z for 2 and 3, swapped on odd turns). OpenCiM rounded to the nearest cell and could put a station 4 cells from where the original does.

Tests: the saved games' rails are the tool's pieces (261 of 261); the 15 metro stations of two saved games are put back by the place tool; the stop tool gives one place per side of straight small roads and none on junctions or away from roads; rails round a block carry a tram line and are saved and loaded again; rails off the roads, tram stops clicked onto a line.

### 2026-12-19 - Tests fixed, boats that queue and turn at docks, docks, heliports and raised tracks as in the original

**Tests**: three installation tests failed.
- Stop upkeep: four saved games (Tokyo 4, USA 2 and 3, scenario 1) bought or sold since their month closed, so their accounts no longer match the month's figures alone. The test now counts those saves apart (`SavedAccounts::changedSince`).
- New line: `linepanel.script` only calls `$line.addVehicle`, so both buses leave together, as in the original. The test asks for what that gives.
- Docks: a dock has two berth lanes leaving the same point in opposite directions. A boat came in on one and its way back started on the other, so it stayed at the dock. A boat that cannot leave a dock now turns onto the other berth (`Traffic::turnAround`, `Transit::stand`). It now sails 4997 m in 600 s, against 772 m before.

**City boats** (`WorldVehicles::step`, after FUN_1010de50 and FUN_100e14b0): each city vehicle moved on its own, so boats sailed through each other (98 overlapping pairs in Amsterdam, 540 in London over 15 minutes). In the original, each vehicle holds the nodes it stands on and those it needs to stop, and goes no further than the first node ahead that another vehicle holds. OpenCiM now does the same, keeping 10 m beyond the braking distance (an assumption). The counts drop to 4 and 1, and no boat leaves the water. Test: city boats in Amsterdam and London stay on water and queue.

**Docks and heliports** (`MetroLayout::blocked`, after FUN_100ba2e0):
- A metro station, or a dock or heliport building that covers the ground (`GRID_ITEM_COVER`), needs at least half its cells dry.
- A dock platform (`GRID_ITEM_STOP`) may have at most a quarter of its cells dry.
- OpenCiM had assumed a dock or heliport stood fully on land and a platform fully on water.
- These checks, and the tunnel and bridge ones, apply to child items too, as in the original.
- Docks (`Simulation::planStation`): OpenCiM searched for a waterway up to 8 cells around the pointer. The place tool (FUN_100f7030) puts the dock where the pointer is, on the 4-cell grid (`GRID_ITEM_ALIGN_4`), and nowhere else; OpenCiM now does the same. It still refuses a dock that meets no waterway, since no boat could reach it (an assumption).

**Elevated metro and monorail** (`MetroLayout::plan`, after FUN_100f93d0): the walk, the 45 degree turn limit and the 0x80 change per piece already followed the original. The heights did not. The original takes the height picked under the pointer at the start and at the end: that of a track there, else 0x100 over what stands there, else 0x200 over the ground. The nodes in between keep the lower of the two, raised only to clear the ground (+0x240) and what they cross. OpenCiM put each piece at its own height over the ground, so a track between two high points dipped in the middle. It now keeps the height.

### 2026-12-19 - Cargo ships kept from under low bridges, and the city's trains, planes and ships clicked

**Cargo ships** (`WorldVehicles::spawnBoat`, after FUN_1010ce70): `game.script` (updateERA) gives every city the same boats, cargo ships included. The release worked around it by dropping cargo ships in French cities. The original has a rule instead. A ship whose first unit is more than one cell tall (`this.height = 2` for the cargo ships; the tugs say nothing) does not start when its way passes a node where another way lies between 8.5 m below and 10.5 m above the height origin, unless it is a tunnel: a low bridge. The workaround is gone. OpenCiM marks the water cells under ways and bridges in that range, and a tall ship's route that crosses one is refused, as in the engine. In Paris, whose bridges over the Seine stand at 6 to 12 m, no cargo ship comes in any more and the tugs still do. London is the same; Amsterdam still sees cargo ships. Test: in 30 minutes, Paris gets tugs and no cargo ship, Amsterdam both.

**Clicking the city's vehicles** (`GridWorldVehicle`, `Grid::pick`): the original's `secondaryview.script` has a case for a vehicle without passengers. It shows the model's name and its `$objectinfoText`, which the cargo ships, tugs, trains and planes have in their scripts. OpenCiM could not pick them. The query tool now picks them by their length on the screen, and a plane in the air by its size on the screen alone. Each city vehicle gets a number for that. It has no driver (`getCitizen` gives null). Test: in Helsinki, a cargo ship is clicked and the view names it "Cargo ship", with no script error.

### 2026-12-19 - Speed 3 (x10) faster again, and where city growth stands

Reported: still lags and slowdowns at speed 3; is city growth active?

**Measured first** (`opencim-cli frames MAP SEC realistic x10`, simulation only, M1 Pro). The last game was Paris with the realistic city, time and capacity options. Paris at x10: 28.4 ms a frame after 40 s (6,400 cars, 12,000 walkers), every frame over 16 ms. London: 32.6 ms after 30 s. Without the realistic city, London took 4 ms: the lag comes from the realistic city's numbers. A profile showed 45 % in `Traffic::gapAhead` (the car ahead) and 30 % in car route searches done one at a time when citizens set out. The queues on a segment are short (2 cars at most): the cost was walking about 30 short segments per car and per step, with scattered memory.

Changes (same rules, the simulation stays the same from one run to the next):
- `core/Parallel`: a small thread pool (`parallelFor`) and a `Batch` of work that goes on beside the caller.
- Traffic: at the start of each step, each car's look ahead (gap to the car in front, segments up to the first crossing not reserved) is worked out on all the cores from where everyone stood when the step began; crossings, lane changes and moves then follow one car after another, as before. Cars by segment are now a flat list instead of one vector per segment.
- Car ways: citizens decide where to go one after another; the ways of those setting out by car (their own or the employer's) are looked for beside the rest of the step (traffic, walkers), and they set out at its end. Blocked cars' other ways are looked for the same way. Each search has its own state per thread (`RoadNetwork::prepareRoutes`). Everything is collected before the step ends, so nothing runs while the network changes.
- Walkers work out their heading only when their goal changes.

Result, Paris realistic x10:

| After | Before | Now |
| --- | ---: | ---: |
| 10 s | 10.9 ms | 4.6 ms |
| 20 s | 18.1 ms | 7.2 ms |
| 30 s | 24.4 ms | 9.4 ms |
| 40 s | 28.4 ms | 11.4 ms |

Frames over 16 ms in the 40th second: 29 of 600 instead of 600. The traffic is close to before (4,903 cars at 20 s against 4,879): the look ahead now uses everyone's position at the start of the step, and cars setting out join the road at the end of the step, 0.05 s later. Two runs give the same counts. All tests pass.

**City growth**: active. The timeline is applied at startup and each game day: roads, rails and buildings are added, others demolished, labels given, stops on removed ways demolished with the warning 182 days before. Still missing during play: new buildings get no residents or jobs until the game is reloaded, and the timeline's terrain strokes, water and flags are not applied in a running game.

Missing or still assumed:
- Some frames still take 20 to 55 ms (big batches of trips at the same moment). Drawing and the scripts come on top of these figures; they were not measured in the window this time.

### 2026-12-19 - Line paths and stop direction as in the game, metro stations placed by their real shapes, passengers through the doors

Reported: making a line does not look like the original (the direction of a line is shown with OpenCiM's own marks), people no longer go in and out of vehicles and metro stations, and metro stations are still refused in some places on the surface, with a circle the game probably does not have.

**Line paths** (`Grid::linePaths`, `CityRenderer::drawLinePaths`, after FUN_101119d0): the engine builds a ribbon 2 m wide along the vehicles' way from each stop to the next (1 m each side, the Bezier pieces cut in 4), with the texture coordinate along it growing by a sixteenth of the length per piece, so `path.dds` repeats every 4 m. It draws it with the line's `pathMaterial`, or with `tempPathMaterial` for the hop of a stop being tried. `metro/shaders/path` moves the texture along with time and turns it towards white when `custom0.x` is 1: `linepanel.script` sets that on the selected line. The colours are those of `$pathColors` and `$tempPathColors` in `linepanel.script`. OpenCiM's green and yellow arrows and its green highlight of buildings are gone; the ribbons with the moving arrows of `path.dds` are drawn instead, over the road, for the visible lines (the eye button). Only the hop of the stop being added is pale, as the engine marks only that stop record as temporary.

**Stop direction** (`TracerControl`): `ui.script` (transportStopCreated) gives a new bus or tram stop a tracer with `rotate = true`, a target direction and `stop-direction.dds`. OpenCiM drew its own arrow. The tracer now turns that image to the direction on the screen: the target direction, or for a stop the direction of its lane (assumed: the script's vector is the stop's own axis, which is the lane's).

**Catchment circle**: no script of the game draws one. It is gone, with its preview while placing a stop.

**Metro stations on the surface** (`MetroLayout::blocked`, after FUN_100ba2e0, FUN_100ea530, FUN_100ea260, FUN_100e8130 and FUN_100e8f50): items with `this.diagonals` do not fill their cells whole. Each 16-bit half of the value gives corner points, turned by 4 bits per quarter turn of the item, and each cell gets the quarters (of 0xF00 for a full cell) that lie inside that shape; `GRID_ITEM_CONCAVE` cuts the corners square. Two items collide on a cell only when their quarters meet. OpenCiM used whole cells, so the entrance stairs were refused in the cut corner of diagonal roads. The quarters computed this way match those saved in the maps for every cell (195,506 in scenario 4, 58,976 in Helsinki). New CLI command `opencim-cli stations MAP...` places again every saved station with the place tool's checks: 27 of 30 before, 30 of 30 now (scenarios 4 to 7 and 12, Germany 3 and 4).

**Passengers through the doors** (`Simulation::walkDoors`): the vehicles' scripts give their doors paths (`doorR0-enter`, `doorR1-exit`: from the kerb into the vehicle and back). `ObjectCatalog` reads them. Each time someone gets on, they walk from their place in the queue to the door and in; each time someone gets off, they walk out of the door and set out on foot from there. The doors used are those on the side of the stop.
- Under the ground, people walk to a platform from an entrance of the station (`$station_metroEntrance`, the stairs) and come up by one, the nearest to where they go, within 75 m of the platform.
- Assumed: the vehicle waits until those walking through its doors are in or out; the engine's own waiting rule for its walkers was not found. The choice of entrance and the 75 m reach are OpenCiM's.

Tests: the stop tracer points along the lane; two stops give one ribbon 2 m wide from halt to halt, in the line's colour, flashing while selected; trying a stop gives a pale hop. In scenario 1, passengers walk through the doors beside the buses (9 at once at most in 200 s); in scenario 4 the 10 platforms are reached by an entrance. All 180 test cases pass.

Missing or still assumed:
- The per-cell masks of the `.bmp` files (FUN_100e8670), used when two items are not both cover or block items, are not checked yet.
- `extraPathMaterial` (line+0x154): where the engine uses it was not found. The paths get no fog or light.
- The door walks were checked by tests, not yet watched in the window.

**Showing and hiding the paths** (follow-up): in the original, each line's path is drawn in the city while `$line.visible` is set, at all times, not only in the line tool. `linepanel.script` has an eye per line and an eye for all the lines of the selected kind (`toggleShowLine`), and keeps the choice in the line's saved data (`$data["visible"]`, read back by `initLines`); `game.script` sets `$grid.lines.visible = true` at start. The release had none of this; the paths above follow these flags. Checked in the window on "Berlin Foundations": the bus line's ribbon on its lane, arrows moving along the way it runs. Test: the saved game shows 19 hops for its 3 lines; the eye for all lines takes them away, a second click brings them back.

**Look of the paths checked against the game** (follow-up): the original `metro/shaders/path` (path.vertex, path.fragment) and `metro/graphics/path.dds` (an opaque white band with a transparent outlined arrow, 64 x 128, so arrows twice as long as the ribbon is wide) are what OpenCiM draws, with the same formula. Measured in the window, an unselected bus line gives (55, 127, 199) over the road, as the shader gives for `0xC040A0FF` over that road; the selected line flashes towards white, as `selectLine` asks. Remaining difference: where our lanes through a crossing do not line up with the road's (0.3 m on a 6 m piece in Berlin), the ribbon shows the same small kink the vehicles drive; the engine's own curve between path nodes (FUN_10084bc0, FUN_10084cc0) is not checked against ours yet. All 181 test cases pass (one run earlier showed one failed case that a full run afterwards did not repeat; its output was not kept).

### 2026-12-19 - Vehicles open their doors, make their sounds and keep their units coupled; lit underground, open stairs, following while turning

Reported: no animation and no sound for any transport; doors should open at stops with passengers getting on and off; metro units look badly coupled. Then, after the bus doors were checked: people going down into the metro find nothing, the underground should always be lit, the entrances' stairs cannot be seen and nobody goes into them, and the camera that follows a vehicle should keep following while it is turned.

**What the scripts give** (`ObjectCatalog`, field list of FUN_10105fa0): `frontAnchor` and `rearAnchor` (2 m when absent, the engine's default), the skeleton and its "default" animation, `doorOpenStart/Len`, `doorCloseStart/Len` and the second set (`...2`), the sounds made with `new_sound(this)` (`engineSound`, `moveSound`, `moveTunnelSound`, `doorOpenSound`, `doorCloseSound`, `hornSound`, `bellSound`) with their volume and distances, and the second value of each `$trailers` entry (the unit is turned round).

**Units coupled** (`Traffic::appendAgents`, `WorldVehicles::appendAgents`, after FUN_10106ea0): the engine sets each unit between two points that follow the way, `rearOffset - rearAnchor` from its rear and `rearAnchor + frontAnchor` further, the origin `rearAnchor / (rearAnchor + frontAnchor)` of the way between them; anchors under 0.11 mean none. OpenCiM put these points half way to the bumpers: 3.3 m from the middle of a metro car instead of 5.5 m, so the ends of the cars swung out in curves. The last unit of `metro-01` (`["metro-01", true]`) now faces backwards, its cab at the end.

**Trains folding at buffer stops** (`Traffic::crossOver`, `RoadNetwork::trackTurn`): at a dead end the way of a metro goes on from one track to the other through a half turn 3 m wide. Station turns already made the train change cab; buffer turns were driven through, the train folding round the turn (5.3 m between two cars). The train now stops at the end and changes cab there too; when the track has no lane the other way under the train (a buffer stop), it comes out on the other track, its end that was at the buffer still there. In a test on scenario 4, the widest gap between two cars of a running train is 0.54 m, against 5.3 m before.

**Doors** (`Transit::doors`, `VehicleAnimation`, after FUN_101152a0): in the engine the doors open from `doorOpenStart` over `doorOpenLen` in the first second at the stop, stay open, then close from `doorCloseStart` over `doorCloseLen` in the last second, when nobody gets on or off; the second set moves the doors of the other side. The poses are computed once as meshes (6 for each opening and each closing, `Agent::frame`), the set used is the one whose doors move on the side of the stop. Door sounds play when they start to open and to close; the bell rings 8 cells before the stop (the engine says 8 path nodes; a node taken as a cell). The steam locomotive's looping animation (`playAnimation("default", 0.6, true)`) plays while it moves.

**Sounds** (`Soundscape::hearVehicles`, `Mixer::play3d`, after FUN_1010e3f0 and the engine's FMOD settings): an engine sound (buses, cars, boats, helicopters, planes) has the volume of the vehicle's acceleration (followed at 4 m/s^2 a second), between 0.4 and 1, and the pitch of 0.2 times its speed, between 0.4 and 1. Rail vehicles have `moveSound`, `moveTunnelSound` under the ground: volume 0.2 times the speed up to 1 (silent when standing), pitch 0.5 + 0.1 times the speed up to 1. Someone stuck for more than 5 s honks, by a chance of one in 50 each second, at a pitch between 0.8 and 1. Volume as FMOD with rolloff 1: full within `minDistance`, then `minDistance / distance`, nothing beyond `maxDistance` (faded over its last tenth here); a sound does not start when the camera's zoom is beyond its `maxDistance`, as in the engine. The 32 loudest loops play. The underground view hears the tunnels only. The game's sound volume applies. Assumed: the speed is taken in m/s; a vehicle is under the ground when 3 m below the terrain (the engine reads its lane's tunnel flag).

**Lit underground** (`CityRenderer::drawScene`): in the underground view, stations, tunnels and trains have their lamps on at any hour.

**Entrances' stairs** (`ObjectDef::groundMask`, `pave`): an entrance (`GRID_ITEM_TUNNEL | COVER | ENABLE_BASE`) paved the whole of its footprint, so the ground covered its well and the steps could not be seen. Its `.bmp` (4 pixels a cell) leaves the well open; the ground is no longer paved there. People who reach an entrance walk down its steps, and those who come out of a train walk up the steps of the entrance they leave by (`Simulation::walkStairs`), the steps taken from the model (its lowest point and the flight leading to it). The elevated stations' stairs, which go up, are not walked yet.

**Following a vehicle** (`CameraFollow`): the right button stopped following as soon as it was pressed, so turning the free camera let the vehicle go. Now only a right click without dragging stops it; dragging turns the view around the vehicle, which goes on being followed, also when the mouse reaches an edge while turning.

Tests: metro-01's anchors, turned cab, door times and sounds are read; its poses open the left doors with the first set and the right ones with the second; in scenario 1 doors open and close 50 times in 150 s, their poses show, engines are heard; a metro line of scenario 4 keeps its four cars within 0.54 m, the end cab turned in every position, and people go down and up the entrances' stairs; dragging with the right button keeps following, a right click lets go.

**Side of the doors, as the engine does it** (follow-up; `Simulation::openSet`, `Simulation::walkDoors`): reported, people leave the metro on the wrong side. OpenCiM picked the door set and the doors people use by whichever side lies closer to the stop's point, which for the metro is on the track, so the side was a matter of chance. The engine does not look at where the platform is: FUN_101152a0 uses the first door set, unless the path the vehicle came in by is flagged GRID_PATH_ALTERNATIVE_STOP (0x40000), and then the second set (`doorOpenStart2` and following). The station scripts give these flags (`metrou_station0`: `t-i7`, `t-k7` GRID_PATH_STOP, `t-m7`, `t-o7` GRID_PATH_ALTERNATIVE_STOP), so each direction of a track opens the doors of its own side. OpenCiM now does the same: the flag of the last flagged segment the vehicle came along picks the set; every stop of a bus, tram, boat or helicopter has GRID_PATH_STOP and opens the first. A unit facing against its way (the engine's unit flag 0x7c & 2: the turned end cab of `metro-01`, every car of a train that changed cab) has its sides swapped and opens the other set. Checked on scenario 7, unit by unit at every metro stop: the side of the doors that open faces the platform in every case, against two whole stops and every end cab on the wrong side before the swap. People get on and off only through the door paths on the side of the set that opens (the side on which its doors move in the model); those waiting come to them from that side. A model without door animation keeps the doors nearest to the stop. The engine never reads the door path names (`doorL0-exit`, `doorR0-enter`...). Not watched in the window yet.

**Turning objects with the keyboard** (asked; `GridPlayer::turnPlaced`, `keyName`): with the place tool, ";" and ":" turn the object a quarter turn each way, as the right button does (it turns it one way only). OpenCiM addition: the original has only the right button.

**Waiting on the platform** (`Simulation::queueSpot`, `Simulation::platformOf`): in the original's underground view the passengers stand all along the platform beside the train. OpenCiM put them in rows behind the stop point as at a bus shelter, which for the metro is on the track. They now stand spread over the platform item beside the stop (the GRID_ITEM_STOP model of the station, `station_metrou0a`/`0b` and the like, on its floor, ends kept clear), facing the track, and go from there to the open doors. Where they stand is OpenCiM's: the engine's rule for the places on the platform was not found.

**Elevated stations' stairs** (`Simulation::findEntrances`): `metroe_station0.script` builds each of its two flights from pieces of one cell, each 1.5 m higher (`stairs_metroe0a05`), down to a landing on the street (`stairs_metroe0b`). Their models have no walk paths; OpenCiM chains the pieces from each landing and walks people up and down along them. Before, at elevated stations people vanished at the foot of the station (161 times in ten minutes of scenario 7, none now).

**Trains held for good, and metro-04's other side** (follow-up): with people spread over the platform, each was still sent to a door by its number, up to 80 m away, and the train waits for those walking to its doors: in scenario 5 a train stood at its stop for the whole ten minutes, as new people kept coming. Those getting on now go to the open door nearest to where they wait, among the doors alongside the platform (a train longer than its station has cars beyond its ends). `metro-04` gives its second door set with negative lengths (`doorOpenStart2 = 14`, `doorOpenLen2 = -2`: the animation played backwards); OpenCiM took it for no second set, so its turned end cab opened on the track side. The engine's `start + length * fraction` takes them as they are, and so does OpenCiM now. It is the only vehicle of the game with such times.

**Checked on every saved game with lines** (ten minutes each, a probe counting by kind of way): buses, trams, metros and helicopters; nobody finds no door, nobody finds no stairs. On the ten saved games with a metro, 2,635 people got on and 2,204 off a train (Munich 1990: 1,436 on and 1,163 off, against 734 and 381 while trains were held); 60 of these used a door whose outside did not face the platform's middle, 36 of them in Munich 1990 (not looked into further); unit by unit, every open set faces the platform. Scenario 4 starts with its lines stopped, as saved. No saved game has a boat line.

### 2026-12-20 - Map editor: roads shown while laid, and roads that no longer stand on each other

Reported: the map editor still lays roads badly, it must work as the original; the DLC buildings do not all seem to be there.

Seen in the window (a new map, drags with the mouse): the road being drawn was not shown until it was built, only its price; a large road dragged across a small one was built over it, the two overlapping, with bits of road missing on both sides of the crossing.

- **What a tool plans is drawn** (`Simulation::pieceAgent`): the preview only knew the rails' and metro's models; a road piece, an alley or an object of the editor had a model only once one of its kind had been built. They now get their model the first time they are shown, so the whole way shows under the pointer while dragging, marked when refused.
- **Roads on roads** (`MetroLayout::blocked`, after FUN_100ea530): the engine finds two items on the ground (GRID_ITEM_COVER) in each other's way when they share a quarter of a cell, whatever their nodes. OpenCiM let any two way pieces of different nodes overlap, so a large road could be laid over a small one (the pieces of the small road under its pavement stayed). Two roads or alleys on the ground now meet when one covers the middle of the other's node; the tool then refuses, as the original does ("In the way"). Pavements that only touch at a join (an avenue or a tunnel's end beside a large road) are still let through: the engine's own rule would refuse them too (they share cells), kept for now.
- How the original joins a small road to a large one, read on Berlin: the junction `large_small_j4` (12 cells long) covers the small road up to 6 cells from the large road's node, the small road starts again 8 cells away. A small road dragged to 8 cells from a large road's node gets `large_small_j3`, a second one from the other side `large_small_j4`, as on the map; ending 4 cells away, on the large road's pavement, is refused.
- Checked as well: a drag straight then diagonal gives dead end, straight pieces, `small_turn45r`, diagonals and `small_diagend`; the grass seen in the corner of the turn is the model's own (on the game's maps the ground there is paved).
- **DLC buildings**: the editor's building menu lists what the map's location loads (its `$envsets`): Paris, London, New York, California, Tokyo and St Petersburg each bring their own buildings, the German, Austrian, Dutch and Finnish locations the game's. Checked: a new map in "France" lists the Paris buildings. As in the original, a map does not offer the buildings of other locations.
- Still OpenCiM's: a road dragged across another of the same kind makes one junction at the crossing; the engine looks for joins only at the two ends of a drag (FUN_100f2e60 is given the first and last flags only there) and would refuse it.

Tests: the editor's roads test moves its alley and tunnel off the avenue's and the large road's pavements, where the stricter rule refuses them; 63 of 63 checks.

### 2026-12-20 - Metro view, train paint, the catchment while placing a stop, every location's buildings

Reported: the camera goes back to the surface when adding a metro stop to a line; no label then; rain shows on the underground rails; one train has a texture fault; the stops should show the buildings they serve while being placed; the editor should offer every building of every location, sorted by country and category (tabs rather than one long list).

- **No weather underground** (`CityRenderer`): the underground view copies the frame options with no rain, wet ground or snow, so the rails no longer shine with rain.
- **The underground view stays while building the metro** (`content/opencim/scripts/game.script`): `minimap.script` forces the underground view for the subway track tool and goes back to the surface on any other tool. OpenCiM keeps it for adding stops to a line and for placing a metro station; any other object still goes back to the surface. A game script of an add-on must define `updateERA($year)`: `game.script` calls it on each (without it, the scenarios failed to load).
- **Planned stops** (`GridPlayer`): a stop planned and then dropped is sent `onDestroy` before going, as a built one is, so the scripts take its label away.
- **Train paint** (`ObjectCatalog`, `CityRenderer`): the trailers of a train (`metro01b` behind `metro01`) were not painted in the company colour while the cars that pull them were, so the cars of a train alternated. A trailer now takes the `$type` of the vehicle that pulls it. The colour is the company's: scenario 7 sets `$companyColor = 0xFFFF0000`, hence red trains there.
- **Catchment while placing** (`mappicture::overlay`, `Grid::plannedStops`): with a stop tool, `ui.script` turns on GRID_VIEW_CATCHMENT. The engine's value (FUN_100eafd0) goes through the whole list of stops, the one under the pointer included; OpenCiM counted built stops only, so nothing changed while moving the tool. The stop under the pointer now counts (bus stops and the stops the stop tool places), and the colours follow the pointer.
- **Every location's buildings** (OpenCiM addition; `ObjectCatalog::addAllLocations`, `Grid.locationBuildings()`, `content/opencim/scripts/environment.script` and `buildings.script`): the catalog reads the buildings of every location's envsets. One whose model the map's location has already keeps its name; any other is added as `location:name` (`france:grocery-01`), also when a saved map is loaded. The building menu gets a tab for each location (the map's own first, then by name, then the add-ons' buildings), the category list showing the categories of that tab. `$level.$buildings` stays as the original has it. The tabs are put on the game's object list by a script that watches for the building menu, since the menu itself is the game's script.

Checks: scenario 7, bus stop tool: the buildings near the pointer turn green and the colours move with it. New map in the editor (Germany): 13 location tabs and Add-ons; France - Commercial lists the Paris shops; a Paris grocery placed on the German map. Underground in scenario 7: all cars of the train in the same colour.

Follow-up, same day (reported: transport colours not as in the game, people vanishing in the metro stations and never seen on the escalators or in the hall, no labels on stations built on a new map, the monorail):

- **Vehicle colours, as the game paints them** (`CityRenderer`): `linepanel.script` gives each line `$line.color = $companyColor`, and the game's `shaders/default/colorize.fragment` does `diffuse.rgb *= mix(1, colour, normalmap.a)` when the material has a normal map, else with the diffuse map's alpha. The paint mask of the game's vehicles is the alpha of their normal map (the material's normal entry has mode 8, its source `*_c.png`, 273 materials such as `metro01_n.dds`). OpenCiM guessed a mask from the specular map and repainted the car in the colour; the vehicles of a line now take the colour exactly that way, without guessing. The Berlin metro is dark with the red band only.
- **People in the underground stations** (`Simulation::walkDoors`, `findEntrances`): those getting off walked 2 m out of the door and were hidden until they came up the street stairs. They now walk along the platform to the foot of the escalator, then up it, through the hall and up to the street. `metrou_station0.script` builds the flight from the platform out of `stairs_metrou0a05` pieces (one cell, 1.5 m higher each) up to the hall (`service_metrou0`); the street entrance (`stairs_metrou0b`) comes down into the hall. The entrance's stairs are joined to the flight whose top is nearest to their foot, so those going down to the platform take the same way. OpenCiM's: the models have no walk paths; the way through the hall is a straight line.
- **Labels of new stops** (`Grid::changed`, `GridStop::announced`): a built stop was told to the scripts (`transportStopCreated`, which gives the label in `ui.script`) only if its object did not exist yet. When the view or a tool had asked for it between the build and the update, it never got a label. Each built stop is now told once. Checked in a new Berlin sandbox: an underground station and a monorail station built with the game's tools both show their labels.
- Monorail station on water: FUN_100ba2e0 checks every item of types 10 to 13 without a parent (half its cells dry, its height within 5 x 128 of the average ground), and the monorail's station is GRID_ITEM_SMALL_TRAM. Tried and left out: OpenCiM stands it 0x240 over the highest ground, so the slope test refused it nearly everywhere, and with the water test alone no place was left on Tokyo 2004-2008 for the monorail test. Where the engine stands the add-on's station is not known.
- Station placement, compared with FUN_100ba2e0: the underground station's checks are the engine's (half dry, and every cell of the tunnel items at least its height (`type.height << 8`) above). The refusals seen in Berlin were on the river.

- **Catchment while placing a station, a dock or a heliport** (`GridPlayer::plan`): their stop items (the platforms) count as the stop under the pointer, so every stop of the game shows the buildings it would serve as it moves. Checked with the monorail station and the elevated metro station.
- **Monorail line through the game's panels** (checked in a new Berlin sandbox): two monorail stations, a track between them, a tram-type line made with the line panel (first stop, second, first again: closed), a `mono-01` given to it and the line started: the train runs (169 m, then 583 m). No hold seen. The monorail trains are not on sale in 1980 (their dates are Tokyo's); the test gave one directly.

- **Monorail riders use the station's stairs** (`Simulation::findEntrances`, `Transit::climbs`): Tokyo's station (mono-station.script) brings one flight of stairs (`stairs_mono`) from the street up to its platforms, but people walked straight to the platform, 7.75 m up, and appeared there. The flight's foot and top come from its model (the middle of its lowest and highest vertices: 7.6 m high); its foot, 2 m out on the street, is the station's entrance. The platforms within 20 m of it are reached by those stairs as the metro's are: people come to the entrance, climb, wait along the platform, and those getting off walk along it to the stairs and down (the walk is OpenCiM's: the add-on has no walk paths). Checked on Tokyo 2004-2008: 3 people carried in 20 minutes, 3 at once through the doors, people on the stairs; in a Berlin sandbox the train comes in, stands and leaves on time (3.8 km in a few game hours, no hold). The monorail test now checks that its platforms are reached from the street by the stairs.
- **Nothing under the ground through the water** (`CityRenderer::cull`, `lid`): a metro tunnel laid under the Spree showed as a band through the water in the surface view, the tunnel's box standing a little above the river bed. Above the ground the renderer now leaves out tunnel pieces whose top lies below the ground, or below the water's surface over a river, and the trains and people more than 2.5 m below it; ramps reach the surface and stay. The underground view is unchanged. An underground station cannot be put in the river (FUN_100ba2e0: half its cells dry), as checked: "On water."
- **Monorail stations on water, undone**: the check of the previous entry is taken back (see above), and the full suite is back to 186 of 187.

Not done yet (reported, still open):

- Monorail: labels and laying. Seen in scenario 7: a monorail track starting over a building keeps its height (0x100 over the building) and comes down towards its end; the station's preview stands on the ground and is refused on the square (not looked into further).
- A monorail station's second label stands some way off the station.
- The world trains test (`vehicles do not run through each other`) found 4 overlaps against at most 2; not looked into.

### 2026-12-20 - Passengers standing still on the platform, and getting in through the side of the cars

Reported (screenshot of an underground station, a platform between two tracks): people stand on the platform and do not move; some get into the train without going through the doors.

- **Each way on its own side** (`Simulation::queueSpot`): the two stops of a platform between two tracks (one per way) put their queues over the whole width of the same platform, in the same places. Beside a train that had come in, those waiting for the other way stood still among the others, as if it were theirs. People now wait on the half of the platform along their stop's track, facing it (between 0.08 and 0.36 of its width from its middle).
- **A place of one's own** (`Simulation::queueSpot`): the place on the platform came from the rank in the queue, so whenever someone got on, everyone behind jumped to another place. It now comes from the person's number and the stop, and stays the same while they wait.
- **Only doors that open onto the platform** (`Simulation::walkDoors`): among the doors of the open set, those whose outside does not face the platform's middle line are left out. Before, a person sent to one of these was put on the track side of the car and went in through it (60 such uses on the ten saved games with a metro).
- Not changed: a train lets one person on and one off each second, as the original (`kBoarding`; every door at once with the Remastered option), so at a busy stop the last ones wait beside the open train for over a minute.

Checks, ten minutes each: Berlin 1988-1991, 351 on and 305 off; Munich 1990-1991, 1,468 on and 1,133 off; no door used that does not face the platform, none without a door. Longest wait beside an open train of one's line: 35 s and 72 s, the time for the queue ahead to get on one a second. Not watched in the window yet.

### 2026-12-20 - The game's icon on OpenCiM.app and opencim.exe

Reported: the game's icon was neither on the released `OpenCiM.app` nor on `opencim.exe`. It was only read at build time from the Steam shortcut of the computer that built OpenCiM, so the release (built on GitHub) had none.

- **The icon is now in the repository** (`src/app/assets`): `opencim.icns` is the Steam shortcut's icon (16 to 512 px); `opencim.ico` holds the three images of `Cities In Motion.exe` (16, 32, 48 px, read from its resources) and a 256 px image from the `.icns`, for the Windows Explorer. Same drawing in both.
- **macOS**: the release puts `OpenCiM.icns` in `OpenCiM.app/Contents/Resources` and names it in `Info.plist` (`CFBundleIconFile`). The `.icns` is also built into the executable (`MacIconData.h`, generated by CMake), so `src/app/MacIcon.cpp` shows it in the Dock even outside the bundle; `cmake/set-mac-icon.sh` gives it to `build/opencim` in the Finder. Steam's shortcut is no longer looked for.
- **Windows**: CMake generates `opencim.rc` (icon resource 1), so `opencim.exe` has the icon in the Explorer; SDL takes the executable's first icon for the window and the taskbar.

Checks: build on Apple Silicon; an `OpenCiM.app` packaged as the release does shows the game's icon in the Finder. The Windows build is not checked here (next GitHub release).

### 2026-12-20 - Start month of a sandbox game

Asked: a box beside the start year of the sandbox menu, to choose the start month.

- **The original**: `metro/ui/menus/sandbox.script` only chooses the year, in a number box from 1920 to 2020 by steps of 5, and always starts on the 1st of January (`mkdate(1, 1, year)`); `main.script` hands `$selectedDate` to the campaign as its start date.
- **OpenCiM** (`src/ui/SandboxMenu.cpp`, applied when the script is read, as the graphics menu): a "Mois :" box (Month, Monat, Mes) right of the year's, built with the game's own number box (`createNumberEdit`) and showing the game's month names (`$map_date_months`). Its arrows go from December to January and back. The start date becomes the 1st of the chosen month of the chosen year.

Checks: in the French game, the box shows beside the year; its arrows change the month; a game on Amsterdam started in "Octobre 1980" opens on Wednesday 1 October 1980 (shown in the time bar).

### 2026-12-20 - Brighter clear days in the day and night mode

Reported: London on a fine day looked grey and dull (screenshot of 1 January 1980 at noon, day and night, seasons and clear weather on).

- **Cause**: the light of the day and night mode (`lightingAt`, OpenCiM's own values chosen by eye) had a sky light almost neutral grey and nearly as strong as the sun, so shadows were barely darker than sunlit walls and everything looked flat. The horizon of a clear day took the location's beige fog colour, and the low winter sun stayed orange at noon.
- **Now** (`src/game/Lighting.cpp`): the sky light of a clear day is weaker and bluer (0.50 to 0.52, 0.58 to 0.60, 0.74 to 0.76), the sun stronger (1.75, up to 30 % more when it is low, as the original's exposure rule does), white from 16 degrees up instead of 30, and the clear horizon pale blue with a little of the location's haze. Clouds and mist (`Weather::apply`) still turn it grey. The classic light (fixed hour, the original's) is unchanged.
- **The original's HDR lighting** is done the same day (next entry).

Checks: screenshots of London on 15 June at 14:00 and 1 January at noon, before and after; tests.

### 2026-12-20 - The original's HDR lighting (bloom, exposure, saturation)

The game's "HDR lighting" option (`$bloom`, on by default) and its saturation slider had no effect. They now do what the engine does.

- **What the engine does** (GSystem.dll, `gsBloomEffect_OGL`: input `0x100352a0`, output `0x100316d0`, fields read in its constructor `0x100315d0`; shaders `shaders/bloom/*.fragment`; script `metro/scripts/engine.script` lines 266-294): the scene is drawn into a floating point picture; its colours squared (`scale`) go into four levels of 512x256 to 64x32, each blurred across then down (`blur`); the root mean square of the red of the 64x32 level is the measured light m, and the exposure E follows it with a half-life of one second (from 0.5 at first, 1.0 if it goes wrong); the levels are added 0.40, 0.30, 0.20, 0.10 (`add`); the final pass shows `(scene + bloom) * 0.9 / (3E + 0.1)`, with the saturation (`mix` towards grey by `saturation + (1 - saturation) * weight * (max - min)`) and a soft clip of what is brighter than white (`final`). Constants read in the DLL: 3.0 (`0x10159514`), 0.1 (`0x1015661c`), 2048 (`0x10159adc`), lightness 0.9. The levels keep the picture's proportions (the written part of the 2:1 targets); the rest stays black and counts in the measure, as in the engine.
- **Saturation**: `MAIN.$saturation` of the location script (0.5 St Petersburg, 0.6 Germany and Ulm, 0.8 Finland, Tokyo and New York, 1.0 the others) times the menu's. It rises from grey in half a second when a city is shown (engine.script). Not done: in scenarios the engine first stays grey 3 s, then turns to colour in 3 s.
- **The scene's light with this option**: linear, as the game's shaders (`color.fragment`): `(ambient + diffuse) * texture`, the light's colours times the location's magnitude (`ARGB * magnitude / 255`), times the usual material colour 0x80 (63 of the 69 materials sampled; 5 have 0x40); a shadow takes 80 % of the sun away (`shadow.fragment`: `diffuse *= 0.2 + 0.8 * shadow`); the occlusion map darkens the texture under every light (`maps.fragment`). Without the option, OpenCiM's light stays as before.
- **Day and night (OpenCiM's)**: the light of `lightingAt` brought to the location's strength (`hdrLighting`); the exposure does not go below 0.12, or the original's automatic exposure would turn the night into day (measured: day 0.19 to 0.29, night with its lamps 0.12, dusk 0.065).
- **Code**: `src/render/Bloom.cpp` (the passes, written again for OpenGL 4.1, the measure read back a frame later without waiting), `CityRenderer` (RGBA16F picture, `uHdr` in the shaders), `GraphicsSettings` (`$bloom`, `$saturation`), `Location` (`MAIN.$saturation`), `hdrLighting` in `Lighting.cpp`. The landmarks' glow pass copies into a picture of the same format (OpenGL refuses a multisampled copy between formats: error 1282 at night). Secondary views keep the light without bloom, as before.
- **Cost**: measured with `--benchmark` on London, M1 Pro, 1512x945: 0.4 ms more a frame at most (9.1 to 9.5 ms at 150 m, 32.6 to 33.0 ms at 1500 m). Nothing in the simulation.

Checks: screenshots of London with the original's fixed light (8:30) and with day and night on 15 June 14:00, 1 January noon, 20:30 and 23:30.

### 2026-12-20 - Rain: wet ground, puddles, spray, lightning and its sounds

After the weather mod of Pfahli's OpenCiM (GPL-3.0-or-later, `port/data/mods/weather`), its rules and values written again for OpenGL. Traffic is not slowed (asked).

- **Water on the ground** (`Weather.cpp`): a film and standing water counted in game hours (30 s a game hour here): the water rises with `rain^2 * (0.8 + 2.2 heavy)` and dries by `0.15 + 0.1 water` an hour, between 0 and 8; puddles are `(water - 1) / 2`, reached at 0.1 a second. A map opened in the rain starts with water 3.
- **Wet ground** (`wetGround` in `CityRenderer.cpp`, from `wet.glsl`): on roads, pavements and squares a little darker and 15 % more saturated, a sheen as the puddles come; puddles first in the gutter along the kerb (up to 45 % of the road there), a few in the lanes and on pavements, never across a kerb; ripples while it rains; the grey sky in them, between 62 % and 110 % of the dry ground, and never brighter than it but in a flash. Grass only 3 % darker.
- **Where the kerb is**: the ways are drawn from above into a 1024x1024 map of 256 m around the camera (4 roadway, 3 pavement, 1 verge), again when the camera has moved 96 m or the ways changed; their distances to the kerb (8 rays out to 2.2 m) are baked once into a second texture, so the ground reads one texel. Puddles fade out at 300 to 400 m.
- **Spray** behind moving road vehicles from a quarter wet (the threshold and strength of the mod's `spray.particle`; the look is OpenCiM's, the mod's drops were too faint to see): from each rear wheel a mist that rises, spreads to 1.3 m and is left behind in about a second, and droplets thrown up at 1 to 3 m/s, slowed by the air and falling back, drawn as short streaks; full from 30 km/h; up to 96 a car, the 48 nearest cars within 140 m, computed on the GPU without state. The simulation only passes each car's speed (`Agent::speed`).
- **Lightning**: a strike every 10 to 60 s, closeness at random: a flash of 0.35 to 0.8 rising in 0.05 s, halving every 0.12 s; thunder 0.5 to 6 s later, close, mid or distant by closeness, pitch and volume by it.
- **Sounds** (`Soundscape`): light rain, rain, heavy rain on roofs, wet traffic, at the mod's levels; seven CC0 files from freesound.org in `content/opencim/weather/sounds` (authors in `LICENSES.txt`). No credit in `THIRD_PARTY.md` (asked); the code comments name the mod.
- **Cost** (`--benchmark`, London, rain, M1 Pro, 1512x945): puddles and the surface map within the noise (first version with 40 reads a pixel: up to 12 ms, hence the baked distances); in all 13.0 ms at 150 m, 45.0 ms at 1500 m. Nothing in the simulation but one float a car.
- **Found**: the dark patches on London's roads, dry or wet, are the game's asphalt texture.

Checks: screenshots of London in clear weather, rain and storm, 15 June 14:00; tests (the only failure is the known one, `test_installation.cpp:3616`, trains overlapping).

### 2026-12-20 - The original's water

OpenCiM's water (a flat turquoise sheet, nearly opaque, with the city mirrored in it) is replaced by the original's, read from the game (`metro/shaders/water/water.vertex`, `water.fragment`; `waterMaterial` in `metro/scripts/engine.script`).

- **Shader**: four scrolled samples of `water-n` and `water-n2` (scales 0.0527, 0.0313, 0.0898, 0.0703, the original's speeds), normal `n1 * n2 + n3 * n4`; sun diffuse and specular (glossiness 128) with the material 0xAA0C1010 and specular 0x606060; the sky map `textures/envmap.dds` reflected with `0.2 * (2 + 1.4 dot(n, view))`; shadows as the original (diffuse `0.2 + 0.8 shadow`, reflection `0.5 + 0.5 shadow`); alpha `(0xAA / 255 + r)` times the depth.
- **Depth**: the alpha of the original's vertices, `clamp((-0x140 - height) >> 2, 0, 255)` doubled (GSystem.dll `createWaterVertex`, as in Pfahli's OpenCiM `docs/renderer/terrain.md` section 7), read per pixel from the terrain's heights: the bed shows near the banks, with the original's foam `(0.55, 0.55, 0.60)`; the waves' alpha `1 + 0.1 wave` (no vertex waves: still one sheet).
- **Kept from OpenCiM**: boat wakes and rain rings on the surface; the sky map dimmed at night (the original has no night).
- **Option**: "City mirrored in the water" (`$waterReflections`, graphics menu, off as the original): the old mirror picture of the city, in place of the sky map.
- **Cube maps**: `DdsImage` reads the six faces, `TextureCache::cube` uploads them.
- **Cost** (`--benchmark`, London, M1 Pro, 1512x945): without the mirror 11.6 ms at 150 m and 29.0 ms at 3000 m, against 13.0 and 39.6 ms with it (the old default).

Checks: screenshots of the Thames by a bridge at 14:00 and 23:00, from 160 m and 40 m.

### 2026-12-20 - Rain and snow that can be seen

Rain was drawn but could not be seen: drops 0.3 to 0.5 pixels wide, at most 4 pixels long, and their opacity divided again by their width (a seventh at 250 m). Snowflakes under a pixel, and a chosen snowfall could open in a lull (0.18). A storm kept sharp sun shadows. All OpenCiM's own (the original has no weather).

- **Rain** (`kFallVertex`, `drawPrecipitation`): drops about a pixel wide, as long as the streak a drop falling 6 to 9 m/s draws in a 1/30 s exposure (0.25 to 0.6 m, 3 to 30 pixels); far drops at 45 % from 400 m instead of vanishing; 24000 instead of 14000; density `rain^1.4`, so a normal rain is about a third of a downpour, its drops shorter and fainter (opacity 0.40 near, 0.55 far, times `0.45 + 0.55 rain`). No grey overlay.
- **Snow**: flakes of 2 to 6 pixels across, varied, at 55 % far away; density `sqrt(snow)`; the chosen "snow" weather never drops below about half (its lull 0.55 instead of 0.24).
- **Light under a covered sky** (`Weather::apply`): the sun `(1 - 0.95 overcast) * (1 - 0.7 max(rain, snow))` instead of `1 - 0.8 overcast`: no shadows in a storm, the light of the sky alone.

- **Cost** (`--benchmark`, London, M1 Pro, 1512x945): rain 11.0 ms at 150 m and 38.1 ms at 1500 m, storm 10.9 and 37.2 ms, snow 11.1 and 44.4 ms (the drops are instanced quads; the frames are faster than before mostly because the water no longer draws the city twice).

Checks: screenshots of London from 250 m in rain, storm and snow, 15 June 14:00.

### 2026-12-20 - Restrain HDR glare and light the Paris monuments

- HDR no longer runs the separate landmark/sign halo before its own bloom. Night bloom fades to 25% strength; night lights use half-strength input values to match the HDR lighting scale before exposure. A shared highlight shoulder preserves hue and stone detail instead of bleaching bright surfaces towards white.
- Four inward-facing projectors reveal the Eiffel Tower's lower arches and first-deck underside. Additional downlights illuminate the paving between the legs.
- The obelisk model has four warm ground projectors, with cone, range, surface normals and material occlusion; the profile also follows its distant mesh.
- Checked OpenGL captures at 23:30 of Westminster/Big Ben, the Arc de Triomphe, the obelisk and the Eiffel Tower with installed game data; no rendering errors.

### 2026-12-20 - Arc de Triomphe floodlights and ground contact

- Replaced the Arc's uniform monument emission with aimed ground floodlights, separate low/upper beams, and interior vault fixtures. The local mesh shadow atlas now covers the Arc too; softened shadow sampling and a small indirect contribution retain the sculpture relief. Distant meshes reuse the same rig.
- Reference: nocturnal photographs and recessed perimeter fixtures in https://www.lightzoomlumiere.fr/photos/christo-arc-de-triomphe-emballe-dates-souvenirs-lumiere/ and https://wakamaga.com/entry/arc-de-triomphe . This is an artistic approximation, not a survey of the real installation.
- Verified the apparent floating was not a height error: the Paris03 terrain around the monument and its placed base are both at 6 m (mesh minimum approximately zero). Added broad reflected illumination on the paved forecourt and a soft approximation of contact shadows around its four piers, following placement rotation and scale. The shared lamp field now carries colour and intensity separately so the Arc's reflected pools remain subdued.
- Build and unit suite pass. OpenGL night captures checked from two sides, with a daylight check; no rendering errors.

### 2026-12-20 - Water appearing on dry terrain

- The water fragment shader used terrain depth alone and ignored the grid's water flag (`0x2000`), so it flooded dry depressions too. It now rejects dry cells before evaluating shoreline depth, waves or reflections, while retaining the underground excavation mask.
- Reproduced false pools beneath trees in two southern Paris areas (camera targets 2400,2880 and 1660,2880); both return to dry terrain after the fix. Checked the Seine near the Louvre with city reflections enabled as well. Build and unit suite pass; captures report no rendering errors.

### 2026-12-20 - Preserve company logo whites in the sandbox menu

- `UiRenderer` now implements the original `metro/ui/menus/logo.fragment` for controls using `logo.shader`: blend the company colour at 80% with the source image using `clamp(2 * red - 1, 0, 1)`. Previously ordinary texture multiplication tinted the white areas as well.
- Logo batches are kept separate from ordinary images and secondary-view masks; parent/control opacity still applies. Checked the French sandbox menu with blue and red company colours, comparing the previous multiplication and the restored shader on the same logo. Build and unit suite pass; no rendering or script errors in the final captures.

### 2026-12-20 - Wet paths, sky reflections and finer tyre spray

- Reproduced the saturated white park paths in Amsterdam near 1963.5,1204.5. `GRID_ITEM_ALLEY` was missing from the renderer's way classification, so paths used the glossy miscellaneous-object wet highlight. Alleys now use a porous wet-ground material, preserving the authored atlas. UI image batches also restore shared texture wrapping and bind a valid float mask texture after the world's integer terrain textures.
- With the day/night or weather sky active, water now reflects that sky's horizon, zenith, clouds and sunlight instead of the original fixed sunny-city cube. The classic cube has a little reflection roughness, and optional scene reflections use a smaller wave distortion.
- Replaced large wheel droplets/puffs with small ballistic streaks and short, low, elongated haze. Rear axle/track estimates come from the vehicle, with pitch and reversing accounted for. Stable per-car/unit seeds replace the position-dependent seed that reshuffled the effect during movement. Density follows speed and standing water; distant subpixel drops lose coverage instead of widening into white beads. This remains a short-lived procedural approximation rather than a persistent fluid simulation.
- Validation: build and unit suite pass; rainy Amsterdam park captures and repeated sandbox frames checked. A controlled 24-frame moving-car render compared 0 and 17 m/s with the same camera: spray appears only with speed, changes over time and stays subtle; OpenGL error 0.

### 2026-12-20 - Fires and fire engines

- Real rule read in the engine (GSystem.dll, grid update FUN_100c48c0, created by hand in Ghidra at 0x100c48c0 because the analysis had not found it). Every cell of the grid is looked at once a game second; each draws `(rand() & 0x1f) << 15 | (rand() & 0x7fff)` and its first building catches fire on 0, the second on 1, and so on: one chance in 2^20 a building and a second. Only `GRID_ITEM_BUILDING` items wider than 3 cells both ways and with homes or jobs (type `+0x2e8` and `+0x304`, the arrays of addHomePlaces and addWorkPlaces) burn, never in the editor (markers shown) nor with `disableEvents`, and only when the era has a fire engine (game.script's first `GRID_VISIT_EMERGENCY_FIRE` car of the era mask). `$grid.startFire` (grid `+0x24c`) forces the next one and goes down.
- The fire is the `fire-medium` object (environment.script), 6 cells square: anywhere on the building wider than 6 cells, else at its corner one cell out; timer 120 (0x78), counted once a second. Up to three fire engines are placed with the same timer on the road ways nearest to it (FUN_100e24f0 and FUN_100e21e0: the ways within 1.5 times the nearest squared distance, height counted 16 times, one drawn each time, kept if none stands within 3 cells). The engine scripts are `GRID_ITEM_TIMER` with `GRID_PATH_BLOCKER` paths: they hold up the traffic. Here they are halted emergency cars in the traffic, warning lights on, so the cars behind wait and then take other ways. OpenCiM's: they stand along the lane where the original turns them a random quarter.
- The object's script is told `onCreateInstance` and `onRemoveInstance` (events 0xc and 0xd): fire-medium.script puts "A fire is raging!" in the news ticker (clicking it shows the place) and counts `$yearlyFires` for the annual report. Its crackling loop (`engineSound`) is heard as the vehicles are.
- Measured rates: Helsinki 1154 buildings may burn (about 4 fires an hour of play), Amsterdam 1106, Berlin 2818 (10), Tokyo 3457 (12), London 1995 4848 (17 an hour; its saved game counts 14 fires in the year so far, a game year lasting some 53 minutes).
- Particles: `new_particleEmitter` and `new_emittingParticleEmitter` are now script objects that keep what the scripts set (FUN_1005e550, defaults of FUN_1005dcf0), with setParticleScale, addColorRange and setTexture. `ParticleField` (src/game/ParticleEffect.cpp) runs them as the engine does (spawn FUN_1005c3f0, life FUN_1005c020): speed and angle round the direction at any bearing, velocity += (gravitation - velocity x airResist) x dt, size growing by `rate` from `from` to `until` seconds of life, colour going from the range's first to its second value, on and off times, and the emitters carried by each particle of an emitting emitter (the sparks' trails). fire-medium.script gives 16 flame emitters, the sparks and the smoke. Drawn as pictures facing the camera with the game's lightsmoke.dds, blended or added, the blended ones from the farthest, lit by the ambient light as shaders/particles does. OpenCiM's: with the enhanced night (lit windows), the flames give their own light. Particles move in the interface's time (real time in the game) and stand still while paused.
- Unrelated fix needed to start the renderer: the tyre spray shader of the current work named a variable `active`, a reserved word for this GLSL compiler; renamed `sprayActive`.
- Verified: build; new tests for the particles (synthetic), for the rule in Berlin (startFire, era 3 engines halted with warning lights within 150 m, 120 s then gone with their cars, nothing while events are off) and through the game's interface in a Helsinki sandbox (18 emitters read from the script with their values, `$yearlyFires` + 1). Full suite: 190 of 191 cases pass; "vehicles do not run through each other" fails on London's city trains (4 overlaps, 2 allowed), and fails the same with fires turned off, so it predates this work. OpenGL capture of a fire at night in Helsinki: flames, sparks, the fire engine with its lights, the red news in the ticker; no rendering or script error.

### 2026-12-20 - Emergency vehicles can be clicked

- The query tool skipped every car without a citizen driving it, so ambulances, police cars and fire engines on a call (services traffic option) and the fire engines at a fire could not be picked. They are now picked like the city's trains and ships: no citizen (`getCitizen` null), the secondary view films the vehicle and gives its model's name and info. Line vehicles still go through their own objects.
- Verified: the sandbox fire test picks a fire engine (model, place, no citizen).

### 2026-12-20 - White dotted seams along pavement edges

- Reproduced under rain on Amsterdam's small-road curve at 894,1002. Terrain coverage was discarded at the pixel centre while road geometry covered individual MSAA samples, leaving uncovered samples showing the brighter scene background along the pavement perimeter.
- Terrain now calculates the road/tunnel/foundation cutout per sample with `interpolateAtSample` and writes `gl_SampleMask`. Lighting and wet-ground shading still run once per pixel. Foundation passes and underground excavation masks follow the same coverage test.
- Checked the same close-up before/after: dotted seams disappear. Render checks pass with antialiasing disabled, 2 samples and 4 samples; no rendering errors. Build, unit suite and whitespace checks pass.

### 2026-12-20 - Fire engines drive to the fires (services traffic)

- User request. With the services traffic option (OpenCiM's own), the fire engines no longer appear at the fire as in the original: they set out from the nearest staffed fire station that has a way there, one after the other (the station's exit has room for one at a time), warning lights on, to the places the original's rule picks (nearest road ways, up to three, 3 cells apart). The fire burns at least its 120 s and goes out once the first engine has worked there 45 s (OpenCiM's); if none can come it burns out after 120 s, at most 600 s. The engines then drive back to their station without lights and leave the streets there (or after 15 min, or 2 min stuck). Without the option, or without a fire station, the original's behaviour stays.
- Verified: new test in Berlin (2 engines, the first there after 46 s, the fire out after 121 s, all back and gone); fire, services traffic, emergency lane change, query tool and vehicle sound tests pass.

### 2026-12-20 - Night windows on working boats

- Recognise the native tug models as boats with cabin lighting, rather than road vehicles. Ships now use window height above the waterline rather than a fraction of the full mesh height: tall masts no longer suppress the lower cabin windows and portholes. The native specular glass masks retain the hull and deck shading.
- Existing active-vehicle light flags and night darkness control the warm window illumination; inactive scenery boats remain unlit. Verified OpenGL captures of the tug and both cargo ships, an inactive tug identical to the unlit baseline, and identical active/inactive daytime captures. No GL errors. Build and unit suite pass.

### 2026-12-20 - Vehicle wear and breakdowns: check, and a realistic wear option

User request: too many breakdowns despite high maintenance. Check of the original's rules:

- Wear (`player.script`, `onMonth`) and breakdown chance (`GSystem.dll`, `FUN_101152a0`: constants 0.001 and 0.99999 read in the DLL, a draw each second of driving) read again: OpenCiM does exactly the same. Not a porting bug.
- `travelDistance` is in metres: with metres, the formula gives the condition of the 26 vehicles of scenario 9 within about 0.01, at 1.3 to 2 km a month.
- The problem is the original's design: the condition depends only on the whole distance since purchase and never goes back up; maintenance only stretches that distance, 1.8 times at 100 against 50, for 60% of the vehicle's price a year; the chance `(1 - c) / c` climbs very fast. Bus of reliability 0.5: at maintenance 50, 2.7 breakdowns a year at 5 years, 5.5 at 10, 11 at 20 (a quarter of the time stopped); at 100, 1.5, 3.0 and 6.2.
- `docs/formats/economy.md` still gave the old assumed breakdown rule: replaced by the engine's.

Implemented, as an OpenCiM option ("Realistic wear" in the General menu, off by default, from the next city loaded):

- Wear: the same curve, but each month maintenance repairs `0.0012 x level` of the wear left (6% at 50, 12% at 100), half as much at 15 years. Without maintenance it is the original's rule. The wear left is kept by the vehicle; for a saved game it is taken from its condition.
- Breakdowns: the original chance, counted as if the condition were never under 0.35, times `1.5 - level / 100`.
- The game's scripts keep the accounts: when the option is on, `player.script` asks the vehicle for its new condition and the line panel (the game's or Line Statistics Plus's copy) gives each vehicle the maintenance level of its kind. A change of level counts from the next month end.
- Same bus: at maintenance 50, 0.9 breakdowns a year at 5 years, 1.2 at 10, 1.7 at 20; about 0.2 at 100; 3 to 5 at 25; as the original at 0. Old vehicles still get worse, so replacing them stays worthwhile.
- Menu: the weather list shows 7 rows and scrolls, to make room for the new box.

Checks:

- Unit tests: 127 pass, with three new ones (wear over 10 and 25 years, breakdown chance, script changes).
- Installation: two new tests pass. The scripts call the vehicle in Amsterdam without errors. With the option, `player.script` and both line panels are changed, and the realistic time change stays.
- General menu opened without a window: no script errors, the box saves `$realisticWear = true`.

Still open:

- The vehicle's age is counted in calendar years. In realistic time the calendar runs slower than the accounts, so vehicles age more slowly there.
- Not tried by playing a whole game.

### 2026-12-20 - News ticker on one line

- User report: the news at the bottom of the screen showed as a small block of wrapped lines instead of a band scrolling across.
- Cause: `petitionbar.script` sets the text control 100 wide, then widens it to `getTextWidth()`. OpenCiM measured the text wrapped in those 100 pixels, so the control stayed narrow. The engine asks the control's font for the width of the text alone, without the box (`GSystem.dll`, 0x100a8050): `getTextWidth` now gives the whole line. The other uses in the game's scripts (editor labels, achievements, links, menu icons, tooltips) also measure a label.
- `getTextHeight` still counts the lines wrapped in the control's width: the petition panel sizes its text with it (*assumed*: 0x100a80a0 also asks the font, and how it knows the width was not found).
- Checks: new installation test (a 100-wide control as the ticker, widened to more than 200 pixels, then one line). Full suite: everything passes except the London city trains check (`rails <= 2`, 4 found): the city's trains use neither the text measure nor the wear.
- Still open: the yellow square shown when a citizen gives a task was not reproduced yet.

### 2026-12-20 - World vehicle collision bodies follow the rendered units

- Reproduced four train overlaps in London's existing installation test. Collision bodies followed the rail curve while rendered carriages are rigid between their bogie poses. Body sampling now uses the same unit poses as rendering, including reversed units and pitch.
- The existing 600-second checks now report zero train overlaps in London, Amsterdam and scenario 1, without relaxing their thresholds. Boat and road checks remain within their existing limits. Unit suite passes.
- The broader completion checklist is tracked in `docs/STABILIZATION.md`; scenario gameplay, full saves and platform validation remain open.

### 2026-12-20 - Preserve vehicle history in OpenCiM saves

- Vehicle records optionally carry the versioned OpenCiM chunk `0x4f435602`, version 1: exact condition, double-precision mileage, realistic wear, maintenance, month-start mileage, both earnings counters, carried count and breakdown count. Original maps without the extension retain their old loading behaviour. Invalid numeric histories are rejected.
- Format round-trip tests cover precise mileage, negative earnings and old records. The real-game tram line save/load test restores the history, then verifies that the tram continues to run (75 assertions pass). This is vehicle history persistence, not full in-flight traffic or citizen restoration.

### 2026-12-20 - Resume OpenCiM line vehicles between stops

- Added versioned vehicle chunk `0x4f435603` for service vehicle motion: current path, remaining route, progress, speed, reversal, stop/exchange/breakdown timers and pending arrivals. Segment geometry is remapped after rebuilding the network; unresolved geometry logs a warning and retains the old stop-based restart.
- Synthetic tests check continued movement, remapping reordered graph indices, pending arrival delivery and invalid-state rejection. The installation tram test compares all unit poses immediately after reload (under 1 mm) and exact speed, then checks continued circulation. Citizen traffic, passenger identities and original-game in-flight records are not yet restored.

### 2026-12-20 - Preserve citizen identities before restoring passengers

- Added versioned OpenCiM identity table `0x4f435701`: population, citizen category, home, workplace and job duty, in citizen-ID order. Building references are remapped through saved items; free workplace slots are reconstructed in linear time from restored assignments. Legacy maps without this table retain their old loading behaviour.
- Verified the Berlin tram save/load round trip across all 30,255 citizens: same categories and home/work positions after item renumbering, plus resumed tram motion. Format tests reject invalid categories and references. Static identities are now retained; plans, journeys, private car ownership, passengers and queues remain open.

### 2026-12-20 - Restore queued and aboard passengers in OpenCiM saves

- Added versioned root chunk `0x4f435702` for aboard passengers and queues, with stable citizen identity, trip endpoints, remaining plan, destination, transfer legs, paid-ticket masks and waiting duration. Lines and stops are remapped after loading; citizen/route validation occurs before either side is applied.
- The real Berlin tram round-trip test restores an explicitly queued passenger (137.25 s waiting) and an aboard passenger with a transfer, checks their preserved states, then verifies both arrive at the intended workplace. The same test still checks all 30,255 citizen identities and the tram pose/speed. Unit tests cover round trips, fares, transfers, duplicate citizens, bad references and nonfinite waiting times.
- Private cars, walks, door transitions, pending arrival notifications and original-game in-flight state remain open.

### 2026-12-20 - Preserve door walks and pending passenger arrivals

- Passenger extension version 2 retains ready arrivals, held arrivals with their remaining delay/exit point, and short boarding/alighting/exit-stair walks with their exact paths and progress. An expired hold remains distinct from a ready notification, preserving the Citizens/Transit update order. Version 1 remains readable.
- Verified a real scenario-1 bus-door snapshot/reload with identical paths/progress; synthetic tests cover a 2.5-second hold, an expired zero-second hold and notification consumption exactly once. The tram save/load test now covers four rider states and their final destinations (128,480 assertions pass). Unit suite and whitespace checks pass.
- General walks, stop-access walks, private cars and original-game in-flight records remain open.

### 2026-12-20 - Preserve citizen walks and stop-access journeys

- Added versioned OpenCiM walking chunk `0x4f435703`, preserving citizen trip/plan, ordinary/to-stop/from-stop state, model name, position, animation, remaining pavement cells, kerb waiting, steering state and connection/ticket metadata. Pending searches and ready arrivals retain their update phase. Saving waits for searches but does not settle them or advance the simulation.
- Synthetic tests compare active and pending-search walks step by step and verify arrival delivery once. The real tram save/reload checks all saved walker poses, animations, paths and logical states (133,362 assertions). A native bus-door snapshot includes 356 ordinary walkers, 23 walking to a stop and one walking from a stop; state and connection checks pass (2,043 assertions). Unit suite passes.
- Private driving, idle citizens' plans, decorative strollers and native original-game in-flight save blocks remain open.

### 2026-12-20 - Preserve citizen driving trips

- Versioned root chunk `0x4f435704` preserves the driver trip, owned and current model names, tint and existing geometry-based motion record, or a pending road arrival. Traffic restores a non-service car with the original citizen identity. Reservations are reacquired on update.
- Berlin round trip restores 674 road vehicles including the tram, with checks of driver identity, model, route, progress, speed and tint (140,099 assertions pass). Synthetic test verifies a restored private driver arrives exactly once. Unit suite passes.
- Idle schedules, parked cars, autonomous service/world vehicles and native save records remain open.

### 2026-12-20 - Preserve citizen schedules and parked cars

- Added root chunk `0x4f435705` for idle plans, present/target buildings, timers, model ownership and use, eagerness, parking geometry and driver count. Restores parking assignments without duplicates after restoring active trips. The initial traffic warm-up is skipped for snapshots with schedules.
- Berlin round trip verifies all 30,255 schedules, 2,897 drivers and 622 occupied parking places, with the existing motion and passenger checks (435,657 assertions). Unit suite passes. Autonomous traffic, decorative strollers, global simulation state and original save blocks remain open.

### 2026-12-20 - Preserve world vehicles and decorative walkers

- Added root chunks `0x4f435706` and `0x4f435707`: autonomous train/airplane/boat routes, units, motion, dwell, flight phase, spawning compositions and random state; decorative walker poses, models and pedestrian random state. UI world controls adopt the saved compositions and enabled flag.
- London integration after 600 seconds checks the saved world unit positions, model compositions, route and progress, and decorative walkers (5,799 assertions pass). Unit suite passes. Emergency/service vehicles, global simulation state and original-game save blocks remain open.

### 2026-12-20 - Preserve emergency services, line statistics and simulation runtime

- Added versioned root chunk `0x4f435708` for service/emergency vehicles, calls, fires, returning engines, clocks and random states; later versions retain the hour and citizen clock mode. Routes and item references resolve against the rebuilt city.
- Added line child chunk `0x4f435302` for explicit fares, closed/service state, passenger/transfer counts and per-stop waiting statistics. Older formats retain their previous loading behaviour.
- Berlin tram and fire-response round trips pass together (436,170 assertions); the first full local installation and unit suite passes in 466.94 s.

### 2026-12-20 - Visual and distribution recheck

- Refined church glass with coloured medallions, lead seams and distance filtering; increased night ambient slightly. The asset preview now honours an explicit screenshot hour.
- Inspected new captures with installed content at noon and 23:00 in London, plus Buckingham Palace, the Gothic church and the tram 11 DLC model. These are samples of the full rendering validation.
- Built and verified a local Apple Silicon application bundle and ZIP with the release workflow layout, ad-hoc signature and minimum deployment target 15.0. Documented the existing content interface and added coverage for conditional patches in the archive tests.

### 2026-12-20 - Native save records and campaign continuation

- Checked the original installed scenario records (902,639 citizens, 48,508 vehicles, 33,795 walkers). Native citizen identifiers and idle schedules, connected road vehicle states, line vehicles, passenger queues, onboard riders and pedestrian poses are partially restored. Remaining paths use the existing route search; original parking and unresolved motion states remain incomplete. The original campaign warm-up script resets imported traffic when preparing a fresh scenario.
- Berlin's transport petition is fulfilled using the original scenario and line scripts. Its reward, active line, vehicle and completed objective survive an actual GS save and reload through the original menu (42 assertions).
- Rendered all 49 installed maps at noon and 23:00 and audited 965 window atlases without processing failures. Build and tests verified under Rosetta, with a London screenshot; Windows application, CLI and tests cross-compiled. Intel and Linux packaging workflows added. Runtime checks on native Intel Macs, Windows, Linux and Steam Deck are pending.

### 2026-12-20 - Native player-save continuation and objective completion

- Read native character and owned-car indices directly from the original ordered script lists; checked all 902,639 native citizens and 5,518 vehicle-unit links. Reserved native street and garage parking, including motorcycle and scooter parked variants; restored car-access walks, elapsed queue waiting time and articulated private vehicle compositions. Identity, walker, schedule and driver extensions remain backward readable.
- Matched more connected native road segments (Berlin 919/1,035 and London 1,252/1,459 drivers). Original autonomous trains are only partially restored; native aircraft and water routes remain unresolved.
- Completed 45 pure road-route objectives through built working lines across the twelve campaigns, plus connected lines, fleet expansion, modernization, salary and vehicle-sale objectives; retained the original callbacks and reward handling.
- Full intermediate suite passed (223 tests, 1,428,208 assertions); latest traffic, collision, native state and Berlin objective tests passed (1,098,707 assertions).

### 2026-12-20 - Original route directions, waterways and flight geometry

- The saved segment list leads towards the citizen's destination; the adjacent reference in the fixed header is towards the rear. Forward adjacency is now matched against the rebuilt network. Berlin resumes 1,019/1,035 native drivers and London 1,435/1,459. Same-segment linked-unit distances confirm the positive forward coordinate.
- All 11,000 native water-route reference pairs match the generated waterways in reverse insertion order. Berlin's seven and London's three native boats are resumed. The 11,201 original dynamic aircraft path records provide endpoints, conjugate quaternions, lengths and speed limits; native flight paths are restored and retained in world extension v2. Berlin resumes 12/14 native trains and 1/2 aircraft, London 18/29 trains and 1/1 aircraft. Some world and private routes remain unresolved.
- The 32 original packages loaded through the game menu following the road direction correction. The remaining package and regression checks include the new water and flight geometry.

- Final menu test: all 32 native packages load; 24,678/25,661 drivers, all 16,411 parked vehicles, 215/407 autonomous trains, 293/301 boats and 37/51 aircraft resumed. The package and native state integration test passes 1,121,403 assertions, including water reference connectivity and aircraft save/reload. Scenario tests complete 45 route objectives and seven line-count objective instances through real line construction (429 assertions), along with the additional fleet, modernization and company actions already validated.

### 2026-12-20 - Native train entries, helicopter continuation and financial objectives

- Matched train tail tracks to the locomotive and consist length, including the original negative offsets of units still outside the starting lane. All 32 native packages still load. Restored 314/407 autonomous trains (24/29 in London 1990), 24,678/25,661 drivers, 16,411/16,411 parked vehicles, 293/301 boats and 37/51 autonomous aircraft. The direct native and package tests passed 1,121,405 assertions. A further direct test checked the positions, speeds and compositions of restored world vehicles after an OpenCiM save/reload.
- Restored both original scenario 6 helicopters in mid-flight to within 0.13 m of their native positions, with their recorded speed. The test verifies position and speed after a save/reload and continued flight.
- Achieved all ten pure cash-balance objectives through the original company and bank panel, 45 road-route objectives and seven line-count objectives across the twelve scenarios. Berlin's final objective succeeded through 125 real passenger arrivals and the required cash balance, and remained completed after reload. Accepting the original end-of-scenario petition starts the second campaign scenario (92 assertions). The 149 unit tests and targeted vehicle collision test passed.

### 2026-12-20 - Subway tunnels join the stations, underground view as the engine draws it

- Tunnels refused to join a station's end. Checked in GSystem.dll and fixed three differences:
  - FUN_100f4790, at the start of a drag on a dead end (a station's end) with connection e: a first step 45 or 90 degrees off it becomes e - 3 or e + 3, so the track leaves the dead end turning by 45 degrees at most. OpenCiM kept the raw direction towards the pointer and refused the 90 degree turn.
  - FUN_100f2550, forward pass: a piece without a slope model takes the height reached, a piece joined to an existing track gives its own. OpenCiM let the free end keep the tool's depth, so a tunnel leaving a station towards another level was refused ("cannot reach the height").
  - FUN_100b8020 with a height given: under the ground the track tool first takes the underground item under the pointer (its cells, its height), then the plane of the tool's depth (`Grid::pickUnderground`).
- Arriving at 90 degrees onto a dead end stays refused, as in the engine (no piece has those connections).
- Underground view: roads and buildings are not drawn there and the ground has holes under fully covered cells (FUN_100d6ab0, 0xf00), through which the engine shows the viewport's clear colour 0xFF373028 (engine.script). OpenCiM showed the fog colour, so roads and buildings appeared as glowing white shapes. The clear colour is now the engine's brown under the ground.
- Checked with a scratch exploration on Berlin (two stations, both ends, 8 directions, levels -2/-3/-4, both drag directions): every drag leaving a station now passes, except through the station itself or under water. Ramp `metro_subway_ground`: tunnels leave and reach its underground end; ground tracks from its ground end; elevated tracks from a ground dead end and into it climb and come down by 0x80 a piece; a subway track under a ground end does not join it.
- New installation tests: the subway tool in the original interface lays a tunnel from a station's end pointed at its own depth while the tool is one level above (fails without the start rule), and tunnels leave a station towards the three depths in five directions with slopes of at most 0x80. `opencim --underground` takes screenshots of the underground view.

### 2026-12-20 - OpenCiM 0.9.0

- Operating hours per line, persistent citizens and simulation state, improved night lighting, building search and line statistics.
- Corrected tram track placement and metro connections. The detailed compatibility and validation results are in COMPATIBILITY.md and docs/STABILIZATION.md.

### 2026-12-20 - Notarized macOS distribution

- Configured Developer ID signing, hardened runtime, Apple notarization and ticket stapling for both macOS architectures. Added a workflow option to sign existing release archives without rebuilding the game. Gatekeeper verification is part of packaging.

### 2026-12-20 - Tram rails refused in game: investigation

- Reported: tram rails along a large road towards a junction with rails stay red. Not reproduced. On Berlin, through the original interface (sandbox, rails tool, mouse drag), 27 of 40 drags along ordinary roads are built. The 13 refused ones are refused by the engine's own rules: across buildings, onto a small road's level crossing (`GRID_ITEM_DISABLE_TRAM`), past a road's end. Through the planner alone, along every straight large road and avenue piece of the map: 8, 16 and 32 cells, refused only on water, by a missing piece or by the fire station below. At the six large road junctions with two clean arms: rails into the junction, turning there, then extended onto them and away from them, all built.
- Compared with Pfahli's OpenCiM (`port/src/engine/tool_tracks.cpp`, after the Linux engine's mouseMoveLayTram, createTramBlock, checkTram and gsGridItem::checkConflict): the same walk and joins. Differences found: his 45 degree switches and trams over level crossings are his own additions, not the engine's. The engine tests conflicts by layer (a tram piece on a road takes its road's layer; covering and block items conflict where their cells overlap; other items share cells where their walk maps leave pavement), where OpenCiM refuses any non-optional item in the cells. A diagonal building generated from another mesh takes that mesh's script, so its footprint is the script's width and length; OpenCiM blocks the square of width + length cells, which reaches the large road beside the Berlin fire station (892, 448). Not changed: the map's cover cells do not confirm either footprint.
- A refused plan was shown in red with no reason anywhere. The reason now goes to the log (`tool: refused: ...`) each time it changes.
- Rails and tram tests pass (8 cases, 456,423 assertions). Status: cause of the report still unknown; waiting for the logged reason or the place.

### 2026-12-21 - Conflict rule of the engine for every build tool

- What stands in the way of a new piece is now decided by gsGridItem::checkConflict (Linux build L:0x08183aa0), in the transcription of Pfahli's OpenCiM (`port/src/engine/grid_edit.cpp` gridItemsConflict, `tools.cpp` gridCheckConflict), rewritten in `MetroLayout::clash`. The checks, in the engine's order: related items (parent, child, grandparent except stops, siblings of the same preview state) and markers never conflict; each item has a layer (flags & 0x1c004), and rails lying on a road take the road's layer; rails on their road's node pass; the stop rules; bridges and tunnels by their heights; covering and block items where their cells overlap, then matching corner heights (gsGridItem::getY) between LOCK_GROUND pieces; everything else by its walk map (`<stem>.bmp`, 4×4 pixels a cell, turned with the item), sharing a cell only where every quarter-cell is pavement or open ground in one of the two. Before this change, any non-optional item in the cells blocked the piece.
- As gsGridPlayer checkConflict does, an optional item in the way of a required one gives way, and the new pieces of one plan are checked against each other (the engine lays them as previews before the check, and also compares consecutive ones).
- The template defaults of the gsGridObject constructor (L:0x08186210): height 1 where the script gives none (it was 0).
- A diagonal "b" building generated from another mesh reads its own `.script` when it has one (for example apartmentbldg02b: 9×9, diagonals 0x5454), and its walk map from the same place. The old footprint, a square of width + length cells, is gone.
- New installation test: the items of the 49 original maps conflict with each other in at most 1 case in 2,000, as the original editor laid them. Result: 351 pairs among 3,399,180 items, mostly hand-placed props (fences against bollards, a bench against the railway terminal). It was 1,760 pairs on Berlin alone before the variant scripts were read.
- Two tests had scenes the engine refuses: in the map editor test, a large road whose 8 cells overlapped by one row the 10 cells of an avenue (it is now laid past the avenue's end); in the metro test, a tunnel between two new stations running under the Spree, 1 unit too close to the river bed (the stations are now searched where the track also passes).
- Not taken from Pfahli's port: his own additions (45 degree tram switches, trams over level crossings, curved roads).
- Tests: 149 unit cases pass (131,895 assertions), the 79 installation cases pass (1,598,717 assertions), and the 52 construction cases pass with the check between new pieces. Status: done. The refusal reason is still written to the log (`tool: refused: ...`) in case a drag stays red.

### 2026-12-21 - Build tools checked against the engine's track functions

- Compared line by line with Pfahli's transcription of the Linux engine (`port/src/engine/tool_tracks.cpp`: createTramBlock L:0x081926b0, createTrackBlock L:0x08195400, mouseMoveLayTrack L:0x0819cc70; `tools.cpp` gridCheckConflict).
- Metro tracks: at each end of a drag, createTrackBlock joins the tracks of the same kind on the nodes around (along the axes first, then on the diagonals; ground and elevated join each other, a tunnel only at its depth), unless either side would turn by more than 45 degrees. OpenCiM only joined a track lying on the drag's own end node, so a line stopped one node short stayed apart. Added (`MetroLayout::joinNeighbours`). New installation test: a tunnel started on the node next to another's dead end turns that dead end into a straight piece (fails without the join).
- Rails: side joins at the ends of a drag now look at the road under the neighbouring rails, as createTramBlock does: no join across a slope or bridge of that road, and the 45 degree turns beside the join are looked for in every byte of the connections only when that road does not already go that way. Tram stops are never joined (they are not road nodes), as in the engine.
- Terrain: covering trees and buildings (types 0x11 to 0x14) need half their cells dry, as docks and heliports already did (gridCheckConflict, L:0x0813f5e0.c:77-166). Tunnels under the ground and bridges at most 0xa00 over it already matched.
- Difference left as it is: in the middle of a drag the engine does not merge with a track already on a node (the new piece is in its way), where OpenCiM makes the junction piece.

### 2026-12-21 - Tram rails on slopes, trams turning at dead ends, vehicles spread on their line

- Rails on a wide road's slopes: after a slope or bridge piece of a large road or avenue, the rails walk went on by 16 cells instead of 8 and skipped the next road piece; the rails there were missing, and a flat piece lay half buried in the slope. mouseMoveLayTram (L:0x08193b00, step2 in Pfahli's transcription) doubles a step of 4 cells only. Fixed. New installation test on Berlin's large road down from the bridge at z = 1278 (two slope pieces, two rail slopes).
- Screenshot mode (`--rails`, `--metro`): models brought by what was just built are now given to the renderer, as the game does, so they show on the picture.
- Trams turn at the dead ends of their rails, as a metro at a buffer stop. The original's tram dead end pieces have no lane (a line needed a loop, and the game marked dead ends with a warning). RoadNetwork::connect now joins the end of a tram lane that leads nowhere to the start of the lane beside it going the other way, on the other track, that nothing leads into; Traffic stops the tram there and changes cab (crossOver), as for the metro. Found again at each connect: extending the line moves the turn to the new end, a loop has none. A route through such a turn costs 60 s more, so a loop is preferred. New installation test: rails with two dead ends on Berlin, one stop near each, a tram goes back and forth (54 cab changes in 15 minutes, never round the turn).
- New vehicles of a line start where the line is the emptiest: the stop furthest along the line (by its hops' lengths) from the stops the others go to, instead of all at the first stop. Also for a vehicle sent from the depot. A stop given (saved games) still wins. New unit test.
- Return loops: 23 of 24 loops round Berlin blocks lay (the other: a statue in the way). The reported failure is not reproduced; the refusal reason is in the log.

### 2026-12-21 - Positional ticket and emergency vehicle audio

- The original `linepanel.script` and Line Statistics Plus call `vehicle.playSound($passengerSound)` after earning a fare. The sound has volume 0.6, full gain within 50 m and a maximum distance of 300 m. `GridThing::playSound` now submits this as a positioned sound using the actual emitter and script distances. The native economy uses the same cue after a positive payment. Repeated fares on a single vehicle within a frame are combined, one cue per vehicle is played at a time, and at most eight script cues are mixed. The nearest audible sources and followed vehicle have priority.
- `secondaryview.script` already sets `forceSounds` on the visible camera target and clears it when switching to the data panel, deselecting or losing the instance. The audio mixer now uses it for the followed vehicle, with a single centred sound regardless of the main camera's distance. Pausing, muting sound or leaving the city stops active calls and clears pending cues.
- Emergency sirens use the live response state of the city's ambulances, police cars and fire engines, and stop when the vehicle reaches its destination or returns. Original fires whose engines appear directly at the scene have a brief arrival siren. Fire crackling, engine and siren sounds have independent mixer voices. Sirens and other positional city sounds have a maximum audible distance of 300 m (shorter original ranges still apply). The secondary view also restores the sounds of its selected vehicle, including doors, bells and horns, at any distance.
- Original synthesized audio follows the map's configured location. Profiles cover France, Germany (including Munich and Ulm), the Netherlands, Austria, England, the United States (both US locations), Finland, Russia and Japan, with a generic two-tone profile for other locations. The French and continental European tones use published frequencies and cadences, the Japanese ambulance uses the documented 770/960 Hz cycle, and the sweep profiles are representative of the countries' emergency vehicles. The additional map pack follows its configured location. References: [Federal Signal tone table](https://www.avertisseursprioritaires.fr/wp-content/uploads/2016/10/Notice-Programmation-Federal-Signal-LM500-DP.pdf), [HELLA regional examples](https://www.hella.com/soe/en/News/Tone-sequence-of-the-RTK-audio-examples-4796/), [Haztec tone list](https://haztec.uk/pages/siren-tones), [Tokyo Fire Department research](https://www.tfd.metro.tokyo.lg.jp/content/safetyreport/000007279.pdf), [Finnish public broadcaster Yle](https://yle.fi/a/3-8448307).
- Validation: macOS application and test executable compiled in an isolated copy, 152 unit tests passed (132,221 assertions), and seven installation tests passed (2,748 assertions), including a real Berlin campaign fare event, secondary-camera selection and deselection, dispatch, arrival, return, fire save/reload, and existing vehicle audio. The generated waveforms and mixer were checked programmatically; in-game listening remains to be checked by ear.
- Follow-up: the shared positional sound attenuation caps all city sound sources at 300 m, preserving any shorter source range. Door, bell and horn sounds now also identify the followed vehicle. The application builds, the full unit suite (including 361 audio assertions) passes, and the installed vehicle door/sound test passes all 143 assertions.
- Tram terminus: the tram dead ends (small road, large road, avenue) are drawn and run as OpenCiM's terminus, `content/opencim/tracks/<kind>_terminus.object`, made by `scripts/make_tram_terminus.py` from the original's rail strip (tram.dds, 1.4 m wide, a texture length every 6 m): both tracks to the end, and a crossover from the end of the track coming in back onto the other track, joining it at a lane node of the piece before (12 m long on a small road, 18 m on an avenue, 36 m across a large road's 9 m). Its lanes: the track coming in to the end, the crossover, and the other track from the end. The catalog gives the dead ends that model when it is there; the item stays the game's (saves unchanged). The turn takes the nearest lane going back that leads on: the crossover when it joins the track before, else the other track. A model may name a material of the game by its path (`/metro/objects/tracks/tram`). The original dead ends lie with their end at -x (seen on the first picture: the crossover went past the end), the generator turns its drawing half a turn.
- Tests: 152 unit cases pass (132,221 assertions). Tram, rails, line, vehicle, map and editor installation cases: 65 of 66 pass; the failure is in the saved drivers being changed in parallel (test_installation.cpp:4141), not in this work. Status: done; the dead end warning icon of the original scripts still shows over the termini.

### 2026-12-21 - Metro final validation

- Audit of 49 installed maps: 2,256/2,256 saved metro track models and 685/685 recorded station parts matched. The reconstruction with placement checks accepted 65/66 stations and ramps. CiMcity has a pre-existing straight and turn at node (588, 516); the duplicate turn overlaps the valid connector near the ramp. Rebuilding the ramp succeeds after removing the conflicting turn in a test copy. The bulldozer now leaves the indexed track and neighbouring connections intact when removing a shadowed duplicate. The original collision checks continue to apply.
- A station or ramp that joined existing tracks listed each replaced track twice (once in `addTrack`, once in `stationChildren`), crediting its price twice. Each track now appears once in the removal and price lists.
- Extended the Berlin underground construction test to save and reload the new line while a train is moving, compare its unit positions to within 1 mm, speed and active cab, then verify continued travel and cab changes. The line travels more than 8 km in the first 600 s with passengers aboard.
- Final validation: macOS application compiled, full unit suite passed, and all nine final metro/station tests passed. The broader vehicle/station selection also found an unrelated London decorative-pedestrian save/reload regression (762/1,233 strollers restored), which remains open outside this metro work.

### 2026-12-21 - Paris terrain holes after the timeline

- Reproduced large sky-coloured holes beside the avenues towards the edge of Paris after applying the timeline to 1980. The map still carried cover bits of removed buildings and roads. The previous approximate footprint calculation also disagreed with the game's quarter-cell geometry, particularly on diagonal pieces.
- City loading now reconstructs the cover and paving masks using the same rotated `cellShape` and script grid extents as the construction tools. Overlapping cover and pavement owners are counted per quarter, so removing a tram track, prop or building cannot uncover another owner's ground. All ordinary terrain attributes and heights are retained. Existing maps and saves acquire the corrected coverage on loading, and construction and demolition use it during play.
- A depth-tested terrain pass fills any remaining uncovered pixels under surface meshes (for example around a road added on uneven terrain by the timeline). Only pixels still at clear depth qualify. Excavations and the metro stairs retain their openings, and the extra pass skips underground views and chunks without eligible surfaces.
- Compared reconstructed cover against the 49 installed maps: 41 were exactly identical; eight had 5,323 cells with differing cover, predominantly missing cover in the originals. In Paris, the visual comparison at the same camera angle and settings reduced pixels in the light blue sky-colour range from 14,737 to 89. The perimeter and outer avenues were also inspected at a closer distance. The macOS application builds, the unit suite passes, and seven installation tests pass (1,899 assertions), including the Paris timeline, overlap/removal, metro construction and reload, and access to platforms.

### 2026-12-21 - OpenCiM 0.9.1

- Native driver and autonomous vehicle restoration, closer zoom, tram and metro construction and turnarounds, positional vehicle audio, regional sirens, terrain coverage and additional scenario objectives. The release uses the existing signed and notarized macOS publishing workflow.

### 2026-12-21 - Trams on slopes, trams and cars, stops on slopes and at junctions

- Trams and cars on one street have lanes of their own, so neither saw the other. Trams now take part in the check made beside a vehicle (`Traffic::besideGap`), both ways. On a Berlin street in 20 minutes: 14 units inside each other before, none after. Only vehicles going the same way are compared there; those that cross are in the next entry.
- The crossover of a tram terminus was flat, over pieces that may be slopes: the tram ran in the air, and past 1 m of difference its end no longer joined the other track, so the line had no way on. `RoadNetwork::connect` gives each of its points the height of the rails beside it, and `Simulation::crossoverAgents` draws its rails along the lane (they are no longer in the terminus models).
- Between a dead end and the point where its crossover joins, the other track is never driven: a tram stop there could not be reached. It is now served from the track beside it, as a metro platform is.
- Stops on slopes: the original has no sloped stop model and refuses them (GRIDMODE_CREATE_STOP, L:0x0818ff00). OpenCiM allows them, on purpose: the model's base follows the way under it, posts upright, cut where the slope begins or ends (`Simulation::bentStop`). The people waiting follow it too. Stops of a loaded game are drawn the same way.
- Tram stops stood 0.2 m too high everywhere, measured on the 33 tram stops of Munich's germany03 and scenario12. They now have the height of the original maps.
- A tram stop could be built on a junction when the rails went straight over it: only the rails were checked, not the road under them. Both must now be straight. Stops already built on a junction stay until removed.
- Screenshots: `--stops x,z,way,look` builds stops first.

### 2026-12-21 - Accidents; trams and cars that cross

- The engine's rule for accidents (GSystem.dll). Once a second, a driver under way faster than 1 cell/s has one chance in 131,072 of turning reckless (FUN_100ceee0: `rand() & 0x7fff`, then `& 3`), never while `$grid.disableEvents` is set (grid +0x24d). That car no longer slows down for a taken lane (FUN_101075d0). When the lane ahead is taken, it and those on it are wrecks (FUN_1010de50, FUN_1010a260): they brake at 4 cells/s2 and slide aside, in a direction drawn at random, by 0.4 m for each metre (trailers 0.2). Below 1 cell/s each drops the `crash` object for 60 s (FUN_10109d70), whose two GRID_PATH_BLOCKER ways of 12 m close the lanes, and one time in four the era's police car stands in the nearest street as long. A private wreck is left after standing 30 s, a line's vehicle after 60 s: it is taken away and set out again.
- Here: `Traffic::setReckless`, `crash`, `contacts`, `block`; `Simulation::stepAccidents`. OpenCiM's: the crash is when the bodies touch, not when the next lane is taken; the police car stands along its lane, not turned a random quarter; passengers of a wrecked line vehicle get off.
- game.script hears `onCrashBegin`: it counts `$yearlyCollisions` and puts "A traffic accident has occurred!" in the news. Wrecks smoke with the emitter every vehicle's script has for GRIDVEHICLE_CRASHED. Only the game's own interface turns accidents on. Not done: `onCrashEnd` (the game's handler is commented out), and saving: after loading, a wreck is an ordinary car again and the debris are gone.
- Trams and cars that cross each other's way: neither script names the other's lanes, so `RoadNetwork::findCrossings` pairs those that come within 1.6 m without going the same way, and they are reserved like the crossings of a junction. Trams go before cars. Cars also stop for the body of a tram that goes across or against them, as when it leaves a terminus.
- Measured in Berlin on 12 lines through junctions, two trams each, 10 minutes: 148 cars run through by a tram before, 6 after. The price: trams cover 3,040 m instead of 4,330, and 13 cars of 780 have been standing over 30 s at any time, 2 before. A first version had trams wait at the terminus for the very cars that waited behind them (2,380 m).
- Traffic lights: the original has none that rule the traffic, its models are decoration. Nothing to port.

### 2026-12-21 - Emergency services at accidents, how sirens drive, roof signs

- User request, part of the services traffic option (OpenCiM's own); without it, or in a city without these buildings, accidents keep the original's rule. The harder the crash (the difference of the two speeds), the more services come: the police always, an ambulance if someone is hurt (5 to 90 %), the fire brigade in some of those cases. Each leaves the nearest staffed station with a way there, siren on (`Simulation::raiseAlarm`, `stepAccident`), and stops behind the wrecks, or closer by when the street is full. The wrecks and debris stay until the work is done, 300 s at most. The ambulance then drives to its hospital with the siren, the fire brigade goes home without, the police last.
- Sirens, for every emergency vehicle: 1.6 times the limit on a free lane (1.35 before). Past slower traffic they first take a lane change of the road, as before, else drive between the two lines of cars (1.5 m aside), or in the other lane while it is clear for 40 m, and go back once past (`Traffic::steer`, `corridorGap`, `mayGoTo`). The cars within 50 m slow down and squeeze 0.9 m to their side (`Traffic::makeWay`). Trams and vehicles at a stop do not move: they are gone round or waited for.
- Measured in Berlin: 6 accidents, all reached, after 32 s on average, 3 with an ambulance.
- Roof signs stood across the roofs, half in the air. `loadProp` and `loadTree` with their last argument set ask the engine for a diagonal turned from the straight model; a file of that name with a b was used instead when there was one, and those of roofad10 to 12 are drawn the other way. The model is now always turned. Also concerns pbench01 and the add-ons' avenue-lights.

### 2026-12-21 - Buildings on roads as the city grows

- User report: a tower and houses stood on roads in Amsterdam in 1980. When a timeline adds a road, a rail, a station or a building, the engine demolishes everything it conflicts with (FUN_10105a50, FUN_100ea530); the timelines do not name what goes. OpenCiM only took the trees away. It now applies the engine's conflict rule: such items take the place of what is there, required props and runways hide the optional items under them, other props in the way are left out (`MetroLayout::meet`, `arrival`, `Timeline::Rules`). The same when a map is opened at a later year and day after day during a game, where the player's own things in the way go too and are announced as zoning conflicts.
- Demolishing is the bulldozer's action (FUN_100ec260), so the roads that led to what went are closed (`MetroLayout::planMend`). OpenCiM's: this is done once after the changes, not after each one.
- Measured in Amsterdam in 1980: 80 pairs of items in each other's way before, none after, on loading and during a game. In Berlin, Vienna and Helsinki only those of the original maps are left (a guard in his sentry box). A game saved before keeps its buildings on roads.

### 2026-12-21 - Road/tram intersections, validation in progress

- Mixed road/rail reservations no longer expire after the ordinary junction's 20 s patience timeout. Occupied crossings are recovered when traffic is launched, restored or the network grows. A cab change at a tram terminus checks the actual destination footprint, including vehicles travelling along the departure track. A vehicle stopped away from the actual crossing can let the other way clear, and that handoff is recovered on loading a save.
- The synthetic crossing test passes with a 40 s obstruction, restoration during an occupied crossing and a handoff, and 40 mixed arrivals under load without an overlap. The full unit suite and the targeted same-street and sloping-terminus installation tests pass.
- Stress test in Berlin, 12 lines with two trams each for 1,200 simulated seconds. The overlap check samples vehicle bodies once per simulated second. The first run of this expanded test found 1,304 overlapping car/tram unit pairs. The corrected run found zero among 34,134 nearby pairs travelling in different directions. Road vehicles averaged 12.54 m/s, with 4.53% of road vehicle observations stopped for more than 30 s. Without trams, the separate CLI run sampled every 30 s averaged 13.67 m/s and 1.66% stopped for more than 30 s.
- The 24 trams averaged 5,554 m, but four on two heavily trafficked short lines travelled only 725, 761, 1,917 and 1,940 m. They did not meet the stress test's 2,500 m per vehicle criterion. Collision protection and road traffic flow pass the checks, but tram throughput at these two sites remains open. The expanded installation test deliberately retains this failing assertion until the issue is resolved.

### 2026-12-21 - Level crossings, boats, accidents in saved games

Level crossings, checked first: cars ignored the city's trains (two networks that did not know each other), the gates never moved, the bell never rang.

- The engine's rules (GSystem.dll). A piece flagged `GRID_ITEM_CROSS_TRACK` lowers its gates in 1 s while a train holds one of its track nodes, and raises them in 1 s once free, with the poses `doorOpenStart` and `doorCloseStart` of its script; its `moveSound` rings meanwhile (FUN_100eb5a0). A node is free only if nobody holds it nor those that cross it (FUN_100e14b0). A vehicle holds as many nodes ahead as speed / (6 x `this.braking`) + 0.5, plus 1 and its `this.length` (FUN_1010de50).
- Here: `WorldVehicles::holdCrossings`, `Traffic::addLevelCrossing`, `closeLevelCrossing`, `Simulation::stepLevelCrossings`. The crossing piece is drawn among the moving things instead of the map's (`Simulation::animatedItems`). Nobody drives onto a closed crossing, neither a siren nor a reckless driver. A train that finds someone on it brakes before it.
- OpenCiM's: the gates close for good as soon as the train holds the crossing, even if a car is still on it, so that a line of cars cannot keep a train waiting. A crossing laid in the map editor gets its gates and its rule once the map is opened again.
- Measured over 300 s with trains of three units: Helsinki 5 cars of 230 run through by a train before, 0 of 213 after; Berlin 1 of 35 before, 0 of 36 after. Screenshots with the gates up and down, cars waiting behind them. The bell was checked in the list of sounds, not listened to.

Boats:

- A city boat is taken away as many nodes before the end of its way as its first unit is long, or when it has stood for 60 s (FUN_1010f1e0). This replaces the assumption that it sails out until its stern is gone.
- The boats of the lines and the city's own now see each other (`Simulation::meetBoats`, `Traffic::hullGap`). Those of the lines go first, as line vehicles do in the engine. Two boats of lines on waterways that cross: the one behind waits. *Assumed*: a line's boat is 5 m wide, the distances kept beside it.
- Measured in Amsterdam, 10 docks, 3 lines, 12 boats, 600 s: 31 pairs of a line's boat and a city boat touched before (487 samples of half a second), 5 after (16 samples). The lines' boats sail 8 % less far (53.7 km for 58.2). Still open: those 5 pairs, and boats of lines touching around a dock (12 pairs, 14 before), where the two berths leave the same point.

Accidents in saved games (corrects "not done: saving" of the entry on accidents):

- Root chunk 0x4f43570a, written only while there is an accident: the accidents with their services on the way or at work, the debris and the police car beside them, the random draws. The wrecks are named by their driver, line or service. The motion chunk of a wreck or a reckless driver is version 2 (place where it slid); all the others stay version 1. The original ignores these chunks (`SavedAccidents`, `AccidentsCodec`). OpenCiM 0.9.2 and earlier refuses a game saved during an accident for its version 2 motions.
- After loading, wrecks lie where they were, the lanes under the debris are closed again, and the services go on. A game with emergency services at an accident, loaded without the services traffic option: the services are gone and time clears the street, as in the original.
- Tests: chunk round trip and invalid data; in Berlin, saved during accidents with and without services, compared after loading and played on until the street is clear.
- Checks: 160 unit tests pass. Installation tests: 97 of 98 pass. The one that fails is the tram throughput of "Road/tram intersections" above, with the same figures. "Worn vehicles break down" also failed, already in the last commit: it looked for the repair in the last two months only, two breakdowns drawn early had been paid before. It now watches every month.


### 2026-12-21 - Boat contacts and tram handoffs: continued validation

- Boat collision checks now follow the rendered rigid hull, including its stern across bends, rather than only the curved path under it. Both autonomous ships and line boats check their swept bodies before moving. Line boats receive the autonomous ships' updated hull positions after the world step. Launching and changing direction at an occupied berth are refused without changing the existing vehicle pose.
- Dock entry is identified from the actual stop site: its stopping segment follows the segment with the stop flag. A conservative 80 m manoeuvring area is used for docking and launching. This is an OpenCiM rule under validation, not a measured rule of the original engine.
- Amsterdam reproduction: ten docks, three lines and twelve boats, sampled every half-second for 600 simulated seconds. Before the changes: 207 city/line contact samples and 896 line/line contact samples. After the hull and berth checks: zero recorded contacts, but some vehicles still fail the 1,000 m circulation criterion. A lighter six-boat test on three lines, two sharing a dock, passes both contact checks and the 1,000 m criterion for every boat. The existing single-line dock test also passes (4,937 m travelled).
- **Boats remain open:** avoiding contacts is only part of the requirement. Long blocked queues remain at heavily shared docks; the twelve-boat integration test keeps its circulation assertion. These results do not establish that boat traffic is fully corrected. Neither the 80 m clearance nor the observed blocked queues has been established as vanilla behaviour: the remaining congestion is an OpenCiM defect to investigate, not an accepted limit of the original game.
- Tram investigation: handoffs must retain the waiting vehicle's priority and let it approach the actual yield point. A lane shared in the same direction must be treated as following traffic. A cab change relinquishes the previous route's crossing permissions and handoffs. The twelve-line, twenty-four-tram stress test retains its original collision, road-flow and 2,500 m-per-vehicle criteria; final results follow below.


### 2026-12-21 - Boat rules checked directly in the engine

- Read the existing Ghidra export of the unprotected Windows `GSystem.dll`: path insertion and symmetric conflicts (`FUN_100e4dd0`), occupancy checks (`FUN_100e14b0`), route reservation, motion and release (`FUN_1010de50`), speed calculation (`FUN_101075d0`), ship creation (`FUN_1010ce70`) and world update (`FUN_1010f1e0`). Verified the autonomous ship's 60-second standing limit directly at `0x1015c174`.
- The engine uses shared grid path ownership and conflict lists, not an 80 m circular dock exclusion. Removed the experimental fixed clearance. The lighter six-boat result above was obtained with that experiment and does not validate the final code without it.
- OpenCiM's remaining architectural difference: autonomous and line boats have separate networks and exchange hulls; they do not yet share the engine's path reservation mechanism. The sampled contact checks alone do not validate native circulation or prove that vanilla never has visual hull contacts. The correction must coordinate path occupancy, ahead reservations and release, including access to the docks. Boats remain open.
- The application builds and 161 unit tests pass (133,083 assertions) before withdrawing the fixed clearance. The final twenty-four-tram stress run still fails four distance assertions, with zero sampled road/tram overlaps; the original 2,500 m criterion remains unchanged. Trams remain open as well. Final checks after removal of the fixed clearance follow below.

- After withdrawing the fixed clearance: application and tests build; all 161 unit cases pass (133,083 assertions). The original dock-line test passes (4,937.53 m travelled). The twelve-boat test still records zero city/line and line/line contacts, but fails eleven per-vehicle distance assertions; several vessels cannot leave the shared dock. No claim of completed water traffic is made. Four targeted installation cases (existing vehicle collision checks, same-street tram traffic, sloping terminus and the original dock line) passed before the clearance withdrawal, with 56 assertions.


### 2026-12-21 - Driver warning on the depth samplers

- The macOS driver logged once "unit N GLD_TEXTURE_INDEX_2D is unloadable and bound to sampler type (Depth)". Without a shadow map (shadows off, underground view, models drawn over the menus or to pictures) no texture was bound to the sun shadow sampler. The shader does not read it then (`uShadows`), but the driver checks it all the same. The unit it names is its own numbering, not ours.
- A depth texture of one far texel is now bound in these cases (`CityRenderer::noShadows_`). It is the one already used for landmark projectors, now made at start.
- Checks in Berlin, before and after: the warning appeared with shadows off (day and night) and underground, and no longer does. The pictures are identical to the byte, also with shadows on.


### 2026-12-21 - Shared water-path reservations and dock circulation

- Autonomous ships and passenger boats now share `WaterReservations` across their separately numbered geometry graphs. Paths are identified by their endpoints and tangents, owned through the passage of the stern, and requested ahead with a free junction exit. Removing a vehicle releases its claims. Loading a game reconstructs ownership before any movement, including a paused load.
- Checked the floating-point instructions omitted from the Ghidra export. Line vehicle creation (`0x101154b3`) uses `int(sum(frontOffset + rearOffset) / 6 + 0.99)`, taking the maximum with the type's logical length. Anticipation (`0x1010df29`) adds `int(speed / (6 * braking) + 0.5) + 1`; the constants were read directly. Exit room uses logical length separately from braking anticipation. OpenCiM converts its speed back to cells/second for this calculation.
- A stopped vessel relinquishes unused forward claims and gives priority to the vessel physically obstructing it. Routing, including departure from a dock, accounts for both held paths and conflicting paths. Parallel boats inside a soft safety margin may advance without reducing hull clearance. Before entering a bend, a boat checks that its rigid hull can finish turning: stopping halfway round was trapping nearby vessels despite the absence of contacts.
- The original Amsterdam reproduction retains ten docks, three lines sharing a dock, twelve passenger boats, autonomous cargo ships and tugs, half-second contact samples and every boat's 1,000 m requirement over 600 seconds. The first successful run records zero city/line or line/line contacts, with all twelve boats between 1,562 m and 4,402 m. Saving and loading preserve positions and speeds. The final test continues for another 600 seconds: no recorded contacts and each of the twelve boats travels another 1,000 m or more. The full integration case passes all 131 assertions.
- The engine's shared occupancy mechanism is implemented; exact vanilla parity is not claimed. Rigid-hull widths, safety margins, waiting priorities and congestion routing remain OpenCiM choices. There is no fixed 80 m berth exclusion and passenger boats are not removed to resolve queues. The separate tram throughput issue remains open; this water-traffic work does not close it.
- Final checks: the application and tests build. All 165 unit cases pass (133,274 assertions), including common ownership and stern release, a blocked junction exit, departure around a conflicting path owned in the other graph, parallel boats inside the soft margin and waiting before an obstructed bend. Three existing installation cases pass (599 assertions): new dock lines, autonomous ships on Amsterdam/London waterways and both native Helsinki ship saves with preserved motion and completed journeys. Shared water congestion costs are only built for search batches that contain a boat; ordinary road searches do not pay for this calculation.


### 2026-12-21 - Tram rails on bridges

- Reported in Amsterdam: rails were refused on bridges. The walk of the tool followed the bridge correctly, but the final check no longer knew the bridge as the road under the rails: `MetroLayout::tramRoad` only took roads that cover the ground (flag 4), which bridge spans do not. The rails were then checked as laid on open water ("On water." in the log). It now also takes the bridge or tunnel piece at the rails' height, long spans over several nodes included.
- Second cause, on bridges with a road passing right beside their end: the end is a ramp whose low corners meet that road, but the rails on it were compared flat, at the deck's height. Rails on a bridge are no longer compared at the corners; real overlaps are still refused. This part is OpenCiM's choice, not a rule checked in the engine.
- Compared with the engine (`GSystem.dll`, decompiled): `FUN_100f5520` makes the bridge the parent of the rails and `FUN_100ba2e0` then skips the water check, so the first correction is the original's rule. The second is not: `FUN_100ea530` compares the corners at the rails' own height (`FUN_100e90e0`) and refuses. By the engine's rule 28 more bridges are refused: London 4, Paris 3, New York 6, Bucharest 5, Rivercity 9, St Petersburg 1.
- Bridges at the map's edge (Berlin z = 888, San Francisco x = 124): OpenCiM asked for an edge piece of rails, which does not exist. The engine asks for no edge flags for rails; they now end there with the usual dead end.
- Bridges that take rails now: every one of Amsterdam 28, Berlin 20, London 23, Paris 40, New York 34, St Petersburg 58, Tokyo 90, Bucharest 17, Helsinki 13, Vienna 12, San Francisco 9, Munich 6, Ulm 4; Rivercity 52 of 53, Kapalla 14 of 15.
- The two left are refused by the original too. Kapalla (z = 332) is a footbridge covered with platforms, with stairs at its end. Rivercity (x = 384) lacks an end piece on one side: after a span the walk (`FUN_100f83e0`) only looks for another bridge piece, finds an ordinary road and loses it.
- One bridge each in Tokyo, San Francisco and Kapalla was refused only when the drag starts on a slope or a turn beside it; drawn the other way, or from further along the road, it passes.
- New installation tests: rails across every bridge of Amsterdam, Berlin, London, Paris and New York, both ways (replaces the unfinished audit); a tram running over an Amsterdam canal bridge between two stops, and its rails saved with the bridge as parent.


### 2026-12-21 - Persistent water surface and editor profiles

- Added a damped height-field wave simulation for boat disturbances, stepped at 30 Hz and bounded to 769 nodes per side. All moving boat sources contribute; waves persist after departure, reflect at dry boundaries and dissipate. Narrow native embankments are checked between coarse nodes. Secondary views reuse the field.
- Water geometry now samples that field and restrained wind waves. The original water textures, palette, lighting, transparency and optional city reflections remain. Lake, river and sea profiles change background waves, surface detail and damping. This is a visual surface model: no volume transport, river currents, breaking waves or boat buoyancy yet.
- The native editor water tool now has Add/remove, River, Lake and Sea choices, translated in French, English, German and Spanish. A profile click classifies the connected water body without draining it. Profiles persist in grid extension 0x4f43570b and undoable timeline action 0x4f435701. Existing maps default to River. See docs/WATER.md.
- Build passes with warnings as errors. Unit suite passes; five water cases pass 10,981 assertions. Native editor profile/save and timeline/undo cases pass 121 assertions. All installed maps load and all 48 original timelines round-trip unchanged (99 assertions). Final OpenGL shader/render check passes on Amsterdam, M1 Pro. A 1280x800 Amsterdam benchmark measured median render times of 9.3 to 18.7 ms across the five camera distances; no before/after overhead comparison is claimed.


### 2026-12-23 - Campaign objectives and animal runtime after 1.0.5

- The general twelve-scenario test now completes 51 route-objective instances and passes 1,036 assertions. Targeted tests complete 33 additional objective types, including metro construction, fleet renewal, luxury tram shelters, reputation and ten destination-arrival objectives. The [campaign tracker](docs/CAMPAIGN-VALIDATION.md) retains the 16 known IDs still awaiting validation. These tests offer tasks in isolation; complete chronological progression, failures and rewards remain open.
- Fixed Vienna's luxury tram shelter counter: `countStops` accepts the translated display name as well as the internal model name and applies the transport mask in both cases. Scenario vectors and rotations also retain their types through script export and reload.
- Animals use original walk/flight and idle clips, roam locally and spawn at the map's animal markers. Version 2 of the animal runtime extension retains targets, pauses, animation phases and random states; the earlier pose-only version remains readable. Native paths and animation progress are not imported, and movement remains an OpenCiM approximation.
- Validation: 187 unit tests pass 204,746 assertions; six targeted construction, fleet, policy and reputation tests pass 885 assertions. The nine destination objectives outside Tamminiemi pass 6,628 assertions together. Tamminiemi reaches twenty actual arrivals through metro service and feeders (1,764 assertions); a separate bus-frequency test also passes (3,292 assertions). The application builds. These results describe the development working tree after 1.0.5.


### 2026-12-23 - Water material detail and reflection quality

- The water material now decodes the native normal textures and blends rotated slopes, with slowly varying coordinates to reduce repeating bands. Broken directional ripples and small capillary detail fade with projected pixel size. Sun highlights are filtered by normal variation to limit shimmer.
- Retained the muted grey-green palette, with depth-dependent density and stronger grazing reflections. Environment and optional city reflections are softened. Shallow foam follows broken wave crests rather than a uniform grey border, and persistent hull foam responds to scene lighting. The existing surface simulation and editor profiles are unchanged.
- Validation: application builds with warnings as errors; the unit suite passes. OpenGL captures of Amsterdam were inspected at city and close range, and at night in rain. See docs/WATER.md for the material choices and surface simulation limits.


### 2026-12-23 - Remove patterned water in overhead views

- User screenshots showed conspicuous repeating ripple contours. The preceding close-view material checks had not caught the overhead artefact. Replaced domain-warped ripple bands with twelve independent directional wave components, filtered by projected pixel footprint; native texture detail is limited to 80 m from the eye.
- Reduced overhead environment reflection to 2.5 percent and replaced the sharply modulated highlight with a broad microfacet lobe. The persistent disturbance field, shore mask and editor profiles are unchanged.
- Validation: warnings-as-errors build and unit suite pass. Compared identical near-vertical Amsterdam captures before and after, checked a second overhead capture at noon and inspected a close view. The contour pattern is absent in those corrected captures; further visual tuning remains possible.


### 2026-12-23 - Close the final sixteen targeted campaign validations

- Completed the sixteen IDs previously open in the [campaign tracker](docs/CAMPAIGN-VALIDATION.md): global passenger totals and fleet condition, advertising, consecutive monthly operating profits, monthly coverage, legal continuous tram routes, boat/helicopter arrivals and boat interchanges. All 49 IDs in the initial targeted list now have passing gameplay checks.
- Added six installed-game regression cases in `tests/test_campaign.cpp`. They use the original construction costs, vehicle purchases, policies, bank limits and objective thresholds. Completion comes from real service and original events; objective counters and completion states are not assigned. Vienna's operating-profit goal passes its three consecutive months with a funded network of frequent connecting bus lines.
- Updated the README, roadmap, compatibility notes, architecture, contributor instructions and local CSV report in English. Full chronological progression, dependent objectives beyond the initial snapshot, failures, rewards and save resumption remain outside this targeted completion claim.
- Validation: each of the sixteen objectives passed an individual installed-game run. The application and test binaries build; the unit suite passes 187 cases and 204,746 assertions. The combined replay also passed: six installed-game cases covering all sixteen objectives, with 4,792 assertions (result confirmed on 24 December).


### 2026-12-24 - New York at speed 3

- Reported: New York lags at speed 3 (x10). Measured in the real game, New York City sandbox, realistic city, time and capacities, shadows and bloom, 1512 x 945, M1 Pro, same scenario before and after: the update went from 30.6 to 24.3 ms a frame, drawing (waiting for the graphics card) from 25.3 to 23.1 ms, with 46,400 agents.
- As played, the new build gives 33.3 frames a second (new `pace:N` action of `--ui-actions`), but the game then runs at 38 % of the x10 asked for: the processor cannot do more with this many people. The old build had no such measure.
- Late frames no longer snowball: a late frame used to make the next one simulate up to a full second. At the fast speeds each frame now lives what about 18 ms of simulation allow (`App::updateUi`), the clock with it. This is OpenCiM's choice. The adaptive resolution no longer drops because of the simulation.
- Bloom: the automatic exposure is worked out on the graphics card. Reading the light back, even through a buffer, blocked the processor until the picture was done (about 14 ms a frame on macOS), so simulation and drawing could not overlap.
- Same results, checked with a fingerprint of cars and walkers now printed by `opencim-cli frames`: route searches read their data by segment in one place, cars only work out the bodies of those near enough, walkers advance on all the cores, distant ships and out-of-sight agents are skipped early.
- Tried and left: three equal steps a frame at x10 instead of four, and claiming a crossing from the gap seen at the start of the step. The update went down to 17.4 ms, but a campaign tram did not move and Amsterdam boats fell short of the 1,000 m required of them. The original steps and gap are back; the fingerprint of New York 2010 (realistic, x10, 10 s) is the one from before this work.
- Validation: the 196 unit cases pass, and 162 of the 163 installed-game cases in the full run, campaign trams, boats and destination objectives included. The remaining one, the query tool on people and cars, failed once in that run (no car name for the driver picked) and passed five times out of five on its own; its scripts draw at random, so it differs from one run to the next. Not fixed.
- Still open: full x10 speed on the largest realistic cities. What remains is mostly traffic, spread over many small parts, and waiting for car routes.


### 2026-12-24 - Resume original walking paths before rebuilding journeys

- Decoded the native quarter-cell walking stream directly from the saved data: direction nibbles, repeat runs and the progress cursor inside a repeat. Across the 32 installed maps, all 31,922 nonempty path blocks match their encoded lengths and cursors; 31,841 have a usable current waypoint, among 33,795 walker records.
- Citizens and ground animals now follow the recorded remaining planar route when available. Logical-trip path searches remain the recovery for missing origins or paths. Imported walkers retain their actual position and first waypoint height, and still wait before entering road traffic. Ground animals finish their original route before local roaming; the local roaming radius does not truncate that route.
- Versioned OpenCiM extensions retain the remaining native route for citizens, strollers and animals. The updated readers accept walking extension versions 1–3, stroller extension versions 1–2 and animal extension versions 1–3. Synthetic tests cover stroller playback because the selected native continuity fixtures have no unreferenced human walkers with paths.
- Validation: 196 unit cases and 204,931 assertions pass. Three installed route/inventory/animal cases pass together with 9,986,239 assertions, including exact state restoration and continued walking under identical traffic inputs for 2,611 citizen paths and 56 animal paths in Berlin, Vienna and London. The application and tests build with warnings treated as errors. The existing native-vehicle and load-menu checks also pass: all 32 packages reopen and all 51 autonomous aircraft match their recorded routes.
- Still open: future heights on layered walking surfaces, native animal animation progress, bird flight behaviour, exact traffic-interaction timing after reservation reacquisition, arbitrary external saves and loading OpenCiM saves back into the original executable. See the [native save report](docs/NATIVE-SAVE-VALIDATION.md). These changes do not close full original-save interoperability.


### 2026-12-24 - Animate passengers waiting at stops

- Waiting passengers were drawn on frame zero of their walk cycle, producing identical frozen walking poses. Queued characters now use the original `idle` clip with a deterministic phase offset per citizen. Their position stays fixed while the original standing gestures play.
- Idle phases follow the simulation clock, which pauses with the game and is already retained in OpenCiM saves. The clips load when a character model first joins a queue; inactive characters and eras do not allocate idle poses. Characters without an idle clip retain the existing fallback.
- Longer idle clips can use their native 25 fps sampling, capped at 600 poses; ordinary walk and animal cycle sampling is unchanged. Renderer cache keys distinguish the animation and sample count.
- Validation: the application builds; 198 unit cases pass 204,951 assertions. Two installed-game cases pass 23,610 assertions: all 56 installed character idle clips contain visible movement, and all 13 checked queued passengers advance their idle pose after half a simulated second. Pausing and save/reload preserve their pose, and the queue test verifies that only active waiting models load idle clips. The OpenGL application also renders successfully on the local Mac.
