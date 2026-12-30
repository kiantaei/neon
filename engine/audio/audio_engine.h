// =============================================================================
// NEON Engine - CPU procedural and spatial audio foundation
// =============================================================================
#pragma once

#include "core/math/vec.h"
#include "core/types.h"
#include "physics/physics_world.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace neon {
namespace audio {

enum class Waveform { Sine, Square, Triangle, Noise };

struct AudioListener {
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Vec3 velocity{0.0f, 0.0f, 0.0f};
    math::Vec3 right{1.0f, 0.0f, 0.0f};
    math::Vec3 forward{0.0f, 0.0f, -1.0f};
    math::Vec3 up{0.0f, 1.0f, 0.0f};
};

struct SoundSource {
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Vec3 velocity{0.0f, 0.0f, 0.0f};
    f32 frequency = 440.0f;
    f32 amplitude = 0.2f;
    f32 reference_distance = 1.0f;
    f32 radius = 0.0f; // surface radius used to avoid self-occlusion rays
    Waveform waveform = Waveform::Sine;
    usize bus_index = 0;
    bool enabled = true;
    bool loop = true;
    f32 duration_seconds = 0.0f; // zero means indefinite
    f32 age_seconds = 0.0f;
    f32 phase = 0.0f;
    u32 noise_state = 0x9E3779B9u;
};

struct SourceHandle {
    u32 index = 0xFFFFFFFFu;
    u32 generation = 0;
    bool valid() const { return index != 0xFFFFFFFFu && generation != 0; }
    bool operator==(const SourceHandle& other) const {
        return index == other.index && generation == other.generation;
    }
    bool operator!=(const SourceHandle& other) const { return !(*this == other); }
};

struct AudioBus {
    std::string name;
    f32 gain = 1.0f;
    bool muted = false;
};

struct SpatialParameters {
    f32 distance_attenuation = 1.0f;
    f32 doppler = 1.0f;
    f32 left_gain = 0.70710678f;
    f32 right_gain = 0.70710678f;
    f32 occlusion = 1.0f;
};

struct ReverbSettings {
    bool enabled = false;
    f32 delay_seconds = 0.07f;
    f32 feedback = 0.25f;
    f32 wet = 0.2f;
};

struct AudioBuffer {
    u32 sample_rate = 0;
    u32 channels = 2;
    usize frames = 0;
    std::vector<f32> samples; // interleaved left/right
    f32 rms = 0.0f;
    f32 peak = 0.0f;
    usize clipped_samples = 0;
    double mix_time_ms = 0.0;
};

struct AudioTelemetry {
    u64 buffers_rendered = 0;
    u64 frames_rendered = 0;
    usize active_sources = 0;
    usize occlusion_rays = 0;
    usize clipped_samples = 0;
    double last_mix_time_ms = 0.0;
    f32 last_rms = 0.0f;
    f32 last_peak = 0.0f;

    std::string to_json() const;
};

// The engine synthesizes and mixes CPU buffers. It does not open an audio
// device. A physics world or callback can provide real geometric occlusion.
class AudioEngine {
public:
    explicit AudioEngine(u32 sample_rate = 48000);

    SourceHandle add_source(const SoundSource& source);
    bool remove_source(SourceHandle handle);
    bool is_alive(SourceHandle handle) const;
    SoundSource* get_source(SourceHandle handle);
    const SoundSource* get_source(SourceHandle handle) const;
    usize source_count() const { return alive_sources_; }

    usize add_bus(const std::string& name, f32 gain = 1.0f);
    bool set_bus_gain(usize index, f32 gain);
    bool set_bus_muted(usize index, bool muted);
    const AudioBus* get_bus(usize index) const;

    void set_listener(const AudioListener& listener);
    const AudioListener& listener() const { return listener_; }
    void set_master_gain(f32 gain);
    f32 master_gain() const { return master_gain_; }
    void set_reverb(const ReverbSettings& settings);
    const ReverbSettings& reverb() const { return reverb_; }
    void set_physics_world(physics::PhysicsWorld* world) { physics_world_ = world; }
    void set_occlusion_callback(
        std::function<f32(const math::Vec3&, const math::Vec3&)> callback) {
        occlusion_callback_ = std::move(callback);
    }

    SpatialParameters compute_spatial(const SoundSource& source) const;
    AudioBuffer render(usize frames);
    const AudioTelemetry& telemetry() const { return telemetry_; }

    u32 sample_rate() const { return sample_rate_; }

private:
    struct SourceSlot {
        SoundSource source;
        double elapsed = 0;
        u32 generation = 1;
        bool alive = false;
    };

    bool valid_handle(SourceHandle handle) const;
    f32 sample_waveform(SoundSource& source, f32 frequency);
    void ensure_reverb_storage();
    void apply_reverb(AudioBuffer& buffer);
    void finalize_buffer(AudioBuffer& buffer);

    u32 sample_rate_;
    std::vector<SourceSlot> sources_;
    std::vector<u32> free_sources_;
    usize alive_sources_ = 0;
    std::vector<AudioBus> buses_;
    AudioListener listener_;
    f32 master_gain_ = 1.0f;
    ReverbSettings reverb_;
    physics::PhysicsWorld* physics_world_ = nullptr;
    std::function<f32(const math::Vec3&, const math::Vec3&)> occlusion_callback_;

    std::vector<f32> reverb_left_;
    std::vector<f32> reverb_right_;
    usize reverb_index_ = 0;
    std::vector<SpatialParameters> spatial_scratch_;
    std::vector<u32> active_sources_scratch_;
    mutable AudioTelemetry telemetry_;
};

// Writes an interleaved buffer as a 16-bit PCM RIFF/WAVE file.
void write_wav_pcm16(const std::string& path, const AudioBuffer& buffer);

} // namespace audio
} // namespace neon
