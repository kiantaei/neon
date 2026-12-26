#pragma once

#include "audio/audio_engine.h"
#include "ecs/animation.h"
#include <map>

namespace neon::ecs {

struct Listener {
    bool enabled = true;
    math::Vec3 velocity{};
};

struct AudioEmitter {
    audio::SoundSource sound;
    math::Vec3 offset{};
};

class AudioSystem final : public System {
public:
    audio::AudioEngine& mixer() { return mixer_; }
    void define(std::string name, audio::SoundSource sound);
    void update(World& world, f32 dt) override;
    const char* name() const override { return "audio"; }

private:
    audio::AudioEngine mixer_;
    std::map<std::string, audio::SoundSource> clips_;
    std::unordered_map<Entity, audio::SourceHandle> emitters_;
    std::vector<audio::SourceHandle> shots_;
};

} // namespace neon::ecs
