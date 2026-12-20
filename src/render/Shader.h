// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Math.h"
#include "render/Gl.h"
#include <string>
#include <string_view>
#include <unordered_map>

namespace ocim {

class Shader {
public:
    /// `common` is inserted in both stages after the #version line.
    Shader(const char* common, const char* vertex, const char* fragment);
    ~Shader();
    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;

    void use() const { gl::UseProgram(program_); }
    void set(const char* name, int v) const {
        Uniform& u = uniform(name);
        if (u.location < 0 || (u.initialized && u.integer == v)) return;
        u.initialized = true;
        u.integer = v;
        gl::Uniform1i(u.location, v);
    }
    void set(const char* name, float v) const {
        if (const GLint at = changed(name, {v, 0, 0, 0}); at >= 0) gl::Uniform1f(at, v);
    }
    void set(const char* name, Vec2 v) const {
        if (const GLint at = changed(name, {v.x, v.y, 0, 0}); at >= 0) gl::Uniform2f(at, v.x, v.y);
    }
    void set(const char* name, Vec3 v) const {
        if (const GLint at = changed(name, {v.x, v.y, v.z, 0}); at >= 0) gl::Uniform3f(at, v.x, v.y, v.z);
    }
    void set(const char* name, float x, float y, float z, float w) const {
        if (const GLint at = changed(name, {x, y, z, w}); at >= 0) gl::Uniform4f(at, x, y, z, w);
    }
    /// An array of vec4, `count` of them.
    void setArray(const char* name, const float* values, int count) const {
        if (const GLint at = uniform(name).location; at >= 0) gl::Uniform4fv(at, count, values);
    }
    void set(const char* name, const Mat4& m) const {
        if (const GLint at = uniform(name).location; at >= 0) gl::UniformMatrix4fv(at, 1, GL_FALSE, m.m.data());
    }

private:
    struct Uniform {
        GLint location;
        bool initialized = false;
        int integer = 0;
        std::array<float, 4> values{};
    };
    struct NameHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view name) const { return std::hash<std::string_view>{}(name); }
    };
    Uniform& uniform(const char* name) const {
        const auto found = uniforms_.find(name);
        if (found != uniforms_.end()) return found->second;
        return uniforms_.emplace(name, Uniform{gl::GetUniformLocation(program_, name)}).first->second;
    }
    GLint changed(const char* name, const std::array<float, 4>& values) const {
        Uniform& u = uniform(name);
        if (u.location < 0 || (u.initialized && u.values == values)) return -1;
        u.initialized = true;
        u.values = values;
        return u.location;
    }
    mutable std::unordered_map<std::string, Uniform, NameHash, std::equal_to<>> uniforms_;
    GLuint program_ = 0;
};

} // namespace ocim
