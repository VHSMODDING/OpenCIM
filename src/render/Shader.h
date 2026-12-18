// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "render/Gl.h"

namespace ocim {

class Shader {
public:
    /// `common` is inserted in both stages after the #version line.
    Shader(const char* common, const char* vertex, const char* fragment);
    ~Shader();
    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;

    void use() const { gl::UseProgram(program_); }
    void set(const char* name, int v) const { gl::Uniform1i(location(name), v); }
    void set(const char* name, float v) const { gl::Uniform1f(location(name), v); }
    void set(const char* name, Vec2 v) const { gl::Uniform2f(location(name), v.x, v.y); }
    void set(const char* name, Vec3 v) const { gl::Uniform3f(location(name), v.x, v.y, v.z); }
    void set(const char* name, float x, float y, float z, float w) const { gl::Uniform4f(location(name), x, y, z, w); }
    void set(const char* name, const Mat4& m) const { gl::UniformMatrix4fv(location(name), 1, GL_FALSE, m.m.data()); }

private:
    GLint location(const char* name) const { return gl::GetUniformLocation(program_, name); }
    GLuint program_ = 0;
};

} // namespace ocim
