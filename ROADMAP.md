# Roadmap

A version is done when its features have been tested with the real game files.

The [1.0.0 engine build](docs/RELEASE-1.0.0.md) includes [Content API v1](docs/MODDING.md).
The [stabilisation log](docs/STABILIZATION.md) tracks remaining compatibility checks.

Current development work after **1.0.5** completes all 49 objective IDs in the
initial targeted list, including the last 16 previously open. The
[campaign tracker](docs/CAMPAIGN-VALIDATION.md) records these validations. These isolated tests do not close
full campaign progression, failure, reward or save-resumption coverage.

- [x] **0.0.1 Foundation**: build system, game detection, archives, log, tests
- [x] **0.0.2 Asset Explorer**: format parsers, file explorer, city viewer, command-line tool
- [ ] **0.1 First City**: faithful look
  - [x] Terrain, water, roads, buildings, vegetation
  - [x] Shadows, normal and specular maps, night lighting
    - [x] Lit station and railway-terminal interiors, train/aircraft/boat cabins, cathedral stained glass, soft streetlamp halos and pools (including double-arm avenue lights)
    - [x] Eiffel Tower projectors, optical glow, animated white flashes and rotating beacon shafts; pink/violet New Year lighting and fireworks from midnight to 01:00
    - [x] London landmarks: warm white Westminster and Big Ben (pink/violet only at New Year), lit Buckingham Palace windows, aimed Tower Bridge spots; per-projector mesh shadows and New Year fireworks
  - [x] Music and background sound
  - [x] Positional ticket-payment sounds and regional emergency sirens, including the secondary camera
  - [ ] Confirmed on Windows, Linux and Steam Deck
- [x] **0.2 Living City**: road network from lane nodes, traffic, pedestrians, clock
- [x] **0.3 First Transport**: bus stops, bus lines, vehicles, passengers
- [x] **0.5 Transport Network**: all vehicle types, depots, economy, tickets, staff
  - [x] Money: calendar, purchases, tickets, fines, upkeep, energy, wages, wear
  - [x] Loans, breakdowns, depots
  - [x] Changing lines on a journey
  - [x] Configurable operating hours per transport line, including overnight service, retained in saves
  - [x] Trams and trolleys: lines on the map's rails, laying rails
  - [x] Metro: lines through the map's stations, laying tracks and building stations
  - [x] Boats, helicopters: waterways, docks, heliports, flights
- [x] **0.6 Original Interface**: the game's own menus and in-game interface, drawn from its files
  - [x] Main menu, options, map and campaign selection, loading screen
  - [x] Stops, lines, vehicles and money through the game's own panels
  - [x] Building catalogue search and improved line statistics
  - [x] Tram track placement and metro station connections corrected
  - [x] The other building tools: rails, metro, stations, docks, heliports and demolition, with the mouse. Roads are only built in the map editor in the original (see 0.8)
  - [x] Underground view
  - [x] Saving and loading a game from the game's menus
  - [x] Secondary view: the selected building or vehicle filmed live, through the game's mask
  - [x] Small map: view outline, routes of the lines and data modes (`renderMap`)
  - [x] In-game toolbars, info panels, line and company windows
  - [x] Original fonts, icons, cursors and interface sounds
- [ ] **0.8 Compatibility**: game scripts, scenarios, campaigns, original saved games, map editor
  - [x] Single scenarios and the campaign start from the game's menus
  - [x] A finished scenario leads to the next one of the campaign (Berlin final objective reached through gameplay, saved, resumed and followed by scenario 2)
  - [x] The city grows with its timeline (`.timeline`) at the start and during the game
  - [ ] Every scenario objective checked through gameplay: all 194 tasks start and 173 initially offered objectives are checked without script errors; the general test completes 51 route-objective instances, seven general line-count instances, one additional mode-specific line-count objective and ten cash-balance objectives. Targeted tests complete all 49 objective IDs in the initial validation list, including metro construction, fleet renewal, upgraded shelters, reputation and actual destination arrivals. The [initial targeted list](docs/CAMPAIGN-VALIDATION.md) is closed; complete chronological campaign validation remains open.
  - [ ] Original saved games with their passengers, citizens and vehicles under way: all 32 installed native save packages load via the game menu; direct import restores 25,661/25,661 driving-state records (25,631 moving, 30 parked arrivals), 16,411/16,411 parked vehicles, 407/407 trains, 301/301 boats and 51/51 aircraft; native ownership, parking, car-access walks, water routes, dynamic flight geometry and both native helicopters supported; all recorded autonomous train and aircraft route references matched; animal models, poses and bird altitude imported, and scenario vectors/rotations retain their script types; native planar walking routes and their repeat cursors imported and retained in OpenCiM saves; layered walking heights, bird flight behaviour, native animation progress and complete interoperability remain open
  - [x] Map editor (`editor.script`)
    - [x] Stage 1: new map, buildings, props and markers (with their turns and "b" models), bulldozer, renaming, saving (`.grid`, `.dds`, `.scenario`), loading, save and play
    - [x] Stage 2: terrain, water, pavements, fields, ruins, trees
    - [x] Stage 3: roads, alleys, bridges, tunnels, railways and the network
    - [x] Stage 4: timeline (actions dated by the time bar) and undo
- [ ] **0.9 Living city**: the citizens as the player sees and follows them
  - [x] Animal walk/flight and idle clips, local roaming, marker spawning and saved runtime state; movement rules remain approximate
  - [x] Persistent citizen identities, household and job assignments, schedules and ongoing journeys in OpenCiM saves
  - [x] Clicking a walker or a car opens the secondary view on its citizen (portrait, name, home, work, destination, way of travel, pins, camera following), as in the original
  - [x] Realistic time without endless jams: trips seen at most an hour and a half of the day, drivers leave a car after standing a minute, departures for work count the trip, evening outings spread out
  - [x] The main camera follows what the secondary view shows (a click on its picture), until the right button or a move of the view by hand
  - [x] Moods over people waiting at stops (impatient, annoyed) and those who give up walk away angry, counted in the customers' happiness, as in the original
  - [x] Fast speeds stay smooth: ways on foot searched about three times faster and on the other cores
  - [x] The city's own trains come into the railway stations and terminals and planes land and take off at the airports, with the models of each era (game.script's updateERA)
  - [x] The city's own boats come in at the map's edges and sail out over another
  - [x] A right click on the city lets go of what is selected
  - [x] Fires as in the original: buildings catch fire at the engine's rate, burn 120 s with the fire object's flames, sparks, smoke and crackling, fire engines of the era stand in the nearest streets, the news ticker and the year's count of fires
- [ ] **1.0**: complete game, stable modding interface
  - [x] Version the engine as 1.0.0 and document and test Content API v1
  - [ ] Finish gameplay and platform validation and the remaining script compatibility work
- [ ] **Later: free road building in the map editor**
  - [ ] Curved small roads: straight, curved and freehand modes, snapping to dead ends, saved in the map
  - [ ] Car lanes and pedestrians on curves
  - [ ] Junctions at any angle
  - [ ] Roundabouts of one and two lanes, trams round them
  - [ ] Large roads, avenues, footpaths and tram tracks on curves
