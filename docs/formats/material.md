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

1. If the object's script sets `colorMap`, continuous alpha is a tint mask and the surface is opaque. Binary DXT1
   transparency remains cut out even with a palette (for example the bicycle racks). Trees are also cut out.
2. Mode 1, or mode 8 with the cut-out marker: cut out.
3. Mode 8 without the marker: translucent.
4. Otherwise: opaque.

Scripts can also switch a material to additive blending (`MATERIAL_ADDITIVE_A`), used for lamp glow.

Private cars also declare `colorMap` when their diffuse material has mode 0 (opaque). Many era 3
cars have a DXT5 paint mask: the transparent regions correspond to windows, wheels and trim. Most
of the older cars and era 4 cars instead have opaque DXT1 diffuse maps. Their specular maps use a
distinctive blue-grey for painted metal, commonly RGB (69, 84, 94), while glass is bright and rubber
is dark. OpenCiM derives a conservative paint mask from the specular and diffuse colours in this
case, caches the result at load time, and uses the model's original palette. This inferred mask is
an approximation; it is not a separate mask supplied by the game.

## Illumination and the Remastered cycle

The original default shader adds the material's illumination texture, where present, independently
of the diffuse lighting. New York and Tokyo have authored illumination atlases for many buildings and vehicles;
the vehicle atlases include the actual headlamp and rear-lamp pixels. OpenCiM uses these textures
directly in its fixed-light mode, and fades their emission with the Remastered day/night cycle.
For buildings with no illumination atlas, the optional cycle identifies connected bright glass areas
in the specular map of occupied buildings and assigns a stable light state to each pane using its atlas identifier. Filtered coverage outside a pane cannot select a second light state along its edges. The grain fallback retains a separate copy of the original bright-glass mask: diffuse brightness attenuation applies only to inferred gaps, so light grey authored panes remain illuminated. `opencim-cli window-audit` checks every installed specular atlas for this invariant, including textures referenced by materials with nonstandard names. On night
assets, the same mask subdues illuminated interiors in daylight. Road cars, buses, trams and metro
trains without an illumination atlas use a conservative lens approximation on front/rear model geometry;
public transport cabin windows are inferred from their specular maps. These fallbacks are
OpenCiM approximations; authored illumination maps take precedence.

Street lighting in Remastered uses the placed streetlamp models rather than an image overlay.
The bulb anchor is estimated from their geometry (the authored glow mesh, when present, supplies
its horizontal centre). A cached spatial field stores the two nearest lamps at each 6 m cell;
world-space attenuation and surface normals determine illumination on roads, ground and façades.
Historic lanterns have a warmer colour than the taller electric fixtures. These are visual
approximations, not photometric measurements of the original lamps.

Nighttime sign animation uses a separate cached mask from the original illumination atlas. Neutral window panes
and warm interiors stay steady; saturated shop signs, roof advertisements and Tokyo's illuminated panels pulse
with a stable phase per placement. London and Paris restaurant lettering and the Lyceum marquee use limited
atlas regions where no authored emission exists. Their masonry, frames and roofs keep ordinary surface lighting.
A restrained highlight bloom also runs when those signs are visible, without requiring a landmark in view.
Tokyo's `anim-ads01` and `anim-ads02` materials additionally step through their four authored atlas rows at 2.8
and 3 frames per second; the red vertex colour keeps their frames stationary, as `alter-anim-ad.vertex` specifies.
Those screens keep a steady backlight while their pictures change.
