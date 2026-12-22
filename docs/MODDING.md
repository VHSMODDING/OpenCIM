# Content and add-ons

OpenCiM loads game-compatible content through its virtual filesystem. This
documents the currently supported content interface, as implemented by
`Vfs::mountGame` and exercised by the archive and installation tests.

## Content API v1

Version 1 covers virtual path resolution, load order, conditional patches and
top-level script discovery. No manifest or version field is required. Existing
v1 paths and precedence must keep working in compatible releases. New optional
files can extend the interface. Incompatible changes require a new API version
and migration instructions.

For portable results use lowercase ASCII filenames and avoid files within one
loose layer that differ only by case or slash spelling. Filesystem enumeration
order for such duplicates is unspecified.

## Layout and loading

- Install a loose add-on in the game's `addons/<name>/` directory, or place
  its `.gs` archive in `addons/`.
- An archive with its own mount location uses that location. An add-on archive
  with no mount location is mounted at `addons/<archive name>/`.
- Base archives load first, add-on archives next, loose add-on files after
  those, then OpenCiM's content archives and finally its loose folders. Archives in each directory load by filename.
  The last mounted file at a virtual path takes precedence.
- Virtual paths are case-insensitive, accept either slash and a leading slash,
  and reject parent-directory traversal. Use a unique lowercase add-on name.
- OpenCiM's content directory is resolved from `OPENCIM_CONTENT`, the packaged
  content next to the application, or the development content directory.
  An explicit nonempty override replaces the entire content root. An invalid
  override disables that layer.
  A folder containing `patch.txt` is loaded only if the corresponding add-on
  already exists in the virtual filesystem.

Top-level `scripts/environment.script` and `scripts/game.script` participate
in the game's environment and game setup. Object, material, texture, and map
formats are described in [formats/README.md](formats/README.md).

## Minimal example

Place a text file at `addons/mycity/info.txt` under the data directory.
The virtual path `/ADDONS/MyCity/info.txt` resolves to the same file.
A content folder `mycity/` with an empty `patch.txt` and its own `info.txt`
overrides that file only when the add-on is present.

## Engine behavior for add-ons

Helicopter models can define two rotors on a propeller material. The engine
reads four literal quaternion parameters in pairs, one hub and one axis per
rotor. The red vertex channel selects the rotor. Keep the fuselage and doors
on other materials. Rotation speed is adjusted to reduce strobing.

Buildings with an engine sound use the ambience volume and the sound’s
distance settings. They share the 32 spatial loop slots with vehicles.
For script sounds, `length` and `currentPos` are seconds. A missing audio
output returns zero. The playback position resets on stop.

## Compatibility checks

The same installed content can be inspected without graphics using
`opencim-cli list`, `opencim-cli scripts`, and `opencim-cli check`.
The unit tests cover archive mount locations, loose overrides, conditional
patches and top-level add-on script discovery. The installation tests exercise
maps, vehicles and texts from installed extensions.

The script interpreter and object formats have compatibility gaps documented in
[COMPATIBILITY.md](../COMPATIBILITY.md). OpenCiM's internal C++ interfaces,
and the set of original engine script functions that are still being
implemented, are evolving. Add-ons should include only content they have the
right to distribute.
