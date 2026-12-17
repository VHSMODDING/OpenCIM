// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/Shader.h"

#include <stdexcept>
#include <string>

namespace ocim {
namespace {

GLuint compile(GLenum stage, const char* common, const char* source) {
    const GLuint s = gl::CreateShader(stage);
    const char* parts[] = {"#version 410 core\n", common, source};
    gl::ShaderSource(s, 3, parts, nullptr);
    gl::CompileShader(s);
    GLint ok = 0;
    gl::GetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char text[2048] = "";
        gl::GetShaderInfoLog(s, sizeof text, nullptr, text);
        gl::DeleteShader(s);
        throw std::runtime_error(std::string("shader compilation failed: ") + text);
    }
    return s;
}

} // namespace

Shader::Shader(const char* common, const char* vertex, const char* fragment) {
    const GLuint vs = compile(GL_VERTEX_SHADER, common, vertex);
    const GLuint fs = compile(GL_FRAGMENT_SHADER, common, fragment);
    program_ = gl::CreateProgram();
    gl::AttachShader(program_, vs);
    gl::AttachShader(program_, fs);
    gl::LinkProgram(program_);
    gl::DeleteShader(vs);
    gl::DeleteShader(fs);
    GLint ok = 0;
    gl::GetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        char text[2048] = "";
        gl::GetProgramInfoLog(program_, sizeof text, nullptr, text);
        throw std::runtime_error(std::string("shader link failed: ") + text);
    }
}

Shader::~Shader() { gl::DeleteProgram(program_); }

} // namespace ocim
