# GS archive (`.gs`)

Verified on the installed Collection archives: all 20,698 mounted files passed the archive and format integrity check.

| Offset | Type | Content |
|---|---|---|
| 0 | char[4] | `GS10` |
| 4 | u32 | File size minus 8 |
| 8 | chunk `0x01000000` | Root: directory, then data. Its body starts at 16 |
| after it | chunk `1`, 44 bytes | Closing text, ignored |

## Directory, chunk `0x01100000`

`u32` number of entries, then chunks:

| Type | Content |
|---|---|
| `0x01130000` | Optional. char[128] parent folder. Files appear in `parent` + archive name + `/` |
| `0x01140000` | Optional. char[128] complete folder, empty for the root |
| `0x01120000` | One entry |

With neither location chunk, files appear in a folder named after the archive. `metro.gs` is the only case among the
game's archives. Add-ons made outside the studio do the same, and in the `addons` folder the engine puts them in
`addons/<name>/`: Line Statistics Plus and Schwebebahn refer to their files there.

Entry, 0x90 bytes:

| Type | Content |
|---|---|
| u8[4] | Copy of the first uncompressed bytes |
| u32 | Data offset, relative to file offset 16 |
| u32 | Uncompressed size |
| u32 | Compressed size |
| char[128] | Path, with `/` separators |

## Data, chunk `0x01200000`

One zlib stream per entry, aligned on 4 bytes. There is no encryption. In the game's archives the data chunk ends with
the root. Line Statistics Plus declares it 16 bytes short; its entries still end within the root, and the game reads it.

The first 4 bytes of an entry are not checked by OpenCiM.

## Writing

OpenCiM writes archives as the game's `writePackage` does, checked against `userdata/state.gs` of the game: no location
chunk, each file under its own name without folder, data aligned on 4 bytes, then the closing chunk `1` of 44 bytes. Its
text is ignored when reading; OpenCiM writes its own. A saved game `userdata/saves/NAME.gs` is then read as the folder
`userdata/saves/NAME/`.
