# OpenCiM

**Open Cities in Motion**

An open-source engine for *Cities in Motion* (2011).

OpenCiM reimplements the game engine and loads the cities, vehicles, textures and music from your own copy of the game. Play in the game's own interface, explore the original cities in 3D, watch their traffic, build a public transport network and make maps with the game's editor on current systems. No original game files are included, downloaded or modified.

<p align="center">
  <img src="https://img.shields.io/badge/platform-macOS_Apple_Silicon-black?style=plastic&amp;logo=apple&amp;logoColor=white" alt="Platform: macOS Apple Silicon">
  <img src="https://img.shields.io/badge/platform-Windows_10%2F11-blue?style=plastic" alt="Platform: Windows 10/11">
  <img src="https://img.shields.io/badge/architecture-arm64_%2F_x64-blue?style=plastic" alt="Architectures: arm64 and x64">
  <img src="https://img.shields.io/badge/status-in_development-orange?style=plastic" alt="Status: in development">
</p>

<p align="center">
  <strong>OpenCiM 0.8.0 for macOS Apple Silicon and Windows x64</strong><br>
  <a href="https://github.com/VHSMODDING/OpenCIM/releases"><strong>Downloads</strong></a> · <a href="#building-from-source">Build and launch</a> · <a href="COMPATIBILITY.md">Compatibility notes</a>
</p>

