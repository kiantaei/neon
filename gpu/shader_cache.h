#pragma once

#include <map>
#include <string>
#include <utility>

namespace neon::gpu {

// Handles belong to the current GL context. Render passes borrow the programs.
class ShaderCache {
    using Stage = std::pair<unsigned, std::string>;
    std::map<Stage, unsigned> stages_;
    std::map<std::pair<unsigned, unsigned>, unsigned> programs_;
    std::map<unsigned, std::map<std::string, int, std::less<>>> uniforms_;

    template<class Api>
    unsigned compile(const Api& gl, unsigned type, const char* source, std::string* error) {
        const Stage key{type, source};
        if (auto found = stages_.find(key); found != stages_.end()) return found->second;
        const unsigned shader = gl.CreateShader(type);
        if (!shader) {
            if (error) *error = "shader allocation failed";
            return 0;
        }
        gl.ShaderSource(shader, 1, &source, nullptr);
        gl.CompileShader(shader);
        int ok = 0;
        gl.GetShaderiv(shader, 0x8B81 /* GL_COMPILE_STATUS */, &ok);
        if (!ok) {
            if (error) {
                int length = 0;
                gl.GetShaderiv(shader, 0x8B84 /* GL_INFO_LOG_LENGTH */, &length);
                std::string log(length > 0 ? length : 1, '\0');
                gl.GetShaderInfoLog(shader, static_cast<int>(log.size()), nullptr, log.data());
                *error = std::string(type == 0x8B31 ? "vertex" : "fragment") + " shader: " + log.c_str();
            }
            gl.DeleteShader(shader);
            return 0;
        }
        stages_.emplace(key, shader);
        return shader;
    }

public:
    ShaderCache() = default;
    ShaderCache(const ShaderCache&) = delete;
    ShaderCache& operator=(const ShaderCache&) = delete;

    template<class Api>
    unsigned link(const Api& gl, const char* vertex, const char* fragment, std::string* error) {
        if (error) error->clear();
        if (!vertex || !fragment) {
            if (error) *error = "missing shader source";
            return 0;
        }
        const unsigned vs = compile(gl, 0x8B31 /* GL_VERTEX_SHADER */, vertex, error);
        if (!vs) return 0;
        const unsigned fs = compile(gl, 0x8B30 /* GL_FRAGMENT_SHADER */, fragment, error);
        if (!fs) return 0;
        const auto key = std::make_pair(vs, fs);
        if (auto found = programs_.find(key); found != programs_.end()) return found->second;

        const unsigned program = gl.CreateProgram();
        if (!program) {
            if (error) *error = "program allocation failed";
            return 0;
        }
        gl.AttachShader(program, vs);
        gl.AttachShader(program, fs);
        gl.LinkProgram(program);
        int ok = 0;
        gl.GetProgramiv(program, 0x8B82 /* GL_LINK_STATUS */, &ok);
        if (!ok) {
            if (error) {
                int length = 0;
                gl.GetProgramiv(program, 0x8B84 /* GL_INFO_LOG_LENGTH */, &length);
                std::string log(length > 0 ? length : 1, '\0');
                gl.GetProgramInfoLog(program, static_cast<int>(log.size()), nullptr, log.data());
                *error = std::string("program link: ") + log.c_str();
            }
            gl.DeleteProgram(program);
            return 0;
        }
        programs_.emplace(key, program);
        return program;
    }

    template<class Api>
    int uniform(const Api& gl, unsigned program, const char* name) {
        auto& locations = uniforms_[program];
        if (auto found = locations.find(name); found != locations.end()) return found->second;
        const int location = gl.GetUniformLocation(program, name);
        locations.emplace(name, location);
        return location;
    }

    template<class Api>
    void clear(const Api& gl, bool current) {
        if (current) {
            for (const auto& entry : programs_) gl.DeleteProgram(entry.second);
            for (const auto& entry : stages_) gl.DeleteShader(entry.second);
        }
        uniforms_.clear();
        programs_.clear();
        stages_.clear();
    }
};

} // namespace neon::gpu
