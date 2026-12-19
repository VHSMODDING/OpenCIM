#!/bin/sh
# Gives the opencim executable the game's own macOS icon, the one Steam puts in
# its "Cities in Motion" shortcut, read from the player's computer: the icon is
# never copied into this repository. Without the shortcut, nothing changes.
# Usage: set-mac-icon.sh ICNS EXECUTABLE
[ -f "$1" ] || exit 0
osascript -l JavaScript - "$1" "$2" >/dev/null 2>&1 <<'JS'
ObjC.import('AppKit');
function run(argv) {
  const image = $.NSImage.alloc.initWithContentsOfFile(argv[0]);
  $.NSWorkspace.sharedWorkspace.setIconForFileOptions(image, argv[1], 0);
}
JS
exit 0
