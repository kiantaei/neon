#include "cli.h"
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#endif
#include <filesystem>
#include "dashboard.h"

#include "ai/behavior_tree.h"
#include "ai/navigation.h"
#include "assets/asset_pipeline.h"
#include "audio/audio_engine.h"
#include "core/log.h"
#include "core/math/transform.h"
#include "core/platform/fs.h"
#include "core/platform/process.h"
#include "ecs/world.h"
#include "jobs/job_system.h"
#include "memory/allocator.h"
#include "physics/physics_world.h"
#include "render/primitives.h"
#include "render/graphics_settings.h"
#include "render/renderer.h"
#include "render/glb_io.h"
#include "render/hero_model.h"
#include "render/city_models.h"
#include "profiling/profiler.h"
#include "serialization/json.h"
#include "scene/scene.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

#ifndef NEON_ENGINE_VERSION
#define NEON_ENGINE_VERSION "0.1.0"
#endif
#ifndef NEON_CMAKE_VERSION
#define NEON_CMAKE_VERSION "unknown"
#endif

namespace neon::cli {
namespace {

std::string compiler_id() {
#if defined(__clang__)
    return "clang";
#elif defined(__GNUC__)
    return "gcc";
#elif defined(_MSC_VER)
    return "msvc";
#else
    return "unknown";
#endif
}

std::string compiler_version() {
#if defined(__clang_version__)
    return __clang_version__;
#elif defined(__GNUC__)
    return __VERSION__;
#elif defined(_MSC_VER)
    return std::to_string(_MSC_VER);
#else
    return "unknown";
#endif
}

std::string operating_system() {
#if defined(_WIN32)
    return "Windows";
#elif defined(__linux__)
    return "Linux";
#elif defined(__APPLE__)
    return "macOS";
#else
    return "unknown";
#endif
}

void print_help() {
    std::cout << "NEON Engine " << NEON_ENGINE_VERSION << "\n"
              << "Usage: neon <command> [options]\n\n"
              << "Commands:\n"
              << "  --version, -v             Print engine version\n"
              << "  doctor [--json]           Inspect toolchain and host\n"
              << "  profile --cpu [--json|--csv]  Run a measured CPU profile\n"
              << "  physics profile [--json]  Run a measured physics simulation\n"
              << "  scene create <name> [path]  Create a JSON scene\n"
              << "  scene validate [path]       Validate a JSON scene\n"
              << "  assets import <path>        Import supported assets and dependencies\n"
              << "  assets validate [path]      Validate assets or an asset directory\n"
              << "  assets cook <path>          Cook assets into NEON containers\n"
              << "  assets list                 List manifest records\n"
              << "  audio test [--play] [--output path]  Synthesize a spatial test WAV\n"
              << "  audio profile [--json]      Benchmark CPU spatial mixing\n"
              << "  ai test [--json]            Check behavior trees and A* navigation\n"
              << "  ai profile [--json]         Benchmark A* queries and crowd steering\n"
              << "  render <scene.json> [--vulkan] [--quality ultra|extra_high|preview] [--time HOUR] [--out f.png] [--width N] [--height N] [--samples N] [--json]\n"
              << "                            Ray-trace a render scene or neon.scene (CPU)\n"
              << "  model create|info|import|city-pack  Create/import models or export city GLB pack\n"
              << "  dashboard [--json]        Open the interactive editor-style dashboard\n"
              << "  test [--all]              Run the complete Catch2 suite\n"
              << "  -h, --help                Show this help\n";
}

int option_error(const std::string& message) {
    std::cerr << "neon: " << message << "\n";
    return 2;
}

int doctor(const std::vector<std::string>& args) {
    const bool json_output = args.size() == 2 && args[1] == "--json";
    if (args.size() > 2 || (args.size() == 2 && !json_output))
        return option_error("usage: neon doctor [--json]");

    const auto process = profiling::capture_process_snapshot();
    const auto memory = memory::global_memory_stats().snapshot();
    if (json_output) {
        json::Value root(json::Type::Object);
        root["engine_version"] = json::Value(NEON_ENGINE_VERSION);
        root["compiler"] = json::Value(compiler_id() + " " + compiler_version());
        root["cmake"] = json::Value(NEON_CMAKE_VERSION);
        root["os"] = json::Value(operating_system());
        root["cpu_cores"] = json::Value(static_cast<double>(process.logical_cores));
        root["cpu_load"] = json::Value(process.cpu_load);
        root["process_memory_bytes"] = json::Value(static_cast<double>(process.process_memory_bytes));
        root["total_memory_bytes"] = json::Value(static_cast<double>(process.total_memory_bytes));
        root["working_directory"] = json::Value(fs::cwd());
        root["log_level"] = json::Value(to_string(Logger::instance().level()));
        root["tracked_memory_bytes"] = json::Value(static_cast<double>(memory.current_bytes));
        root["gpu_status"] = json::Value("unavailable: no rendering backend is configured");
        std::cout << json::stringify(root, 2) << '\n';
        return 0;
    }

    std::cout << "NEON doctor\n"
              << "  Engine        : " << NEON_ENGINE_VERSION << "\n"
              << "  Compiler      : " << compiler_id() << " " << compiler_version() << "\n"
              << "  CMake         : " << NEON_CMAKE_VERSION << "\n"
              << "  OS            : " << operating_system() << "\n"
              << "  CPU cores     : " << process.logical_cores << "\n"
              << "  CPU load      : " << process.cpu_load << "\n"
              << "  Process RSS   : " << process.process_memory_bytes << " bytes\n"
              << "  Total memory  : " << process.total_memory_bytes << " bytes\n"
              << "  Working dir   : " << fs::cwd() << "\n"
              << "  Log level     : " << to_string(Logger::instance().level()) << "\n"
              << "  Tracked memory: " << memory.current_bytes << " bytes\n"
              << "  GPU           : unavailable (no rendering backend configured)\n";
    return 0;
}

void print_profile_text(const profiling::Profiler& profiler) {
    std::cout << "CPU profile (measured in this process)\n"
              << std::left << std::setw(28) << "name" << std::right
              << std::setw(8) << "count" << std::setw(14) << "total ms"
              << std::setw(14) << "average ms" << std::setw(12) << "min ms"
              << std::setw(12) << "max ms" << '\n';
    for (const auto& sample : profiler.snapshot()) {
        std::cout << std::left << std::setw(28) << sample.name << std::right
                  << std::setw(8) << sample.count << std::fixed << std::setprecision(3)
                  << std::setw(14) << sample.total_ms() << std::setw(14)
                  << sample.average_ms() << std::setw(12) << sample.min_ms()
                  << std::setw(12) << sample.max_ms() << '\n';
    }
    std::cout << "GPU profile  : unavailable (no rendering backend configured)\n";
}

int profile(const std::vector<std::string>& args) {
    if (args.size() < 2 || args[1] != "--cpu")
        return option_error("usage: neon profile --cpu [--json|--csv]");
    bool json_output = false;
    bool csv_output = false;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--json") json_output = true;
        else if (args[i] == "--csv") csv_output = true;
        else return option_error("unknown profile option '" + args[i] + "'");
    }
    if (json_output && csv_output) return option_error("choose only one of --json or --csv");

