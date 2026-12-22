# Tram track toolbar icons

`tram-rails-{grass,left,right}.png` are the source images, generated with the built-in imagegen tool using the installed `metro/ui/toolbar/tram-track.dds` icon as a style reference. No original game icon is redistributed here.

The 64×64 DDS files are the game assets, with normal, hover (`_ho`) and selected (`_se`) states. `scripts/export_tram_icons.py` exports them, preserving transparency and the existing 46×46 crop inside the 64×64 canvas.

Prompt template:

> Create one standalone small city-building game toolbar icon, matching the attached reference icon's sparse geometry, muted grey/silver palette and diagonal lower-left to upper-right road orientation. Reference is style only. Subject: [variant]. Road width must be constant, parallel edges, no bulges. Orthographic top down view rotated diagonally exactly like the reference. Simple crisp flat shapes and subtle metallic edges, highly legible reduced to 46x46 pixels. No text, letters, labels, frame, background, train, vehicle or scenery. Icon artwork should occupy the central 72% of a square transparent canvas, to fit the existing game's 64x64 icon crop (9 pixel margin).

Variants:

- Grass: two parallel tram tracks on a narrow green grass median, with ONE unchanged dark grey car lane on each outer side.
- Left: one tram-only track on a pale gravel lane on the LEFT of a two-lane road, one dark grey car-only lane on the RIGHT; show two thin silver rails on the reserved lane.
- Right: one dark grey car-only lane on the LEFT, one tram-only track on a pale gravel reserved lane on the RIGHT; show two thin silver rails on the reserved lane.
