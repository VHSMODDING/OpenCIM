# File formats

These notes come from studying the data files of one installation (Steam build 302439) and, where a function of the
engine is named (`FUN_...`, in `GSystem.dll`), from reading it. They contain no content nor code from the game.

| File | Document |
|---|---|
| `.gs` | [gs-archive.md](gs-archive.md) |
| `.grid` | [grid.md](grid.md) |
| `.timeline` | [timeline.md](timeline.md) |
| `.object` | [object.md](object.md) |
| `.material` | [material.md](material.md) |
| `.skeleton`, `.animation` | [animation.md](animation.md) |
| `.dds`, `.bmp` | [images.md](images.md) |
| `.script`, `.scenario`, `.strings` | [scripts.md](scripts.md) |
| Money, calendar, prices | [economy.md](economy.md) |

Conventions: all numbers are little-endian. `u16` and `u32` are unsigned, `i16` is signed, `f32` is an IEEE float,
`char[n]` is text padded with NUL bytes.

Most binary files are made of **chunks**: `u32 type`, `u32 size`, then `size` bytes. A chunk may contain other chunks.

Each fact is marked *assumed* or *unknown* when it is not verified.

Not studied yet: `.scene`. Fonts: [fonts.md](fonts.md); state machines (`.states`): [scripts.md](scripts.md#state-machines-states).
