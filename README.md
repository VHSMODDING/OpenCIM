# OpenCiM

**Open Cities in Motion**

An open-source engine for *Cities in Motion* (2011).

OpenCiM reimplements the game engine and loads the cities, vehicles, textures and music from your own copy of the game. Play in the game's own interface, explore the original cities in 3D, watch their traffic, build a public transport network and make maps with the game's editor on current systems. No original game files are included, downloaded or modified.

<p align="center">
  <img src="https://img.shields.io/badge/macOS-Apple_Silicon-black?style=plastic&amp;logo=apple&amp;logoColor=white" alt="macOS Apple Silicon">
  <img src="https://img.shields.io/badge/Windows-10_%7C_11-0078D6?style=plastic&amp;logo=windows&amp;logoColor=white" alt="Windows 10 and 11">
  <img src="https://img.shields.io/badge/engine-1.0.7-blue?style=plastic" alt="Engine version 1.0.7">
</p>

<p align="center">
  <strong>OpenCiM 1.0.7</strong><br>
  <a href="https://github.com/VHSMODDING/OpenCIM/releases/latest"><strong>Download</strong></a> · <a href="#download-and-install">Install</a> · <a href="COMPATIBILITY.md">Compatibility notes</a>
</p>

> **OpenCiM engine 1.0.7.** The game runs in its own interface, driven by its scripts: menus, sandbox games, every kind of line (bus, tram, metro, boat, helicopter), the building tools, saving, scenarios and the campaign, and the map editor. Campaign integration tests exercise route, fleet, company and passenger objectives, including Berlin’s final passenger-and-balance objective. Native saved citizen and vehicle states are partially supported. This is not a complete replacement for the original game yet. See [What works](#what-works) for the current limits.

## Updates in 1.0.7

Enable *Settings > General > Realistic economy* before loading a city to
include the current month's fares and fines in its financial results. With
realistic capacities, larger vehicles cost up to 25% more to maintain and
power. The option also moderates car traffic in large realistic cities and
uses financial months for vehicle age with realistic wear.

Realistic time now restores the next accounting deadline when loading a new
save. Unlimited money survives repairs and month-end costs. Tram junctions
connect outer tracks to grass medians, and station windows have smoother edges.


Passengers waiting at stops now use their original idle animations, with an
independent phase for each citizen. Pausing and OpenCiM save/reload retain the
waiting pose. The idle clips load when a character model first joins a queue.

## Updates in 1.0.6

Version 1.0.6 completes 51 route-objective instances in the general
campaign test and all 49 objective IDs in the targeted validation list. The last
16 now pass through actual service, passenger arrivals, coverage and operating
profits. Full campaign progression, failure conditions and rewards remain open. See the [campaign validation tracker](docs/CAMPAIGN-VALIDATION.md)
for the completed IDs and the scope of these tests.

Animals use the original walk, flight and idle clips, roam locally and spawn at
animal markers on maps without native animal records. OpenCiM saves preserve
their movement and animation state. Ground animals first finish their imported native walking route. Native animal
animation progress and bird flight behaviour remain unverified; subsequent
roaming remains an OpenCiM approximation. Saved scenario vectors
and rotations also retain their types when exported by the scripts. Original
citizen and stroller walking routes now retain their quarter-cell waypoints
and progress across OpenCiM saves; see the
[native save validation report](docs/NATIVE-SAVE-VALIDATION.md) for the remaining limits.

## About this project

OpenCiM is an independent community project, in the spirit of other open-source game engine reimplementations. It uses C++20, SDL3 and OpenGL 4.1, with a shared engine for the graphical application and command-line tools.

The [development journal](port-project.md) records the work as it progresses.

---

## Contents

- [Status](#status)
- [Requirements](#requirements)
- [Download and install](#download-and-install)
- [Game files](#game-files)
- [Updates](#updates)
- [Controls](#controls)
- [Building a transport network](#building-a-transport-network)
- [What works](#what-works)
- [Tools and options](#tools-and-options)
- [Project layout](#project-layout)
- [Roadmap](#roadmap)
- [Help wanted](#help-wanted)
- [Licence and credits](#licence-and-credits)

---

## Status

| Platform | Release archive name | Status |
|---|---|---|
| macOS 15 Sequoia or later, Apple Silicon (M1 and later) | `OpenCiM-1.0.7-macOS-AppleSilicon.zip` | Tested on macOS Sequoia and an M1 Pro, with compatibility gaps |
| Windows 10 and 11, 64-bit | `OpenCiM-1.0.7-Windows-x64.zip` | Cross-compiled on macOS, pending testing on Windows |
| macOS 15 Sequoia or later, Intel | `OpenCiM-1.0.7-macOS-Intel.zip` | x86-64 build, tests and rendering verified under Rosetta |
| Linux, SteamOS, Steam Deck | `OpenCiM-1.0.7-Linux-x64.tar.gz` | Linux build workflow configured; runtime verification pending |

Version **1.0.0** introduced [Content API v1](docs/MODDING.md) and fixes the Berlin tram terminus slowdown. See [release validation](docs/RELEASE-1.0.0.md) and [COMPATIBILITY.md](COMPATIBILITY.md) for validation results and known differences from the original.

## Requirements

| Requirement | Details |
|---|---|
| Game data | A legitimate installation of Cities in Motion (2011); installed add-ons are optional |
| System | macOS 15 Sequoia or later on Apple Silicon, or Windows 10 or 11 (64-bit) |
| Graphics | OpenGL 4.1 support |

## Download and install

Download the file for your system from the [latest release](https://github.com/VHSMODDING/OpenCIM/releases/latest). Nothing else is needed but your own copy of **Cities in Motion (2011)**, with any add-ons you want to use.

### macOS

1. Unzip the download and move `OpenCiM.app` to the *Applications* folder.
2. Open OpenCiM. Official macOS releases are signed and notarised by the release workflow when signing credentials are configured. Local development packages use an ad hoc signature and are not notarised. macOS may ask for confirmation on first launch.

### Windows

1. Extract the whole folder wherever you like. Keep the `content` folder beside `opencim.exe`.
2. Run `opencim.exe`. If SmartScreen warns about an unknown publisher, choose *More info > Run anyway*.

### First launch

OpenCiM looks for the Steam installation of the game and asks for its folder when it cannot find it. The game's own interface opens automatically: start a sandbox game, a scenario or the campaign, or open the map editor from its menus.

In the original interface, *Settings > General* offers, in three sections, the language and the optional free camera (Interface), day and night cycle, seasons and weather (World), and realistic capacities, boarding by every door, services traffic, realistic city, realistic wear, realistic economy and realistic time, where a sandbox day follows hours, weekdays and holidays (Simulation). These additions are disabled by default and work with the installed Collection cities and vehicle packs.

Confirm graphics changes with **OK** to apply them while playing. Full screen uses the desktop resolution. The selected window size applies in windowed mode. Changing the language updates the menus immediately, though existing panels may keep their previous text until reopened. Options marked *from the next city loaded* take effect when you load a city.

With the day and night cycle, window lights follow household hours: many are lit in the evening, most go dark overnight, and they return around waking time before fading with daylight. Friday and Saturday nights end later, with later weekend mornings and rare residential parties whose windows slowly change between red, violet, yellow and green.

The enhanced sky has drifting low clouds and high wisps, a clear sky, partly cloudy and overcast states, rain and storm clouds, seasonal day lengths, coloured twilight, stars and moonlight. Water uses the same sky and cloud patterns for its reflections. Select a fixed weather state or **Changing** under *Settings > General*; the dynamic weather uses the city's climate and season. These are procedural visual approximations, not a physical atmosphere simulation.

The building catalogue has **All** country and category filters, with search beside the category selector. Search is limited to the selected country and category; **All** removes the corresponding filter. The German locations are grouped under Germany, and New York and California under United States.

Water has a deforming surface and persistent boat disturbances, using the game's own water material. In the map editor's water tool, select **River**, **Lake** or **Sea**, then click a connected body of water to set its profile. **Add / remove** retains the original flooding tool. Profiles are saved by OpenCiM and can be undone; see [water rendering](docs/WATER.md) for the current limits.

Installed **Line Statistics Plus** can be enabled in *Settings > General*. It is disabled by default; the choice applies to the next city loaded. With it disabled, the original line panel and OpenCiM's line operating hours remain available.

Line service profiles are selected from a compact dropdown in the brown margin beside the stop list: 24-hour service (default), extended urban (05:00–01:00), daytime (06:00–22:00), workday (06:00–19:00) and night (22:00–06:00). With a 24-minute day at normal speed, they provide 24, 20, 16, 13 and 8 minutes of service respectively. At closing time vehicles unload at the next stop before disappearing, and return at reopening. The dropdown shows only the time ranges; vehicles finishing their trips may remain visible after closing time.

## Game files

OpenCiM needs the original game's data. If automatic detection does not find your installation, select the folder containing `metro.gs`. You can change it later with *City > Change game folder...*, or supply it when launching:

```sh
opencim --game "/path/to/Cities in Motion"
```

Installed add-on archives are read along with the base game. The original installation is kept read-only; no game data is distributed in this repository.

OpenCiM also includes the community CiMx Birthday DLC: the CiMcity sandbox map, Hovercabs, metro stations, terminal covers and construction tools. The vehicles appear in the helicopter shop. French, English, German and Spanish texts are supplied for the vehicles and map; the main station and accessory names are translated in French, German and Spanish.

## Updates

At each launch OpenCiM asks GitHub for the project's latest release (with `curl`) and the bar at the bottom of the main menu tells, in the game's language, whether this version is up to date or a newer one is available. Nothing else is sent, and the game starts the same without a network.

## Controls

In the game's interface, the controls are the original's (*Settings > Controls*), with a few additions:

| Action | Input |
|---|---|
| Select a vehicle, a walker, a car or a building | Left click |
| Let go of the selection | Right click on the city |
| Follow the selection with the camera | Click the picture of the secondary view |
| Turn and tilt the free camera (option) | Right drag |
| Toggle full screen | F11 |

The game camera can zoom to 12 m from its target, allowing closer inspection of vehicles and streets.

In OpenCiM's own viewer:

| Action | Input |
|---|---|
| Move the camera | Left drag, WASD or arrow keys |
| Rotate the camera | Right drag, Q and E |
| Zoom | Mouse wheel |
| Finish placing stops | Escape or *Done* |

The *Windows* menu opens the asset explorer and the log.

## Building a transport network

In the game's interface, stops, lines and vehicles are made with the original panels and toolbars. In OpenCiM's own viewer, start with buses in the *Lines* window:

1. Choose *New bus line*, then click on the side of a street to place each stop in order. White dots show possible positions.
2. Plan stops for the return journey too: vehicles only serve stops on their own side of the street.
3. Choose *Done* (or press Escape), select a bus and click *Add*. Citizens can then walk to the stops and use the line.

Use *Pause*, *Delete line* and the small *x* buttons to manage lines and vehicles. Each line can have operating hours, including overnight service and 24-hour service. Scenario maps can contain existing lines.

Trams can use the map's rails, and rails can be laid along roads. Metro tracks can be laid and stations built underground, at ground level or elevated, and docks and heliports can be built for boat and helicopter lines. Buildings, trees, rails, tracks and stops can be demolished, and a game can be saved and loaded from the original menus.

## What works

| Area | Current state |
|---|---|
| Game data | Steam detection, game folder selection, GS archives and installed add-ons, including the Collection cities and vehicle packs |
| Rendering | Original cities in 3D, buildings, roads, trees, water, shadows and location lighting; optional day and night cycle, seasons and weather; Eiffel Tower and London landmarks lit at night; some materials and terrain blending remain approximate |
| Original interface | All menus, loading screen, in-game panels, toolbars, small map and secondary view, run by the game's own scripts; building stops, rails, metro tracks and stations, docks and heliports, demolition, underground view, saving and loading |
| Traffic and citizens | Road traffic, parked cars, pedestrians and journeys between homes, workplaces and other destinations; walkers and cars can be clicked to follow their citizen; the city's own trains, planes and boats; traffic density differs from the original |
| Buses | Stops, lines, vehicles, passengers and transfers; some passenger waiting times still differ |
| Trams and trolleys | Existing and new lines on map rails, plus laying rails along roads; road/tram crossings use shared reservations and vehicle body checks |
| Metro | Saved map lines and new lines, track laying and station construction at the three levels, demolition, underground view |
| Boats and helicopters | Docks, heliports, waterways, flights and lines |
| Company finances | Calendar, ticket income, purchases, operating costs, loans, repairs and vehicle wear; partial implementation, with interface checks still needed |
| Scenarios and campaign | Started from the game’s menus with their briefing; cities grow with their timeline; all 194 tasks start and 173 initially offered objectives are checked without a script error. The general test completes 51 route-objective instances; targeted tests complete all 49 objective IDs in the initial validation list. Complete chronological campaign validation remains open: see the [tracker](docs/CAMPAIGN-VALIDATION.md) |
| Map editor | New maps, buildings, props and markers, bulldozer, names, terrain, water, trees, roads, alleys, the railway, bridges, tunnels, the timeline and undo, saving, loading and playing a map |
| Audio | Music, district and weather ambience, positional vehicle sounds, ticket payments and regional emergency sirens |
| OpenCiM options | Off by default: free camera, day and night, seasons and weather, realistic capacities, boarding by every door, services traffic, realistic city, realistic wear, realistic economy and realistic time |
| Original saved games | All 32 installed native saves load, with citizen identities, drivers, walkers, line vehicles and passengers. Direct tests restore all recorded private drivers, parked vehicles and autonomous trains, boats and aircraft. Animal models, poses and bird altitude are imported; citizen and ground-animal native planar walking routes are retained, including across OpenCiM saves. Layered walking heights, bird flight behaviour, native animation progress and full interoperability remain incomplete: see the [save report](docs/NATIVE-SAVE-VALIDATION.md) |
| Animals | Original walk, flight and idle clips, local roaming and spawning at animal markers; OpenCiM saves retain targets, pauses, animation phases and random states. Movement rules remain approximate |
| Vehicles and ambience | Helicopter rotors animate from model metadata. Buildings with a configured loop emit spatial sound |
| Remaining gaps | Building-specific sound events and full mod compatibility |

OpenCiM's own saves retain the company, lines, operating hours, citizen identities and schedules, ongoing trips, parked vehicles, autonomous traffic, service state, animal roaming and animation state through versioned extensions.

See [COMPATIBILITY.md](COMPATIBILITY.md) for detailed feature and platform status, known differences and tested add-ons, and [ROADMAP.md](ROADMAP.md) for the plan.

## Tools and options

The graphical application accepts `--game DIR`, `--map FILE` and `--screenshot FILE.bmp`. Run `opencim --help` for all options; `--original-ui` starts directly in the game's interface.

`opencim-cli` inspects game data from the terminal, with commands including `detect`, `maps`, `list`, `info` and `check`.

| Environment variable | Purpose |
|---|---|
| `OPENCIM_GAME_DIR` | Path to the game folder |
| `OPENCIM_STEAM_DIR` | Path to Steam when it is outside the usual locations |

## Project layout

| Path | Contents |
|---|---|
| `src/app` | Application, windows, input and asset explorer |
| `src/render` | OpenGL renderer, camera, shaders and textures |
| `src/sim` | Traffic, citizens, public transport and company simulation |
| `src/game` | City assembly, object catalogue, rules and lighting |
| `src/formats`, `src/vfs` | Game format readers, GS archives and virtual filesystem |
| `src/steam`, `src/core` | Installation detection and shared utilities |
| `src/audio` | Music and ambience mixer |
| `src/script`, `src/ui` | Interpreter for the game's scripts and the controls of its interface |
| `src/cli` | Command-line tools |
| `tests` | Synthetic tests and checks against a local game installation |
| `docs/formats` | Notes on the original game's file formats |

Read [ARCHITECTURE.md](ARCHITECTURE.md) for the engine structure, [docs/formats](docs/formats/README.md) for format documentation, and [docs/MODDING.md](docs/MODDING.md) for the supported content layout.

## Roadmap

1. Verify graphics and controls on Windows, Linux, Steam Deck and Intel Macs.
2. Validate failure conditions, rewards, save resumption and complete chronological campaign progression beyond the [completed targeted objective list](docs/CAMPAIGN-VALIDATION.md).
3. Expand native save coverage and verify vehicle lighting across more maps.
4. Extend script compatibility while preserving Content API v1.

See [ROADMAP.md](ROADMAP.md) for completed milestones and the detailed plan.

## Help wanted

Contributions and comparisons with the original game are welcome:

- **Gameplay and rendering comparisons:** report differences in traffic, transport, lighting or materials, with screenshots and the map name when possible.
- **Platform testing:** try the Windows download, or build OpenCiM for Intel Macs, Linux or Steam Deck, and report the results.
- **Engine work:** help with the missing systems and known gaps listed in [COMPATIBILITY.md](COMPATIBILITY.md).
- **Documentation:** improve setup instructions and document the game formats.

See [CONTRIBUTING.md](CONTRIBUTING.md), which also explains how to build OpenCiM from source, before opening a pull request. Do not commit original game files or decompiled code.

## Licence and credits

OpenCiM is free software under the **GNU General Public License, version 3 or later**. See [LICENSE](LICENSE) and [THIRD_PARTY.md](THIRD_PARTY.md) for dependency licences and credits.

This is an unofficial community project, unaffiliated with the original developer or publisher. *Cities in Motion* and its content belong to their respective owners. A legitimate copy of the game is required to use this engine.