> **Status: work in progress (0.8.0).** The game runs in its own interface, driven by its scripts: menus, sandbox games, every kind of line (bus, tram, metro, boat, helicopter), the building tools, saving, scenarios and the campaign, and the map editor. Objectives reached by playing and the original saved games are still to come. This is not a complete replacement for the original game yet. See [What works](#what-works) for the current limits.

## About this project

OpenCiM is an independent community project, in the spirit of other open-source game engine reimplementations. It uses C++20, SDL3 and OpenGL 4.1, with a shared engine for the graphical application and command-line tools.

The [development journal](port-project.md) records the work as it progresses.

---

## Contents

- [Status](#status)
- [Requirements](#requirements)
- [Quick start](#quick-start)
- [Game files](#game-files)
- [Controls](#controls)
- [Building a transport network](#building-a-transport-network)
- [What works](#what-works)
- [Building from source](#building-from-source)
- [Tools and options](#tools-and-options)
- [Project layout](#project-layout)
- [Roadmap](#roadmap)
- [Help wanted](#help-wanted)
- [Licence and credits](#licence-and-credits)

---

## Status

| Platform | Architecture | Status |
|---|---|---|
| macOS | Apple Silicon | Tested on an M1 Pro; playable transport prototype, with compatibility gaps |
| macOS | Intel | Targeted, not tested |
| Windows 10/11 | x64 | Automated build and ZIP packaging configured; not yet tested on a Windows computer |
| Linux / SteamOS / Steam Deck | Not tested | Targeted, not tested |

Version **0.8.0** is under active development. See [COMPATIBILITY.md](COMPATIBILITY.md) for tested features and known differences from the original.

## Requirements

| Requirement | Details |
|---|---|
| Game data | A legitimate installation of Cities in Motion (2011); installed add-ons are optional |
| Graphics | OpenGL 4.1 support |
| Build tools | CMake 3.24+, a C++20 compiler and Git |
| First build | Internet access to download dependencies |

## Quick start

1. Have a legitimate copy of **Cities in Motion (2011)** installed, including any add-ons you want to use.
2. Use a package from [Releases](https://github.com/VHSMODDING/OpenCIM/releases) or [build OpenCiM](#building-from-source), then launch `opencim --original-ui` to start in the game's own main menu.
3. On first launch, confirm the game folder. OpenCiM looks for a Steam installation automatically and asks for the folder when needed.
4. Start a sandbox game, a scenario or the campaign, or open the map editor, from the game's menus.

**Windows 10/11 (64-bit):** choose the `OpenCiM-<version>-Windows-x64.zip` package, extract the whole folder and keep `content` beside `opencim.exe`. Run `opencim.exe` and choose *City > Original interface*, or open PowerShell in the extracted folder and run `./opencim.exe --original-ui`.

Without `--original-ui`, OpenCiM opens its own viewer: choose a city from the *City* menu to explore it, or open the *Lines* window to create a bus line; *City > Original interface* switches to the game's interface. The *View* window provides pause, simulation speed, sound volume and the number of drivers. In the original interface, *Settings > General* offers, in three sections, the language and the optional free camera (Interface), day and night cycle, seasons and weather (World), and realistic capacities, boarding by every door, services traffic, the realistic city and realistic time, where a sandbox day follows hours, weekdays and holidays (Simulation). These additions are disabled by default and work with the installed Collection cities and vehicle packs.

## Game files

OpenCiM needs the original game's data. If automatic detection does not find your installation, select the folder containing `metro.gs`. You can change it later with *City > Change game folder...*, or supply it when launching:

```sh
./build/opencim --game "/path/to/Cities in Motion"
```

Installed add-on archives are read along with the base game. The original installation is kept read-only; no game data is distributed in this repository.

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

Use *Pause*, *Delete line* and the small *x* buttons to manage lines and vehicles. Scenario maps can contain existing lines.

Trams can use the map's rails, and rails can be laid along roads. Metro tracks can be laid and stations built underground, at ground level or elevated, and docks and heliports can be built for boat and helicopter lines. Buildings, trees, rails, tracks and stops can be demolished, and a game can be saved and loaded from the original menus.

## What works

| Area | Current state |
|---|---|
| Game data | Steam detection, game folder selection, GS archives and installed add-ons, including the Collection cities and vehicle packs |
| Rendering | Original cities in 3D, buildings, roads, trees, water, shadows and location lighting; optional day and night cycle, seasons and weather; Eiffel Tower and London landmarks lit at night; some materials and terrain blending remain approximate |
| Original interface | All menus, loading screen, in-game panels, toolbars, small map and secondary view, run by the game's own scripts; building stops, rails, metro tracks and stations, docks and heliports, demolition, underground view, saving and loading |
| Traffic and citizens | Road traffic, parked cars, pedestrians and journeys between homes, workplaces and other destinations; walkers and cars can be clicked to follow their citizen; the city's own trains, planes and boats; traffic density differs from the original |
| Buses | Stops, lines, vehicles, passengers and transfers; some passenger waiting times still differ |
| Trams and trolleys | Existing and new lines on map rails, plus laying rails along roads; trams and cars still ignore each other |
| Metro | Saved map lines and new lines, track laying and station construction at the three levels, demolition, underground view |
| Boats and helicopters | Docks, heliports, waterways, flights and lines |
| Company finances | Calendar, ticket income, purchases, operating costs, loans, repairs and vehicle wear; partial implementation, with interface checks still needed |
| Scenarios and campaign | Started from the game's menus with their briefing; cities grow with their timeline; every task starts and its condition is checked without a script error; reaching the objectives by playing is still to be tried |
| Map editor | New maps, buildings, props and markers, bulldozer, names, terrain, water, trees, roads, alleys, the railway, bridges, tunnels, the timeline and undo, saving, loading and playing a map |
| Audio | Music and background ambience; no vehicle or building sounds yet |
| OpenCiM options | Off by default: free camera, day and night, seasons and weather, realistic capacities, boarding by every door, services traffic, realistic city and realistic time |
| Not yet implemented | Loading original saved games, traffic lights, vehicle and building sounds, and full mod support |

OpenCiM's own saves keep the lines and the company, but not the traffic and the citizens under way.

See [COMPATIBILITY.md](COMPATIBILITY.md) for detailed feature and platform status, known differences and tested add-ons, and [ROADMAP.md](ROADMAP.md) for the plan.

## Building from source

The build downloads SDL3, Dear ImGui, miniaudio and doctest. Run the commands below from the repository root.

### macOS

Install Apple's Command Line Tools and CMake if needed, then run from the repository root:

```sh
xcode-select --install
./scripts/build.sh
./build/opencim
```

### Linux

On Debian or Ubuntu, install the development packages first:

```sh
sudo apt install build-essential cmake git zlib1g-dev libgl1-mesa-dev libx11-dev libxext-dev \
  libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev \
  wayland-protocols libegl1-mesa-dev libdbus-1-dev libudev-dev
```

Then build and launch:

```sh
./scripts/build.sh
./build/opencim
```

### Windows

Install Git, CMake 3.24+ and Visual Studio 2022 (or its Build Tools) with the **Desktop development with C++** workload, including MSVC and the Windows SDK. Open **Developer PowerShell for VS 2022** in the repository root, then build for x64 and launch:

```powershell
.\scripts\build.ps1 -A x64 -DOPENCIM_BUNDLED_ZLIB=ON
.\build\Release\opencim.exe --original-ui
```

The script downloads the dependencies, including zlib, and runs the tests. A graphics driver with OpenGL 4.1 support is required. The Windows release workflow packages the executables and `content` together; gameplay has not yet been tested on a Windows computer.

The build scripts also run the test suite. To configure and build manually:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

## Tools and options

The graphical application accepts `--game DIR`, `--map FILE` and `--screenshot FILE.bmp`. Run `opencim --help` for all options.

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

Read [ARCHITECTURE.md](ARCHITECTURE.md) for the engine structure and [docs/formats](docs/formats/README.md) for format documentation.

## Roadmap

1. Validate Windows, Linux and Steam Deck support.
2. Reach the scenarios' objectives by playing and load the original saved games (0.8).
3. Finish the living city: citizens as the player sees and follows them (0.9).
4. Work towards full game compatibility and a stable modding interface (1.0).

See [ROADMAP.md](ROADMAP.md) for completed milestones and the detailed plan.

## Help wanted

Contributions and comparisons with the original game are welcome:

- **Gameplay and rendering comparisons:** report differences in traffic, transport, lighting or materials, with screenshots and the map name when possible.
- **Platform testing:** try Intel Macs, Windows, Linux or Steam Deck and report the build and runtime results.
- **Engine work:** help with the missing systems and known gaps listed in [COMPATIBILITY.md](COMPATIBILITY.md).
- **Documentation:** improve setup instructions and document the game formats.

See [CONTRIBUTING.md](CONTRIBUTING.md) before opening a pull request. Do not commit original game files or decompiled code.

## Licence and credits

OpenCiM is free software under the **GNU General Public License, version 3 or later**. See [LICENSE](LICENSE) and [THIRD_PARTY.md](THIRD_PARTY.md) for dependency licences and credits.

This is an unofficial community project, unaffiliated with the original developer or publisher. *Cities in Motion* and its content belong to their respective owners. A legitimate copy of the game is required to use this engine.
