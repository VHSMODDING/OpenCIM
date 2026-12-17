# Fonts (`.font`, `.fnt`)

A font is a folder of `metro/fonts`, for instance `metro/fonts/tahoma-8`.

## `normal.font` and `normal.dds`

16 bytes of header, then for each of the 256 characters four f32: u, v, width and height, as fractions of `normal.dds`. A character with no width has no glyph. The 256 cells follow Windows-1252: 0x80 to 0x9F hold the euro sign, typographic quotes and apostrophes, dashes and the ellipsis.

## `<language>.fnt`

For languages beyond Windows-1252 (`ja`, `pl`, `ru`): a BMFont binary file, version 3, with its own pages.

## Size

`setFont(dir, color, width, height, spacing, lineOffset, language)` on a control: `height` is the drawn height of a cell in pixels. The tahoma-8 atlas (256 px, cells of 15 px) drawn at height 15 is at scale 1.
