// =============================================================================
// NEON Engine GPU backend - OpenGL 3.3 core dynamic loader + Win32 WGL context
// =============================================================================
// Self-contained (links only opengl32, gdi32, user32). Supports MSAA FBO resolve,
// texture arrays/uniform helpers and instanced rendering.
// =============================================================================
#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <GL/gl.h>

#include <string>
#include "gpu/shader_cache.h"

#ifndef GL_COMPILE_STATUS
#define GL_COMPILE_STATUS 0x8B81
#endif
#ifndef GL_LINK_STATUS
#define GL_LINK_STATUS 0x8B82
#endif
#ifndef GL_VERTEX_SHADER
#define GL_VERTEX_SHADER 0x8B31
#endif
#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER 0x8B30
#endif
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_ELEMENT_ARRAY_BUFFER
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#endif
#ifndef GL_STATIC_DRAW
#define GL_STATIC_DRAW 0x88E4
#endif
#ifndef GL_DYNAMIC_DRAW
#define GL_DYNAMIC_DRAW 0x88E8
#endif
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER 0x8CA8
#endif
#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif
#ifndef GL_DEPTH_ATTACHMENT
#define GL_DEPTH_ATTACHMENT 0x8D00
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
#ifndef GL_RENDERBUFFER
#define GL_RENDERBUFFER 0x8D41
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_DEPTH_COMPONENT32F
#define GL_DEPTH_COMPONENT32F 0x8CAC
#endif
#ifndef GL_DEPTH_COMPONENT
#define GL_DEPTH_COMPONENT 0x1902
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif
#ifndef GL_SRGB8_ALPHA8
#define GL_SRGB8_ALPHA8 0x8C43
#endif
#ifndef GL_LINEAR_MIPMAP_LINEAR
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#endif
#ifndef GL_RGBA16F_INTERNAL
#define GL_RGBA16F_INTERNAL 0x881A
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_REPEAT
#define GL_REPEAT 0x2901
#endif
#ifndef GL_POLYGON_OFFSET_FILL
#define GL_POLYGON_OFFSET_FILL 0x8037
#endif
#ifndef GL_UNPACK_ALIGNMENT
#define GL_UNPACK_ALIGNMENT 0x0CF5
#endif
#ifndef GL_TEXTURE_WIDTH
#define GL_TEXTURE_WIDTH 0x1000
#endif
#ifndef GL_TEXTURE_HEIGHT
#define GL_TEXTURE_HEIGHT 0x1001
#endif

#define WGL_DRAW_TO_WINDOW_ARB 0x2001
#define WGL_SUPPORT_OPENGL_ARB 0x2010
#define WGL_DOUBLE_BUFFER_ARB 0x2011
#define WGL_PIXEL_TYPE_ARB 0x2013
#define WGL_TYPE_RGBA_ARB 0x202B
#define WGL_COLOR_BITS_ARB 0x2014
#define WGL_DEPTH_BITS_ARB 0x2022
#define WGL_STENCIL_BITS_ARB 0x2023
#define WGL_SAMPLES_ARB 0x2042
#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001

