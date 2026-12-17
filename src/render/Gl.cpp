// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/Gl.h"

#include <SDL3/SDL_video.h>

#include <cstring>
#include <stdexcept>
#include <string>

namespace ocim::gl {

#define X(type, name) type name = nullptr;
OCIM_GL_FUNCTIONS(X)
#undef X

void load() {
#define X(type, name)                                                         \
    name = reinterpret_cast<type>(SDL_GL_GetProcAddress("gl" #name));         \
    if (!name) throw std::runtime_error("OpenGL function missing: gl" #name);
    OCIM_GL_FUNCTIONS(X)
#undef X
}

bool hasExtension(const char* name) {
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i)
        if (std::strcmp(reinterpret_cast<const char*>(GetStringi(GL_EXTENSIONS, static_cast<GLuint>(i))), name) == 0) return true;
    return false;
}

} // namespace ocim::gl
