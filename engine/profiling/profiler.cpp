#include "profiling/profiler.h"

#include "core/platform/process.h"
#include "core/platform/time.h"
#include "serialization/json.h"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <utility>

namespace neon {
namespace profiling {
namespace {

json::Value unsigned_number(u64 value) {
    return json::Value(static_cast<double>(value));
}

json::Value signed_number(i64 value) {
    return json::Value(static_cast<double>(value));
}

std::string csv_escape(const std::string& value) {
    if (value.find_first_of(",\"\n\r") == std::string::npos) return value;
    std::string result = "\"";
    for (char c : value) {
        if (c == '"') result += "\"\"";
        else result += c;
    }
    result += '"';
    return result;
}

} // namespace

void Profiler::record(const std::string& name, i64 elapsed_ns) {
    const i64 duration = std::max<i64>(elapsed_ns, 0);
    std::scoped_lock lock(mutex_);
    auto& entry = entries_[name.empty() ? "unnamed" : name];
    if (entry.count == 0) {
        entry.min_ns = duration;
        entry.max_ns = duration;
    } else {
        entry.min_ns = std::min(entry.min_ns, duration);
        entry.max_ns = std::max(entry.max_ns, duration);
    }
    ++entry.count;
    entry.total_ns += duration;
    entry.last_ns = duration;
}

void Profiler::reset() {
    std::scoped_lock lock(mutex_);
    entries_.clear();
}

std::vector<Sample> Profiler::snapshot() const {
    std::scoped_lock lock(mutex_);
    std::vector<Sample> result;
    result.reserve(entries_.size());
    for (const auto& item : entries_) {
        const auto& entry = item.second;
        result.push_back(Sample{item.first, entry.count, entry.total_ns, entry.min_ns,
                                entry.max_ns, entry.last_ns});
    }
    return result;
}

std::string Profiler::to_json() const {
    const auto samples = snapshot();
    json::Value root(json::Type::Object);
    json::Value process(json::Type::Object);
    const ProcessSnapshot process_snapshot = capture_process_snapshot();
    process["pid"] = signed_number(process_snapshot.pid);
    process["logical_cores"] = unsigned_number(process_snapshot.logical_cores);
    process["cpu_load"] = json::Value(process_snapshot.cpu_load);
    process["process_memory_bytes"] = unsigned_number(process_snapshot.process_memory_bytes);
    process["total_memory_bytes"] = unsigned_number(process_snapshot.total_memory_bytes);
    process["timestamp_ns"] = signed_number(process_snapshot.timestamp_ns);
    root["process"] = std::move(process);

    json::Value sample_array(json::Type::Array);
    for (const auto& sample : samples) {
        json::Value item(json::Type::Object);
        item["name"] = json::Value(sample.name);
        item["count"] = unsigned_number(sample.count);
        item["total_ms"] = json::Value(sample.total_ms());
        item["average_ms"] = json::Value(sample.average_ms());
        item["min_ms"] = json::Value(sample.min_ms());
        item["max_ms"] = json::Value(sample.max_ms());
        item["last_ms"] = json::Value(sample.last_ms());
        sample_array.push_back(std::move(item));
    }
    root["cpu_samples"] = std::move(sample_array);
    root["gpu_status"] = json::Value("unavailable: no GPU backend is active");
    return json::stringify(root, 2);
}

std::string Profiler::to_csv() const {
    std::ostringstream output;
    output << "name,count,total_ms,average_ms,min_ms,max_ms,last_ms\n";
    output << std::fixed << std::setprecision(6);
    for (const auto& sample : snapshot()) {
        output << csv_escape(sample.name) << ',' << sample.count << ','
               << sample.total_ms() << ',' << sample.average_ms() << ','
               << sample.min_ms() << ',' << sample.max_ms() << ','
               << sample.last_ms() << '\n';
    }
    return output.str();
}

ScopeTimer Profiler::scope(const std::string& name) {
    return ScopeTimer(*this, name);
}

ScopeTimer::ScopeTimer(Profiler& profiler, std::string name)
    : profiler_(&profiler), name_(std::move(name)), start_ns_(time::monotonic_ns()), active_(true) {}

ScopeTimer::~ScopeTimer() {
    stop();
}

ScopeTimer::ScopeTimer(ScopeTimer&& other) noexcept
    : profiler_(std::exchange(other.profiler_, nullptr)),
      name_(std::move(other.name_)), start_ns_(other.start_ns_), active_(other.active_) {
    other.active_ = false;
}

ScopeTimer& ScopeTimer::operator=(ScopeTimer&& other) noexcept {
    if (this == &other) return *this;
    stop();
    profiler_ = std::exchange(other.profiler_, nullptr);
    name_ = std::move(other.name_);
    start_ns_ = other.start_ns_;
    active_ = other.active_;
    other.active_ = false;
    return *this;
}

void ScopeTimer::stop() {
    if (!active_ || !profiler_) return;
    const i64 elapsed = time::monotonic_ns() - start_ns_;
    profiler_->record(name_, elapsed);
    active_ = false;
    profiler_ = nullptr;
}

ProcessSnapshot capture_process_snapshot() {
    ProcessSnapshot result;
    result.pid = process::pid();
    result.logical_cores = process::hw_concurrency();
    result.cpu_load = process::cpu_load();
    result.process_memory_bytes = process::process_memory_usage_bytes();
    result.total_memory_bytes = process::total_physical_memory_bytes();
    result.timestamp_ns = time::now_ns();
    return result;
}

void FrameProfiler::push(const FrameSample& sample) {
    ring_[write_] = sample;
    last_ = sample;
    write_ = (write_ + 1) % kCapacity;
    if (count_ < kCapacity) ++count_;
}

void FrameProfiler::clear() {
    write_ = 0;
    count_ = 0;
    last_ = {};
}

FrameBudgetSummary FrameProfiler::summarize() const {
    FrameBudgetSummary s;
    s.sample_count = count_;
    if (count_ == 0) return s;

    std::vector<f32> totals;
    totals.reserve(count_);
    double sum_tot = 0, sum_phy = 0, sum_ai = 0, sum_aud = 0, sum_ren = 0, sum_scr = 0;
    for (usize i = 0; i < count_; ++i) {
        const FrameSample& f = ring_[i];
        totals.push_back(f.total_ms);
        sum_tot += f.total_ms;
        sum_phy += f.physics_ms;
        sum_ai += f.ai_ms;
        sum_aud += f.audio_ms;
        sum_ren += f.render_ms;
        sum_scr += f.script_ms;
    }
    std::sort(totals.begin(), totals.end());
    const double inv = 1.0 / static_cast<double>(count_);
    s.avg_total_ms = static_cast<f32>(sum_tot * inv);
    s.avg_physics_ms = static_cast<f32>(sum_phy * inv);
    s.avg_ai_ms = static_cast<f32>(sum_ai * inv);
    s.avg_audio_ms = static_cast<f32>(sum_aud * inv);
    s.avg_render_ms = static_cast<f32>(sum_ren * inv);
    s.avg_script_ms = static_cast<f32>(sum_scr * inv);
    const usize p95_idx = std::min(count_ - 1, static_cast<usize>((count_ * 95) / 100));
    const usize p99_idx = std::min(count_ - 1, static_cast<usize>((count_ * 99) / 100));
    s.p95_total_ms = totals[p95_idx];
    s.p99_total_ms = totals[p99_idx];
    s.fps = s.avg_total_ms > 1e-4f ? (1000.0f / s.avg_total_ms) : 0.0f;
    s.last_draw_calls = last_.draw_calls;
    s.last_instanced_draws = last_.instanced_draws;
    s.last_triangles = last_.triangles;
    s.last_render_scale = last_.render_scale;
    s.process_memory_bytes = last_.process_memory_bytes;
    s.total_memory_bytes = last_.total_memory_bytes;
    s.over_60fps_budget = s.p95_total_ms > 16.67f;
    return s;
}

std::vector<std::string> FrameProfiler::format_overlay_lines() const {
    const FrameBudgetSummary s = summarize();
    std::vector<std::string> lines;
    if (s.sample_count == 0) {
        lines.push_back("PROFILER: NO SAMPLES");
        return lines;
    }
    std::ostringstream l0, l1, l2, l3;
    l0 << std::fixed << std::setprecision(1)
       << "FPS " << s.fps << "  AVG " << s.avg_total_ms << "MS  P95 " << s.p95_total_ms << "MS";
    l1 << std::fixed << std::setprecision(2)
       << "PHY " << s.avg_physics_ms << "  AI " << s.avg_ai_ms
       << "  AUD " << s.avg_audio_ms << "  REN " << s.avg_render_ms
       << "  SCR " << s.avg_script_ms;
    l2 << "DRAWS " << s.last_draw_calls << "  INST " << s.last_instanced_draws
       << "  TRIS " << s.last_triangles
       << "  SCALE " << static_cast<int>(s.last_render_scale * 100.0f + 0.5f) << "%";
    const double proc_mb = static_cast<double>(s.process_memory_bytes) / (1024.0 * 1024.0);
    const double tot_gb = static_cast<double>(s.total_memory_bytes) / (1024.0 * 1024.0 * 1024.0);
    l3 << std::fixed << std::setprecision(1) << "RAM " << proc_mb << " MB";
    if (tot_gb > 0.01) l3 << " / " << tot_gb << " GB";
    lines.push_back(l0.str());
    lines.push_back(l1.str());
    lines.push_back(l2.str());
    lines.push_back(l3.str());
    return lines;
}

std::string FrameProfiler::to_json() const {
    const FrameBudgetSummary s = summarize();
    json::Value root(json::Type::Object);
    root["sample_count"] = unsigned_number(s.sample_count);
    root["fps"] = json::Value(static_cast<double>(s.fps));
    root["avg_total_ms"] = json::Value(static_cast<double>(s.avg_total_ms));
    root["p95_total_ms"] = json::Value(static_cast<double>(s.p95_total_ms));
    root["p99_total_ms"] = json::Value(static_cast<double>(s.p99_total_ms));
    root["physics_ms"] = json::Value(static_cast<double>(s.avg_physics_ms));
    root["ai_ms"] = json::Value(static_cast<double>(s.avg_ai_ms));
    root["audio_ms"] = json::Value(static_cast<double>(s.avg_audio_ms));
    root["render_ms"] = json::Value(static_cast<double>(s.avg_render_ms));
    root["script_ms"] = json::Value(static_cast<double>(s.avg_script_ms));
    root["draw_calls"] = unsigned_number(s.last_draw_calls);
    root["instanced_draws"] = unsigned_number(s.last_instanced_draws);
    root["triangles"] = unsigned_number(s.last_triangles);
    root["render_scale"] = json::Value(static_cast<double>(s.last_render_scale));
    root["process_memory_bytes"] = unsigned_number(s.process_memory_bytes);
    root["total_memory_bytes"] = unsigned_number(s.total_memory_bytes);
    root["over_60fps_budget"] = json::Value(s.over_60fps_budget);
    return json::stringify(root, 2);
}

} // namespace profiling
} // namespace neon