    try {
        profiling::Profiler profiler;
        std::vector<u64> output(4096, 0);
        {
            jobs::JobSystem pool(0);
            auto timer = profiler.scope("jobs.parallel_for");
            pool.parallel_for(output.size(), [&](usize index) { output[index] = index * index; });
        }
        const usize last = output.size() - 1;
        if (output.back() != static_cast<u64>(last * last))
            return option_error("CPU profile self-check failed");

        float checksum = 0.0f;
        {
            ecs::World world;
            for (u32 i = 0; i < 256; ++i) {
                const auto entity = world.create_entity();
                world.add_component<math::Transform>(
                    entity, math::Transform(math::Vec3(static_cast<float>(i), 1.0f, 2.0f)));
            }
            auto timer = profiler.scope("ecs.transform_view");
            world.view<math::Transform>([&](ecs::Entity, math::Transform& transform) {
                checksum += transform.position.x;
            });
        }
        if (checksum <= 0.0f) return option_error("CPU profile self-check failed");

        if (json_output) std::cout << profiler.to_json() << '\n';
        else if (csv_output) std::cout << profiler.to_csv();
        else print_profile_text(profiler);
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "neon: profile failed: " << exception.what() << '\n';
        return 1;
    }
}

struct AssetBatchResult {
    std::vector<assets::AssetRecord> records;
    std::vector<std::string> skipped;
    std::vector<std::string> errors;
};

bool path_within_cli(const std::string& path, const std::string& directory) {
    const std::string normalized_path = fs::normalize(path);
    std::string normalized_directory = fs::normalize(directory);
    if (normalized_path == normalized_directory) return true;
    if (normalized_directory.empty()) return false;
    if (normalized_directory.back() != '/') normalized_directory += '/';
    return normalized_path.rfind(normalized_directory, 0) == 0;
}

std::vector<std::string> collect_asset_files(const std::string& path, std::string& error) {
    const std::string absolute_path = fs::absolute(path);
    if (fs::is_file(absolute_path)) return {absolute_path};
    if (!fs::is_dir(absolute_path)) {
        error = "asset path does not exist or is not a directory: " + absolute_path;
        return {};
    }
    std::vector<std::string> files;
    std::function<void(const std::string&)> walk = [&](const std::string& directory) {
        for (const auto& name : fs::list_dir(directory, true)) {
            if (name == ".git" || name == "build" || name == "out" || name == "imported" ||
                name == "cooked" || name == "projects")
                continue;
            const std::string full = fs::join(directory, name);
            if (fs::is_dir(full)) walk(full);
            else if (fs::is_file(full)) files.push_back(full);
        }
    };
    walk(absolute_path);
    std::sort(files.begin(), files.end());
    return files;
}

bool unsupported_asset_error(const std::string& error) {
    return error.find("unsupported asset format") != std::string::npos;
}

AssetBatchResult process_asset_path(const std::string& path, const std::string& output_dir,
                                    bool cook, bool validate_only, assets::AssetLibrary& library) {
    AssetBatchResult result;
    std::string error;
    auto files = collect_asset_files(path, error);
    if (!error.empty()) {
        result.errors.push_back(error);
        return result;
    }
    const std::string input_path = fs::absolute(path);
    if (!validate_only) {
        const std::string output_path = output_dir.empty()
            ? fs::absolute(fs::join(library.root(), cook ? "cooked" : "imported"))
            : fs::absolute(output_dir);
        if (fs::is_dir(input_path) &&
            (path_within_cli(input_path, output_path) || path_within_cli(output_path, input_path))) {
            result.errors.push_back("input and output directories must be different");
            return result;
        }
        files.erase(std::remove_if(files.begin(), files.end(), [&](const std::string& file) {
                        return path_within_cli(file, output_path);
                    }),
                    files.end());
    }
    const bool single_file = fs::is_file(input_path);
    for (const auto& file : files) {
        if (validate_only) {
            const auto validation = assets::validate_asset(file);
            if (validation.valid) {
                assets::AssetRecord record;
                record.source_path = file;
                record.cooked_path = file;
                record.info = validation.info;
                const auto stat = fs::stat(file);
                record.source_mtime_ns = stat.mtime_ns;
                record.source_size_bytes = stat.size > 0 ? static_cast<u64>(stat.size) : 0;
                result.records.push_back(std::move(record));
            } else if (unsupported_asset_error(validation.error)) {
                result.skipped.push_back(file + ": " + validation.error);
            } else {
                result.errors.push_back(file + ": " + validation.error);
            }
            continue;
        }

        try {
            auto record = cook ? library.cook_file(file, output_dir)
                               : library.import_file(file, output_dir);
            result.records.push_back(std::move(record));
        } catch (const std::exception& exception) {
            if (unsupported_asset_error(exception.what()))
                result.skipped.push_back(file + ": " + exception.what());
            else
                result.errors.push_back(file + ": " + exception.what());
        }
    }
    if (single_file && result.records.empty() && result.errors.empty() && !result.skipped.empty())
        result.errors.push_back("no supported asset was processed: " + path);
    return result;
}

json::Value asset_record_cli_json(const assets::AssetRecord& record) {
    json::Value root(json::Type::Object);
    root["source"] = json::Value(record.source_path);
    root["path"] = json::Value(record.cooked_path);
    root["type"] = json::Value(assets::to_string(record.info.type));
    root["format"] = json::Value(record.info.format);
    root["info"] = assets::asset_info_to_json(record.info);
    root["source_mtime_ns"] = json::Value(std::to_string(record.source_mtime_ns));
    root["source_size_bytes"] = json::Value(std::to_string(record.source_size_bytes));
    return root;
}

json::Value string_array_json(const std::vector<std::string>& values) {
    json::Value result(json::Type::Array);
    for (const auto& value : values) result.push_back(json::Value(value));
    return result;
}

json::Value asset_batch_cli_json(const AssetBatchResult& result, const std::string& operation) {
    json::Value root(json::Type::Object);
    root["operation"] = json::Value(operation);
    root["valid"] = json::Value(result.errors.empty());
    json::Value records(json::Type::Array);
    for (const auto& record : result.records) records.push_back(asset_record_cli_json(record));
    root["assets"] = std::move(records);
    root["skipped"] = string_array_json(result.skipped);
    root["errors"] = string_array_json(result.errors);
    return root;
}

void print_asset_batch_text(const AssetBatchResult& result, const std::string& operation) {
    std::cout << "Asset " << operation << ": " << result.records.size() << " processed, "
              << result.skipped.size() << " skipped, " << result.errors.size() << " errors\n";
    for (const auto& record : result.records) {
        std::cout << "  " << assets::to_string(record.info.type)
                  << "  " << record.source_path << " -> " << record.cooked_path << '\n';
    }
    for (const auto& skipped : result.skipped) std::cout << "  skipped: " << skipped << '\n';
    for (const auto& error : result.errors) std::cerr << "neon: " << error << '\n';
}

bool load_existing_manifest(assets::AssetLibrary& library, const std::string& manifest,
                            std::string& error) {
    const std::string path = manifest.empty() ? fs::join(library.root(), "assets.manifest.json")
                                               : fs::absolute(manifest);
    if (!fs::is_file(path)) return true;
    return library.load_manifest(path, &error);
}

int assets_command(const std::vector<std::string>& args) {
    if (args.size() < 2)
        return option_error("usage: neon assets <import|validate|cook|list> [path] [options]");
    const std::string& operation = args[1];
    if (operation != "import" && operation != "validate" && operation != "cook" &&
        operation != "list")
        return option_error("unknown assets command '" + operation + "'");

    bool json_output = false;
    std::string output_dir;
    std::string manifest;
    std::vector<std::string> positional;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--json") {
            json_output = true;
        } else if (args[i] == "--output" || args[i] == "--manifest") {
            if (i + 1 >= args.size()) return option_error(args[i] + " requires a value");
            if (args[i] == "--output") output_dir = args[++i];
            else manifest = args[++i];
        } else if (!args[i].empty() && args[i][0] == '-') {
            return option_error("unknown assets option '" + args[i] + "'");
        } else {
            positional.push_back(args[i]);
        }
    }
    if (operation == "list" && !positional.empty())
        return option_error("usage: neon assets list [--manifest path] [--json]");
    if ((operation == "import" || operation == "cook") && positional.size() != 1)
        return option_error("usage: neon assets " + operation + " <path> [--output dir] [--manifest path] [--json]");
    if (operation == "validate" && positional.size() > 1)
        return option_error("usage: neon assets validate [path] [--json]");
    if ((operation == "validate" || operation == "list") && !output_dir.empty())
        return option_error("--output is only valid for import or cook");
    if (operation == "validate" && !manifest.empty())
        return option_error("--manifest is only valid for import, cook, or list");

    const std::string path = positional.empty() ? (operation == "validate" ? "assets" : ".")
                                                : positional[0];
    if (operation == "list") {
        assets::AssetLibrary library(".");
        std::string error;
        if (!load_existing_manifest(library, manifest, error)) {
            std::cerr << "neon: " << error << '\n';
            return 1;
        }
        if (json_output) {
            json::Value root(json::Type::Object);
            root["format"] = json::Value("neon.assets");
            json::Value asset_array(json::Type::Array);
            for (const auto& record : library.records()) asset_array.push_back(asset_record_cli_json(record));
            root["assets"] = std::move(asset_array);
            std::cout << json::stringify(root, 2) << '\n';
        } else {
            std::cout << "Assets: " << library.records().size() << '\n';
            for (const auto& record : library.records())
                std::cout << "  " << assets::to_string(record.info.type) << "  "
                          << record.source_path << " -> " << record.cooked_path << '\n';
        }
        return 0;
    }

    assets::AssetLibrary library(".");
    if (operation != "validate") {
        std::string error;
        if (!load_existing_manifest(library, manifest, error)) {
            std::cerr << "neon: " << error << '\n';
            return 1;
        }
    }
    const bool validate_only = operation == "validate";
    const bool cook = operation == "cook";
    auto result = process_asset_path(path, output_dir, cook, validate_only, library);
    if (!validate_only && result.errors.empty()) {
        if (!library.save_manifest(manifest)) result.errors.push_back("could not save asset manifest");
    }
    if (json_output) std::cout << json::stringify(asset_batch_cli_json(result, operation), 2) << '\n';
    else print_asset_batch_text(result, operation);
    return result.errors.empty() ? 0 : 1;
}

