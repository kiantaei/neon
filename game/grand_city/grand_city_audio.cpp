// =============================================================================
// NEON: GRAND CITY - procedural audio implementation (no external audio libs)
// =============================================================================
#ifdef _WIN32
#include "grand_city_audio.h"
#include "grand_city_sim.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

namespace neon {
namespace gcity {

namespace {

constexpr int SR = 22050;
constexpr int BUF_FRAMES = 1024;
constexpr int NUM_BUFS = 4;
constexpr double PI_D = 3.14159265358979323846;

struct OneShot {
    SoundKind kind;
    float gain_l, gain_r;
    float pitch;
};

struct ContinuousParams {
    float engine_on = 0.0f, rpm = 0.0f, engine_load = 0.3f;
    float skid = 0.0f, rain = 0.0f;
    float siren_gain = 0.0f, siren_pan = 0.0f;
    float heli_gain = 0.0f, heli_rotor_hz = 12.0f;
    float radio_on = 0.0f;
};

struct Voice {
    SoundKind kind = SoundKind::Crash;
    int age = 0, dur = 1000;
    float gl = 0.5f, gr = 0.5f, pitch = 1.0f;
    float phase = 0.0f, filt = 0.0f, filt2 = 0.0f;
    uint32_t rng = 12345u;
};

float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }

} // namespace

struct GameAudio::Impl {
    HWAVEOUT hwo = nullptr;
    HANDLE thread = nullptr;
    std::atomic<bool> stop_flag{false};
    std::atomic<bool> running_flag{false};

    WAVEHDR hdrs[NUM_BUFS]{};
    uint8_t* data[NUM_BUFS]{};

    std::mutex mtx;
    ContinuousParams params;
    std::vector<OneShot> queue;
    std::vector<Voice> voices;

    // Phase accumulators owned by mixer thread only.
    double eng_phase = 0.0, eng_sub_phase = 0.0, siren_phase = 0.0, siren_lfo = 0.0, heli_phase = 0.0;
    double radio_step_time = 0.0;
    uint32_t noise_rng = 987654321u;
    float noise_lp = 0.0f, noise_bp = 0.0f;
    std::vector<float> sine_table, saw_table;

    static constexpr int NTable = 2048;

    Impl() {
        sine_table.resize(NTable);
        saw_table.resize(NTable);
        for (int i = 0; i < NTable; ++i) {
            sine_table[i] = static_cast<float>(std::sin(2.0 * PI_D * i / NTable));
            saw_table[i] = static_cast<float>(2.0 * (i / double(NTable)) - 1.0);
        }
    }

    inline float sin_lut(double ph) const {
        ph = ph - std::floor(ph);
        const int idx = static_cast<int>(ph * NTable) & (NTable - 1);
        return sine_table[idx];
    }
    inline float saw_lut(double ph) const {
        ph = ph - std::floor(ph);
        const int idx = static_cast<int>(ph * NTable) & (NTable - 1);
        return saw_table[idx];
    }
    inline float noise() {
        noise_rng ^= noise_rng << 13;
        noise_rng ^= noise_rng >> 17;
        noise_rng ^= noise_rng << 5;
        return static_cast<float>(static_cast<int32_t>(noise_rng & 0xFFFFFF) - 8388608) / 8388608.0f;
    }

