First public release of OpenCiM, an open-source engine for *Cities in Motion* (2011).

OpenCiM runs the game with its own interface, menus and scripts, and loads the cities, vehicles, textures and music from your own copy of the game. **A legitimate installation of Cities in Motion is required.** No game files are included in these downloads.

This is a work in progress: see the [README](https://github.com/VHSMODDING/OpenCIM#what-works) for what works and [COMPATIBILITY.md](https://github.com/VHSMODDING/OpenCIM/blob/main/COMPATIBILITY.md) for the known gaps.

## What is in this version

- The game's own interface, run by its scripts: main menu, options, loading screen, in-game panels, toolbars, small map and secondary view
- Sandbox games with every kind of line: bus, tram, metro, boat and helicopter, with the original building tools, demolition, underground view, saving and loading
- Scenarios and the campaign started from the game's menus, cities growing with their timeline
- The game's map editor: objects, terrain, water, trees, roads, railways, bridges, tunnels, timeline and undo
- Clickable walkers and cars, the city's own trains, planes and boats
- Optional additions, off by default (*Settings > General*): free camera, day and night cycle, seasons and weather, realistic capacities, realistic city and realistic time
- Installed add-ons and the Collection cities are supported

## Downloads

| File | System |
|---|---|
| `OpenCiM-0.8.0-macOS-AppleSilicon.zip` | macOS 12 or later on Apple Silicon (M1 and later) |
| `OpenCiM-0.8.0-Windows-x64.zip` | Windows 10 and 11, 64-bit |

Both need a graphics card with OpenGL 4.1.

## Getting started

**macOS**: unzip and move `OpenCiM.app` to your Applications folder. The application is not notarised by Apple: the first time, macOS refuses to open it. Open *System Settings > Privacy & Security* and click *Open Anyway*, or run `xattr -dr com.apple.quarantine /Applications/OpenCiM.app` in the Terminal.

**Windows**: unzip the whole folder and run `opencim.exe`. Keep the `content` folder beside it. If SmartScreen warns about an unknown publisher, choose *More info > Run anyway*.

On first launch, OpenCiM looks for the Steam installation of the game and asks for the folder when it cannot find it (the folder containing `metro.gs`). Choose *City > Original interface* to play in the game's own interface, or start OpenCiM with `--original-ui`.

## Known limits

- The Windows build is produced automatically and has not been tested on a Windows computer yet. Reports are welcome.
- Original saved games cannot be loaded yet. OpenCiM's own saves keep the lines and the company, but not the traffic and the citizens under way.
- The scenarios' objectives have not been reached by playing yet.
- No vehicle or building sounds, no traffic lights.

Please report problems in the [issues](https://github.com/VHSMODDING/OpenCIM/issues), with the map name and screenshots when possible.

*Cities in Motion* and its content belong to their respective owners. OpenCiM is an unofficial community project under the GNU General Public License, version 3 or later.