struct Gl33Api {
    unsigned (APIENTRY* CreateShader)(unsigned) = nullptr;
    void (APIENTRY* ShaderSource)(unsigned, int, const char* const*, const int*) = nullptr;
    void (APIENTRY* CompileShader)(unsigned) = nullptr;
    void (APIENTRY* GetShaderiv)(unsigned, unsigned, int*) = nullptr;
    void (APIENTRY* GetShaderInfoLog)(unsigned, int, int*, char*) = nullptr;
    void (APIENTRY* DeleteShader)(unsigned) = nullptr;
    unsigned (APIENTRY* CreateProgram)() = nullptr;
    void (APIENTRY* AttachShader)(unsigned, unsigned) = nullptr;
    void (APIENTRY* LinkProgram)(unsigned) = nullptr;
    void (APIENTRY* GetProgramiv)(unsigned, unsigned, int*) = nullptr;
    void (APIENTRY* GetProgramInfoLog)(unsigned, int, int*, char*) = nullptr;
    void (APIENTRY* UseProgram)(unsigned) = nullptr;
    void (APIENTRY* DeleteProgram)(unsigned) = nullptr;
    void (APIENTRY* GenVertexArrays)(int, unsigned*) = nullptr;
    void (APIENTRY* BindVertexArray)(unsigned) = nullptr;
    void (APIENTRY* DeleteVertexArrays)(int, const unsigned*) = nullptr;
    void (APIENTRY* GenBuffers)(int, unsigned*) = nullptr;
    void (APIENTRY* BindBuffer)(unsigned, unsigned) = nullptr;
    void (APIENTRY* BufferData)(unsigned, long long, const void*, unsigned) = nullptr;
    void (APIENTRY* BufferSubData)(unsigned, long long, long long, const void*) = nullptr;
    void (APIENTRY* DeleteBuffers)(int, const unsigned*) = nullptr;
    void (APIENTRY* EnableVertexAttribArray)(unsigned) = nullptr;
    void (APIENTRY* VertexAttribPointer)(unsigned, int, unsigned, unsigned char, int, const void*) = nullptr;
    void (APIENTRY* VertexAttribDivisor)(unsigned, unsigned) = nullptr;
    void (APIENTRY* DrawElementsInstanced)(unsigned, int, unsigned, const void*, int) = nullptr;
    void (APIENTRY* DrawArraysInstanced)(unsigned, int, int, int) = nullptr;
    int (APIENTRY* GetUniformLocation)(unsigned, const char*) = nullptr;
    void (APIENTRY* UniformMatrix4fv)(int, int, unsigned char, const float*) = nullptr;
    void (APIENTRY* Uniform3f)(int, float, float, float) = nullptr;
    void (APIENTRY* Uniform4f)(int, float, float, float, float) = nullptr;
    void (APIENTRY* Uniform1f)(int, float) = nullptr;
    void (APIENTRY* Uniform1i)(int, int) = nullptr;
    void (APIENTRY* Uniform2f)(int, float, float) = nullptr;
    void (APIENTRY* GenFramebuffers)(int, unsigned*) = nullptr;
    void (APIENTRY* BindFramebuffer)(unsigned, unsigned) = nullptr;
    void (APIENTRY* FramebufferTexture2D)(unsigned, unsigned, unsigned, unsigned, int) = nullptr;
    void (APIENTRY* FramebufferRenderbuffer)(unsigned, unsigned, unsigned, unsigned) = nullptr;
    void (APIENTRY* GenRenderbuffers)(int, unsigned*) = nullptr;
    void (APIENTRY* BindRenderbuffer)(unsigned, unsigned) = nullptr;
    void (APIENTRY* RenderbufferStorage)(unsigned, int, int, int) = nullptr;
    void (APIENTRY* RenderbufferStorageMultisample)(unsigned, int, int, int, int) = nullptr;
    void (APIENTRY* BlitFramebuffer)(int, int, int, int, int, int, int, int, unsigned, unsigned) = nullptr;
    void (APIENTRY* DrawBuffers)(int, const unsigned*) = nullptr;
    unsigned (APIENTRY* CheckFramebufferStatus)(unsigned) = nullptr;
    void (APIENTRY* DeleteFramebuffers)(int, const unsigned*) = nullptr;
    void (APIENTRY* DeleteRenderbuffers)(int, const unsigned*) = nullptr;
    void (APIENTRY* ActiveTexture)(unsigned) = nullptr;
    void (APIENTRY* GenerateMipmap)(unsigned) = nullptr;
    void (APIENTRY* GetTexParameterfv)(unsigned, unsigned, float*) = nullptr;
    void (APIENTRY* GetTexParameteriv)(unsigned, unsigned, int*) = nullptr;
    void (APIENTRY* GetTexLevelParameteriv)(unsigned, int, unsigned, int*) = nullptr;
    void (WINAPI* wglSwapInterval)(int) = nullptr;
};

// Global function table initialized by create_context().
extern Gl33Api g_gl;

struct GpuGlContext {
    HWND hwnd = nullptr;
    HDC hdc = nullptr;
    HGLRC hglrc = nullptr;
    bool valid = false;
    int max_samples = 0;
    std::string renderer_name, version;

    mutable neon::gpu::ShaderCache shaders;
    bool create(HWND window, std::string* error);
    void destroy();
    unsigned link_program(const char* vs, const char* fs, std::string* error) const;
};

#endif // _WIN32