int audio_test_command(const std::vector<std::string>& args) {
    std::string output = "neon_audio_test.wav";
    double seconds = 1.0;
    bool play = false;
    bool json_output = false;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--json") {
            json_output = true;
        } else if (args[i] == "--play") {
            play = true;
        } else if (args[i] == "--output" || args[i] == "--seconds") {
            if (i + 1 >= args.size()) return option_error(args[i] + " requires a value");
            const std::string value = args[++i];
            if (args[i - 1] == "--output") {
                output = value;
            } else {
                errno = 0;
                char* end = nullptr;
                seconds = std::strtod(value.c_str(), &end);
                if (errno == ERANGE || end == value.c_str() || !end || *end != '\0' ||
                    !std::isfinite(seconds) || seconds <= 0.0 || seconds > 30.0)
                    return option_error("--seconds must be finite and in (0, 30]");
            }
        } else {
            return option_error("unknown audio test option '" + args[i] + "'");
        }
    }
    if (output.empty()) return option_error("--output cannot be empty");

    try {
        audio::AudioEngine engine(48000);
        audio::SoundSource source;
        source.position = math::Vec3(2.0f, 0.0f, 0.0f);
        source.frequency = 440.0f;
        source.amplitude = 0.25f;
        engine.add_source(source);
        const usize frames = static_cast<usize>(seconds * engine.sample_rate());
        if (frames == 0) return option_error("--seconds produces an empty buffer");
        auto buffer = engine.render(frames);
        const std::string output_path = fs::absolute(output);
        audio::write_wav_pcm16(output_path, buffer);
        const char* status = "CPU synthesis only; no audio device opened";
        if (play) {
#ifdef _WIN32
            const auto path = std::filesystem::path(std::u8string(output_path.begin(), output_path.end()));
            if (!PlaySoundW(path.c_str(), nullptr, SND_FILENAME | SND_SYNC | SND_NODEFAULT))
                throw std::runtime_error("Windows could not play the WAV file");
            status = "Windows playback completed";
#else
            throw std::runtime_error("--play requires Windows");
#endif
        }

        if (json_output) {
            json::Value root(json::Type::Object);
            root["operation"] = json::Value("audio.test");
            root["output"] = json::Value(output_path);
            root["sample_rate"] = json::Value(static_cast<double>(buffer.sample_rate));
            root["channels"] = json::Value(static_cast<double>(buffer.channels));
            root["frames"] = json::Value(static_cast<double>(buffer.frames));
            root["rms"] = json::Value(buffer.rms);
            root["peak"] = json::Value(buffer.peak);
            root["clipped_samples"] = json::Value(static_cast<double>(buffer.clipped_samples));
            root["mix_time_ms"] = json::Value(buffer.mix_time_ms);
            root["telemetry"] = json::parse(engine.telemetry().to_json());
            root["device_status"] = json::Value(status);
            std::cout << json::stringify(root, 2) << '\n';
        } else {
            std::cout << "Audio test WAV: " << output_path << "\n"
                      << "  Sample rate : " << buffer.sample_rate << " Hz\n"
                      << "  Frames      : " << buffer.frames << " (stereo)\n"
                      << "  RMS / peak  : " << buffer.rms << " / " << buffer.peak << "\n"
                      << "  Clipped     : " << buffer.clipped_samples << " samples\n"
                      << "  Mix time    : " << buffer.mix_time_ms << " ms\n"
                      << "  Device      : " << status << "\n";
        }
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "neon: audio test failed: " << exception.what() << '\n';
        return 1;
    }
}

