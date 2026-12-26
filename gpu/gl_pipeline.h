#pragma once

// OpenGL 3.3 links shader stages independently of framebuffer and VAO state.
// Bind fixed pass state explicitly because individual batches can change it.
namespace neon::gpu {

enum class Pass { shadow, opaque, fullscreen, overlay };

template<class Api>
void bind_pipeline(const Api& gl, unsigned program, Pass pass, GLenum depth_function = GL_LESS) {
    gl.UseProgram(program);
    const bool depth = pass == Pass::shadow || pass == Pass::opaque;
    if (depth) {
        ::glEnable(GL_DEPTH_TEST);
        ::glDepthMask(GL_TRUE);
        ::glDepthFunc(depth_function);
        ::glEnable(GL_CULL_FACE);
        ::glCullFace(GL_BACK);
    } else {
        ::glDisable(GL_DEPTH_TEST);
        ::glDisable(GL_CULL_FACE);
    }
    if (pass == Pass::overlay) {
        ::glEnable(GL_BLEND);
        ::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        ::glDisable(GL_BLEND);
    }
}

} // namespace neon::gpu
