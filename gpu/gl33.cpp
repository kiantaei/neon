// =============================================================================
// NEON Engine GPU backend - OpenGL 3.3 core dynamic loader (implementation)
// =============================================================================
#ifdef _WIN32
#include "gl33.h"

#include <cstring>

Gl33Api g_gl;

namespace {

template <typename T>
T load_gl(const char* name) {
    void* p = reinterpret_cast<void*>(wglGetProcAddress(name));
    if (!p) {
        HMODULE dll = GetModuleHandleA("opengl32.dll");
        if (dll) p = reinterpret_cast<void*>(GetProcAddress(dll, name));
    }
    return reinterpret_cast<T>(p);
}

using ChoosePixelFormatARB = BOOL (WINAPI*)(HDC, const int*, const float*, unsigned, int*, unsigned*);
using CreateContextAttribsARB = HGLRC (WINAPI*)(HDC, HGLRC, const int*);
using SwapIntervalEXT = void (WINAPI*)(int);

} // namespace

bool GpuGlContext::create(HWND window, std::string* error) {
    destroy();
    hwnd = window;

    // WGL rule: a window HDC's pixel format may only be set ONCE. Therefore we
    // bootstrap extension entry points on a throwaway hidden window's context,
    // then choose & set the real pixel format once on the caller's window.
    HWND dummy = CreateWindowExA(0, "Static", "neon_gl_bootstrap", WS_POPUP | WS_DISABLED,
                                 0, 0, 64, 64, nullptr, nullptr,
                                 GetModuleHandleA(nullptr), nullptr);
    HDC dummy_dc = dummy ? GetDC(dummy) : nullptr;
    HGLRC dummy_rc = nullptr;
    auto cleanup_dummy = [&]() {
        wglMakeCurrent(nullptr, nullptr);
        if (dummy_rc) { wglDeleteContext(dummy_rc); dummy_rc = nullptr; }
        if (dummy_dc && dummy) { ReleaseDC(dummy, dummy_dc); dummy_dc = nullptr; }
        if (dummy) { DestroyWindow(dummy); dummy = nullptr; }
    };

    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    pfd.iLayerType = PFD_MAIN_PLANE;

    bool boot_ok = false;
    if (dummy_dc) {
        const int temp_fmt = ChoosePixelFormat(dummy_dc, &pfd);
        if (temp_fmt && SetPixelFormat(dummy_dc, temp_fmt, &pfd)) {
            dummy_rc = wglCreateContext(dummy_dc);
            if (dummy_rc && wglMakeCurrent(dummy_dc, dummy_rc)) boot_ok = true;
        }
    }

    auto choose_arb = boot_ok ? reinterpret_cast<ChoosePixelFormatARB>(wglGetProcAddress("wglChoosePixelFormatARB")) : nullptr;
    auto create_attribs = boot_ok ? reinterpret_cast<CreateContextAttribsARB>(wglGetProcAddress("wglCreateContextAttribsARB")) : nullptr;

    hdc = GetDC(window);
    if (!hdc) {
        cleanup_dummy();
        if (error) *error = "GetDC failed";
        return false;
    }

    int format = 0;
    max_samples = 0;
    if (choose_arb) {
        for (int samples : {8, 4, 0}) {
            int attribs[] = {
                WGL_DRAW_TO_WINDOW_ARB, GL_TRUE,
                WGL_SUPPORT_OPENGL_ARB, GL_TRUE,
                WGL_DOUBLE_BUFFER_ARB, GL_TRUE,
                WGL_PIXEL_TYPE_ARB, WGL_TYPE_RGBA_ARB,
                WGL_COLOR_BITS_ARB, 32,
                WGL_DEPTH_BITS_ARB, 24,
                WGL_STENCIL_BITS_ARB, 8,
                WGL_SAMPLES_ARB, samples,
                0, 0
            };
            if (samples == 0) attribs[16] = 0; // terminate before WGL_SAMPLES_ARB
            unsigned count = 0;
            if (choose_arb(hdc, attribs, nullptr, 1, &format, &count) && count > 0) {
                max_samples = samples;
                break;
            }
        }
    }
    if (!format) format = ChoosePixelFormat(hdc, &pfd);
    PIXELFORMATDESCRIPTOR chosen{};
    chosen.nSize = sizeof(chosen);
    DescribePixelFormat(hdc, format, sizeof(chosen), &chosen);
    const bool pf_ok = format && SetPixelFormat(hdc, format, &chosen);

    cleanup_dummy();

    hglrc = nullptr;
    if (pf_ok && create_attribs) {
        const int ctx_attribs[] = {
            WGL_CONTEXT_MAJOR_VERSION_ARB, 3,
            WGL_CONTEXT_MINOR_VERSION_ARB, 3,
            WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
            0
        };
        hglrc = create_attribs(hdc, nullptr, ctx_attribs);
    }
    if (!hglrc && pf_ok) hglrc = wglCreateContext(hdc);
    if (!hglrc || !wglMakeCurrent(hdc, hglrc)) {
        if (error) *error = "failed to create OpenGL 3.3 context (pixel format ok=" + std::string(pf_ok ? "1" : "0") + ")";
        destroy();
        return false;
    }

    auto& a = g_gl;
    a.CreateShader = load_gl<decltype(a.CreateShader)>("glCreateShader");
    a.ShaderSource = load_gl<decltype(a.ShaderSource)>("glShaderSource");
    a.CompileShader = load_gl<decltype(a.CompileShader)>("glCompileShader");
    a.GetShaderiv = load_gl<decltype(a.GetShaderiv)>("glGetShaderiv");
    a.GetShaderInfoLog = load_gl<decltype(a.GetShaderInfoLog)>("glGetShaderInfoLog");
    a.DeleteShader = load_gl<decltype(a.DeleteShader)>("glDeleteShader");
    a.CreateProgram = load_gl<decltype(a.CreateProgram)>("glCreateProgram");
    a.AttachShader = load_gl<decltype(a.AttachShader)>("glAttachShader");
    a.LinkProgram = load_gl<decltype(a.LinkProgram)>("glLinkProgram");
    a.GetProgramiv = load_gl<decltype(a.GetProgramiv)>("glGetProgramiv");
    a.GetProgramInfoLog = load_gl<decltype(a.GetProgramInfoLog)>("glGetProgramInfoLog");
    a.UseProgram = load_gl<decltype(a.UseProgram)>("glUseProgram");
    a.DeleteProgram = load_gl<decltype(a.DeleteProgram)>("glDeleteProgram");
    a.GenVertexArrays = load_gl<decltype(a.GenVertexArrays)>("glGenVertexArrays");
    a.BindVertexArray = load_gl<decltype(a.BindVertexArray)>("glBindVertexArray");
    a.DeleteVertexArrays = load_gl<decltype(a.DeleteVertexArrays)>("glDeleteVertexArrays");
    a.GenBuffers = load_gl<decltype(a.GenBuffers)>("glGenBuffers");
    a.BindBuffer = load_gl<decltype(a.BindBuffer)>("glBindBuffer");
    a.BufferData = load_gl<decltype(a.BufferData)>("glBufferData");
    a.BufferSubData = load_gl<decltype(a.BufferSubData)>("glBufferSubData");
    a.DeleteBuffers = load_gl<decltype(a.DeleteBuffers)>("glDeleteBuffers");
    a.EnableVertexAttribArray = load_gl<decltype(a.EnableVertexAttribArray)>("glEnableVertexAttribArray");
    a.VertexAttribPointer = load_gl<decltype(a.VertexAttribPointer)>("glVertexAttribPointer");
    a.VertexAttribDivisor = load_gl<decltype(a.VertexAttribDivisor)>("glVertexAttribDivisor");
    a.DrawElementsInstanced = load_gl<decltype(a.DrawElementsInstanced)>("glDrawElementsInstanced");
    a.DrawArraysInstanced = load_gl<decltype(a.DrawArraysInstanced)>("glDrawArraysInstanced");
    a.GetUniformLocation = load_gl<decltype(a.GetUniformLocation)>("glGetUniformLocation");
    a.UniformMatrix4fv = load_gl<decltype(a.UniformMatrix4fv)>("glUniformMatrix4fv");
    a.Uniform3f = load_gl<decltype(a.Uniform3f)>("glUniform3f");
    a.Uniform4f = load_gl<decltype(a.Uniform4f)>("glUniform4f");
    a.Uniform1f = load_gl<decltype(a.Uniform1f)>("glUniform1f");
    a.Uniform1i = load_gl<decltype(a.Uniform1i)>("glUniform1i");
    a.Uniform2f = load_gl<decltype(a.Uniform2f)>("glUniform2f");
    a.GenFramebuffers = load_gl<decltype(a.GenFramebuffers)>("glGenFramebuffers");
    a.BindFramebuffer = load_gl<decltype(a.BindFramebuffer)>("glBindFramebuffer");
    a.FramebufferTexture2D = load_gl<decltype(a.FramebufferTexture2D)>("glFramebufferTexture2D");
    a.FramebufferRenderbuffer = load_gl<decltype(a.FramebufferRenderbuffer)>("glFramebufferRenderbuffer");
    a.GenRenderbuffers = load_gl<decltype(a.GenRenderbuffers)>("glGenRenderbuffers");
    a.BindRenderbuffer = load_gl<decltype(a.BindRenderbuffer)>("glBindRenderbuffer");
    a.RenderbufferStorage = load_gl<decltype(a.RenderbufferStorage)>("glRenderbufferStorage");
    a.RenderbufferStorageMultisample = load_gl<decltype(a.RenderbufferStorageMultisample)>("glRenderbufferStorageMultisample");
    a.BlitFramebuffer = load_gl<decltype(a.BlitFramebuffer)>("glBlitFramebuffer");
    a.DrawBuffers = load_gl<decltype(a.DrawBuffers)>("glDrawBuffers");
    a.CheckFramebufferStatus = load_gl<decltype(a.CheckFramebufferStatus)>("glCheckFramebufferStatus");
    a.DeleteFramebuffers = load_gl<decltype(a.DeleteFramebuffers)>("glDeleteFramebuffers");
    a.DeleteRenderbuffers = load_gl<decltype(a.DeleteRenderbuffers)>("glDeleteRenderbuffers");
    a.ActiveTexture = load_gl<decltype(a.ActiveTexture)>("glActiveTexture");
    a.GenerateMipmap = load_gl<decltype(a.GenerateMipmap)>("glGenerateMipmap");
    a.GetTexParameterfv = load_gl<decltype(a.GetTexParameterfv)>("glGetTexParameterfv");
    a.GetTexParameteriv = load_gl<decltype(a.GetTexParameteriv)>("glGetTexParameteriv");
    a.GetTexLevelParameteriv = load_gl<decltype(a.GetTexLevelParameteriv)>("glGetTexLevelParameteriv");
    a.wglSwapInterval = reinterpret_cast<SwapIntervalEXT>(wglGetProcAddress("wglSwapIntervalEXT"));

    if (!a.CreateShader || !a.CreateProgram || !a.GenVertexArrays || !a.GenBuffers ||
        !a.DrawElementsInstanced || !a.BlitFramebuffer || !a.GenFramebuffers) {
        if (error) *error = "OpenGL 3.3 core functions unavailable";
        destroy();
        return false;
    }
    const auto* ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const auto* ren = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    version = ver ? ver : "unknown";
    renderer_name = ren ? ren : "unknown";
    int max_s = 0;
    glGetIntegerv(0x8D57 /*GL_MAX_SAMPLES*/, &max_s);
    if (max_s < max_samples) max_samples = max_s;
    if (a.wglSwapInterval) a.wglSwapInterval(1);
    valid = true;
    return true;
}