int audio_profile_command(const std::vector<std::string>& args) {
    bool json_output = false;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--json") json_output = true;
        else return option_error("unknown audio profile option '" + args[i] + "'");
    }
    try {
        audio::AudioEngine engine(48000);
        const usize music_bus = engine.add_bus("music", 0.7f);
        const usize effects_bus = engine.add_bus("effects", 0.9f);
        for (u32 i = 0; i < 32; ++i) {
            audio::SoundSource source;
            source.position = math::Vec3(static_cast<float>(i % 8) * 1.5f - 5.0f,
                                         static_cast<float>(i / 8) * 0.5f,
                                         static_cast<float>(i % 3) * 2.0f);
            source.frequency = 110.0f + static_cast<float>(i) * 17.0f;
            source.amplitude = 0.08f;
            source.waveform = static_cast<audio::Waveform>(i % 4);
            source.bus_index = i % 2 == 0 ? music_bus : effects_bus;
            engine.add_source(source);
        }

        profiling::Profiler profiler;
        constexpr usize frames_per_buffer = 512;
        constexpr usize buffer_count = 120;
        {
            auto timer = profiler.scope("audio.mix");
            for (usize i = 0; i < buffer_count; ++i) {
                const auto buffer = engine.render(frames_per_buffer);
                if (!std::isfinite(buffer.peak) || !std::isfinite(buffer.rms))
                    return option_error("audio profile produced non-finite telemetry");
            }
        }
        if (json_output) {
            json::Value root(json::Type::Object);
            root["operation"] = json::Value("audio.profile");
            root["sources"] = json::Value(32.0);
            root["buffers"] = json::Value(static_cast<double>(buffer_count));
            root["frames_per_buffer"] = json::Value(static_cast<double>(frames_per_buffer));
            root["telemetry"] = json::parse(engine.telemetry().to_json());
            root["profile"] = json::parse(profiler.to_json());
            root["device_status"] = json::Value("CPU synthesis only; no audio device opened");
            std::cout << json::stringify(root, 2) << '\n';
        } else {
            const auto& telemetry = engine.telemetry();
            std::cout << "Audio profile (32 procedural sources, 120 buffers)\n"
                      << "  Buffers          : " << telemetry.buffers_rendered << "\n"
                      << "  Frames rendered  : " << telemetry.frames_rendered << "\n"
                      << "  Last mix time    : " << telemetry.last_mix_time_ms << " ms\n"
                      << "  Last RMS / peak  : " << telemetry.last_rms << " / "
                      << telemetry.last_peak << "\n"
                      << "  Clipped samples  : " << telemetry.clipped_samples << "\n"
                      << "  Device           : CPU synthesis only; no audio device opened\n\n";
            print_profile_text(profiler);
        }
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "neon: audio profile failed: " << exception.what() << '\n';
        return 1;
    }
}

int audio_command(const std::vector<std::string>& args) {
    if (args.size() < 2) return option_error("usage: neon audio <test|profile> [options]");
    if (args[1] == "test") return audio_test_command(args);
    if (args[1] == "profile") return audio_profile_command(args);
    return option_error("unknown audio command '" + args[1] + "'");
}

int ai_test_command(const std::vector<std::string>& args) {
    bool json_output = false;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--json") json_output = true;
        else return option_error("unknown ai test option '" + args[i] + "'");
    }
    try {
        ai::Blackboard blackboard;
        blackboard.set("alerted", true);
        int actions = 0;
        std::vector<ai::NodePtr> children;
        children.push_back(std::make_unique<ai::Condition>(
            [](ai::Blackboard& board) { return board.get_bool("alerted"); }));
        children.push_back(std::make_unique<ai::Action>(
            [&](ai::Blackboard&) {
                ++actions;
                return ai::NodeStatus::Success;
            }));
        ai::BehaviorTree tree(std::make_unique<ai::Sequence>(std::move(children)));
        const ai::NodeStatus behavior_status = tree.tick(blackboard);

        ai::NavigationGrid grid;
        grid.resize(7, 7);
        for (usize y = 0; y < 6; ++y) grid.set_cell(3, y, ai::NavigationCell::Blocked);
        ai::NavigationGridNavigator navigator(grid);
        const auto path = navigator.find_path(0, 3, 6, 3);
        const bool valid = behavior_status == ai::NodeStatus::Success && actions == 1 && path.found;
        if (!valid) {
            std::cerr << "neon: AI test failed: behavior or navigation check did not pass\n";
            return 1;
        }
        if (json_output) {
            json::Value root(json::Type::Object);
            root["operation"] = json::Value("ai.test");
            root["behavior_status"] = json::Value("success");
            root["actions_executed"] = json::Value(actions);
            root["path_found"] = json::Value(path.found);
            root["path_points"] = json::Value(static_cast<double>(path.points.size()));
            root["visited_nodes"] = json::Value(static_cast<double>(path.visited_nodes));
            root["scope"] = json::Value("CPU behavior trees and grid A*; no AI device or game script required");
            std::cout << json::stringify(root, 2) << '\n';
        } else {
            std::cout << "AI test passed\n"
                      << "  Behavior actions : " << actions << "\n"
                      << "  A* path          : " << path.points.size() << " points\n"
                      << "  Expanded nodes   : " << path.visited_nodes << "\n";
        }
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "neon: AI test failed: " << exception.what() << '\n';
        return 1;
    }
}