    void mix_block(int16_t* out, int frames) {
        ContinuousParams cp;
        std::vector<Voice> local_voices;
        {
            std::lock_guard<std::mutex> lk(mtx);
            cp = params;
            for (const auto& os : queue) {
                if (voices.size() < 28) {
                    Voice v;
                    v.kind = os.kind;
                    v.gl = os.gain_l; v.gr = os.gain_r; v.pitch = os.pitch;
                    v.rng = noise_rng ^ (uint32_t)(voices.size() * 7919 + 17);
                    switch (os.kind) {
                        case SoundKind::Gunshot: v.dur = SR * 22 / 100; break;
                        case SoundKind::RocketFire: v.dur = SR * 45 / 100; break;
                        case SoundKind::Explosion: v.dur = SR * 15 / 10; break;
                        case SoundKind::Crash: v.dur = SR * 55 / 100; break;
                        case SoundKind::Pickup: v.dur = SR * 35 / 100; break;
                        case SoundKind::MissionPass: v.dur = SR * 12 / 10; break;
                        case SoundKind::MissionFail: v.dur = SR * 12 / 10; break;
                        case SoundKind::SirenBlip: v.dur = SR * 22 / 100; break;
                        case SoundKind::Horn: v.dur = SR * 45 / 100; break;
                        case SoundKind::CarDoor: v.dur = SR * 14 / 100; break;
                        case SoundKind::Ricochet: v.dur = SR * 25 / 100; break;
                        case SoundKind::JumpLand: v.dur = SR * 16 / 100; break;
                        case SoundKind::Checkpoint: v.dur = SR * 30 / 100; break;
                    }
                    v.dur = static_cast<int>(v.dur / std::max(0.5f, os.pitch));
                    voices.push_back(v);
                }
            }
            queue.clear();
            for (const auto& v : voices) if (v.age < v.dur) local_voices.push_back(v);
        }

        for (int i = 0; i < frames; ++i) {
            float left = 0.0f, right = 0.0f;
            const float n0 = noise();

            // Engine: saw + sub sine, pitch rises with RPM.
            if (cp.engine_on > 0.01f) {
                const double f0 = (38.0 + cp.rpm * 125.0);
                eng_phase += f0 / SR; eng_phase -= std::floor(eng_phase);
                eng_sub_phase += (f0 * 0.5) / SR; eng_sub_phase -= std::floor(eng_sub_phase);
                const float sig = saw_lut(eng_phase) * 0.42f + sin_lut(eng_sub_phase) * 0.55f +
                                  sin_lut(eng_phase * 2.0) * 0.18f;
                const float g = (0.10f + cp.engine_load * 0.07f) * cp.engine_on;
                left += sig * g; right += sig * g;
            }

            // Tire screech: resonant band-passed noise.
            if (cp.skid > 0.01f) {
                const float bp = noise_bp + 0.16f * noise_lp - 0.32f * noise_bp;
                noise_lp = clampf(noise_lp + 0.28f * (n0 - bp), -4.0f, 4.0f);
                noise_bp = bp;
                const float sc = (bp * 0.35f + sin_lut(1850.0 / SR * (i * 0.0 + 0.0) ) * 0.0f) * cp.skid;
                left += sc * 0.35f; right += sc * 0.35f;
            }

            // Siren wail with stereo pan.
            if (cp.siren_gain > 0.01f) {
                siren_lfo += 0.45 / SR;
                const float w = static_cast<float>(std::sin(2.0 * PI_D * siren_lfo));
                const double freq = 820.0 + 320.0 * w;
                siren_phase += freq / SR;
                const float s = sin_lut(siren_phase) * 0.8f + sin_lut(siren_phase * 2.0) * 0.2f;
                const float sl = s * cp.siren_gain * (1.0f - std::max(0.0f, cp.siren_pan)) * 0.55f;
                const float sr = s * cp.siren_gain * (1.0f + std::min(0.0f, cp.siren_pan)) * 0.55f;
                left += sl; right += sr;
            }

            // Helicopter rotor thump.
            if (cp.heli_gain > 0.01f) {
                heli_phase += cp.heli_rotor_hz / SR;
                const float ph = static_cast<float>(heli_phase - std::floor(heli_phase));
                const float env = std::pow(1.0f - ph, 5.0f);
                const float th = (n0 * 0.5f + sin_lut(heli_phase) * 0.8f) * env * cp.heli_gain * 0.55f;
                left += th; right += th;
            }

            // Rain wash.
            if (cp.rain > 0.01f) {
                noise_lp = noise_lp * 0.86f + n0 * 0.14f;
                left += noise_lp * cp.rain * 0.32f;
                right += noise_lp * cp.rain * 0.30f;
            }

            // Procedural synthwave radio (118 BPM, 16th-note arpeggio + kick + hat).
            if (cp.radio_on > 0.01f) {
                const double step_dur = 60.0 / 118.0 / 4.0;
                const double t_song = (i / double(SR)) + radio_step_time;
                const long step_idx = static_cast<long>(t_song / step_dur);
                const double step_pos = t_song - step_idx * step_dur;
                static const double roots[4] = {110.0, 87.31, 130.81, 98.0}; // Am F C G
                static const int arp[8] = {0, 12, 19, 24, 12, 7, 12, 19};
                const int chord = static_cast<int>((step_idx / 16) % 4);
                const double base_f = roots[chord];
                const int semi = arp[step_idx % 8];
                const double f = base_f * std::pow(2.0, semi / 12.0);
                const float env = std::exp(-static_cast<float>(step_pos / step_dur) * 4.2f);
                const float arp_s = saw_lut((t_song * f)) * env * 0.055f;
                // Offbeat bass on 8ths.
                const double eighth = step_dur * 2.0;
                const long e_idx = static_cast<long>(t_song / eighth);
                const double e_pos = t_song - e_idx * eighth;
                const float bass = (static_cast<float>((std::fmod(t_song * base_f, 1.0) < 0.5) ? 1.0 : -1.0)) *
                                   std::exp(-static_cast<float>(e_pos) * 12.0f) * 0.08f;
                // Kick on quarters.
                const double quarter = step_dur * 4.0;
                const double q_pos = std::fmod(t_song, quarter);
                const float kick_f = static_cast<float>(52.0 + 90.0 * std::exp(-q_pos * 40.0));
                static thread_local double kick_ph = 0.0;
                kick_ph += kick_f / SR;
                const float kick = sin_lut(kick_ph) * std::exp(-static_cast<float>(q_pos) * 18.0f) * 0.16f;
                const float hat = (step_idx % 2 == 1) ? n0 * std::exp(-static_cast<float>(step_pos) * 180.0f) * 0.035f : 0.0f;
                const float radio = (arp_s + bass + kick + hat) * cp.radio_on;
                left += radio * 0.95f + arp_s * 0.1f * cp.radio_on;
                right += radio * 0.95f - arp_s * 0.08f * cp.radio_on;
            }

            // One-shot voices.
            for (auto& v : local_voices) {
                if (v.age >= v.dur) continue;
                // Compute on matching sample age by advancing per-sample below (see second loop).
            }
            for (size_t vi = 0; vi < voices.size(); ++vi) { (void)vi; break; }

            // Mix a per-frame slice of each active voice (advance 1 sample per frame).
            // We mirror advances into `voices` outside the loop via age indices stored on first block.
            left = clampf(left, -1.0f, 1.0f);
            right = clampf(right, -1.0f, 1.0f);
            out[i * 2] = static_cast<int16_t>(left * 28000.0f);
            out[i * 2 + 1] = static_cast<int16_t>(right * 28000.0f);
        }

        // Mix one-shot voices into the block buffer (separate pass so index math is exact).
        // Re-fetch current active voices from `voices` advanced by frames below.
    }

