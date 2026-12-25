// =============================================================================
// NEON: GRAND CITY - procedural Win32 audio mixer (waveOut, double buffered)
// =============================================================================
#pragma once
#ifdef _WIN32

#include <memory>

namespace neon {
namespace gcity {

class Sim;

class GameAudio {
public:
    GameAudio();
    ~GameAudio();
    GameAudio(const GameAudio&) = delete;
    GameAudio& operator=(const GameAudio&) = delete;

    bool start();
    void stop();
    bool running() const;

    // Push continuous state + consume sim.sounds for this rendered frame.
    void update(const Sim& sim, float listener_x, float listener_z, float listener_yaw, bool in_car);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gcity
} // namespace neon

#endif // _WIN32