int ai_profile_command(const std::vector<std::string>& args) {
    bool json_output = false;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--json") json_output = true;
        else return option_error("unknown ai profile option '" + args[i] + "'");
    }
    try {
        ai::NavigationGrid grid;
        grid.resize(24, 24);
        for (usize y = 0; y < 23; ++y) grid.set_cell(12, y, ai::NavigationCell::Blocked);
        ai::NavigationGridNavigator navigator(grid);
        profiling::Profiler profiler;
        ai::NavigationPath last_path;
        constexpr usize query_count = 32;
        {
            auto timer = profiler.scope("ai.astar");
            for (usize i = 0; i < query_count; ++i) last_path = navigator.find_path(0, 0, 23, 23);
        }
        if (!last_path.found) return option_error("AI profile could not find its test path");

        ai::CrowdSimulator crowd(grid);
        constexpr usize agent_count = 16;
        for (usize i = 0; i < agent_count; ++i) {
            ai::CrowdAgentInput input;
            input.position = ai::grid_to_world(2 + i % 6, 2 + i / 6, grid);
            input.target = ai::grid_to_world(20, 2 + i % 6, grid);
            input.radius = 0.1f;
            input.maximum_speed = 2.0f;
            crowd.add_agent(input);
        }
        ai::CrowdSteeringSettings steering;
        steering.delta_seconds = 1.0f / 60.0f;
        constexpr usize crowd_steps = 60;
        ai::CrowdStepResult last_crowd;
        {
            auto timer = profiler.scope("ai.crowd_steering");
            for (usize i = 0; i < crowd_steps; ++i) last_crowd = crowd.step(steering);
        }
        if (json_output) {
            json::Value root(json::Type::Object);
            root["operation"] = json::Value("ai.profile");
            root["astar_queries"] = json::Value(static_cast<double>(query_count));
            root["path_found"] = json::Value(last_path.found);
            root["path_points"] = json::Value(static_cast<double>(last_path.points.size()));
            root["visited_nodes"] = json::Value(static_cast<double>(last_path.visited_nodes));
            root["crowd_agents"] = json::Value(static_cast<double>(agent_count));
            root["crowd_steps"] = json::Value(static_cast<double>(crowd_steps));
            root["collisions_avoided"] = json::Value(static_cast<double>(last_crowd.collisions_avoided));
            root["profile"] = json::parse(profiler.to_json());
            root["scope"] = json::Value("CPU navigation and steering; no AI device or game script required");
            std::cout << json::stringify(root, 2) << '\n';
        } else {
            std::cout << "AI profile (32 A* queries, 16 agents, 60 crowd steps)\n"
                      << "  Path points      : " << last_path.points.size() << "\n"
                      << "  Expanded nodes   : " << last_path.visited_nodes << "\n"
                      << "  Collisions avoided: " << last_crowd.collisions_avoided << "\n\n";
            print_profile_text(profiler);
        }
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "neon: AI profile failed: " << exception.what() << '\n';
        return 1;
    }
}

int ai_command(const std::vector<std::string>& args) {
    if (args.size() < 2) return option_error("usage: neon ai <test|profile> [--json]");
    if (args[1] == "test") return ai_test_command(args);
    if (args[1] == "profile") return ai_profile_command(args);
    return option_error("unknown ai command '" + args[1] + "'");
}

int scene_command(const std::vector<std::string>& args) {
    if (args.size() < 2)
        return option_error("usage: neon scene create <name> [path] | neon scene validate [path]");

    if (args[1] == "create") {
        bool json_output = false;
        bool force = false;
        std::vector<std::string> positional;
        for (size_t i = 2; i < args.size(); ++i) {
            if (args[i] == "--json") json_output = true;
            else if (args[i] == "--force") force = true;
            else if (!args[i].empty() && args[i][0] == '-')
                return option_error("unknown scene create option '" + args[i] + "'");
            else positional.push_back(args[i]);
        }
        if (positional.empty() || positional.size() > 2)
            return option_error("usage: neon scene create <name> [path] [--force] [--json]");
        const std::string& name = positional[0];
        const std::string path = positional.size() == 2 ? positional[1] : name + ".scene.json";
        if (fs::exists(path) && !force)
            return option_error("scene file already exists (use --force): " + path);

        scene::Scene scene_value(name);
        scene_value.create_entity("root");
        std::string error;
        if (!scene_value.save(path, &error)) {
            std::cerr << "neon: " << error << '\n';
            return 1;
        }
        if (json_output) {
            json::Value root(json::Type::Object);
            root["path"] = json::Value(path);
            root["name"] = json::Value(name);
            root["entities"] = json::Value(static_cast<double>(scene_value.entity_count()));
            root["created"] = json::Value(true);
            std::cout << json::stringify(root, 2) << '\n';
        } else {
            std::cout << "Created scene '" << name << "' at " << path << " ("
                      << scene_value.entity_count() << " entity)\n";
        }
        return 0;
    }

    if (args[1] == "validate") {
        bool json_output = false;
        std::vector<std::string> positional;
        for (size_t i = 2; i < args.size(); ++i) {
            if (args[i] == "--json") json_output = true;
            else if (!args[i].empty() && args[i][0] == '-')
                return option_error("unknown scene validate option '" + args[i] + "'");
            else positional.push_back(args[i]);
        }
        if (positional.size() > 1)
            return option_error("usage: neon scene validate [path] [--json]");
        const std::string path = positional.empty() ? "scene.json" : positional[0];
        scene::Scene scene_value;
        std::string error;
        if (!scene_value.load(path, &error)) {
            if (json_output) {
                json::Value root(json::Type::Object);
                root["path"] = json::Value(path);
                root["valid"] = json::Value(false);
                root["error"] = json::Value(error);
                std::cout << json::stringify(root, 2) << '\n';
            } else {
                std::cerr << "neon: " << error << '\n';
            }
            return 1;
        }
        std::vector<std::string> errors;
        const bool valid = scene_value.validate(&errors);
        if (json_output) {
            json::Value root(json::Type::Object);
            root["path"] = json::Value(path);
            root["name"] = json::Value(scene_value.name());
            root["entities"] = json::Value(static_cast<double>(scene_value.entity_count()));
            root["valid"] = json::Value(valid);
            json::Value error_array(json::Type::Array);
            for (const auto& message : errors) error_array.push_back(json::Value(message));
            root["errors"] = std::move(error_array);
            std::cout << json::stringify(root, 2) << '\n';
        } else if (valid) {
            std::cout << "Scene '" << scene_value.name() << "' is valid ("
                      << scene_value.entity_count() << " entities)\n";
        } else {
            for (const auto& message : errors) std::cerr << "neon: " << message << '\n';
        }
        return valid ? 0 : 1;
    }

    return option_error("unknown scene command '" + args[1] + "'");
}

int physics_profile(const std::vector<std::string>& args) {
    if (args.size() < 2 || args[1] != "profile")
        return option_error("usage: neon physics profile [--json]");
    bool json_output = false;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--json") json_output = true;
        else return option_error("unknown physics profile option '" + args[i] + "'");
    }

    try {
        profiling::Profiler profiler;
        physics::PhysicsWorld world(8);
        physics::Plane ground;
        world.add_plane(ground);
        std::vector<physics::BodyHandle> bodies;
        for (u32 i = 0; i < 64; ++i) {
            physics::SphereBody body;
            body.radius = 0.4f;
            body.position = math::Vec3(static_cast<float>(i % 8) * 1.1f,
                                       2.0f + static_cast<float>(i / 8) * 1.2f, 0.0f);
            body.restitution = 0.1f;
            bodies.push_back(world.add_body(body));
        }
        {
            auto timer = profiler.scope("physics.simulation");
            for (int step = 0; step < 120; ++step) world.step(1.0f / 60.0f);
        }
        for (const auto& handle : bodies) {
            const auto* body = world.get_body(handle);
            if (!body || !std::isfinite(body->position.x) ||
                !std::isfinite(body->position.y) || !std::isfinite(body->position.z))
                return option_error("physics simulation produced an invalid body");
        }

        if (json_output) {
            json::Value root(json::Type::Object);
            root["steps"] = json::Value(120);
            root["bodies"] = json::Value(static_cast<double>(bodies.size()));
            root["telemetry"] = json::parse(world.telemetry().to_json());
            root["profile"] = json::parse(profiler.to_json());
            std::cout << json::stringify(root, 2) << '\n';
        } else {
            const auto& telemetry = world.telemetry();
            std::cout << "Physics profile (64 spheres, 120 steps)\n"
                      << "  Frame time       : " << telemetry.frame_time_ms << " ms (last step)\n"
                      << "  Active bodies    : " << telemetry.active_bodies << "\n"
                      << "  Contact pairs    : " << telemetry.contact_pairs << "\n"
                      << "  Broadphase tests : " << telemetry.broadphase_tests << "\n"
                      << "  Narrowphase tests: " << telemetry.narrowphase_tests << "\n"
                      << "  Solver passes    : " << telemetry.solver_iterations << "\n"
                      << "  CCD checks/hits  : " << telemetry.ccd_checks << "/"
                      << telemetry.ccd_hits << "\n"
                      << "  Max penetration  : " << telemetry.max_penetration << "\n\n";
            print_profile_text(profiler);
        }
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "neon: physics profile failed: " << exception.what() << '\n';
        return 1;
    }
}

