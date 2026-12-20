#!/bin/sh
# Gives the opencim executable the game's own icon in the Finder
# (src/app/assets/opencim.icns).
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
