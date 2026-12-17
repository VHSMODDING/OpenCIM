# Material (`.material`)

Read from 971 files.

Chunk `0x02013100`:

| Type | Content |
|---|---|
| char[32] | Name |
| u32 | Flags (low 24 bits), opacity (high byte) |
| u32 | Unknown, perhaps specular strength |
| u8[4] | Ambient colour |
| u8[4] | Diffuse colour, 0x80 is neutral |
| u8[4] | Illumination colour (*assumed*) |
| u8[4] | Unknown colour |
| u32[4] | Vertex and index range, as in `.object` |

| Flag | Meaning |
|---|---|
| `0x400` | The two texture coordinate sets are swapped |
| `0x200` | Decal, drawn over another surface |
| others | Unknown |

Then one chunk per texture: `0x02013110` diffuse, `...20` normal, `...30` specular, `...40` illumination,
`...50` ambient occlusion.

| Type | Content |
|---|---|
| u8[2] | 0x00, 0xFF |
| u8 | Cut-out marker |
| u8 | Alpha mode |
| u8[4] | FF FF 00 00 |
| char[32] | Texture name |
| chunks | Names of the artist's source images, ignored |

## Use of the alpha channel

Found by comparing the result with what the objects should look like, so *assumed*:

1. If the object's script sets `colorMap`, alpha is a tint mask and the surface is opaque. Trees are also cut out.
2. Mode 1, or mode 8 with the cut-out marker: cut out.
3. Mode 8 without the marker: translucent.
4. Otherwise: opaque.

Scripts can also switch a material to additive blending (`MATERIAL_ADDITIVE_A`), used for lamp glow.