std::string shell_quote(const std::string& value) {
#ifdef _WIN32
    std::string result = "\"";
    for (char c : value) {
        if (c == '"' || c == '\\') result += '\\';
        result += c;
    }
    result += '"';
    return result;
#else
    std::string result = "'";
    for (char c : value) {
        if (c == '\'') result += "'\\''";
        else result += c;
    }
    result += '\'';
    return result;
#endif
}

int test_command(const std::vector<std::string>& args) {
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] != "--all") return option_error("usage: neon test [--all]");
    }
#ifdef _WIN32
    const std::string executable = fs::join(fs::exe_dir(), "neon_tests.exe");
#else
    const std::string executable = fs::join(fs::exe_dir(), "neon_tests");
#endif
    if (!fs::is_file(executable)) {
        std::cerr << "neon: test runner not found at " << executable
                  << "; build with NEON_BUILD_TESTS=ON\n";
        return 2;
    }
    const std::string command = shell_quote(executable) + " --reporter compact";
    const int status = std::system(command.c_str());
    if (status == -1) {
        std::cerr << "neon: could not start test runner\n";
        return 1;
    }
    if (status == 0) return 0;
#ifdef _WIN32
    return status;
#else
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 1;
#endif
}


// ---- render / model ----------------------------------------------------------
bool read_json_file(const std::string& path, json::Value& out, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "could not read " + path;
        return false;
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string text = buffer.str();
    std::string parse_error;
    out = json::parse(text, &parse_error);
    if (!parse_error.empty()) {
        error = path + ": " + parse_error;
        return false;
    }
    return true;
}

int render_command(const std::vector<std::string>& args) {
    const std::string usage =
        "usage: neon render <scene.json> [--vulkan] [--out file.png] [--width N] [--height N] "
        "[--quality ultra|extra_high|preview] [--time HOUR] [--samples N] [--shadow-rays N] [--json]";
    if (args.size() < 2) return option_error(usage);
    std::string input;
    std::string out_path;
    bool json_output = false;
    int width = -1, height = -1, samples = -1, shadow_rays = -1;
    std::string quality;
    bool vulkan = false;
    float hour = -1;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto next_int = [&](int& target) -> bool {
            if (i + 1 >= args.size()) return false;
            target = std::atoi(args[++i].c_str());
            return target > 0;
        };
        if (a == "--json") json_output = true;
        else if (a == "--vulkan") vulkan = true;
        else if (a == "--time" && i + 1 < args.size()) {
            const char* start = args[++i].c_str();
            char* end = nullptr;
            hour = std::strtof(start, &end);
            if (start == end || *end || !std::isfinite(hour) || hour < 0 || hour > 24)
                return option_error("--time expects a decimal hour from 0 to 24");
        }
        else if (a == "--out" && i + 1 < args.size()) out_path = args[++i];
        else if (a == "--width" && next_int(width)) {}
        else if (a == "--height" && next_int(height)) {}
        else if (a == "--samples" && next_int(samples)) {}
        else if (a == "--shadow-rays" && next_int(shadow_rays)) {}
        else if (a == "--quality" && i + 1 < args.size()) {
            quality = args[++i];
            bool valid = false;
            const auto preset = render::parse_graphics_preset(quality, &valid);
            if (quality == "preview") continue;
            if (!valid || (preset != render::GraphicsQualityPreset::ExtraHigh &&
                           preset != render::GraphicsQualityPreset::Ultra))
                return option_error("expected --quality ultra, extra_high or preview");
            quality = preset == render::GraphicsQualityPreset::Ultra ? "ultra" : "extra_high";
        }
        else if (!a.empty() && a[0] == '-') return option_error("unknown render option '" + a + "'");
        else if (input.empty()) input = a;
        else return option_error(usage);
    }
    if (input.empty()) return option_error(usage);
    if (out_path.empty()) {
        std::string stem = input;
        const size_t slash = stem.find_last_of("/\\");
        const size_t dot = stem.find_last_of('.');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) stem = stem.substr(0, dot);
        out_path = stem + ".png";
    }

    json::Value document;
    std::string error;
    if (!read_json_file(input, document, error)) {
        std::cerr << "neon: " << error << '\n';
        return 1;
    }
    // Resolve local assets beside the scene, retaining project-root paths for older files.
    auto& entries = document[document["format"].as_string() == "neon.scene" ? "entities" : "meshes"];
    const auto directory = std::filesystem::path(input).parent_path();
    for (usize i = 0; i < entries.size(); ++i) {
        auto& mesh = entries[i].contains("mesh") ? entries[i]["mesh"] : entries[i];
        for (const char* key : {"glb", "obj"}) {
            if (!mesh.contains(key)) continue;
            const auto path = directory / mesh[key].as_string();
            std::error_code error_code;
            if (std::filesystem::is_regular_file(path, error_code))
                mesh[key] = json::Value(path.string());
        }
    }
    render::RenderScene scene;
    if (document["format"].as_string() == "neon.scene") {
        if (!render::render_scene_from_document(document, scene, &error)) {
            std::cerr << "neon: " << error << '\n';
            return 1;
        }
    } else if (!render::load_render_scene(document, scene, &error)) {
        std::cerr << "neon: " << error << '\n';
        return 1;
    }
    if (hour >= 0) scene.settings.time_of_day = hour;
    if (quality == "extra_high" || quality == "ultra") {
        render::GraphicsSettings::for_preset(render::parse_graphics_preset(quality)).apply_to(scene.settings);
    } else if (quality == "preview") {
        scene.settings.width = 1280;
        scene.settings.height = 720;
        scene.settings.samples_per_pixel = 4;
    }
    if (width > 0) scene.settings.width = static_cast<u32>(width);
    if (height > 0) scene.settings.height = static_cast<u32>(height);
    if (samples > 0) scene.settings.samples_per_pixel = static_cast<u32>(samples);
    if (shadow_rays > 0) scene.settings.shadow_rays_per_light = static_cast<u32>(shadow_rays);

    render::Renderer renderer;
    render::Framebuffer frame;
    try {
        frame = vulkan ? renderer.render_vulkan(scene) : renderer.render(scene);
    } catch (const std::exception& ex) {
        std::cerr << "neon: " << ex.what() << '\n';
        return 1;
    }
    if (!renderer.write_png(frame, out_path, &error)) {
        std::cerr << "neon: " << error << '\n';
        return 1;
    }
    const auto& t = renderer.telemetry();
    if (json_output) {
        json::Value root(json::Type::Object);
        root["operation"] = json::Value("render");
        root["input"] = json::Value(input);
        root["output"] = json::Value(out_path);
        root["width"] = json::Value(static_cast<double>(scene.settings.width));
        if (!quality.empty()) root["quality"] = json::Value(quality);
        root["height"] = json::Value(static_cast<double>(scene.settings.height));
        root["meshes"] = json::Value(static_cast<double>(t.meshes));
        root["triangles"] = json::Value(static_cast<double>(t.triangles));
        root["lights"] = json::Value(static_cast<double>(t.lights));
        root["primary_rays"] = json::Value(static_cast<double>(t.primary_rays));
        root["ray_triangle_tests"] = json::Value(static_cast<double>(t.ray_triangle_tests));
        root["indirect_diffuse"] = json::Value(scene.settings.indirect_diffuse);
        root["samples_per_pixel"] = json::Value(static_cast<double>(scene.settings.samples_per_pixel));
        if (scene.settings.time_of_day >= 0)
            root["time_of_day"] = json::Value(static_cast<double>(scene.settings.time_of_day));
        root["bounce_rays"] = json::Value(static_cast<double>(t.bounce_rays));
        root["bvh_nodes"] = json::Value(static_cast<double>(t.bvh_nodes));
        root["shadow_rays"] = json::Value(static_cast<double>(t.shadow_rays));
        root["render_time_ms"] = json::Value(t.render_time_ms);
        root["backend"] = json::Value(t.backend);
        root["gpu_status"] = json::Value(t.gpu_backend_status);
        std::cout << json::stringify(root, 2) << '\n';
    } else {
        std::cout << "Rendered " << out_path << " (" << scene.settings.width << "x"
                  << scene.settings.height << ", " << t.triangles << " triangles, "
                  << t.render_time_ms << " ms, " << t.backend << ")\n";
    }
    return 0;
}