void GpuGlContext::destroy() {
    if (hglrc) { wglMakeCurrent(nullptr, nullptr); wglDeleteContext(hglrc); hglrc = nullptr; }
    if (hwnd && hdc) { ReleaseDC(hwnd, hdc); hdc = nullptr; }
    valid = false;
}

unsigned GpuGlContext::link_program(const char* vs_src, const char* fs_src, std::string* error) const {
    auto compile = [&](unsigned type, const char* src) -> unsigned {
        const unsigned s = g_gl.CreateShader(type);
        g_gl.ShaderSource(s, 1, &src, nullptr);
        g_gl.CompileShader(s);
        int ok = 0;
        g_gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[4096]{};
            g_gl.GetShaderInfoLog(s, sizeof(log), nullptr, log);
            if (error) *error = std::string("shader compile: ") + log;
            g_gl.DeleteShader(s);
            return 0;
        }
        return s;
    };
    const unsigned v = compile(GL_VERTEX_SHADER, vs_src);
    if (!v) return 0;
    const unsigned f = compile(GL_FRAGMENT_SHADER, fs_src);
    if (!f) { g_gl.DeleteShader(v); return 0; }
    const unsigned p = g_gl.CreateProgram();
    g_gl.AttachShader(p, v);
    g_gl.AttachShader(p, f);
    g_gl.LinkProgram(p);
    g_gl.DeleteShader(v);
    g_gl.DeleteShader(f);
    int ok = 0;
    g_gl.GetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096]{};
        g_gl.GetProgramInfoLog(p, sizeof(log), nullptr, log);
        if (error) *error = std::string("program link: ") + log;
        g_gl.DeleteProgram(p);
        return 0;
    }
    return p;
}

#endif // _WIN32
