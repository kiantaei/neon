// =============================================================================
// NEON Engine - OpenGL 3.3 dynamic loader + Win32 WGL context
// =============================================================================
// Uses only Windows system libraries (opengl32, gdi32, user32). No GLFW/GLAD
// dependency: core 3.3 entry points are resolved via wglGetProcAddress.
// =============================================================================
#pragma once

#include "core/types.h"

#include <string>
#include "gpu/shader_cache.h"

struct HWND__;
typedef HWND__* HWND;
struct HDC__;
typedef HDC__* HDC;
struct HGLRC__;
typedef HGLRC__* HGLRC;

namespace neon {
namespace game {

// OpenGL 2.0+ constants not present in the Win32 SDK OpenGL 1.1 header.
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
#ifndef GL_DEPTH_ATTACHMENT
#define GL_DEPTH_ATTACHMENT 0x8D00
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_DEPTH_COMPONENT
#define GL_DEPTH_COMPONENT 0x1902
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

// WGL_ARB pixel format / context constants.
#define WGL_DRAW_TO_WINDOW_ARB 0x2001
#define WGL_SUPPORT_OPENGL_ARB 0x2010
#define WGL_DOUBLE_BUFFER_ARB 0x2011
#define WGL_PIXEL_TYPE_ARB 0x2013
#define WGL_TYPE_RGBA_ARB 0x202B
#define WGL_COLOR_BITS_ARB 0x2014
#define WGL_DEPTH_BITS_ARB 0x2022
#define WGL_STENCIL_BITS_ARB 0x2023
#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001

typedef void (*GlVoidFn)();
typedef void (*PFN_glCompileShader_t)(unsigned int);
typedef void (*PFN_glShaderSource_t)(unsigned int, int, const char* const*, const int*);
typedef void (*PFN_glGetShaderiv_t)(unsigned int, unsigned int, int*);
typedef void (*PFN_glGetProgramiv_t)(unsigned int, unsigned int, int*);
typedef void (*PFN_glGetShaderInfoLog_t)(unsigned int, int, int*, char*);
typedef void (*PFN_glGetProgramInfoLog_t)(unsigned int, int, int*, char*);
typedef unsigned int (*PFN_glCreateShader_t)(unsigned int);
typedef unsigned int (*PFN_glCreateProgram_t)();
typedef void (*PFN_glAttachShader_t)(unsigned int, unsigned int);
typedef void (*PFN_glLinkProgram_t)(unsigned int);
typedef void (*PFN_glUseProgram_t)(unsigned int);
typedef void (*PFN_glDeleteShader_t)(unsigned int);
typedef void (*PFN_glDeleteProgram_t)(unsigned int);
typedef void (*PFN_glGenVertexArrays_t)(int, unsigned int*);
typedef void (*PFN_glBindVertexArray_t)(unsigned int);
typedef void (*PFN_glDeleteVertexArrays_t)(int, const unsigned int*);
typedef void (*PFN_glGenBuffers_t)(int, unsigned int*);
typedef void (*PFN_glBindBuffer_t)(unsigned int, unsigned int);
typedef void (*PFN_glBufferData_t)(unsigned int, long long, const void*, unsigned int);
typedef void (*PFN_glDeleteBuffers_t)(int, const unsigned int*);
typedef void (*PFN_glEnableVertexAttribArray_t)(unsigned int);
typedef void (*PFN_glVertexAttribPointer_t)(unsigned int, int, unsigned int, unsigned char, int, const void*);
typedef int (*PFN_glGetUniformLocation_t)(unsigned int, const char*);
typedef void (*PFN_glUniformMatrix4fv_t)(int, int, unsigned char, const float*);
typedef void (*PFN_glUniform3f_t)(int, float, float, float);
typedef void (*PFN_glUniform4f_t)(int, float, float, float, float);
typedef void (*PFN_glUniform1f_t)(int, float);
typedef void (*PFN_glUniform1i_t)(int, int);
typedef void (*PFN_glUniform2f_t)(int, float, float);
typedef void (*PFN_glGenFramebuffers_t)(int, unsigned int*);
typedef void (*PFN_glBindFramebuffer_t)(unsigned int, unsigned int);
typedef void (*PFN_glFramebufferTexture2D_t)(unsigned int, unsigned int, unsigned int, unsigned int, int);
typedef void (*PFN_glFramebufferRenderbuffer_t)(unsigned int, unsigned int, unsigned int, unsigned int);
typedef void (*PFN_glGenRenderbuffers_t)(int, unsigned int*);
typedef void (*PFN_glBindRenderbuffer_t)(unsigned int, unsigned int);
typedef void (*PFN_glRenderbufferStorage_t)(unsigned int, unsigned int, int, int);
typedef void (*PFN_glDrawBuffers_t)(int, const unsigned int*);
typedef unsigned int (*PFN_glCheckFramebufferStatus_t)(unsigned int);
typedef void (*PFN_glDeleteFramebuffers_t)(int, const unsigned int*);
typedef void (*PFN_glDeleteRenderbuffers_t)(int, const unsigned int*);
typedef void (*PFN_glActiveTexture_t)(unsigned int);
typedef void (*PFN_glGenerateMipmap_t)(unsigned int);

struct GlContext {
    HWND hwnd = nullptr;
    HDC hdc = nullptr;
    HGLRC hglrc = nullptr;
    bool valid = false;
    std::string renderer_name;
    std::string version;