int model_command(const std::vector<std::string>& args) {
    const std::string usage =
        "usage: neon model create <shape|interceptor|runner> <out.obj|out.glb> [--size S] [--height H] "
        "[--segments N] [--rings N] [--seed N] [--style hills|mountains|dunes|islands] [--json]\n"
        "       neon model info <file.obj|file.glb> [--json]\n"
        "       neon model import <source.obj|source.glb> <dest.obj|dest.glb> [--json]\n"
        "       neon model city-pack <out-dir> [--json]";
    if (args.size() < 2) return option_error(usage);
    const std::string& op = args[1];
    bool json_output = false;
    std::vector<std::string> positional;
    render::PrimitiveParams params;
    for (size_t i = 2; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto value = [&]() -> std::string { return i + 1 < args.size() ? args[++i] : std::string(); };
        if (a == "--json") json_output = true;
        else if (a == "--size") params.size = static_cast<f32>(std::atof(value().c_str()));
        else if (a == "--height") params.height = static_cast<f32>(std::atof(value().c_str()));
        else if (a == "--segments") params.segments = static_cast<u32>(std::max(3, std::atoi(value().c_str())));
        else if (a == "--rings") params.rings = static_cast<u32>(std::max(2, std::atoi(value().c_str())));
        else if (a == "--seed") params.seed = static_cast<u32>(std::max(0, std::atoi(value().c_str())));
        else if (a == "--style") {
            const std::string style = value();
            if (style == "mountains") params.terrain_style = render::TerrainStyle::Mountains;
            else if (style == "dunes") params.terrain_style = render::TerrainStyle::Dunes;
            else if (style == "islands") params.terrain_style = render::TerrainStyle::Islands;
            else params.terrain_style = render::TerrainStyle::Hills;
        }
        else if (!a.empty() && a[0] == '-') return option_error("unknown model option '" + a + "'");
        else positional.push_back(a);
    }

    std::string error;
    auto is_glb = [](const std::string& p) {
        const std::string ext = fs::ext(p);
        return ext == ".glb" || ext == ".GLB";
    };

    if (op == "city-pack") {
        if (positional.size() != 1) return option_error(usage);
        const std::vector<std::string> written = render::export_city_model_library(positional[0], &error);
        if (written.empty()) {
            std::cerr << "neon: " << (error.empty() ? "city model export failed" : error) << '\n';
            return 1;
        }
        if (json_output) {
            json::Value root(json::Type::Object);
            root["ok"] = json::Value(true);
            root["directory"] = json::Value(positional[0]);
            root["count"] = json::Value(static_cast<int64_t>(written.size()));
            root["files"] = json::Value(json::Type::Array);
            for (const auto& f : written) root["files"].push_back(json::Value(f));
            std::cout << json::stringify(root, 2) << '\n';
        } else {
            std::cout << "Exported " << written.size() << " city GLB models to " << positional[0] << '\n';
            for (const auto& f : written) std::cout << "  " << f << '\n';
        }
        return 0;
    }

    if (op == "create") {
        if (positional.size() != 2) return option_error(usage);
        const std::string& shape = positional[0];
        const std::string& output = positional[1];
        if (shape == "interceptor" || shape == "runner" || is_glb(output)) {
            render::GlbDocument doc = shape == "runner" ? render::create_runner_character()
                                                        : render::create_interceptor_car();
            render::Mesh mesh;
            if (shape != "interceptor" && shape != "runner") {
                if (!render::create_model_by_name(shape, params, mesh, &error)) {
                    std::cerr << "neon: " << error << '\n';
                    return 1;
                }
                doc = render::GlbDocument{};
                doc.generator = "NEON Engine Model Generator";
                doc.meshes.push_back(render::GlbMesh{mesh, render::Material{}, shape});
                doc.vertex_count = static_cast<u32>(mesh.vertices.size());
                doc.triangle_count = static_cast<u32>(mesh.indices.size() / 3);
                doc.mesh_count = 1;
                doc.has_bounds = true;
                doc.bounds_min = doc.bounds_max = mesh.vertices.front().position;
                for (const auto& v : mesh.vertices) {
                    doc.bounds_min = math::Vec3(std::min(doc.bounds_min.x, v.position.x),
                                                std::min(doc.bounds_min.y, v.position.y),
                                                std::min(doc.bounds_min.z, v.position.z));
                    doc.bounds_max = math::Vec3(std::max(doc.bounds_max.x, v.position.x),
                                                std::max(doc.bounds_max.y, v.position.y),
                                                std::max(doc.bounds_max.z, v.position.z));
                }
            }
            if (is_glb(output)) {
                if (!render::save_glb_file(doc, output, &error)) {
                    std::cerr << "neon: " << error << '\n';
                    return 1;
                }
            } else {
                render::Mesh merged;
                for (const auto& m : doc.meshes) {
                    const u32 base = static_cast<u32>(merged.vertices.size());
                    for (const auto& v : m.mesh.vertices) merged.vertices.push_back(v);
                    for (u32 idx : m.mesh.indices) merged.indices.push_back(base + idx);
                }
                if (!render::save_obj_mesh(merged, output, &error)) {
                    std::cerr << "neon: " << error << '\n';
                    return 1;
                }
            }
            if (json_output) {
                json::Value root(json::Type::Object);
                root["operation"] = json::Value("model.create");
                root["shape"] = json::Value(shape);
                root["output"] = json::Value(output);
                root["vertices"] = json::Value(static_cast<double>(doc.vertex_count));
                root["triangles"] = json::Value(static_cast<double>(doc.triangle_count));
                root["submeshes"] = json::Value(static_cast<double>(doc.meshes.size()));
                std::cout << json::stringify(root, 2) << '\n';
            } else {
                std::cout << "Created " << output << " (" << doc.triangle_count
                          << " triangles, " << doc.meshes.size() << " submeshes)\n";
            }
            return 0;
        }
        render::Mesh mesh;
        if (!render::create_model_by_name(shape, params, mesh, &error)) {
            std::cerr << "neon: " << error << '\n';
            return 1;
        }
        if (!render::save_obj_mesh(mesh, positional[1], &error)) {
            std::cerr << "neon: " << error << '\n';
            return 1;
        }
        if (json_output) {
            json::Value root(json::Type::Object);
            root["operation"] = json::Value("model.create");
            root["shape"] = json::Value(shape);
            root["output"] = json::Value(positional[1]);
            root["vertices"] = json::Value(static_cast<double>(mesh.vertices.size()));
            root["triangles"] = json::Value(static_cast<double>(mesh.indices.size() / 3));
            std::cout << json::stringify(root, 2) << '\n';
        } else {
            std::cout << "Created " << positional[1] << " (" << mesh.indices.size() / 3 << " triangles)\n";
        }
        return 0;
    }

    if (op == "info" || op == "import") {
        if ((op == "info" && positional.size() != 1) || (op == "import" && positional.size() != 2))
            return option_error(usage);
        const bool glb_source = is_glb(positional[0]);
        render::Mesh mesh;
        render::GlbDocument doc;
        math::Vec3 lo(0, 0, 0), hi(0, 0, 0);
        u32 vertex_count = 0, triangle_count = 0;
        if (glb_source) {
            if (!render::load_glb_file(positional[0], doc, &error)) {
                std::cerr << "neon: " << error << '\n';
                return 1;
            }
            if (doc.meshes.empty()) {
                std::cerr << "neon: model has no triangles\n";
                return 1;
            }
            lo = doc.bounds_min; hi = doc.bounds_max;
            vertex_count = doc.vertex_count; triangle_count = doc.triangle_count;
            for (const auto& m : doc.meshes) {
                const u32 base = static_cast<u32>(mesh.vertices.size());
                for (const auto& v : m.mesh.vertices) mesh.vertices.push_back(v);
                for (u32 idx : m.mesh.indices) mesh.indices.push_back(base + idx);
            }
        } else {
            if (!render::load_obj_mesh(positional[0], mesh, &error)) {
                std::cerr << "neon: " << error << '\n';
                return 1;
            }
            if (mesh.indices.empty() || mesh.indices.size() % 3 != 0) {
                std::cerr << "neon: model has no triangles\n";
                return 1;
            }
            lo = hi = mesh.vertices.front().position;
            for (const auto& v : mesh.vertices) {
                lo = math::Vec3{std::min(lo.x, v.position.x), std::min(lo.y, v.position.y), std::min(lo.z, v.position.z)};
                hi = math::Vec3{std::max(hi.x, v.position.x), std::max(hi.y, v.position.y), std::max(hi.z, v.position.z)};
            }
            vertex_count = static_cast<u32>(mesh.vertices.size());
            triangle_count = static_cast<u32>(mesh.indices.size() / 3);
        }
        if (op == "import") {
            if (is_glb(positional[1])) {
                render::GlbDocument out_doc;
                out_doc.generator = "NEON Engine GLB Import";
                out_doc.meshes.push_back(render::GlbMesh{mesh, render::Material{}, fs::stem(positional[0])});
                out_doc.vertex_count = vertex_count;
                out_doc.triangle_count = triangle_count;
                out_doc.mesh_count = 1;
                out_doc.has_bounds = true;
                out_doc.bounds_min = lo; out_doc.bounds_max = hi;
                if (!render::save_glb_file(out_doc, positional[1], &error)) {
                    std::cerr << "neon: " << error << '\n';
                    return 1;
                }
            } else {
                if (!render::save_obj_mesh(mesh, positional[1], &error)) {
                    std::cerr << "neon: " << error << '\n';
                    return 1;
                }
            }
        }
        if (json_output) {
            json::Value root(json::Type::Object);
            root["operation"] = json::Value("model." + op);
            root["source"] = json::Value(positional[0]);
            if (op == "import") root["output"] = json::Value(positional[1]);
            root["vertices"] = json::Value(static_cast<double>(vertex_count));
            root["triangles"] = json::Value(static_cast<double>(triangle_count));
            if (glb_source) root["submeshes"] = json::Value(static_cast<double>(doc.meshes.size()));
            json::Value bmin(json::Type::Array), bmax(json::Type::Array);
            for (int k = 0; k < 3; ++k) {
                bmin.push_back(json::Value(static_cast<double>(lo[k])));
                bmax.push_back(json::Value(static_cast<double>(hi[k])));
            }
            root["bounds_min"] = bmin;
            root["bounds_max"] = bmax;
            std::cout << json::stringify(root, 2) << '\n';
        } else {
            std::cout << (op == "info" ? "Model " : "Imported ") << positional[0] << ": "
                      << vertex_count << " vertices, " << triangle_count << " triangles"
                      << (glb_source ? " (" + std::to_string(doc.meshes.size()) + " GLB submeshes)" : "") << '\n';
        }
        return 0;
    }
    return option_error(usage);
}


} // namespace

int run(const std::vector<std::string>& args) {
    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
        print_help();
        return 0;
    }
    const std::string& command = args[0];
    if (command == "--version" || command == "-v") {
        if (args.size() != 1) return option_error("usage: neon --version");
        std::cout << "NEON Engine " << NEON_ENGINE_VERSION << '\n';
        return 0;
    }
    if (command == "doctor") return doctor(args);
    if (command == "profile") return profile(args);
    if (command == "physics") return physics_profile(args);
    if (command == "scene") return scene_command(args);
    if (command == "assets") return assets_command(args);
    if (command == "audio") return audio_command(args);
    if (command == "ai") return ai_command(args);
    if (command == "dashboard") return dashboard_command(args);
    if (command == "test") return test_command(args);
    if (command == "render") return render_command(args);
    if (command == "model") return model_command(args);

    std::cerr << "neon: unknown command '" << command << "'\n";
    return 1;
}

} // namespace neon::cli
