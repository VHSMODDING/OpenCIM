// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/IntegrityCheck.h"

#include "core/Text.h"
#include "formats/Bmp.h"
#include "formats/Dds.h"
#include "formats/GridMap.h"
#include "formats/Material.h"
#include "formats/ObjectMesh.h"
#include "formats/Skeleton.h"

namespace ocim {

IntegrityResult checkIntegrity(const Vfs& vfs) {
    IntegrityResult result;
    for (const auto& [key, file] : vfs.files()) {
        const std::string ext = extension(key);
        auto& count = result.byExtension[ext.empty() ? "(none)" : ext];
        try {
            const Bytes data = vfs.read(file);
            if (ext == ".object") ObjectMesh::parse(data);
            else if (ext == ".material") Material::parse(data);
            else if (ext == ".grid") GridMap::parse(data);
            else if (ext == ".dds") DdsImage::parse(data);
            else if (ext == ".bmp") BmpImage::parse(data);
            else if (ext == ".skeleton") Skeleton::parse(data);
            else if (ext == ".animation") Animation::parse(data);
            ++count.ok;
        } catch (const std::exception& e) {
            ++count.failed;
            result.errors.push_back(file.path + ": " + e.what());
        }
    }
    return result;
}

} // namespace ocim
