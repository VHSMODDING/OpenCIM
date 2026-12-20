# Content and add-ons

OpenCiM loads game-compatible content through its virtual filesystem. This
documents the currently supported content interface, as implemented by
`Vfs::mountGame` and exercised by the archive and installation tests.

## Layout and loading

- Install a loose add-on in the game's `addons/<name>/` directory, or place
  its `.gs` archive in `addons/`.
- An archive with its own mount location uses that location. An add-on archive
  with no mount location is mounted at `addons/<archive name>/`.
- Base archives load first, add-on archives next, loose add-on files after
  those, and OpenCiM's content last. Archives in each directory load by filename.
  The last mounted file at a virtual path takes precedence.
- Virtual paths are case-insensitive, accept either slash and a leading slash,
  and reject parent-directory traversal. Use a unique lowercase add-on name.
- OpenCiM's content directory is resolved from `OPENCIM_CONTENT`, the packaged
  content next to the application, or the development content directory.
  A folder containing `patch.txt` is loaded only if the corresponding add-on
  already exists in the virtual filesystem.

Top-level `scripts/environment.script` and `scripts/game.script` participate
in the game's environment and game setup. Object, material, texture, and map
formats are described in [formats/README.md](formats/README.md).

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
