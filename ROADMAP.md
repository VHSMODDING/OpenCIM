# Roadmap

A version is done when its features have been tested with the real game files.

- [x] **0.0.1 Foundation**: build system, game detection, archives, log, tests
- [x] **0.0.2 Asset Explorer**: format parsers, file explorer, city viewer, command-line tool
- [ ] **0.1 First City**: faithful look
  - [x] Terrain, water, roads, buildings, vegetation
  - [x] Shadows, normal and specular maps, night lighting
  - [x] Music and background sound
  - [ ] Confirmed on Windows, Linux and Steam Deck
- [x] **0.2 Living City**: road network from lane nodes, traffic, pedestrians, clock
- [x] **0.3 First Transport**: bus stops, bus lines, vehicles, passengers
- [x] **0.5 Transport Network**: all vehicle types, depots, economy, tickets, staff
  - [x] Money: calendar, purchases, tickets, fines, upkeep, energy, wages, wear
  - [x] Loans, breakdowns, depots
  - [x] Changing lines on a journey
  - [x] Trams and trolleys: lines on the map's rails, laying rails
  - [x] Metro: lines through the map's stations, laying tracks and building stations
  - [x] Boats, helicopters: waterways, docks, heliports, flights
- [x] **0.6 Original Interface**: the game's own menus and in-game interface, drawn from its files
  - [x] Main menu, options, map and campaign selection, loading screen
  - [x] Stops, lines, vehicles and money through the game's own panels
  - [x] The other building tools: rails, metro, stations, docks, heliports and demolition, with the mouse. Roads are only built in the map editor in the original (see 0.8)
  - [x] Underground view
  - [x] Saving and loading a game from the game's menus
  - [x] Secondary view: the selected building or vehicle filmed live, through the game's mask
  - [x] Small map: view outline, routes of the lines and data modes (`renderMap`)
  - [x] In-game toolbars, info panels, line and company windows
  - [x] Original fonts, icons, cursors and interface sounds
- [ ] **0.8 Compatibility**: game scripts, scenarios, campaigns, original saved games, map editor
  - [x] Single scenarios and the campaign start from the game's menus
  - [x] A finished scenario leads to the next one of the campaign
  - [x] The city grows with its timeline (`.timeline`) at the start and during the game
  - [ ] Every objective of the scenarios checked by playing: each task starts and its condition is checked without a script error; reaching each one is still to be tried
  - [ ] Original saved games with their passengers, citizens and vehicles under way
  - [ ] Map editor, with the road tools (`editor.script`: roads, alleys, bridges, tunnels)
- [ ] **1.0**: complete game, stable modding interface