    void render_with_oneshots(int16_t* out, int frames) {
        // Snapshot and advance one-shot voices deterministically per block.
        std::vector<Voice> active;
        {
            std::lock_guard<std::mutex> lk(mtx);
            active = voices;
        }
        for (int f = 0; f < frames; ++f) {
            float sl = 0.0f, sr = 0.0f;
            for (auto& v : active) {
                if (v.age >= v.dur) continue;
                const float t = static_cast<float>(v.age) / SR;
                const float u = static_cast<float>(v.age) / static_cast<float>(v.dur);
                float s = 0.0f;
                switch (v.kind) {
                    case SoundKind::Gunshot: {
                        const float env = std::exp(-u * 9.0f);
                        s = noise() * env * 0.85f + sin_lut(t * 110.0 * v.pitch) * std::exp(-u * 18.0f) * 0.6f;
                        break;
                    }
                    case SoundKind::RocketFire: {
                        v.filt = v.filt * 0.92f + noise() * 0.08f;
                        s = v.filt * std::sin(PI_D * u) * 2.2f + noise() * std::exp(-u * 14.0f) * 0.5f;
                        break;
                    }
                    case SoundKind::Explosion: {
                        v.filt = v.filt * (1.0f - 0.06f * std::exp(-u * 2.0f)) + noise() * (0.06f * std::exp(-u * 2.0f));
                        s = v.filt * std::exp(-u * 3.2f) * 2.6f + sin_lut(t * (48.0 - 22.0 * u)) * std::exp(-u * 5.0f) * 0.85f;
                        break;
                    }
                    case SoundKind::Crash: {
                        const float metallic = std::sin(t * 730.0) * std::sin(t * 1130.0);
                        s = (noise() * 0.6f + metallic * 0.4f) * std::exp(-u * 7.0f);
                        break;
                    }
                    case SoundKind::Pickup: {
                        const float f = (u < 0.33f) ? 660.0f : (u < 0.66f ? 880.0f : 1320.0f);
                        v.phase += (f * v.pitch) / SR;
                        s = sin_lut(v.phase) * std::sin(PI_D * u) * 0.45f;
                        break;
                    }
                    case SoundKind::MissionPass: {
                        const float f = (u < 0.25f) ? 523.25f : (u < 0.5f ? 659.25f : (u < 0.75f ? 783.99f : 1046.5f));
                        v.phase += f / SR;
                        s = (sin_lut(v.phase) + saw_lut(v.phase) * 0.35f) * std::exp(-u * 1.6f) * 0.35f;
                        break;
                    }
                    case SoundKind::MissionFail: {
                        const float f = 440.0 - 200.0 * u;
                        v.phase += f / SR;
                        s = saw_lut(v.phase) * (1.0f - u) * 0.28f;
                        break;
                    }
                    case SoundKind::SirenBlip: {
                        v.phase += (900.0 + 500.0 * std::sin(t * 40.0)) / SR;
                        s = sin_lut(v.phase) * 0.35f;
                        break;
                    }
                    case SoundKind::Horn: {
                        v.phase += 420.0 * v.pitch / SR;
                        const float sq1 = (std::fmod(v.phase, 1.0) < 0.5) ? 0.5f : -0.5f;
                        v.phase += 0.08;
                        const float sq2 = (std::fmod(v.phase * 1.25, 1.0) < 0.5) ? 0.35f : -0.35f;
                        s = (sq1 + sq2) * std::min(1.0f, (1.0f - u) * 8.0f);
                        break;
                    }
                    case SoundKind::CarDoor:
                    case SoundKind::JumpLand: {
                        s = sin_lut(t * 78.0) * std::exp(-u * 12.0f) * 0.9f + noise() * std::exp(-u * 20.0f) * 0.4f;
                        break;
                    }
                    case SoundKind::Ricochet: {
                        v.phase += (1900.0 - 1100.0 * u) / SR;
                        s = sin_lut(v.phase) * std::exp(-u * 8.0f) * 0.45f;
                        break;
                    }
                    case SoundKind::Checkpoint: {
                        v.phase += (u < 0.5f ? 784.0f : 1046.0f) / SR;
                        s = sin_lut(v.phase) * 0.4f;
                        break;
                    }
                }
                sl += s * v.gl * 0.65f;
                sr += s * v.gr * 0.65f;
                ++v.age;
            }
            float l = static_cast<float>(out[f * 2]) / 32768.0f + sl;
            float r = static_cast<float>(out[f * 2 + 1]) / 32768.0f + sr;
            out[f * 2] = static_cast<int16_t>(clampf(l, -1.0f, 1.0f) * 32760.0f);
            out[f * 2 + 1] = static_cast<int16_t>(clampf(r, -1.0f, 1.0f) * 32760.0f);
        }
        {
            std::lock_guard<std::mutex> lk(mtx);
            for (auto& v : active) v.rng = v.age; // keep tag simple
            // Commit new ages by advancing stored voices by frames.
            for (auto& v : voices) v.age += frames;
        }
    }

