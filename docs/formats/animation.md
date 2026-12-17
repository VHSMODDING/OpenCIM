# Skeleton and animation (`.skeleton`, `.animation`)

Verified on 982 skeletons and 154 animations. The walk of the pedestrians was checked on screen.

A **pose** is 40 bytes: position `f32[3]`, scale `f32[3]`, rotation `f32[4]` (x, y, z, w). The stored rotation is the
**conjugate** of the usual convention: negate x, y and z before use. This also applies to the nodes of `.object` files.

## Skeleton

Chunk `0x02200000`: char[32] name, `u32` bone count, then one `0x02201000` per bone:

| Type | Content |
|---|---|
| char[32] | Name |
| i32 | Parent, -1 for none. Always an earlier bone |
| pose | Relative to the parent |
| chunk `0x02201010` | Optional, char[32]: name of an attached mesh |

The pose of the file is the one the mesh was attached in. A vertex moves by `posed bone * inverse(rest bone)`, weighted
by the skin of the `.object` file.

## Animation

Chunk `0x02300000`: char[32] name, `u32` track count, `f32` duration in seconds, then one `0x02301000` per bone:
char[32] bone name, `u32` key count, then one `0x02301010` per key, which holds a pose. Keys are evenly spaced.

In 6 of the 154 files the track count is wrong by 1 or 2: read tracks until the end of the chunk instead.
