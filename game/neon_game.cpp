// =============================================================================
// NEON: NIGHT RUN - gameplay simulation implementation
// =============================================================================
#include "game/neon_game.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace neon {
namespace game {
namespace {

constexpr f32 PI = 3.14159265358979323846f;
constexpr f32 GRAVITY = 22.0f;

f32 wrap_angle(f32 a) {
    while (a > PI) a -= 2 * PI;
    while (a < -PI) a += 2 * PI;
    return a;
}
f32 clamp(f32 v, f32 lo, f32 hi) { return std::max(lo, std::min(hi, v)); }
f32 lerp(f32 a, f32 b, f32 t) { return a + (b - a) * t; }

struct Rng {
    u32 state = 0x4E454F4Eu;
    u32 next() {
        state = state * 1664525u + 1013904223u;
        return state;
    }
    f32 unit() { return static_cast<f32>(next()) / 4294967296.0f; }
    f32 range(f32 lo, f32 hi) { return lo + (hi - lo) * unit(); }
};

math::Vec3 forward_from_yaw(f32 yaw) { return math::Vec3(std::sin(yaw), 0.0f, std::cos(yaw)); }
math::Vec3 right_from_yaw(f32 yaw) { return math::Vec3(std::cos(yaw), 0.0f, -std::sin(yaw)); }

} // namespace

Game::Game() {
    build_city();
    build_navigation();
    build_streaming_chunks();
    reset();
}

void Game::build_city() {
    buildings_.clear();
    Rng rng;
    const f32 block_half = CELL_SIZE * 0.5f - ROAD_HALF - 2.4f;
    for (int bx = -3; bx < 3; ++bx) {
        for (int bz = -3; bz < 3; ++bz) {
            const f32 cx = (bx + 0.5f) * CELL_SIZE;
            const f32 cz = (bz + 0.5f) * CELL_SIZE;
            // Central plaza: leave one block open for the monument.
            if (bx == -1 && bz == -1) continue;
            const int split = static_cast<int>(rng.next() % 3);
            if (split == 0) {
                const f32 h = rng.range(9.0f, 34.0f);
                buildings_.push_back(Building{
                    math::Vec3(cx, 0, cz), math::Vec3(block_half, h, block_half),
                    math::Vec3(rng.range(0.16f, 0.30f), rng.range(0.19f, 0.34f), rng.range(0.25f, 0.46f)),
                    rng.next() % 4, rng.next()});
            } else {
                // Two towers per block subdivided along X or Z.
                const bool along_x = split == 1;
                for (int s = -1; s <= 1; s += 2) {
                    const f32 offset = block_half * 0.5f + 0.5f;
                    const f32 hx = along_x ? block_half * 0.5f - 0.5f : block_half;
                    const f32 hz = along_x ? block_half : block_half * 0.5f - 0.5f;
                    const math::Vec3 pos = along_x ? math::Vec3(cx + s * offset, 0, cz)
                                                   : math::Vec3(cx, 0, cz + s * offset);
                    buildings_.push_back(Building{
                        pos, math::Vec3(hx, rng.range(8.0f, 42.0f), hz),
                        math::Vec3(rng.range(0.15f, 0.30f), rng.range(0.18f, 0.34f), rng.range(0.24f, 0.48f)),
                        rng.next() % 4, rng.next()});
                }
            }
        }
    }
}

void Game::build_streaming_chunks() {
    // Group buildings by the chunk containing their centre. Chunk coords use
    // floor division so negative world space lands in negative chunks.
    city_chunks_.clear();
    const f32 size = stream_config_.chunk_size;
    for (const auto& b : buildings_) {
        const i32 cx = static_cast<i32>(std::floor(b.center.x / size));
        const i32 cz = static_cast<i32>(std::floor(b.center.z / size));
        CityChunk* found = nullptr;
        for (auto& c : city_chunks_) {
            if (c.x == cx && c.z == cz) { found = &c; break; }
        }
        if (!found) {
            city_chunks_.push_back(CityChunk{cx, cz, {}, false});
            found = &city_chunks_.back();
        }
        found->members.push_back(&b);
    }
    stream_stats_ = CityStreamStats{};
    stream_stats_.total_chunks = city_chunks_.size();
    stream_stats_.total_buildings = buildings_.size();
    stream_dirty_ = true;
    rebuild_active_buildings();
}

void Game::set_stream_config(const CityStreamConfig& config) {
    const CityStreamConfig next = config.clamped();
    const bool size_changed = next.chunk_size != stream_config_.chunk_size;
    stream_config_ = next;
    if (size_changed) {
        build_streaming_chunks();
    } else {
        stream_dirty_ = true;
    }
}

math::Vec3 Game::player_focus() const {
    if (runner_.active) return runner_.position;
    if (!vehicles_.empty()) return vehicles_[0].position;
    return math::Vec3(0, 0, 0);
}

void Game::rebuild_active_buildings() {
    active_buildings_.clear();
    usize resident = 0;
    for (const auto& c : city_chunks_) {
        if (!c.resident) continue;
        resident++;
        for (const Building* b : c.members) active_buildings_.push_back(*b);
    }
    stream_stats_.resident_chunks = resident;
    stream_stats_.resident_buildings = active_buildings_.size();
    if (stream_dirty_) {
        stream_stats_.revision++;
        stream_dirty_ = false;
    }
}

void Game::update_streaming() {
    if (city_chunks_.empty()) return;
    const math::Vec3 focus = player_focus();
    const f32 size = stream_config_.chunk_size;
    const auto centre_dist = [&](const CityChunk& c) {
        const f32 dx = (c.x + 0.5f) * size - focus.x;
        const f32 dz = (c.z + 0.5f) * size - focus.z;
        return std::sqrt(dx * dx + dz * dz);
    };
    // 1) Unload chunks beyond the unload radius (farthest first). Hysteresis:
    //    unload_radius is strictly larger than load_radius, so border
    //    oscillation cannot thrash residency.
    std::vector<CityChunk*> to_unload;
    for (auto& c : city_chunks_)
        if (c.resident && centre_dist(c) > stream_config_.unload_radius) to_unload.push_back(&c);
    std::sort(to_unload.begin(), to_unload.end(),
              [&](const CityChunk* a, const CityChunk* b) { return centre_dist(*a) > centre_dist(*b); });
    for (CityChunk* c : to_unload) {
        c->resident = false;
        stream_stats_.unloads_total++;
        stream_dirty_ = true;
    }
    // 2) Activate wanted chunks nearest-first within the per-update budget;
    //    the rest stay pending and fill in over the next steps.
    std::vector<CityChunk*> wanted;
    for (auto& c : city_chunks_)
        if (!c.resident && centre_dist(c) <= stream_config_.load_radius) wanted.push_back(&c);
    std::sort(wanted.begin(), wanted.end(),
              [&](const CityChunk* a, const CityChunk* b) { return centre_dist(*a) < centre_dist(*b); });
    usize budget = stream_config_.max_loads_per_update;
    usize pending = 0;
    for (CityChunk* c : wanted) {
        if (budget == 0) { pending++; continue; }
        c->resident = true;
        budget--;
        stream_stats_.loads_total++;
        stream_dirty_ = true;
    }
    stream_stats_.pending_chunks = pending;
    if (stream_dirty_) rebuild_active_buildings();
}

void Game::build_navigation() {
    const f32 cell = 2.0f;
    const f32 extent = WORLD_LIMIT + 8.0f;
    nav_grid_.resize(static_cast<usize>(extent * 2.0f / cell),
                     static_cast<usize>(extent * 2.0f / cell), cell,
                     math::Vec3(-extent, 0.0f, -extent));
    for (const auto& b : buildings_) {
        const f32 margin = 1.8f;
        const f32 minx = b.center.x - b.half.x - margin;
        const f32 maxx = b.center.x + b.half.x + margin;
        const f32 minz = b.center.z - b.half.z - margin;
        const f32 maxz = b.center.z + b.half.z + margin;
        const i32 wmax = static_cast<i32>(nav_grid_.width) - 1;
        const i32 hmax = static_cast<i32>(nav_grid_.height) - 1;
        const usize x0 = static_cast<usize>(std::max(0, std::min(wmax, static_cast<i32>((minx + extent) / cell))));
        const usize x1 = static_cast<usize>(std::max(0, std::min(wmax, static_cast<i32>((maxx + extent) / cell))));
        const usize z0 = static_cast<usize>(std::max(0, std::min(hmax, static_cast<i32>((minz + extent) / cell))));
        const usize z1 = static_cast<usize>(std::max(0, std::min(hmax, static_cast<i32>((maxz + extent) / cell))));
        for (usize x = x0; x <= x1; ++x)
            for (usize z = z0; z <= z1; ++z)
                nav_grid_.set_cell(x, z, ai::NavigationCell::Blocked);
    }
    navigator_.set_grid(nav_grid_);
}

void Game::spawn_traffic() {
    Rng rng(0xC0FFEEu);
    vehicles_.clear();
    // Player: NEON Interceptor parked on the central avenue facing north.
    Vehicle player;
    player.position = math::Vec3(0.0f, 0.0f, -22.0f);
    player.yaw = 0.0f;
    player.role = VehicleRole::Player;
    player.model_kind = 0;
    player.paint = math::Vec3(0.95f, 0.10f, 0.16f);
    vehicles_.push_back(player);

    for (int i = 0; i < 10; ++i) {
        Vehicle v;
        const int road = static_cast<int>(rng.next() % 7) - 3;
        const bool along_z = (i % 2) == 0;
        const f32 lane = (rng.next() % 2 == 0) ? 2.3f : -2.3f;
        const f32 along = rng.range(-130.0f, 130.0f);
        v.position = along_z ? math::Vec3(road * CELL_SIZE + lane, 0, along)
                             : math::Vec3(along, 0, road * CELL_SIZE + lane);
        if ((v.position - player.position).length() < 32.0f) v.position.z += 45.0f;
        v.yaw = along_z ? (lane > 0 ? 0.0f : PI) : (lane > 0 ? PI * 0.5f : -PI * 0.5f);
        v.role = VehicleRole::Traffic;
        const int kind = static_cast<int>(i % 3);
        v.model_kind = kind; // mix of MilkTruck, ToyCar and Interceptor traffic
        const math::Vec3 palette[6] = {{0.95f,0.75f,0.12f}, {0.12f,0.45f,0.92f}, {0.85f,0.86f,0.9f},
                                       {0.15f,0.72f,0.42f}, {0.62f,0.18f,0.88f}, {0.95f,0.35f,0.12f}};
        v.paint = palette[i % 6];
        v.ai_target = v.position + forward_from_yaw(v.yaw) * CELL_SIZE;
        vehicles_.push_back(v);
    }
}

void Game::reset() {
    spawn_traffic();
    runner_ = Runner{};
    runner_.position = math::Vec3(3.0f, 0.0f, -22.0f);
    runner_.active = false;

    checkpoints_.clear();
    // Eight checkpoints on intersections forming a loop through the city.
    const int coords[8][2] = {
        {0, 1}, {2, 1}, {2, -1}, {1, -2},
        {-1, -2}, {-2, 0}, {-1, 2}, {1, 2}
    };
    for (int i = 0; i < 8; ++i)
        checkpoints_.push_back(Checkpoint{
            math::Vec3(coords[i][0] * CELL_SIZE, 0.0f, coords[i][1] * CELL_SIZE), 6.0f, false});

    pickups_.clear();
    Rng rng(0x1234u);
    for (int i = 0; i < 14; ++i) {
        const int road = static_cast<int>(rng.next() % 7) - 3;
        const f32 along = rng.range(-120.0f, 120.0f);
        const bool along_z = (i % 2) == 0;
        const math::Vec3 pos = along_z ? math::Vec3(road * CELL_SIZE + rng.range(-2.5f, 2.5f), 0, along)
                                       : math::Vec3(along, 0, road * CELL_SIZE + rng.range(-2.5f, 2.5f));
        pickups_.push_back(Pickup{pos, i % 3 == 0 ? 0 : 1, false, 0.0f});
    }

    phase_ = GamePhase::Playing;
    time_remaining_ = 180.0f;
    elapsed_ = 0.0f;
    score_ = 0;
    wanted_level_ = 0;
    wanted_decay_timer_ = 0.0f;
    checkpoint_index_ = 0;
    stats_ = Stats{};
    camera_yaw = 0.0f;
    camera_pitch = 0.30f;
    camera_distance = 8.2f;
    camera_position = math::Vec3(0, 5, -34);
    camera_target = math::Vec3(0, 1, -22);
    set_message("NEON NIGHT RUN - REACH ALL 8 CHECKPOINTS", 4.5f);
    // Stream the city around the player start (budgeted, so this also
    // exercises the nearest-first fill-in over the first steps).
    for (auto& c : city_chunks_) c.resident = false;
    stream_dirty_ = true;
    update_streaming();
    rebuild_active_buildings();
}

void Game::set_message(const std::string& text, f32 seconds) {
    message_ = text;
    message_timer_ = seconds;
}

void Game::add_wanted(i32 delta) {
    const i32 before = wanted_level_;
    wanted_level_ = std::max(0, std::min(5, wanted_level_ + delta));
    wanted_decay_timer_ = 22.0f;
    if (wanted_level_ > before)
        set_message("WANTED LEVEL " + std::to_string(wanted_level_) + " - POLICE INBOUND", 2.5f);
}

void Game::step(f32 dt, const InputState& input) {
    dt = clamp(dt, 1.0f / 240.0f, 1.0f / 20.0f);
    stats_.frames++;

    const bool interact_edge = input.interact && !prev_interact_;
    const bool respawn_edge = input.respawn && !prev_respawn_;
    const bool pause_edge = input.pause && !prev_pause_;
    prev_interact_ = input.interact;
    prev_respawn_ = input.respawn;
    prev_pause_ = input.pause;

    if (pause_edge && (phase_ == GamePhase::Playing || phase_ == GamePhase::Paused)) {
        phase_ = phase_ == GamePhase::Playing ? GamePhase::Paused : GamePhase::Playing;
        return;
    }
    if (phase_ == GamePhase::Won || phase_ == GamePhase::Lost) {
        if (respawn_edge) reset();
        return;
    }
    if (phase_ != GamePhase::Playing) return;

    elapsed_ += dt;
    time_remaining_ -= dt;
    if (message_timer_ > 0.0f) message_timer_ = std::max(0.0f, message_timer_ - dt);

    if (respawn_edge) {
        if (runner_.active && !vehicles_.empty()) {
            runner_.position = vehicles_[0].position + math::Vec3(2.5f, 0, 0);
            runner_.velocity = math::Vec3(0, 0, 0);
            runner_.health = 100.0f;
        } else if (!vehicles_.empty()) {
            vehicles_[0].health = 100.0f;
            vehicles_[0].nitro = 100.0f;
        }
        set_message("RESPAWNED", 1.5f);
    }

    if (interact_edge) {
        if (runner_.active) {
            // Re-enter the nearest active vehicle.
            int best = -1;
            f32 best_dist = 4.5f;
            for (size_t i = 0; i < vehicles_.size(); ++i) {
                if (!vehicles_[i].active) continue;
                const f32 d = (vehicles_[i].position - runner_.position).length();
                if (d < best_dist) { best_dist = d; best = static_cast<int>(i); }
            }
            if (best >= 0) {
                runner_.active = false;
                if (best != 0) std::swap(vehicles_[0], vehicles_[static_cast<usize>(best)]);
                vehicles_[0].role = VehicleRole::Player;
                set_message(std::string("ENTERED ") + (vehicles_[0].health < 40 ? "DAMAGED " : "") + "VEHICLE", 1.6f);
            }
        } else if (!vehicles_.empty() && vehicles_[0].active) {
            vehicles_[0].velocity = vehicles_[0].velocity * 0.25f;
            runner_.active = true;
            runner_.position = vehicles_[0].position + right_from_yaw(vehicles_[0].yaw) * 2.2f;
            runner_.velocity = math::Vec3(0, 0, 0);
            runner_.yaw = vehicles_[0].yaw;
            set_message("ON FOOT - PRESS F NEAR A VEHICLE TO DRIVE", 2.5f);
        }
    }

    if (runner_.active) update_runner(dt, input);
    else update_player_vehicle(dt, input);

    update_ai(dt);
    update_collisions(dt);
    update_objectives(dt);
    update_streaming();
    update_camera(dt, input);

    if (time_remaining_ <= 0.0f && phase_ == GamePhase::Playing) {
        time_remaining_ = 0.0f;
        phase_ = GamePhase::Lost;
        set_message("TIME EXPIRED - MISSION FAILED", 10.0f);
    }
}

void Game::update_player_vehicle(f32 dt, const InputState& input) {
    if (vehicles_.empty()) return;
    Vehicle& v = vehicles_[0];
    const f32 throttle = (input.forward ? 1.0f : 0.0f) - (input.backward ? 1.0f : 0.0f);
    const f32 steer_input = (input.right ? 1.0f : 0.0f) - (input.left ? 1.0f : 0.0f);
    v.throttle = throttle;
    v.steer = lerp(v.steer, steer_input, clamp(dt * 8.0f, 0.0f, 1.0f));

    const f32 forward_speed = math::dot(v.velocity, forward_from_yaw(v.yaw));
    const bool boosting = input.boost_or_sprint && v.nitro > 1.0f && throttle > 0.0f;
    const f32 engine_accel = throttle > 0.0f ? (boosting ? 32.0f : 20.0f)
                                             : (throttle < 0.0f ? (forward_speed > 1.0f ? -34.0f : -11.0f) : 0.0f);
    if (boosting) v.nitro = std::max(0.0f, v.nitro - 26.0f * dt);
    else v.nitro = std::min(100.0f, v.nitro + 5.5f * dt);

    // Apply engine force and aerodynamic drag along the car's forward axis.
    const math::Vec3 fwd = forward_from_yaw(v.yaw);
    const math::Vec3 right = right_from_yaw(v.yaw);
    f32 vf = math::dot(v.velocity, fwd) + engine_accel * dt;
    f32 vl = math::dot(v.velocity, right);
    vf -= (0.45f * vf + 0.018f * vf * std::abs(vf)) * dt;
    if (input.handbrake_or_jump) {
        // Handbrake applies real longitudinal braking in addition to rear slip.
        const f32 brake_drop = 22.0f * dt;
        vf = (std::abs(vf) <= brake_drop) ? 0.0f : vf - (vf > 0.0f ? brake_drop : -brake_drop);
    }
    const f32 grip = input.handbrake_or_jump ? 1.4f : 7.5f;
    vl *= std::exp(-grip * dt);
    v.drift = clamp(std::abs(vl) / 8.0f, 0.0f, 1.0f);
    v.velocity = fwd * vf + right * vl;

    // Steering scales with speed and reverses when backing up.
    const f32 speed_factor = clamp(std::abs(vf) / 9.0f, 0.0f, 1.0f);
    const f32 direction = vf >= -0.5f ? 1.0f : -1.0f;
    const f32 turn_rate = v.steer * 2.15f * speed_factor * direction;
    v.yaw = wrap_angle(v.yaw + turn_rate * dt);

    v.position.x += v.velocity.x * dt;
    v.position.z += v.velocity.z * dt;
    v.position.y = 0.0f;
    v.wheel_spin += vf * dt * 2.8f;
    v.body_roll = lerp(v.body_roll, -v.steer * speed_factor * 0.055f, clamp(dt * 6.0f, 0.0f, 1.0f));
    v.body_pitch = lerp(v.body_pitch, -engine_accel * 0.0012f, clamp(dt * 6.0f, 0.0f, 1.0f));
    v.hit_cooldown = std::max(0.0f, v.hit_cooldown - dt);

    const f32 speed = v.velocity.length();
    stats_.distance_driven += speed * dt;
    stats_.max_speed_kmh = std::max(stats_.max_speed_kmh, speed * 3.6f);
    if (speed * 3.6f > 170.0f && wanted_level_ == 0) add_wanted(1);
    score_ += static_cast<i32>(speed * dt * (boosting ? 3.0f : 1.0f) + v.drift * 20.0f * dt);
}

void Game::update_runner(f32 dt, const InputState& input) {
    const math::Vec3 cam_fwd = forward_from_yaw(camera_yaw);
    const math::Vec3 cam_right = right_from_yaw(camera_yaw);
    math::Vec3 wish = cam_fwd * ((input.forward ? 1.0f : 0.0f) - (input.backward ? 1.0f : 0.0f)) +
                      cam_right * ((input.right ? 1.0f : 0.0f) - (input.left ? 1.0f : 0.0f));
    if (wish.length_sq() > 0.001f) {
        wish = wish.normalized();
        runner_.yaw = std::atan2(wish.x, wish.z);
    }
    const f32 max_speed = input.boost_or_sprint ? 9.5f : 5.6f;
    const f32 accel = runner_.on_ground ? 28.0f : 9.0f;
    runner_.velocity.x = lerp(runner_.velocity.x, wish.x * max_speed, clamp(dt * accel * 0.25f, 0.0f, 1.0f));
    runner_.velocity.z = lerp(runner_.velocity.z, wish.z * max_speed, clamp(dt * accel * 0.25f, 0.0f, 1.0f));
    if (input.handbrake_or_jump && runner_.on_ground) {
        runner_.velocity.y = 8.2f;
        runner_.on_ground = false;
    }
    runner_.velocity.y -= GRAVITY * dt;
    runner_.position = runner_.position + runner_.velocity * dt;
    if (runner_.position.y <= 0.0f) {
        runner_.position.y = 0.0f;
        runner_.velocity.y = 0.0f;
        runner_.on_ground = true;
    }
    resolve_building_collision(runner_.position, runner_.velocity, 0.45f, runner_.health, false);
    runner_.position.x = clamp(runner_.position.x, -WORLD_LIMIT, WORLD_LIMIT);
    runner_.position.z = clamp(runner_.position.z, -WORLD_LIMIT, WORLD_LIMIT);
}

void Game::update_ai(f32 dt) {
    const math::Vec3 player_pos = runner_.active ? runner_.position : vehicles_[0].position;
    const f32 player_speed = runner_.active ? runner_.velocity.length() : vehicles_[0].velocity.length();

    // Wanted-level decay when player keeps distance from police.
    if (wanted_level_ > 0) {
        f32 min_police_dist = 1000.0f;
        for (const auto& v : vehicles_)
            if (v.active && v.role == VehicleRole::Police)
                min_police_dist = std::min(min_police_dist, (v.position - player_pos).length());
        if (min_police_dist > 65.0f) {
            wanted_decay_timer_ -= dt;
            if (wanted_decay_timer_ <= 0.0f) {
                wanted_level_--;
                wanted_decay_timer_ = 16.0f;
                if (wanted_level_ == 0) set_message("HEAT LOST - POLICE STAND DOWN", 2.5f);
            }
        } else {
            wanted_decay_timer_ = 22.0f;
        }
    }
    if (wanted_level_ > 0) spawn_police();

    for (size_t i = 1; i < vehicles_.size(); ++i) {
        Vehicle& v = vehicles_[i];
        if (!v.active) continue;
        v.siren_phase += dt * 9.0f;
        v.hit_cooldown = std::max(0.0f, v.hit_cooldown - dt);

        if (v.role == VehicleRole::Police) {
            if ((v.position - player_pos).length() > 180.0f) { v.active = false; continue; }
            v.ai_repath_timer -= dt;
            if (v.ai_repath_timer <= 0.0f) {
                v.ai_repath_timer = 1.1f;
                const auto path = navigator_.find_path(v.position, player_pos);
                v.ai_path.clear();
                if (path.found) {
                    for (usize k = 1; k < path.points.size(); ++k)
                        v.ai_path.push_back(path.points[k].position);
                }
                if (v.ai_path.empty()) v.ai_path.push_back(player_pos);
            }
            while (v.ai_path.size() > 1 && (v.ai_path.front() - v.position).length() < 5.0f)
                v.ai_path.erase(v.ai_path.begin());
            v.ai_target = v.ai_path.empty() ? player_pos : v.ai_path.front();
        }

        const math::Vec3 to_target = v.ai_target - v.position;
        const f32 dist = to_target.length();
        if (dist < 6.0f && v.role == VehicleRole::Traffic) {
            // Choose a new intersection waypoint along the road grid.
            const f32 target_yaw = v.yaw;
            const math::Vec3 fwd = forward_from_yaw(target_yaw);
            v.ai_target = v.position + fwd * (CELL_SIZE * 2.0f);
            if (std::abs(v.ai_target.x) > WORLD_LIMIT || std::abs(v.ai_target.z) > WORLD_LIMIT)
                v.yaw = wrap_angle(v.yaw + PI * 0.5f * (v.position.x > 0 ? 1 : -1));
        }
        const f32 desired_yaw = std::atan2(to_target.x, to_target.z);
        const f32 diff = wrap_angle(desired_yaw - v.yaw);
        v.yaw = wrap_angle(v.yaw + clamp(diff, -1.7f * dt, 1.7f * dt));
        const f32 cruise = v.role == VehicleRole::Police ? 22.0f : (9.0f + player_speed * 0.12f);
        v.velocity = forward_from_yaw(v.yaw) * cruise;
        v.position = v.position + v.velocity * dt;
        v.wheel_spin += cruise * dt * 2.6f;
        v.position.x = clamp(v.position.x, -WORLD_LIMIT, WORLD_LIMIT);
        v.position.z = clamp(v.position.z, -WORLD_LIMIT, WORLD_LIMIT);
        resolve_building_collision(v.position, v.velocity, 1.3f, v.health, false);
    }
}

void Game::spawn_police() {
    i32 active_police = 0;
    for (const auto& v : vehicles_)
        if (v.active && v.role == VehicleRole::Police) active_police++;
    const i32 desired = std::min(5, wanted_level_ + 1);
    if (active_police >= desired) return;

    const math::Vec3 player = vehicles_[0].position;
    Rng rng(static_cast<u32>(elapsed_ * 1000.0f) + 0xACEu + static_cast<u32>(stats_.frames));
    Vehicle police;
    const f32 angle = rng.range(0.0f, 2.0f * PI);
    const f32 radius = 42.0f;
    police.position = math::Vec3(clamp(player.x + std::sin(angle) * radius, -WORLD_LIMIT + 5.0f, WORLD_LIMIT - 5.0f),
                                 0.0f,
                                 clamp(player.z + std::cos(angle) * radius, -WORLD_LIMIT + 5.0f, WORLD_LIMIT - 5.0f));
    police.yaw = std::atan2(player.x - police.position.x, player.z - police.position.z);
    police.role = VehicleRole::Police;
    police.ai_repath_timer = 0.0f;
    vehicles_.push_back(police);
    stats_.police_spawns++;
    set_message("POLICE UNIT DISPATCHED", 1.8f);
}

void Game::resolve_building_collision(math::Vec3& pos, math::Vec3& vel, f32 radius,
                                      f32& health, bool apply_damage) {
    for (const auto& b : buildings_) {
        if (pos.y > b.half.y * 2.0f) continue;
        const f32 cx = clamp(pos.x, b.center.x - b.half.x, b.center.x + b.half.x);
        const f32 cz = clamp(pos.z, b.center.z - b.half.z, b.center.z + b.half.z);
        const f32 dx = pos.x - cx, dz = pos.z - cz;
        const f32 d2 = dx * dx + dz * dz;
        if (d2 >= radius * radius) continue;
        math::Vec3 normal;
        f32 penetration = 0.0f;
        if (d2 > 1e-6f) {
            const f32 d = std::sqrt(d2);
            normal = math::Vec3(dx / d, 0, dz / d);
            penetration = radius - d;
        } else {
            const f32 px = b.half.x + radius - std::abs(pos.x - b.center.x);
            const f32 pz = b.half.z + radius - std::abs(pos.z - b.center.z);
            if (px < pz) { normal = math::Vec3(pos.x >= b.center.x ? 1.0f : -1.0f, 0.0f, 0.0f); penetration = px; }
            else { normal = math::Vec3(0.0f, 0.0f, pos.z >= b.center.z ? 1.0f : -1.0f); penetration = pz; }
        }
        pos = pos + normal * penetration;
        const f32 vn = math::dot(vel, normal);
        if (vn < 0.0f) {
            const f32 impact = -vn;
            vel = vel - normal * (1.35f * vn);
            if (apply_damage && impact > 6.5f && health > 0.0f) {
                health = std::max(0.0f, health - std::min(18.0f, (impact - 5.0f) * 1.1f));
                stats_.collisions++;
                add_wanted(1);
                set_message("COLLISION - DAMAGE TAKEN", 1.4f);
            }
        }
    }
}

void Game::update_collisions(f32 dt) {
    if (!vehicles_.empty()) {
        Vehicle& p = vehicles_[0];
        if (!runner_.active && p.active) {
            resolve_building_collision(p.position, p.velocity, 1.30f, p.health, true);
        }
        p.position.x = clamp(p.position.x, -WORLD_LIMIT, WORLD_LIMIT);
        p.position.z = clamp(p.position.z, -WORLD_LIMIT, WORLD_LIMIT);
        if (p.health <= 0.0f && phase_ == GamePhase::Playing) {
            phase_ = GamePhase::Lost;
            set_message("VEHICLE DESTROYED - MISSION FAILED", 10.0f);
        }
    }
    // Vehicle-vehicle separation and impulse.
    for (size_t i = 0; i < vehicles_.size(); ++i) {
        Vehicle& a = vehicles_[i];
        if (!a.active) continue;
        for (size_t j = i + 1; j < vehicles_.size(); ++j) {
            Vehicle& b = vehicles_[j];
            if (!b.active) continue;
            const math::Vec3 delta = b.position - a.position;
            const f32 dist = delta.length();
            const f32 min_dist = 2.7f;
            if (dist >= min_dist || dist < 1e-4f) continue;
            const math::Vec3 n = delta / dist;
            const f32 push = (min_dist - dist) * 0.5f;
            a.position = a.position - n * push;
            b.position = b.position + n * push;
            const f32 rel = math::dot(a.velocity - b.velocity, n);
            if (rel > 0.0f) {
                a.velocity = a.velocity - n * (rel * 0.75f);
                b.velocity = b.velocity + n * (rel * 0.75f);
                Vehicle& player = i == 0 ? a : b;
                Vehicle& other = i == 0 ? b : a;
                if ((i == 0 || j == 0) && player.hit_cooldown <= 0.0f && !runner_.active) {
                    const f32 dmg = clamp(rel * 1.2f, 2.0f, 22.0f);
                    player.health = std::max(0.0f, player.health - dmg);
                    player.hit_cooldown = 0.75f;
                    stats_.collisions++;
                    add_wanted(1);
                    score_ = std::max(0, score_ - 40);
                    set_message(other.role == VehicleRole::Police ? "POLICE RAM!" : "TRAFFIC COLLISION!", 1.4f);
                }
            }
        }
    }
    (void)dt;
}

void Game::update_objectives(f32 dt) {
    const math::Vec3 player_pos = runner_.active ? runner_.position : vehicles_[0].position;
    if (checkpoint_index_ < static_cast<i32>(checkpoints_.size())) {
        auto& cp = checkpoints_[static_cast<usize>(checkpoint_index_)];
        if ((cp.position - player_pos).length() < cp.radius) {
            cp.reached = true;
            checkpoint_index_++;
            stats_.checkpoints_reached++;
            score_ += 1000;
            time_remaining_ += 12.0f;
            add_wanted(checkpoint_index_ % 2 == 0 ? 1 : 0);
            set_message("CHECKPOINT " + std::to_string(checkpoint_index_) + "/8  +1000  +12s", 2.8f);
            if (checkpoint_index_ >= static_cast<i32>(checkpoints_.size())) {
                phase_ = GamePhase::Won;
                score_ += static_cast<i32>(time_remaining_ * 20.0f);
                set_message("MISSION COMPLETE! FINAL SCORE " + std::to_string(score_), 30.0f);
            }
        }
    }
    for (auto& p : pickups_) {
        if (p.taken) {
            p.respawn_timer -= dt;
            if (p.respawn_timer <= 0.0f) p.taken = false;
            continue;
        }
        if ((p.position - player_pos).length() < 3.0f) {
            p.taken = true;
            p.respawn_timer = 25.0f;
            stats_.pickups_collected++;
            score_ += 150;
            if (p.type == 0) {
                vehicles_[0].health = std::min(100.0f, vehicles_[0].health + 35.0f);
                runner_.health = std::min(100.0f, runner_.health + 35.0f);
                set_message("REPAIR PICKUP +35", 1.6f);
            } else {
                vehicles_[0].nitro = std::min(100.0f, vehicles_[0].nitro + 50.0f);
                set_message("NITRO PICKUP +50", 1.6f);
            }
        }
    }
}

void Game::update_camera(f32 dt, const InputState& input) {
    const bool in_car = !runner_.active && !vehicles_.empty();
    const math::Vec3 target_pos = in_car ? vehicles_[0].position : runner_.position;
    const f32 target_yaw = in_car ? vehicles_[0].yaw : runner_.yaw;

    camera_yaw = wrap_angle(camera_yaw + input.mouse_dx * 0.0045f);
    camera_pitch = clamp(camera_pitch + input.mouse_dy * 0.0035f, 0.06f, 1.15f);
    camera_distance = clamp(camera_distance + input.wheel * 0.9f, 4.5f, 20.0f);

    // Gently align chase camera behind the car when not manually orbiting.
    if (in_car && std::abs(input.mouse_dx) < 0.01f && vehicles_[0].velocity.length() > 2.0f) {
        camera_yaw = wrap_angle(camera_yaw + wrap_angle(target_yaw - camera_yaw) * clamp(dt * 1.6f, 0.0f, 1.0f));
    }
    const f32 dist = in_car ? camera_distance : camera_distance * 0.62f;
    const math::Vec3 focus = target_pos + math::Vec3(0.0f, in_car ? 1.25f : 1.45f, 0.0f);
    const math::Vec3 offset = math::Vec3(-std::sin(camera_yaw) * std::cos(camera_pitch),
                                         std::sin(camera_pitch) + 0.18f,
                                         -std::cos(camera_yaw) * std::cos(camera_pitch)) * dist;
    const math::Vec3 desired = focus + offset;
    camera_position = math::Vec3(lerp(camera_position.x, desired.x, clamp(dt * 7.0f, 0.0f, 1.0f)),
                                 lerp(camera_position.y, std::max(1.2f, desired.y), clamp(dt * 7.0f, 0.0f, 1.0f)),
                                 lerp(camera_position.z, desired.z, clamp(dt * 7.0f, 0.0f, 1.0f)));
    camera_target = focus;
}

void Game::setup_showcase_scene() {
    reset();
    // Road x = -44 (north-south) runs past the west side of the central plaza
    // (plaza block is centred at (-22, -22), so x=-44 and z=-44 are real roads).
    vehicles_[0].position = math::Vec3(-43.0f, 0.0f, -47.0f);
    vehicles_[0].yaw = 0.32f;
    camera_position = math::Vec3(-44.5f, 6.2f, -59.0f); // directly over road x=-44 (clear corridor)
    camera_target = math::Vec3(-27.0f, 2.5f, -30.0f);
    camera_yaw = 0.32f;
    camera_pitch = 0.12f;

    // Staged road traffic on the same road corridor (clear of buildings).
    vehicles_[1].position = math::Vec3(-45.5f, 0.0f, -38.0f); // CesiumMilkTruck on road x=-44
    vehicles_[1].yaw = 0.15f; vehicles_[1].model_kind = 1;
    vehicles_[2].position = math::Vec3(-40.5f, 0.0f, -33.0f); // ToyCar on road x=-44
    vehicles_[2].yaw = -0.25f; vehicles_[2].model_kind = 2;
    vehicles_[2].paint = math::Vec3(0.15f, 0.65f, 1.0f);

    // Two police cruisers responding on the road ahead.
    for (int i = 0; i < 2; ++i) {
        Vehicle cop;
        cop.role = VehicleRole::Police;
        cop.model_kind = 0;
        cop.paint = math::Vec3(0.10f, 0.18f, 0.42f);
        cop.position = math::Vec3(-45.5f + i * 4.5f, 0.0f, -37.5f - i * 4.0f);
        cop.yaw = 2.7f - i * 0.3f;
        cop.siren_phase = static_cast<f32>(i) * 2.0f + 1.2f;
        vehicles_.push_back(cop);
    }
    wanted_level_ = 2;
    wanted_decay_timer_ = 25.0f;
    score_ = 2450;
    time_remaining_ = 164.0f;
    vehicles_[0].nitro = 78.0f;
    vehicles_[0].health = 86.0f;
    set_message("WANTED LEVEL 2 - POLICE INBOUND", 6.0f);
}

HudSnapshot Game::hud() const {
    HudSnapshot h;
    h.phase = phase_;
    const bool in_car = !runner_.active && !vehicles_.empty();
    h.in_vehicle = in_car;
    h.speed_kmh = (in_car ? vehicles_[0].velocity.length() : runner_.velocity.length()) * 3.6f;
    h.health = in_car ? vehicles_[0].health : runner_.health;
    h.nitro = in_car ? vehicles_[0].nitro : 0.0f;
    h.time_remaining = std::max(0.0f, time_remaining_);
    h.score = score_;
    h.wanted_level = wanted_level_;
    h.checkpoint_index = checkpoint_index_;
    h.checkpoint_total = static_cast<i32>(checkpoints_.size());
    h.message = message_;
    h.message_timer = message_timer_;
    for (const auto& v : vehicles_)
        if (v.active && v.role == VehicleRole::Police) h.active_police++;
    h.frames = static_cast<i32>(stats_.frames);
    if (checkpoint_index_ < static_cast<i32>(checkpoints_.size())) {
        const math::Vec3 p = in_car ? vehicles_[0].position : runner_.position;
        const math::Vec3 delta = checkpoints_[static_cast<usize>(checkpoint_index_)].position - p;
        h.checkpoint_distance = delta.length();
        h.checkpoint_bearing = std::atan2(delta.x, delta.z) - camera_yaw;
    }
    return h;
}

} // namespace game
} // namespace neon
