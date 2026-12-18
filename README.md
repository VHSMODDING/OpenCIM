# OpenCiM

**Open Cities in Motion**

An open-source engine for *Cities in Motion* (2011).

OpenCiM reimplements the game engine and loads the cities, vehicles, textures and music from your own copy of the game. Explore the original cities in 3D, watch their traffic and build a public transport network on current systems. No original game files are included, downloaded or modified.

<p align="center">
  <img src="https://img.shields.io/badge/platform-macOS_Apple_Silicon-black?style=plastic&amp;logo=apple&amp;logoColor=white" alt="Platform: macOS Apple Silicon">
  <img src="https://img.shields.io/badge/architecture-arm64-blue?style=plastic" alt="Architecture: arm64">
  <img src="https://img.shields.io/badge/status-in_development-orange?style=plastic" alt="Status: in development">
</p>

<p align="center">
  <strong>OpenCiM 0.3.0 for macOS Apple Silicon</strong><br>
  <a href="#building-from-source"><strong>Build and launch</strong></a> · <a href="COMPATIBILITY.md">Compatibility notes</a>
</p>

> **Status: work in progress (0.3.0).** Cities, traffic and every kind of line (bus, tram, metro, boat, helicopter) work, with known gaps. The game's own menus and in-game panels are being connected. This is not a complete replacement for the original game yet. See [What works](#what-works) for the current limits.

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
| Windows 10/11 | Not tested | Targeted, not tested |
| Linux / SteamOS / Steam Deck | Not tested | Targeted, not tested |

Version **0.3.0** is under active development. See [COMPATIBILITY.md](COMPATIBILITY.md) for tested features and known differences from the original.

## Requirements

| Requirement | Details |
|---|---|
| Game data | A legitimate installation of Cities in Motion (2011); installed add-ons are optional |
| Graphics | OpenGL 4.1 support |
| Build tools | CMake 3.24+, a C++20 compiler and Git |
| First build | Internet access to download dependencies |

## Quick start

1. Have a legitimate copy of **Cities in Motion (2011)** installed, including any add-ons you want to use.
2. [Build OpenCiM](#building-from-source), then launch `opencim`.
3. On first launch, confirm the game folder. OpenCiM looks for a Steam installation automatically and asks for the folder when needed.
4. Choose a city and explore it, or open the *Lines* window to create your first bus line.

The *View* window provides pause, simulation speed, sound volume and the number of drivers. In the original interface, *Settings > General* offers, in three sections, the language and the optional free camera (Interface), day and night cycle, seasons and weather (World), and realistic capacities, boarding by every door, services traffic, the realistic city and realistic time, where a sandbox day follows hours, weekdays and holidays (Simulation). These additions are disabled by default and work with the installed Collection cities and vehicle packs.

## Game files

OpenCiM needs the original game's data. If automatic detection does not find your installation, select the folder containing `metro.gs`. You can change it later with *City > Change game folder...*, or supply it when launching:

```sh
./build/opencim --game "/path/to/Cities in Motion"
```

Installed add-on archives are read along with the base game. The original installation is kept read-only; no game data is distributed in this repository.

## Controls

| Action | Input |
|---|---|
| Move the camera | Left drag, WASD or arrow keys |
| Rotate the camera | Right drag, Q and E |
| Zoom | Mouse wheel |
| Toggle full screen | F11 |
| Finish placing stops | Escape or *Done* |

The *Windows* menu opens the asset explorer and the log.

## Building a transport network

Start with buses in the *Lines* window:

1. Choose *New bus line*, then click on the side of a street to place each stop in order. White dots show possible positions.
2. Plan stops for the return journey too: vehicles only serve stops on their own side of the street.
3. Choose *Done* (or press Escape), select a bus and click *Add*. Citizens can then walk to the stops and use the line.

Use *Pause*, *Delete line* and the small *x* buttons to manage lines and vehicles. Scenario maps can contain existing lines.

Trams can use the map's rails, and rails can be laid along roads. Metro tracks can be laid and stations built underground, at ground level or elevated, and docks and heliports can be built for boat and helicopter lines. Buildings, trees, rails, tracks and stops can be demolished, and a game can be saved and loaded from the original menus.

## What works

| Area | Current state |
|---|---|
| Game data | Steam detection, game folder selection, GS archives and installed add-ons |
| Rendering | Original cities in 3D, buildings, roads, trees, water, shadows and location lighting; some materials and terrain blending remain approximate |
| Camera and interface | Mouse and keyboard controls, pause, speed, sound settings, asset explorer and log; keyboard controls need testing |
| Traffic and citizens | Road traffic, parked cars, pedestrians and journeys between homes, workplaces and other destinations; traffic density differs from the original |
| Buses | Stops, lines, vehicles, passengers and transfers; some passenger waiting times still differ |
| Trams and trolleys | Existing and new lines on map rails, plus laying rails along roads; trams and cars still ignore each other |
| Metro | Saved map lines and new lines, track laying and station construction at the three levels, demolition, underground view |
| Boats and helicopters | Docks, heliports, waterways, flights and lines |
| Original interface | `--original-ui`: all menus, loading screen, and a sandbox game where one builds stops, makes lines and buys vehicles through the game's own panels; other building tools are work in progress |
| Company finances | Calendar, ticket income, purchases, operating costs, loans, repairs and vehicle wear; partial implementation, with interface checks still needed |
| Audio | Music and background ambience; no vehicle or building sounds yet |
| Not yet implemented | Scenarios and campaigns, loading original saved games, traffic lights, map editor and full mod support |

Scenario maps can be viewed and their stored transport lines restarted, but their saved simulation state is not restored. The script interpreter runs the game's interface scripts; scenarios are not checked yet.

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

In a PowerShell terminal configured for Visual Studio 2022:

```powershell
.\scripts\build.ps1
.\build\Release\opencim.exe
```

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
| `src/cli` | Command-line tools |
| `tests` | Synthetic tests and checks against a local game installation |
| `docs/formats` | Notes on the original game's file formats |

Read [ARCHITECTURE.md](ARCHITECTURE.md) for the engine structure and [docs/formats](docs/formats/README.md) for format documentation.

## Roadmap

1. Refine the city rendering and validate Windows, Linux and Steam Deck support.
2. Finish the original interface: in-game panels and tools driven by the game's own scripts.
3. Add road building, the small map's routes and further economy validation.
4. Add scenarios, campaigns, original saved games and the map editor.
5. Work towards full game compatibility and a stable modding interface.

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