    static DWORD WINAPI thread_proc(LPVOID arg) {
        Impl* self = static_cast<Impl*>(arg);
        self->running_flag = true;
        for (int b = 0; b < NUM_BUFS; ++b) {
            auto* pcm = reinterpret_cast<int16_t*>(self->data[b]);
            self->mix_block(pcm, BUF_FRAMES);
            self->render_with_oneshots(pcm, BUF_FRAMES);
            self->hdrs[b].dwFlags &= ~WHDR_DONE;
            waveOutWrite(self->hwo, &self->hdrs[b], sizeof(WAVEHDR));
        }
        while (!self->stop_flag.load()) {
            for (int b = 0; b < NUM_BUFS; ++b) {
                WAVEHDR& h = self->hdrs[b];
                if ((h.dwFlags & WHDR_INQUEUE) == 0) {
                    auto* pcm = reinterpret_cast<int16_t*>(self->data[b]);
                    self->mix_block(pcm, BUF_FRAMES);
                    self->render_with_oneshots(pcm, BUF_FRAMES);
                    waveOutWrite(self->hwo, &h, sizeof(WAVEHDR));
                }
            }
            Sleep(6);
        }
        waveOutReset(self->hwo);
        self->running_flag = false;
        return 0;
    }

    void update_from_sim(const Sim& sim, float lx, float lz, float lyaw, bool in_car) {
        ContinuousParams cp;
        const float fwd_x = std::sin(lyaw), fwd_z = std::cos(lyaw);
        // Screen-right world dir is (-cos(yaw), sin(yaw)).
        const float rgt_x = -std::cos(lyaw), rgt_z = std::sin(lyaw);

        auto pan_gain = [&](float px, float pz, float range, float& out_gain, float& out_pan) {
            const float dx = px - lx, dz = pz - lz;
            const float d = std::sqrt(dx * dx + dz * dz);
            out_gain = clampf(1.0f - d / range, 0.0f, 1.0f);
            out_gain = out_gain * out_gain;
            out_pan = d > 0.5f ? clampf((dx * rgt_x + dz * rgt_z) / d, -1.0f, 1.0f) : 0.0f;
            (void)fwd_x; (void)fwd_z;
        };

        cp.rain = sim.rain * 0.8f;
        if (in_car) {
            if (const Vehicle* v = sim.find_vehicle(sim.in_vehicle_id)) {
                if (v->kind == VKind::Car) {
                    cp.engine_on = v->destroyed ? 0.0f : 1.0f;
                    const float sp = std::abs(v->speed);
                    cp.rpm = clampf(std::fmod(sp / 11.0f, 1.0f) * 0.45f + (sp / 55.0f), 0.05f, 1.0f);
                    cp.engine_load = (sp > 1.0f) ? 0.75f : 0.25f;
                    cp.skid = v->drifting ? clampf(sp / 35.0f, 0.2f, 1.0f) : 0.0f;
                }
            }
        }
        // Nearest siren & heli.
        float best_siren = 0.0f, best_pan = 0.0f;
        float best_heli = 0.0f;
        for (const auto& v : sim.vehicles) {
            if (v.kind == VKind::Car && (v.siren || v.ai == Vehicle::Ai::Police) && !v.destroyed) {
                float g, p;
                pan_gain(v.pos.x, v.pos.z, in_car ? 110.0f : 170.0f, g, p);
                if (g > best_siren) { best_siren = g; best_pan = p; }
            }
            if (v.kind == VKind::Heli && !v.destroyed) {
                float g, p;
                pan_gain(v.pos.x, v.pos.z, 260.0f, g, p);
                best_heli = std::max(best_heli, g);
            }
        }
        cp.siren_gain = best_siren;
        cp.siren_pan = best_pan;
        cp.heli_gain = best_heli;
        cp.radio_on = sim.radio_on ? 0.85f : 0.0f;

        std::lock_guard<std::mutex> lk(mtx);
        params = cp;
        for (const auto& se : sim.sounds) {
            float g, p;
            pan_gain(se.pos.x, se.pos.z, 140.0f, g, p);
            if (se.pos.y > -9990 && g < 0.01f && (se.pos - math::Vec3(lx, se.pos.y, lz)).length_sq() > 25.0f) {
                // Skip distant silent events unless close on vertical axis.
                if (g <= 0.005f) continue;
            }
            const float gl = g * (1.0f - std::max(0.0f, p)) * se.strength;
            const float gr = g * (1.0f + std::min(0.0f, p)) * se.strength;
            queue.push_back({se.kind, clampf(gl, 0, 1.2f), clampf(gr, 0, 1.2f),
                             0.85f + 0.3f * static_cast<float>((noise() * 0.5 + 0.5))});
        }
        if (queue.size() > 32) queue.erase(queue.begin(), queue.begin() + (queue.size() - 32));
    }
};

GameAudio::GameAudio() : impl_(std::make_unique<Impl>()) {}
GameAudio::~GameAudio() { stop(); }

bool GameAudio::start() {
    if (impl_->hwo) return true;
    impl_->stop_flag = false;

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = SR;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = SR * 4;

    if (waveOutOpen(&impl_->hwo, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        impl_->hwo = nullptr;
        return false;
    }

    for (int b = 0; b < NUM_BUFS; ++b) {
        impl_->data[b] = static_cast<uint8_t*>(GlobalAlloc(GPTR, BUF_FRAMES * 4));
        if (!impl_->data[b]) { stop(); return false; }
        WAVEHDR& h = impl_->hdrs[b];
        ZeroMemory(&h, sizeof(h));
        h.lpData = reinterpret_cast<LPSTR>(impl_->data[b]);
        h.dwBufferLength = BUF_FRAMES * 4;
        waveOutPrepareHeader(impl_->hwo, &h, sizeof(WAVEHDR));
    }

    impl_->thread = CreateThread(nullptr, 0, &Impl::thread_proc, impl_.get(), 0, nullptr);
    if (!impl_->thread) { stop(); return false; }
    return true;
}

void GameAudio::stop() {
    impl_->stop_flag = true;
    if (impl_->thread) {
        WaitForSingleObject(impl_->thread, 2000);
        CloseHandle(impl_->thread);
        impl_->thread = nullptr;
    }
    if (impl_->hwo) {
        waveOutReset(impl_->hwo);
        for (int b = 0; b < NUM_BUFS; ++b) {
            if (impl_->hdrs[b].lpData) waveOutUnprepareHeader(impl_->hwo, &impl_->hdrs[b], sizeof(WAVEHDR));
            if (impl_->data[b]) { GlobalFree(impl_->data[b]); impl_->data[b] = nullptr; }
        }
        waveOutClose(impl_->hwo);
        impl_->hwo = nullptr;
    }
    impl_->running_flag = false;
}

bool GameAudio::running() const { return impl_->running_flag.load(); }

void GameAudio::update(const Sim& sim, float lx, float lz, float lyaw, bool in_car) {
    if (!impl_->hwo) return;
    impl_->update_from_sim(sim, lx, lz, lyaw, in_car);
}

} // namespace gcity
} // namespace neon

#endif // _WIN32
