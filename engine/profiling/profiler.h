// =============================================================================
// NEON Engine - CPU profiling and structured telemetry
// =============================================================================
#pragma once

#include "core/types.h"

#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace neon {
namespace profiling {

struct Sample {
    std::string name;
    u64 count = 0;
    i64 total_ns = 0;
    i64 min_ns = 0;
    i64 max_ns = 0;
    i64 last_ns = 0;

    double average_ms() const {
        return count == 0 ? 0.0 : static_cast<double>(total_ns) / static_cast<double>(count) / 1e6;
    }
    double total_ms() const { return static_cast<double>(total_ns) / 1e6; }
    double min_ms() const { return static_cast<double>(min_ns) / 1e6; }
    double max_ms() const { return static_cast<double>(max_ns) / 1e6; }
    double last_ms() const { return static_cast<double>(last_ns) / 1e6; }
};

struct ProcessSnapshot {
    i64 pid = 0;
    u32 logical_cores = 0;
    double cpu_load = 0.0;
    u64 process_memory_bytes = 0;
    u64 total_memory_bytes = 0;
    i64 timestamp_ns = 0;
};

class ScopeTimer;

class Profiler {
public:
    void record(const std::string& name, i64 elapsed_ns);
    void reset();
    std::vector<Sample> snapshot() const;
    std::string to_json() const;
    std::string to_csv() const;
    ScopeTimer scope(const std::string& name);

private:
    struct Entry {
        u64 count = 0;
        i64 total_ns = 0;
        i64 min_ns = 0;
        i64 max_ns = 0;
        i64 last_ns = 0;
    };
    mutable std::mutex mutex_;
    std::map<std::string, Entry> entries_;
};

// RAII timer. Moving a scope transfers ownership of the recording.
class ScopeTimer {
public:
    ScopeTimer(Profiler& profiler, std::string name);
    ~ScopeTimer();
    ScopeTimer(const ScopeTimer&) = delete;
    ScopeTimer& operator=(const ScopeTimer&) = delete;
    ScopeTimer(ScopeTimer&& other) noexcept;
    ScopeTimer& operator=(ScopeTimer&& other) noexcept;
    void stop();

private:
    Profiler* profiler_ = nullptr;
    std::string name_;
    i64 start_ns_ = 0;
    bool active_ = false;
};

ProcessSnapshot capture_process_snapshot();

// Compact per-frame telemetry for the in-game overlay and IDE profiler panel.
struct FrameSample {
    f32 total_ms = 0.0f;
    f32 physics_ms = 0.0f;
    f32 ai_ms = 0.0f;
    f32 audio_ms = 0.0f;
    f32 render_ms = 0.0f;
    f32 script_ms = 0.0f;
    u32 draw_calls = 0;
    u32 instanced_draws = 0;
    u32 triangles = 0;
    f32 render_scale = 1.0f;
    u64 process_memory_bytes = 0;
    u64 total_memory_bytes = 0;
};

struct FrameBudgetSummary {
    usize sample_count = 0;
    f32 fps = 0.0f;
    f32 avg_total_ms = 0.0f;
    f32 p95_total_ms = 0.0f;
    f32 p99_total_ms = 0.0f;
    f32 avg_physics_ms = 0.0f;
    f32 avg_ai_ms = 0.0f;
    f32 avg_audio_ms = 0.0f;
    f32 avg_render_ms = 0.0f;
    f32 avg_script_ms = 0.0f;
    u32 last_draw_calls = 0;
    u32 last_instanced_draws = 0;
    u32 last_triangles = 0;
    f32 last_render_scale = 1.0f;
    u64 process_memory_bytes = 0;
    u64 total_memory_bytes = 0;
    bool over_60fps_budget = false;
};

class FrameProfiler {
public:
    static constexpr usize kCapacity = 120;

    void push(const FrameSample& sample);
    void clear();
    usize size() const { return count_; }
    const FrameSample& latest() const { return last_; }
    FrameBudgetSummary summarize() const;
    std::vector<std::string> format_overlay_lines() const;
    std::string to_json() const;

private:
    FrameSample ring_[kCapacity]{};
    usize write_ = 0;
    usize count_ = 0;
    FrameSample last_{};
};

} // namespace profiling
} // namespace neon
