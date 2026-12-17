# Mesh (`.object`)

Verified on 1,829 files.

Chunk `0x02000000`: char[32] name, `f32[3]` position and `f32[4]` rotation in the artist's scene (not needed to place
the object), then chunks:

| Type | Content |
|---|---|
| `0x02010000` | Main mesh |
| `0x02040000` | Second, lighter mesh, in 236 files: replaces the main one from 300 m, see below |
| `0x02600000` | Node: `u32` 0, char[32] name, `f32[3]` position, `f32[4]` rotation, stored as in [animation.md](animation.md) |

### Lighter mesh

The original engine draws the map in sectors, each prepared twice: with the main meshes, and with the second ones
(`FUN_100d6ab0` in `GSystem.dll`). In the second version, an object without a lighter mesh keeps its main one, unless its
script has `GRID_ITEM_HIDE_LOD`: then it is not drawn. Such small items also stop moving from 300 m. That the sectors change
at the same 300 m is *assumed*: the main version is prepared from 400 m. OpenCiM chooses for each object, not for each sector.

### Lanes

A node name is a kind, a lane letter and a number: `t-a0`, `t-a1`, `t-a2` are the points of lane `a`, in driving order.

| Kind | Use |
|---|---|
| `t-*` | Lane for vehicles |
| `s-*`, `e-*` | Links from and to a platform (*assumed*) |
| `p-*` | Parking spot |

The node's local -x axis points in the driving direction. Vehicles drive on the right. Lanes of two tiles join where
their points coincide: 99.7 to 99.9 % of the lanes of the large maps lead on. A lane may also start or end at an inner
point of another one. The script of the tile gives each segment its flags, see [scripts.md](scripts.md).

## Mesh

| Type | Content |
|---|---|
| `0x02011000` | `u32` count, vertices, then optional chunks below |
| `0x02012000` | `u32` count, `u32` indices (triangles) |
| `0x02013000` | `u32` count, then one `0x02013100` per material |

Vertex, 36 bytes: position `f32[3]`, normal `f32[3]`, colour `u8[4]`, texture coordinates `f32[2]`.

Optional vertex chunks: `0x02011200` is `u32` 2 and a second set of texture coordinates. `0x02011100` is the
skin: `u32` 4, then for each vertex 4 times `u32` bone and `f32` weight.

Material slot, 72 bytes: char[32] name, 24 bytes repeated from the material file, then `u32` first vertex, vertex count,
first index, index count. The material is `<name>.material` in the same folder.
