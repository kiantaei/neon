#include "audio/audio_engine.h"

#include "core/platform/fs.h"
#include "core/platform/time.h"
#include "serialization/binary.h"
#include "serialization/json.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace neon {
namespace audio {
namespace {

bool finite_vector(const math::Vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool finite_source(const SoundSource& source) {
    return finite_vector(source.position) && finite_vector(source.velocity) &&
           std::isfinite(source.frequency) && std::isfinite(source.amplitude) &&
           std::isfinite(source.reference_distance) && std::isfinite(source.radius) &&
           std::isfinite(source.duration_seconds) && std::isfinite(source.age_seconds) &&
           std::isfinite(source.phase);
}

bool valid_source_parameters(const SoundSource& source, usize bus_count) {
    return finite_source(source) && source.frequency >= 0.0f && source.amplitude >= 0.0f &&
           source.reference_distance > 0.0f && source.radius >= 0.0f &&
           source.duration_seconds >= 0.0f && source.age_seconds >= 0.0f &&
           source.bus_index < bus_count;
}

void require_finite_listener(const AudioListener& listener) {
    if (!finite_vector(listener.position) || !finite_vector(listener.velocity) ||
        !finite_vector(listener.right) || !finite_vector(listener.forward) ||
        !finite_vector(listener.up))
        throw std::invalid_argument("listener vectors must be finite");
}

json::Value size_number(usize value) {
    return json::Value(static_cast<double>(value));
}

json::Value u64_number(u64 value) {
    return json::Value(static_cast<double>(value));
}

void write_tag(binary::ByteWriter& writer, const char* tag) {
    writer.write_bytes(tag, 4);
}

} // namespace

std::string AudioTelemetry::to_json() const {
    json::Value root(json::Type::Object);
    root["buffers_rendered"] = u64_number(buffers_rendered);
    root["frames_rendered"] = u64_number(frames_rendered);
    root["active_sources"] = size_number(active_sources);
    root["occlusion_rays"] = size_number(occlusion_rays);
    root["clipped_samples"] = size_number(clipped_samples);
    root["last_mix_time_ms"] = json::Value(last_mix_time_ms);
    root["last_rms"] = json::Value(last_rms);
    root["last_peak"] = json::Value(last_peak);
    return json::stringify(root, 2);
}

AudioEngine::AudioEngine(u32 sample_rate) : sample_rate_(sample_rate) {
    if (sample_rate_ == 0) throw std::invalid_argument("audio sample rate cannot be zero");
    buses_.push_back(AudioBus{"master", 1.0f, false});
}

SourceHandle AudioEngine::add_source(const SoundSource& source) {
    if (!valid_source_parameters(source, buses_.size()))
        throw std::invalid_argument("invalid audio source parameters");

    u32 index = 0;
    u32 generation = 1;
    if (!free_sources_.empty()) {
        index = free_sources_.back();
        free_sources_.pop_back();
        generation = sources_[index].generation + 1;
        if (generation == 0) generation = 1;
        sources_[index].generation = generation;
        sources_[index].source = source;
        sources_[index].elapsed = source.age_seconds;
        sources_[index].alive = true;
    } else {
        index = static_cast<u32>(sources_.size());
        SourceSlot slot;
        slot.source = source;
        slot.elapsed = source.age_seconds;
        slot.generation = 1;
        slot.alive = true;
        if (slot.source.noise_state == 0) slot.source.noise_state = 0x9E3779B9u;
        sources_.push_back(std::move(slot));
    }
    sources_[index].source.phase -= std::floor(sources_[index].source.phase);
    if (sources_[index].source.noise_state == 0) sources_[index].source.noise_state = 0x9E3779B9u;
    ++alive_sources_;
    return SourceHandle{index, generation};
}

bool AudioEngine::valid_handle(SourceHandle handle) const {
    return handle.valid() && handle.index < sources_.size() && sources_[handle.index].alive &&
           sources_[handle.index].generation == handle.generation;
}

bool AudioEngine::remove_source(SourceHandle handle) {
    if (!valid_handle(handle)) return false;
    sources_[handle.index].alive = false;
    --alive_sources_;
    free_sources_.push_back(handle.index);
    return true;
}

bool AudioEngine::is_alive(SourceHandle handle) const {
    return valid_handle(handle);
}

SoundSource* AudioEngine::get_source(SourceHandle handle) {
    return valid_handle(handle) ? &sources_[handle.index].source : nullptr;
}

const SoundSource* AudioEngine::get_source(SourceHandle handle) const {
    return valid_handle(handle) ? &sources_[handle.index].source : nullptr;
}

usize AudioEngine::add_bus(const std::string& name, f32 gain) {
    if (name.empty() || !std::isfinite(gain) || gain < 0.0f)
        throw std::invalid_argument("invalid audio bus");
    buses_.push_back(AudioBus{name, gain, false});
    return buses_.size() - 1;
}

bool AudioEngine::set_bus_gain(usize index, f32 gain) {
    if (index >= buses_.size() || !std::isfinite(gain) || gain < 0.0f) return false;
    buses_[index].gain = gain;
    return true;
}

bool AudioEngine::set_bus_muted(usize index, bool muted) {
    if (index >= buses_.size()) return false;
    buses_[index].muted = muted;
    return true;
}

const AudioBus* AudioEngine::get_bus(usize index) const {
    return index < buses_.size() ? &buses_[index] : nullptr;
}

void AudioEngine::set_listener(const AudioListener& listener) {
    require_finite_listener(listener);
    listener_ = listener;
}

void AudioEngine::set_master_gain(f32 gain) {
    if (!std::isfinite(gain) || gain < 0.0f) throw std::invalid_argument("invalid master gain");
    master_gain_ = gain;
}

void AudioEngine::set_reverb(const ReverbSettings& settings) {
    const double delay_frames = static_cast<double>(settings.delay_seconds) * sample_rate_;
    if (!std::isfinite(settings.delay_seconds) || settings.delay_seconds < 0.0f ||
        delay_frames > static_cast<double>(std::numeric_limits<usize>::max()) ||
        !std::isfinite(settings.feedback) || settings.feedback < 0.0f || settings.feedback > 0.95f ||
        !std::isfinite(settings.wet) || settings.wet < 0.0f || settings.wet > 1.0f)
        throw std::invalid_argument("invalid reverb settings");
    reverb_ = settings;
    reverb_left_.clear();
    reverb_right_.clear();
    reverb_index_ = 0;
}

SpatialParameters AudioEngine::compute_spatial(const SoundSource& source) const {
    if (!valid_source_parameters(source, buses_.size()))
        throw std::invalid_argument("source contains invalid parameters");
    require_finite_listener(listener_);
    SpatialParameters result;
    const math::Vec3 delta = source.position - listener_.position;
    const f32 distance = delta.length();
    if (!std::isfinite(distance)) throw std::runtime_error("non-finite source distance");
    if (distance <= 1e-6f) return result;

    const math::Vec3 direction = delta / distance;
    result.distance_attenuation = 1.0f / (1.0f + distance / source.reference_distance);

    // Listener velocity toward the source raises the observed frequency;
    // source velocity away from the listener lowers it.
    constexpr f32 speed_of_sound = 343.0f;
    const f32 listener_toward = math::dot(listener_.velocity, direction);
    const f32 source_away = math::dot(source.velocity, direction);
    const f32 numerator = std::max(0.0f, speed_of_sound + listener_toward);
    const f32 denominator = std::max(0.1f * speed_of_sound, speed_of_sound + source_away);
    result.doppler = std::clamp(numerator / denominator, 0.25f, 4.0f);

    math::Vec3 right = listener_.right.normalized();
    if (right.length_sq() <= 1e-12f) right = math::Vec3(1.0f, 0.0f, 0.0f);
    const f32 pan = std::clamp(math::dot(direction, right), -1.0f, 1.0f);
    const f32 angle = (pan + 1.0f) * 0.25f * PI;
    result.left_gain = std::cos(angle);
    result.right_gain = std::sin(angle);

    if (physics_world_ && distance > source.radius + 1e-4f) {
        ++telemetry_.occlusion_rays;
        const auto hits = physics_world_->raycast(listener_.position, direction, distance);
        for (const auto& hit : hits) {
            if (hit.distance < distance - source.radius - 1e-4f) {
                result.occlusion = 0.35f;
                break;
            }
        }
    }
    if (occlusion_callback_) {
        const f32 callback_occlusion = occlusion_callback_(listener_.position, source.position);
        if (!std::isfinite(callback_occlusion))
            throw std::runtime_error("occlusion callback returned a non-finite value");
        result.occlusion *= std::clamp(callback_occlusion, 0.0f, 1.0f);
    }
    return result;
}

f32 AudioEngine::sample_waveform(SoundSource& source, f32 frequency) {
    f32 sample = 0.0f;
    if (source.waveform == Waveform::Noise) {
        source.noise_state ^= source.noise_state << 13;
        source.noise_state ^= source.noise_state >> 17;
        source.noise_state ^= source.noise_state << 5;
        sample = static_cast<f32>(source.noise_state) / 2147483647.5f - 1.0f;
    } else {
        const f32 phase = source.phase;
        if (source.waveform == Waveform::Sine)
            sample = std::sin(2.0f * PI * phase);
        else if (source.waveform == Waveform::Square)
            sample = phase < 0.5f ? 1.0f : -1.0f;
        else
            sample = 1.0f - 4.0f * std::abs(phase - 0.5f);
    }
    source.phase += frequency / static_cast<f32>(sample_rate_);
    source.phase -= std::floor(source.phase);
    return sample;
}

void AudioEngine::ensure_reverb_storage() {
    const usize delay_frames = static_cast<usize>(reverb_.delay_seconds * sample_rate_);
    if (!reverb_.enabled || delay_frames == 0) {
        reverb_left_.clear();
        reverb_right_.clear();
        reverb_index_ = 0;
        return;
    }
    if (reverb_left_.size() != delay_frames) {
        reverb_left_.assign(delay_frames, 0.0f);
        reverb_right_.assign(delay_frames, 0.0f);
        reverb_index_ = 0;
    }
}

void AudioEngine::apply_reverb(AudioBuffer& buffer) {
    if (!reverb_.enabled) return;
    ensure_reverb_storage();
    if (reverb_left_.empty()) return;
    const usize delay_size = reverb_left_.size();
    const f32 wet = reverb_.wet;
    const f32 feedback = reverb_.feedback;
    for (usize frame = 0; frame < buffer.frames; ++frame) {
        const usize index = frame * 2;
        const f32 dry_left = buffer.samples[index];
        const f32 dry_right = buffer.samples[index + 1];
        const f32 delayed_left = reverb_left_[reverb_index_];
        const f32 delayed_right = reverb_right_[reverb_index_];
        buffer.samples[index] = dry_left + wet * delayed_left;
        buffer.samples[index + 1] = dry_right + wet * delayed_right;
        reverb_left_[reverb_index_] = dry_left + feedback * delayed_left;
        reverb_right_[reverb_index_] = dry_right + feedback * delayed_right;
        if (++reverb_index_ >= delay_size) reverb_index_ = 0;
    }
}

void AudioEngine::finalize_buffer(AudioBuffer& buffer) {
    double square_sum = 0.0;
    f32 peak = 0.0f;
    usize clipped = 0;
    for (f32& sample : buffer.samples) {
        if (!std::isfinite(sample)) throw std::runtime_error("audio mix produced a non-finite sample");
        if (sample > 1.0f || sample < -1.0f) ++clipped;
        sample = std::clamp(sample, -1.0f, 1.0f);
        square_sum += static_cast<double>(sample) * sample;
        peak = std::max(peak, std::abs(sample));
    }
    buffer.rms = buffer.samples.empty()
        ? 0.0f
        : static_cast<f32>(std::sqrt(square_sum / static_cast<double>(buffer.samples.size())));
    buffer.peak = peak;
    buffer.clipped_samples = clipped;
}

AudioBuffer AudioEngine::render(usize frames) {
    if (frames > std::numeric_limits<usize>::max() / (2 * sizeof(f32)))
        throw std::length_error("audio buffer is too large");
    const i64 start = time::monotonic_ns();
    AudioBuffer buffer;
    buffer.sample_rate = sample_rate_;
    buffer.channels = 2;
    buffer.frames = frames;
    buffer.samples.assign(frames * 2, 0.0f);

    require_finite_listener(listener_);
    spatial_scratch_.resize(sources_.size());
    active_sources_scratch_.clear();
    if (active_sources_scratch_.capacity() < alive_sources_) {
        active_sources_scratch_.reserve(alive_sources_);
    }
    usize active = 0;
    for (usize i = 0; i < sources_.size(); ++i) {
        auto& slot = sources_[i];
        if (!slot.alive || !slot.source.enabled) continue;
        if (!valid_source_parameters(slot.source, buses_.size()))
            throw std::runtime_error("source was modified to an invalid state");
        if (!slot.source.loop && slot.source.duration_seconds > 0.0f &&
            slot.source.age_seconds >= slot.source.duration_seconds) {
            slot.source.enabled = false;
            continue;
        }
        if (slot.source.age_seconds != static_cast<f32>(slot.elapsed)) slot.elapsed = slot.source.age_seconds;
        spatial_scratch_[i] = compute_spatial(slot.source);
        active_sources_scratch_.push_back(static_cast<u32>(i));
        ++active;
    }

    // Source-outer, frame-inner mixing skips dead slots entirely and hoists
    // bus gain, spatial attenuation, pan, and phase increment out of the sample loop.
    const f32 inv_sr_f = 1.0f / static_cast<f32>(sample_rate_);
    const double inv_sr_d = 1.0 / static_cast<double>(sample_rate_);
    constexpr f32 two_pi = 2.0f * PI;
    f32* out = buffer.samples.data();
    for (u32 idx : active_sources_scratch_) {
        auto& slot = sources_[idx];
        auto& source = slot.source;
        const SpatialParameters& sp = spatial_scratch_[idx];
        const AudioBus& bus = buses_[source.bus_index];
        const f32 bus_gain = bus.muted ? 0.0f : bus.gain;
        const f32 gain = source.amplitude * sp.distance_attenuation *
                         sp.occlusion * bus_gain * master_gain_;
        const f32 frequency = source.frequency * sp.doppler;
        if (!std::isfinite(gain) || !std::isfinite(frequency))
            throw std::runtime_error("audio mix produced a non-finite gain or frequency");
        const f32 left_g = gain * sp.left_gain;
        const f32 right_g = gain * sp.right_gain;
        const f32 phase_inc = frequency * inv_sr_f;
        if (!std::isfinite(phase_inc))
            throw std::runtime_error("audio mix produced a non-finite phase increment");
        const bool wrap_simple = phase_inc >= 0.0f && phase_inc < 1.0f;
        const bool has_duration = !source.loop && source.duration_seconds > 0.0f;
        f32 phase = source.phase;
        u32 noise = source.noise_state ? source.noise_state : 0x9E3779B9u;
        double elapsed = slot.elapsed;
        bool expired = false;
        usize rendered = 0;

        if (source.waveform == Waveform::Noise) {
            for (usize frame = 0; frame < frames; ++frame) {
                noise ^= noise << 13;
                noise ^= noise >> 17;
                noise ^= noise << 5;
                const f32 s = static_cast<f32>(noise) / 2147483647.5f - 1.0f;
                out[frame * 2] += s * left_g;
                out[frame * 2 + 1] += s * right_g;
                phase += phase_inc;
                if (wrap_simple) { if (phase >= 1.0f) phase -= 1.0f; }
                else phase -= std::floor(phase);
                elapsed += inv_sr_d;
                rendered = frame + 1;
                if (has_duration && static_cast<f32>(elapsed) >= source.duration_seconds) {
                    expired = true;
                    break;
                }
            }
        } else if (source.waveform == Waveform::Sine) {
            for (usize frame = 0; frame < frames; ++frame) {
                const f32 s = std::sin(two_pi * phase);
                out[frame * 2] += s * left_g;
                out[frame * 2 + 1] += s * right_g;
                phase += phase_inc;
                if (wrap_simple) { if (phase >= 1.0f) phase -= 1.0f; }
                else phase -= std::floor(phase);
                elapsed += inv_sr_d;
                rendered = frame + 1;
                if (has_duration && static_cast<f32>(elapsed) >= source.duration_seconds) {
                    expired = true;
                    break;
                }
            }
        } else if (source.waveform == Waveform::Square) {
            for (usize frame = 0; frame < frames; ++frame) {
                const f32 s = phase < 0.5f ? 1.0f : -1.0f;
                out[frame * 2] += s * left_g;
                out[frame * 2 + 1] += s * right_g;
                phase += phase_inc;
                if (wrap_simple) { if (phase >= 1.0f) phase -= 1.0f; }
                else phase -= std::floor(phase);
                elapsed += inv_sr_d;
                rendered = frame + 1;
                if (has_duration && static_cast<f32>(elapsed) >= source.duration_seconds) {
                    expired = true;
                    break;
                }
            }
        } else {
            for (usize frame = 0; frame < frames; ++frame) {
                const f32 s = 1.0f - 4.0f * std::abs(phase - 0.5f);
                out[frame * 2] += s * left_g;
                out[frame * 2 + 1] += s * right_g;
                phase += phase_inc;
                if (wrap_simple) { if (phase >= 1.0f) phase -= 1.0f; }
                else phase -= std::floor(phase);
                elapsed += inv_sr_d;
                rendered = frame + 1;
                if (has_duration && static_cast<f32>(elapsed) >= source.duration_seconds) {
                    expired = true;
                    break;
                }
            }
        }
        (void)rendered;
        source.phase = phase;
        source.noise_state = noise;
        slot.elapsed = elapsed;
        source.age_seconds = static_cast<f32>(elapsed);
        if (expired) {
            source.enabled = false;
            --active;
        }
    }

    apply_reverb(buffer);
    finalize_buffer(buffer);
    buffer.mix_time_ms = static_cast<double>(time::monotonic_ns() - start) / 1e6;
    ++telemetry_.buffers_rendered;
    telemetry_.frames_rendered += frames;
    telemetry_.active_sources = active;
    telemetry_.clipped_samples += buffer.clipped_samples;
    telemetry_.last_mix_time_ms = buffer.mix_time_ms;
    telemetry_.last_rms = buffer.rms;
    telemetry_.last_peak = buffer.peak;
    return buffer;
}

void write_wav_pcm16(const std::string& path, const AudioBuffer& buffer) {
    if (buffer.channels != 2 || buffer.sample_rate == 0 ||
        buffer.frames > std::numeric_limits<usize>::max() / buffer.channels ||
        buffer.samples.size() != buffer.frames * buffer.channels)
        throw std::invalid_argument("invalid audio buffer for WAV export");
    if (buffer.frames > (std::numeric_limits<u32>::max() - 36) / 4)
        throw std::length_error("WAV file is too large");
    const u64 data_size_64 = static_cast<u64>(buffer.frames) * 4;
    if (data_size_64 > std::numeric_limits<u32>::max() - 36)
        throw std::length_error("WAV file is too large");
    const u32 data_size = static_cast<u32>(data_size_64);
    const u64 byte_rate = static_cast<u64>(buffer.sample_rate) * 4;
    if (byte_rate > std::numeric_limits<u32>::max()) throw std::length_error("WAV byte rate is too large");

    binary::ByteWriter writer;
    writer.reserve(44u + static_cast<usize>(data_size));
    write_tag(writer, "RIFF");
    writer.write_u32(36 + data_size);
    write_tag(writer, "WAVE");
    write_tag(writer, "fmt ");
    writer.write_u32(16);
    writer.write_u16(1); // PCM
    writer.write_u16(2);
    writer.write_u32(buffer.sample_rate);
    writer.write_u32(static_cast<u32>(byte_rate));
    writer.write_u16(4); // block align
    writer.write_u16(16);
    write_tag(writer, "data");
    writer.write_u32(data_size);
    for (f32 sample : buffer.samples) {
        if (!std::isfinite(sample)) throw std::runtime_error("cannot export a non-finite audio sample");
        sample = std::clamp(sample, -1.0f, 1.0f);
        const i32 pcm = static_cast<i32>(std::lrint(sample * 32767.0f));
        writer.write_u16(static_cast<u16>(pcm));
    }
    if (!fs::write_file(path, writer.data())) throw std::runtime_error("could not write WAV: " + path);
}

} // namespace audio
} // namespace neon
