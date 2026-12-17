# Contributing

## Legal rules

These rules protect the project. A contribution that breaks one is refused.

- Never commit a file of the original game, or anything converted from one. This includes screenshots of its textures
  and copies of its scripts.
- Do not use or describe decompiled code of the original program. Formats are studied from the data files only.
- Do not help anyone to obtain the game without buying it, to bypass its protection, or to use add-ons they do not own.
- State the origin and licence of any code that you did not write.

## Facts about formats

Do not guess. Each statement in `docs/formats` is one of:

- **verified**: say how, for example "true for all 29 maps";
- **assumed**: it looks right, but has not been proven;
- **unknown**.

The same applies to features: [COMPATIBILITY.md](COMPATIBILITY.md) calls something operational only after it was tested.

## Code

- C++20, 4-space indentation, names as in the surrounding code.
- `core`, `steam`, `vfs`, `formats` and `game` must not depend on SDL, OpenGL or ImGui.
- Parsers read through `ByteReader` and throw `FormatError` on bad data. They must never crash on a damaged file.
- Start each source file with `// SPDX-License-Identifier: GPL-3.0-or-later`.

## Tests

```sh
ctest --test-dir build --output-on-failure
```

- `unit` uses synthetic data built in `tests/Synthetic.h`. It runs anywhere, and in continuous integration.
- `installation` checks your own copy of the game, and is skipped when there is none. Run it after any change to a parser
  or to the placement of objects.

Add a test with each fix. Build once with `-DOPENCIM_WERROR=ON` before you open a pull request.
