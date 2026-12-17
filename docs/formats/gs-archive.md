# GS archive (`.gs`)

Verified on 11 archives: all 13,708 entries decompress to their exact size.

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

With neither location chunk, files appear in a folder named after the archive. `metro.gs` is the only case.

Entry, 0x90 bytes:

| Type | Content |
|---|---|
| u8[4] | Copy of the first uncompressed bytes |
| u32 | Data offset, relative to file offset 16 |
| u32 | Uncompressed size |
| u32 | Compressed size |
| char[128] | Path, with `/` separators |

## Data, chunk `0x01200000`

One zlib stream per entry, aligned on 4 bytes. There is no encryption.

The first 4 bytes of an entry are not checked by OpenCiM.