    // Core 3.3 function table.
    PFN_glCreateShader_t CreateShader = nullptr;
    PFN_glShaderSource_t ShaderSource = nullptr;
    PFN_glCompileShader_t CompileShader = nullptr;
    PFN_glGetShaderiv_t GetShaderiv = nullptr;
    PFN_glGetShaderInfoLog_t GetShaderInfoLog = nullptr;
    PFN_glDeleteShader_t DeleteShader = nullptr;
    PFN_glCreateProgram_t CreateProgram = nullptr;
    PFN_glAttachShader_t AttachShader = nullptr;
    PFN_glLinkProgram_t LinkProgram = nullptr;
    PFN_glGetProgramiv_t GetProgramiv = nullptr;
    PFN_glGetProgramInfoLog_t GetProgramInfoLog = nullptr;
    PFN_glUseProgram_t UseProgram = nullptr;
    PFN_glDeleteProgram_t DeleteProgram = nullptr;
    PFN_glGenVertexArrays_t GenVertexArrays = nullptr;
    PFN_glBindVertexArray_t BindVertexArray = nullptr;
    PFN_glDeleteVertexArrays_t DeleteVertexArrays = nullptr;
    PFN_glGenBuffers_t GenBuffers = nullptr;
    PFN_glBindBuffer_t BindBuffer = nullptr;
    PFN_glBufferData_t BufferData = nullptr;
    PFN_glDeleteBuffers_t DeleteBuffers = nullptr;
    PFN_glEnableVertexAttribArray_t EnableVertexAttribArray = nullptr;
    PFN_glVertexAttribPointer_t VertexAttribPointer = nullptr;
    PFN_glGetUniformLocation_t GetUniformLocation = nullptr;
    PFN_glUniformMatrix4fv_t UniformMatrix4fv = nullptr;
    PFN_glUniform3f_t Uniform3f = nullptr;
    PFN_glUniform4f_t Uniform4f = nullptr;
    PFN_glUniform1f_t Uniform1f = nullptr;
    PFN_glUniform1i_t Uniform1i = nullptr;
    PFN_glUniform2f_t Uniform2f = nullptr;
    PFN_glGenFramebuffers_t GenFramebuffers = nullptr;
    PFN_glBindFramebuffer_t BindFramebuffer = nullptr;
    PFN_glFramebufferTexture2D_t FramebufferTexture2D = nullptr;
    PFN_glFramebufferRenderbuffer_t FramebufferRenderbuffer = nullptr;
    PFN_glGenRenderbuffers_t GenRenderbuffers = nullptr;
    PFN_glBindRenderbuffer_t BindRenderbuffer = nullptr;
    PFN_glRenderbufferStorage_t RenderbufferStorage = nullptr;
    PFN_glDrawBuffers_t DrawBuffers = nullptr;
    PFN_glCheckFramebufferStatus_t CheckFramebufferStatus = nullptr;
    PFN_glDeleteFramebuffers_t DeleteFramebuffers = nullptr;
    PFN_glDeleteRenderbuffers_t DeleteRenderbuffers = nullptr;
    PFN_glActiveTexture_t ActiveTexture = nullptr;
    PFN_glGenerateMipmap_t GenerateMipmap = nullptr;
    GlVoidFn SwapIntervalEXT = nullptr;

    mutable neon::gpu::ShaderCache shaders;
    bool create(HWND window, std::string* error);
    void destroy();
    unsigned int link_program(const char* vertex_source, const char* fragment_source,
                              std::string* error) const;
};

} // namespace game
} // namespace neon
