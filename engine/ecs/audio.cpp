#include "ecs/audio.h"
#include "core/math/transform.h"
#include <algorithm>
#include <stdexcept>

namespace neon::ecs {

void AudioSystem::define(std::string name, audio::SoundSource sound) {
    if (name.empty() || !(sound.duration_seconds > 0))
        throw std::invalid_argument("one-shot sounds require a name and positive duration");
    sound.loop = false;
    sound.enabled = true;
    sound.age_seconds = 0;
    const auto validation = mixer_.add_source(sound);
    mixer_.remove_source(validation);
    clips_.insert_or_assign(std::move(name), sound);
}

void AudioSystem::update(World& world, f32) {
    audio::AudioListener listener;
    bool selected = false;
    world.view<Listener, math::Transform>([&](Entity, const Listener& component, const math::Transform& pose) {
        if (selected || !component.enabled) return;
        listener.position = pose.transform_point({});
        listener.right = pose.right();
        listener.forward = -pose.forward();
        listener.up = pose.up();
        listener.velocity = component.velocity;
        selected = true;
    });
    mixer_.set_listener(listener);

    std::erase_if(emitters_, [&](const auto& entry) {
        const auto entity = entry.first;
        if (world.has_component<AudioEmitter>(entity) && world.has_component<math::Transform>(entity)
            && mixer_.is_alive(entry.second)) return false;
        mixer_.remove_source(entry.second);
        return true;
    });
    world.view<AudioEmitter, math::Transform>([&](Entity entity, const AudioEmitter& emitter,
                                                  const math::Transform& pose) {
        auto source = emitter.sound;
        source.position = pose.transform_point(emitter.offset);
        auto found = emitters_.find(entity);
        if (found == emitters_.end()) {
            emitters_.emplace(entity, mixer_.add_source(source));
            return;
        }
        auto& current = *mixer_.get_source(found->second);
        source.phase = current.phase;
        source.age_seconds = current.age_seconds;
        source.noise_state = current.noise_state;
        current = source;
    });

    std::erase_if(shots_, [&](auto handle) {
        const auto* source = mixer_.get_source(handle);
        if (source && source->enabled) return false;
        mixer_.remove_source(handle);
        return true;
    });
    world.view<AnimationEvents, math::Transform>([&](Entity, AnimationEvents& events,
                                                    const math::Transform& pose) {
        std::erase_if(events.pending, [&](const AnimationEvent& event) {
            if (event.channel != "audio") return false;
            const auto clip = clips_.find(event.value);
            if (clip != clips_.end()) {
                auto source = clip->second;
                source.position = pose.transform_point(event.offset);
                shots_.push_back(mixer_.add_source(source));
            }
            return true;
        });
    });
}

} // namespace neon::ecs
