// SPDX-License-Identifier: GPL-3.0-or-later
#include "formats/Material.h"

namespace ocim {

Material Material::parse(ByteView data) {
    ByteReader file(data);
    if (file.u32() != 0x02013100) throw FormatError("material: unexpected chunk");
    ByteReader r(file.view(file.u32()));

    Material m;
    m.name = r.fixedString(32);
    const std::uint32_t word = r.u32();
    m.flags = word & 0xFFFFFF;
    m.opacity = static_cast<float>(word >> 24) / 255;
    r.skip(4); // unidentified, probably specular strength
    r.skip(4); // ambient colour
    m.color = r.u32();
    r.skip(2 * 4); // unidentified colours
    r.skip(4 * 4); // vertex and index range, only meaningful inside .object files

    while (!r.atEnd()) {
        const std::uint32_t type = r.u32();
        ByteReader map(r.view(r.u32()));
        map.skip(2); // constant 0x00, 0xFF
        const bool cutOut = map.u8() != 0;
        const unsigned mode = map.u8();
        map.skip(4); // constant
        const std::string texture = map.fixedString(32);
        switch (type) {
        case 0x02013110:
            m.diffuse = texture;
            if (mode == 1 || (mode == 8 && cutOut)) m.alpha = Alpha::Test;
            else if (mode == 8) m.alpha = Alpha::Blend;
            break;
        case 0x02013120: m.normal = texture; break;
        case 0x02013130: m.specular = texture; break;
        case 0x02013140: m.illumination = texture; break;
        case 0x02013150: m.occlusion = texture; break;
        default: break;
        }
    }
    return m;
}

} // namespace ocim
