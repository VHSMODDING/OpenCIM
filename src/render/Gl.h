// SPDX-License-Identifier: GPL-3.0-or-later
// OpenGL 4.1 core, the newest version macOS offers. Functions newer than
// OpenGL 1.1 are loaded at run time and live in namespace gl.
#pragma once
#include <SDL3/SDL_opengl.h>

#define OCIM_GL_FUNCTIONS(X)                                   \
    X(PFNGLACTIVETEXTUREPROC, ActiveTexture)                   \
    X(PFNGLATTACHSHADERPROC, AttachShader)                     \
    X(PFNGLBINDBUFFERPROC, BindBuffer)                         \
    X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer)               \
    X(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer)             \
    X(PFNGLBLITFRAMEBUFFERPROC, BlitFramebuffer)               \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus) \
    X(PFNGLDELETERENDERBUFFERSPROC, DeleteRenderbuffers)       \
    X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer) \
    X(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers)             \
    X(PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC, RenderbufferStorageMultisample) \
    X(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers)         \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D)     \
    X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers)               \
    X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray)               \
    X(PFNGLBUFFERDATAPROC, BufferData)                         \
    X(PFNGLBUFFERSUBDATAPROC, BufferSubData)                   \
    X(PFNGLCOMPILESHADERPROC, CompileShader)                   \
    X(PFNGLCOMPRESSEDTEXIMAGE2DPROC, CompressedTexImage2D)     \
    X(PFNGLCREATEPROGRAMPROC, CreateProgram)                   \
    X(PFNGLCREATESHADERPROC, CreateShader)                     \
    X(PFNGLDELETEBUFFERSPROC, DeleteBuffers)                   \
    X(PFNGLDELETEPROGRAMPROC, DeleteProgram)                   \
    X(PFNGLDELETESHADERPROC, DeleteShader)                     \
    X(PFNGLDELETEVERTEXARRAYSPROC, DeleteVertexArrays)         \
    X(PFNGLDRAWARRAYSINSTANCEDPROC, DrawArraysInstanced)       \
    X(PFNGLDRAWELEMENTSINSTANCEDPROC, DrawElementsInstanced)   \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) \
    X(PFNGLGENBUFFERSPROC, GenBuffers)                         \
    X(PFNGLTEXIMAGE3DPROC, TexImage3D)                         \
    X(PFNGLTEXSUBIMAGE3DPROC, TexSubImage3D)                   \
    X(PFNGLGENERATEMIPMAPPROC, GenerateMipmap)                 \
    X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays)               \
    X(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog)           \
    X(PFNGLGETPROGRAMIVPROC, GetProgramiv)                     \
    X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog)             \
    X(PFNGLGETSHADERIVPROC, GetShaderiv)                       \
    X(PFNGLGETSTRINGIPROC, GetStringi)                         \
    X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation)         \
    X(PFNGLLINKPROGRAMPROC, LinkProgram)                       \
    X(PFNGLMAPBUFFERRANGEPROC, MapBufferRange)                 \
    X(PFNGLUNMAPBUFFERPROC, UnmapBuffer)                       \
    X(PFNGLSHADERSOURCEPROC, ShaderSource)                     \
    X(PFNGLUNIFORM1FPROC, Uniform1f)                           \
    X(PFNGLUNIFORM1IPROC, Uniform1i)                           \
    X(PFNGLUNIFORM2FPROC, Uniform2f)                           \
    X(PFNGLUNIFORM3FPROC, Uniform3f)                           \
    X(PFNGLUNIFORM4FPROC, Uniform4f)                           \
    X(PFNGLUNIFORM4FVPROC, Uniform4fv)                         \
    X(PFNGLUNIFORMMATRIX4FVPROC, UniformMatrix4fv)             \
    X(PFNGLUSEPROGRAMPROC, UseProgram)                         \
    X(PFNGLVERTEXATTRIBDIVISORPROC, VertexAttribDivisor)       \
    X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer)

namespace ocim::gl {

#define X(type, name) extern type name;
OCIM_GL_FUNCTIONS(X)
#undef X

/// Call once with a current context. Throws std::runtime_error when the
/// driver lacks a required function.
void load();
bool hasExtension(const char* name);

} // namespace ocim::gl
