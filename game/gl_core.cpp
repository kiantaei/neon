// =============================================================================
// NEON Engine - OpenGL 3.3 core context + dynamic loader implementation
// =============================================================================
#include "game/gl_core.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <GL/gl.h>

#include <cstring>

namespace neon {
namespace game {
namespace {

typedef bool (WINAPI *PFN_wglChoosePixelFormatARB_t)(HDC, const int*, const float*, unsigned int, int*, unsigned int*);
typedef HGLRC (WINAPI *PFN_wglCreateContextAttribsARB_t)(HDC, HGLRC, const int*);
typedef void (WINAPI *PFN_wglSwapIntervalEXT_t)(int);

const char* GL_VERSION_STRING = "GL_VERSION";
const char* GL_RENDERER_STRING = "GL_RENDERER";

template <typename T>
T load_gl(const char* name) {
    void* p = reinterpret_cast<void*>(wglGetProcAddress(name));
    if (!p) {
        HMODULE dll = GetModuleHandleA("opengl32.dll");
        if (dll) p = reinterpret_cast<void*>(GetProcAddress(dll, name));
    }
    return reinterpret_cast<T>(p);
}

} // namespace

bool GlContext::create(HWND window, std::string* error) {
    destroy();
    hwnd = window;
    hdc = GetDC(window);
    if (!hdc) {
        if (error) *error = "GetDC failed";
        return false;
    }

    // Temporary context to query WGL extensions.
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    pfd.iLayerType = PFD_MAIN_PLANE;
    const int temp_format = ChoosePixelFormat(hdc, &pfd);
    if (!temp_format || !SetPixelFormat(hdc, temp_format, &pfd)) {
        if (error) *error = "ChoosePixelFormat/SetPixelFormat failed for temporary context";
        ReleaseDC(window, hdc); hdc = nullptr;
        return false;
    }
    HGLRC temp_rc = wglCreateContext(hdc);
    if (!temp_rc || !wglMakeCurrent(hdc, temp_rc)) {
        if (error) *error = "wglCreateContext failed for temporary context";
        if (temp_rc) wglDeleteContext(temp_rc);
        ReleaseDC(window, hdc); hdc = nullptr;
        return false;
    }

    auto choose_arb = reinterpret_cast<PFN_wglChoosePixelFormatARB_t>(wglGetProcAddress("wglChoosePixelFormatARB"));
    auto create_attribs = reinterpret_cast<PFN_wglCreateContextAttribsARB_t>(wglGetProcAddress("wglCreateContextAttribsARB"));
    if (choose_arb && create_attribs) {
        const int pixel_attribs[] = {
            WGL_DRAW_TO_WINDOW_ARB, GL_TRUE,
            WGL_SUPPORT_OPENGL_ARB, GL_TRUE,
            WGL_DOUBLE_BUFFER_ARB, GL_TRUE,
            WGL_PIXEL_TYPE_ARB, WGL_TYPE_RGBA_ARB,
            WGL_COLOR_BITS_ARB, 32,
            WGL_DEPTH_BITS_ARB, 24,
            WGL_STENCIL_BITS_ARB, 8,
            0
        };
        int format = 0;
        unsigned int num_formats = 0;
        if (choose_arb(hdc, pixel_attribs, nullptr, 1, &format, &num_formats) && num_formats > 0) {
            wglMakeCurrent(hdc, nullptr);
            wglDeleteContext(temp_rc);
            PIXELFORMATDESCRIPTOR chosen{};
            chosen.nSize = sizeof(chosen);
            chosen.nVersion = 1;
            DescribePixelFormat(hdc, format, sizeof(chosen), &chosen);
            if (!SetPixelFormat(hdc, format, &chosen)) {
                if (error) *error = "SetPixelFormat failed for ARB format";
                ReleaseDC(window, hdc); hdc = nullptr;
                return false;
            }
            const int context_attribs[] = {
                WGL_CONTEXT_MAJOR_VERSION_ARB, 3,
                WGL_CONTEXT_MINOR_VERSION_ARB, 3,
                WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
                0
            };
            hglrc = create_attribs(hdc, nullptr, context_attribs);
        } else {
            hglrc = temp_rc;
            temp_rc = nullptr;
        }
    } else {
        hglrc = temp_rc;
        temp_rc = nullptr;
    }
    if (temp_rc) { wglDeleteContext(temp_rc); temp_rc = nullptr; }
    if (!hglrc || !wglMakeCurrent(hdc, hglrc)) {
        if (error) *error = "failed to create OpenGL 3.3 core context";
        destroy();
        return false;
    }

    // Load core 3.3 entry points.
    CreateShader = load_gl<PFN_glCreateShader_t>("glCreateShader");
    ShaderSource = load_gl<PFN_glShaderSource_t>("glShaderSource");
    CompileShader = load_gl<PFN_glCompileShader_t>("glCompileShader");
    GetShaderiv = load_gl<PFN_glGetShaderiv_t>("glGetShaderiv");
    GetShaderInfoLog = load_gl<PFN_glGetShaderInfoLog_t>("glGetShaderInfoLog");
    DeleteShader = load_gl<PFN_glDeleteShader_t>("glDeleteShader");
    CreateProgram = load_gl<PFN_glCreateProgram_t>("glCreateProgram");
    AttachShader = load_gl<PFN_glAttachShader_t>("glAttachShader");
    LinkProgram = load_gl<PFN_glLinkProgram_t>("glLinkProgram");
    GetProgramiv = load_gl<PFN_glGetProgramiv_t>("glGetProgramiv");
    GetProgramInfoLog = load_gl<PFN_glGetProgramInfoLog_t>("glGetProgramInfoLog");
    UseProgram = load_gl<PFN_glUseProgram_t>("glUseProgram");
    DeleteProgram = load_gl<PFN_glDeleteProgram_t>("glDeleteProgram");
    GenVertexArrays = load_gl<PFN_glGenVertexArrays_t>("glGenVertexArrays");
    BindVertexArray = load_gl<PFN_glBindVertexArray_t>("glBindVertexArray");
    DeleteVertexArrays = load_gl<PFN_glDeleteVertexArrays_t>("glDeleteVertexArrays");
    GenBuffers = load_gl<PFN_glGenBuffers_t>("glGenBuffers");
    BindBuffer = load_gl<PFN_glBindBuffer_t>("glBindBuffer");
    BufferData = load_gl<PFN_glBufferData_t>("glBufferData");
    DeleteBuffers = load_gl<PFN_glDeleteBuffers_t>("glDeleteBuffers");
    EnableVertexAttribArray = load_gl<PFN_glEnableVertexAttribArray_t>("glEnableVertexAttribArray");
    VertexAttribPointer = load_gl<PFN_glVertexAttribPointer_t>("glVertexAttribPointer");
    GetUniformLocation = load_gl<PFN_glGetUniformLocation_t>("glGetUniformLocation");
    UniformMatrix4fv = load_gl<PFN_glUniformMatrix4fv_t>("glUniformMatrix4fv");
    Uniform3f = load_gl<PFN_glUniform3f_t>("glUniform3f");
    Uniform4f = load_gl<PFN_glUniform4f_t>("glUniform4f");
    Uniform1f = load_gl<PFN_glUniform1f_t>("glUniform1f");
    Uniform1i = load_gl<PFN_glUniform1i_t>("glUniform1i");
    Uniform2f = load_gl<PFN_glUniform2f_t>("glUniform2f");
    GenFramebuffers = load_gl<PFN_glGenFramebuffers_t>("glGenFramebuffers");
    BindFramebuffer = load_gl<PFN_glBindFramebuffer_t>("glBindFramebuffer");
    FramebufferTexture2D = load_gl<PFN_glFramebufferTexture2D_t>("glFramebufferTexture2D");
    FramebufferRenderbuffer = load_gl<PFN_glFramebufferRenderbuffer_t>("glFramebufferRenderbuffer");
    GenRenderbuffers = load_gl<PFN_glGenRenderbuffers_t>("glGenRenderbuffers");
    BindRenderbuffer = load_gl<PFN_glBindRenderbuffer_t>("glBindRenderbuffer");
    RenderbufferStorage = load_gl<PFN_glRenderbufferStorage_t>("glRenderbufferStorage");
    DrawBuffers = load_gl<PFN_glDrawBuffers_t>("glDrawBuffers");
    CheckFramebufferStatus = load_gl<PFN_glCheckFramebufferStatus_t>("glCheckFramebufferStatus");
    DeleteFramebuffers = load_gl<PFN_glDeleteFramebuffers_t>("glDeleteFramebuffers");
    DeleteRenderbuffers = load_gl<PFN_glDeleteRenderbuffers_t>("glDeleteRenderbuffers");
    ActiveTexture = load_gl<PFN_glActiveTexture_t>("glActiveTexture");
    GenerateMipmap = load_gl<PFN_glGenerateMipmap_t>("glGenerateMipmap");
    SwapIntervalEXT = reinterpret_cast<GlVoidFn>(wglGetProcAddress("wglSwapIntervalEXT"));

    const bool core_ok = CreateShader && CreateProgram && GenVertexArrays && GenBuffers &&
                         GetUniformLocation && GenFramebuffers;
    if (!core_ok) {
        if (error) *error = "OpenGL 3.3 core functions unavailable";
        destroy();
        return false;
    }
    const auto* ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const auto* ren = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    version = ver ? ver : "unknown";
    renderer_name = ren ? ren : "unknown";
    (void)GL_VERSION_STRING; (void)GL_RENDERER_STRING;
    if (SwapIntervalEXT) SwapIntervalEXT();
    if (!(ShaderSource && CompileShader && GetShaderiv && GetShaderInfoLog && DeleteShader && AttachShader && LinkProgram && GetProgramiv && GetProgramInfoLog && DeleteProgram && UseProgram)) {
        if (error) *error = "Missing OpenGL shader entry points";
        destroy();
        return false;
    }
    valid = true;
    return true;
}

void GlContext::destroy() {
    shaders.clear(*this, hglrc && wglGetCurrentContext() == hglrc);
    if (hglrc) {
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(hglrc);
        hglrc = nullptr;
    }
    if (hwnd && hdc) {
        ReleaseDC(hwnd, hdc);
        hdc = nullptr;
    }
    valid = false;
}

unsigned int GlContext::link_program(const char* vs, const char* fs, std::string* error) const {
    if (!valid || wglGetCurrentContext() != hglrc) {
        if (error) *error = "OpenGL context is not current";
        return 0;
    }
    return shaders.link(*this, vs, fs, error);
}

} // namespace game
} // namespace neon
