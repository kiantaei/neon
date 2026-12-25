// =============================================================================
// NEON: GRAND CITY - Simulation implementation (platform-independent)
// =============================================================================
#include "grand_city_sim.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>

namespace neon {
namespace gcity {

namespace {

constexpr f32 GRAVITY = 16.0f;

f32 clampf(f32 v, f32 lo, f32 hi) { return v < lo ? lo : (v > hi ? hi : v); }

math::Vec3 lerp3(const math::Vec3& a, const math::Vec3& b, f32 t) {
    return a + (b - a) * t;
}

f32 dist2_xz(const math::Vec3& a, const math::Vec3& b) {
    const f32 dx = a.x - b.x, dz = a.z - b.z;
    return dx * dx + dz * dz;
}

bool seg_intersects_aabb_2d(const math::Vec3& a, const math::Vec3& b,
                            f32 minx, f32 maxx, f32 minz, f32 maxz) {
    // 2D slab test on XZ.
    const f32 dx = b.x - a.x, dz = b.z - a.z;
    f32 t0 = 0.0f, t1 = 1.0f;
    auto clip = [&](f32 p, f32 q) -> bool {
        if (std::abs(p) < 1e-8f) return q >= 0.0f;
        const f32 r = q / p;
        if (p < 0.0f) { if (r > t1) return false; if (r > t0) t0 = r; }
        else { if (r < t0) return false; if (r < t1) t1 = r; }
        return true;
    };
    return clip(-dx, a.x - minx) && clip(dx, maxx - a.x) &&
           clip(-dz, a.z - minz) && clip(dz, maxz - a.z);
}

const char* arch_label(render::VehicleArchetype a) {
    switch (a) {
        case render::VehicleArchetype::Sports: return "COMET SPORTS";
        case render::VehicleArchetype::Super:  return "INFERNUS GT";
        case render::VehicleArchetype::Muscle: return "SABRE TURBO";
        case render::VehicleArchetype::Police: return "VCPD CRUISER";
        case render::VehicleArchetype::Taxi:   return "CITY CABBIE";
        case render::VehicleArchetype::SUV:    return "RANCHER XL";
        case render::VehicleArchetype::Van:    return "BURRITO VAN";
        case render::VehicleArchetype::Truck:  return "PHANTOM HAULER";
    }
    return "VEHICLE";
}

math::Vec3 arch_dims(render::VehicleArchetype a) {
    // Returns (length, height, width).
    switch (a) {
        case render::VehicleArchetype::Super:  return {4.7f, 1.22f, 2.08f};
        case render::VehicleArchetype::Muscle: return {4.85f, 1.34f, 2.0f};
        case render::VehicleArchetype::Police: return {4.85f, 1.48f, 2.02f};
        case render::VehicleArchetype::Taxi:   return {4.75f, 1.62f, 1.98f};
        case render::VehicleArchetype::SUV:    return {4.95f, 1.86f, 2.12f};
        case render::VehicleArchetype::Van:    return {5.2f, 2.2f, 2.1f};
        case render::VehicleArchetype::Truck:  return {10.4f, 3.45f, 2.5f};
        case render::VehicleArchetype::Sports:
        default:                               return {4.6f, 1.32f, 1.98f};
    }
}

void vehicle_perf(render::VehicleArchetype a, f32& max_speed, f32& accel) {
    switch (a) {
        case render::VehicleArchetype::Super:  max_speed = 43.0f; accel = 23.0f; break;
        case render::VehicleArchetype::Sports: max_speed = 37.0f; accel = 19.5f; break;
        case render::VehicleArchetype::Muscle: max_speed = 38.5f; accel = 21.5f; break;
        case render::VehicleArchetype::Police: max_speed = 36.5f; accel = 20.0f; break;
        case render::VehicleArchetype::SUV:    max_speed = 29.0f; accel = 14.5f; break;
        case render::VehicleArchetype::Taxi:   max_speed = 32.0f; accel = 17.0f; break;
        case render::VehicleArchetype::Van:    max_speed = 26.0f; accel = 12.5f; break;
        case render::VehicleArchetype::Truck:  max_speed = 25.0f; accel = 10.5f; break;
    }
}

} // namespace

// ---- Math & RNG helpers ---------------------------------------------------------

f32 Sim::wrap_angle(f32 a) {
    while (a > PI_F) a -= 2.0f * PI_F;
    while (a < -PI_F) a += 2.0f * PI_F;
    return a;
}

f32 Sim::lerp_angle(f32 a, f32 b, f32 t) {
    return a + wrap_angle(b - a) * clampf(t, 0.0f, 1.0f);
}

f32 Sim::rand01() {
    // xorshift32 deterministic PRNG
    u32 x = rng_state_ ? rng_state_ : 0x12345678u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    rng_state_ = x;
    return static_cast<f32>((x >> 8) & 0xFFFFFFu) / 16777216.0f;
}

int Sim::rand_int(int lo, int hi) {
    if (hi <= lo) return lo;
    return lo + static_cast<int>(rand01() * static_cast<f32>(hi - lo + 1)) % (hi - lo + 1);
}

f32 Sim::rand_range(f32 a, f32 b) { return a + (b - a) * rand01(); }

math::Vec3 Sim::random_car_color() {
    static const math::Vec3 palette[] = {
        {0.86f, 0.09f, 0.12f}, {0.06f, 0.32f, 0.82f}, {0.95f, 0.78f, 0.08f},
        {0.08f, 0.09f, 0.12f}, {0.92f, 0.93f, 0.95f}, {0.12f, 0.62f, 0.30f},
        {0.72f, 0.10f, 0.52f}, {0.95f, 0.42f, 0.06f}, {0.18f, 0.22f, 0.30f},
        {0.52f, 0.06f, 0.10f}, {0.12f, 0.72f, 0.78f}, {0.55f, 0.58f, 0.64f}
    };
    return palette[rand_int(0, static_cast<int>(sizeof(palette) / sizeof(palette[0])) - 1)];
}

// ---- Init & city construction ---------------------------------------------------

void Sim::init(u32 seed) {
    rng_state_ = seed ? seed : 1u;
    next_vehicle_id_ = 1;
    buildings.clear(); props.clear(); vehicles.clear(); peds.clear();
    projectiles.clear(); pickups.clear(); skids.clear();
    fx.clear(); sounds.clear();
    skid_head = 0;
    traffic_clock = 0.0f;
    sim_time = 0.0f;
    in_vehicle_id = -1;
    health = 100.0f; armor = 50.0f; cash = 2500.0f;
    weapon = Weapon::Pistol;
    fire_cd = 0.0f; melee_cd = 0.0f;
    parachuting = false;
    wasted = busted = false;
    wasted_timer = busted_timer = arrest_progress = 0.0f;
    heat = 0.0f; evade_timer = 0.0f; police_sees_player = false; police_busted_cd = 0.0f;
    time_of_day = 18.35f;
    time_flow = true;
    wetness = 0.32f; rain = 0.0f;
    radio_on = true; paused = false; bullet_time = 0.0f;
    mission = Mission{};
    skids.resize(700);
    ramps_hit = cars_passed_checks = explosions_count = shots_fired = carjacks_count = 0;
    max_altitude_reached = 0.0f; last_ramp_air = 0.0f;

    cam = CameraState{};
    player_body = Ped{};
    player_body.police = false;
    player_body.shirt = math::Vec3(0.95f, 0.32f, 0.16f); // bright Hawaiian hero shirt
    player_body.pants = math::Vec3(0.13f, 0.17f, 0.28f);
    player_body.skin = math::Vec3(0.82f, 0.62f, 0.48f);
    player_body.hair = math::Vec3(0.14f, 0.09f, 0.06f);

    build_city();
    populate_props_and_pickups();
    spawn_initial_parked_cars();
    populate_traffic_and_peds();
    reset_player(math::Vec3(-78.0f, 0.0f, -16.0f), false); // On Downtown avenue -80
    player_body.yaw = 0.0f;
    cam.yaw = 0.0f;
    cam.pitch = 0.24f;
    cam.initialized = false;

    // Spawn two parked helicopters on helipads & boats near the pier.
    spawn_helicopter(math::Vec3(-112.0f, 0.24f, 126.0f), PI_F * 0.25f, false, true);
    spawn_helicopter(math::Vec3(368.0f, ground_height(368.0f, -205.0f) + 0.1f, -205.0f), -PI_F * 0.5f, false, true);
    spawn_speedboat(math::Vec3(418.0f, WATER_LEVEL, -50.0f), PI_F * 0.5f);
    spawn_speedboat(math::Vec3(422.0f, WATER_LEVEL, -80.0f), PI_F * 0.5f);
    spawn_speedboat(math::Vec3(410.0f, WATER_LEVEL, 160.0f), PI_F * 0.5f);

    // Hero showcase custom car (NeonInterceptor) parked on the curb ahead of player.
    Vehicle* hero = spawn_vehicle(render::VehicleArchetype::Sports, math::Vec3(-71.8f, 0.0f, -10.5f), 0.0f,
                                  math::Vec3(0.08f, 0.12f, 0.18f), Vehicle::Ai::Parked);
    if (hero) {
        hero->custom_model = 0; // view slot 0 = NeonInterceptor.glb
        hero->label = "NEON INTERCEPTOR";
        hero->max_speed = 41.0f;
        hero->accel = 24.0f;
    }
}

void Sim::reset_player(math::Vec3 pos, bool in_car) {
    if (!in_car) {
        in_vehicle_id = -1;
        player_body.pos = pos;
        player_body.pos.y = std::max(pos.y, surface_height(pos.x, pos.z));
        player_body.vel = math::Vec3(0, 0, 0);
        player_body.speed = 0.0f;
        player_body.hp = health;
        player_body.dead = false;
        health = std::max(health, 100.0f);
        player_body.hp = health;
        wasted = busted = false;
    }
    cam.initialized = false;
}

void Sim::build_city() {
    buildings.clear();
    props.clear();

    auto add_bld = [&](f32 cx, f32 cz, f32 hx, f32 hz, f32 h, BStyle st) -> Building& {
        Building b;
        b.min = math::Vec3(cx - hx, 0.0f, cz - hz);
        b.max = math::Vec3(cx + hx, h, cz + hz);
        b.style = st;
        switch (st) {
            case BStyle::GlassBlue: b.tile_u = 20.0f; b.tile_v = 24.0f; break;
            case BStyle::GlassTeal: b.tile_u = 20.0f; b.tile_v = 24.0f; break;
            case BStyle::GlassBronze: b.tile_u = 20.0f; b.tile_v = 24.0f; break;
            case BStyle::Residential: b.tile_u = 24.0f; b.tile_v = 16.0f; break;
            case BStyle::ArtDeco: b.tile_u = 24.0f; b.tile_v = 16.0f; break;
            default: b.tile_u = 16.0f; b.tile_v = 12.0f; break;
        }
        buildings.push_back(b);
        return buildings.back();
    };

    // 25 city blocks inside the 6x6 avenue/street grid.
    for (int gx = 0; gx < GRID_LINES - 1; ++gx) {
        for (int gz = 0; gz < GRID_LINES - 1; ++gz) {
            const f32 cx = GRID_START + GRID_STEP * (static_cast<f32>(gx) + 0.5f);
            const f32 cz = GRID_START + GRID_STEP * (static_cast<f32>(gz) + 0.5f);

            // Central Park block (gx=1, gz=3): green park, no buildings.
            if (gx == 1 && gz == 3) continue;
            // Stunt Park block (gx=3, gz=4): open concrete stunt arena.
            if (gx == 3 && gz == 4) continue;

            const bool downtown = (gx >= 1 && gx <= 3 && gz <= 2);
            const bool deco_block = (gx == 4);

            for (int sx = -1; sx <= 1; sx += 2) {
                for (int sz = -1; sz <= 1; sz += 2) {
                    const f32 lx = cx + sx * 22.0f;
                    const f32 lz = cz + sz * 22.0f;
                    if (downtown) {
                        const f32 hx = rand_range(11.5f, 17.5f);
                        const f32 hz = rand_range(11.5f, 17.5f);
                        const f32 h = rand_range(56.0f, 148.0f);
                        BStyle st = static_cast<BStyle>((rand_int(0, 2) == 0) ? 0 : (rand_int(0, 1) == 0 ? 1 : 2));
                        auto& b = add_bld(lx, lz, hx, hz, h, st);
                        b.neon_trim = rand01() < 0.55f;
                        static const math::Vec3 neons[] = {
                            {0.1f, 0.95f, 1.0f}, {1.0f, 0.12f, 0.65f}, {1.0f, 0.62f, 0.1f}, {0.4f, 0.3f, 1.0f}
                        };
                        b.neon_color = neons[rand_int(0, 3)];
                        if (rand01() < 0.35f) b.tint = math::Vec3(1.1f, 1.1f, 1.15f);
                        continue;
                    }

                    // Landmark block (gx=2, gz=1): NEON SPIRE + twin glass towers.
                    if (gx == 2 && gz == 1) {
                        // handled below after loop (one giant landmark, skip regular 2x2)
                    }

                    if (deco_block) {
                        // Art-deco mid-rise hotels with pastel tints.
                        static const math::Vec3 pastels[] = {
                            {1.0f, 0.78f, 0.84f}, {0.74f, 0.96f, 0.90f}, {1.0f, 0.94f, 0.74f},
                            {0.76f, 0.90f, 1.0f}, {1.0f, 0.84f, 0.70f}
                        };
                        const f32 h = rand_range(22.0f, 48.0f);
                        auto& b = add_bld(lx, lz, rand_range(13.0f, 16.0f), rand_range(13.0f, 16.0f), h,
                                          rand01() < 0.7f ? BStyle::ArtDeco : BStyle::Residential);
                        b.tint = pastels[rand_int(0, 4)];
                        b.neon_trim = true;
                        b.neon_color = math::Vec3(1.0f, 0.35f, 0.75f);
                        continue;
                    }

                    // Midtown mix: brick apartments, residential towers, shops.
                    static const BStyle mid_styles[] = {
                        BStyle::Residential, BStyle::BrickRed, BStyle::BrickBrown,
                        BStyle::Concrete, BStyle::Residential, BStyle::BrickRed
                    };
                    BStyle st = mid_styles[rand_int(0, 5)];
                    const f32 h = (st == BStyle::BrickRed || st == BStyle::BrickBrown)
                                      ? rand_range(15.0f, 30.0f) : rand_range(28.0f, 58.0f);
                    auto& b = add_bld(lx, lz, rand_range(12.0f, 17.0f), rand_range(12.0f, 17.0f), h, st);
                    if (st == BStyle::BrickBrown) b.tint = math::Vec3(0.95f, 0.85f, 0.78f);
                }
            }

            // Add a lower podium/shop building tucked along inner edge on non-downtown blocks for variety.
            if (!downtown && !deco_block && rand01() < 0.6f) {
                // Small corner plaza storefront block on inner lot border (does not overlap 2x2 sublots).
            }
        }
    }

    // Remove overlapping regular sub-lot buildings in Landmark block (gx=2, gz=1) and place NEON SPIRE.
    {
        const f32 lcx = GRID_START + GRID_STEP * 2.5f; // -20
        const f32 lcz = GRID_START + GRID_STEP * 1.5f; // -140
        buildings.erase(std::remove_if(buildings.begin(), buildings.end(), [&](const Building& b) {
            return b.min.x >= lcx - 45.0f - 0.1f && b.max.x <= lcx + 45.0f + 0.1f &&
                   b.min.z >= lcz - 45.0f - 0.1f && b.max.z <= lcz + 45.0f + 0.1f;
        }), buildings.end());
        auto& spire = add_bld(lcx, lcz, 19.0f, 19.0f, 150.0f, BStyle::Landmark);
        spire.tile_u = 20.0f; spire.tile_v = 24.0f;
        spire.neon_trim = true; spire.neon_color = math::Vec3(0.15f, 0.92f, 1.0f);
        spire.shop_base = true; spire.rooftop_props = false;
        // Two flanking towers in remaining corners.
        auto& f1 = add_bld(lcx - 30.0f, lcz - 30.0f, 11.0f, 11.0f, 92.0f, BStyle::GlassBlue);
        f1.neon_trim = true; f1.neon_color = math::Vec3(1.0f, 0.2f, 0.7f);
        auto& f2 = add_bld(lcx + 30.0f, lcz + 30.0f, 11.0f, 11.0f, 104.0f, BStyle::GlassTeal);
        f2.neon_trim = true; f2.neon_color = math::Vec3(1.0f, 0.6f, 0.1f);
    }

    // Ocean Drive beachfront Art-Deco hotel strip between avenue 280 and coastal road 340.
    {
        static const math::Vec3 pastel_hotels[] = {
            {1.0f, 0.72f, 0.80f}, {0.72f, 0.96f, 0.86f}, {1.0f, 0.92f, 0.68f},
            {0.70f, 0.88f, 1.0f}, {1.0f, 0.80f, 0.66f}, {0.90f, 0.76f, 1.0f}
        };
        for (int i = 0; i < 22; ++i) {
            const f32 z = -320.0f + 15.2f + static_cast<f32>(i) * 30.4f;
            // Leave cross streets clear (streets at z=-320,-200,...,280 +/- 11m).
            bool near_street = false;
            for (int s = 0; s < GRID_LINES; ++s) {
                const f32 sz = GRID_START + GRID_STEP * s;
                if (std::abs(z - sz) < 20.5f) near_street = true;
            }
            if (near_street) continue;
            const f32 h = rand_range(16.0f, 25.0f);
            auto& b = add_bld(309.0f, z, 13.0f, 11.4f, h, BStyle::ArtDeco);
            b.tint = pastel_hotels[i % 6];
            b.tile_u = 24.0f; b.tile_v = 16.0f;
            b.neon_trim = true;
            b.neon_color = (i % 2 == 0) ? math::Vec3(1.0f, 0.2f, 0.65f) : math::Vec3(0.1f, 0.95f, 1.0f);
        }
    }

    // Port warehouses along west dock strip (x in [-398, -334]).
    for (int i = 0; i < 6; ++i) {
        const f32 z = -265.0f + static_cast<f32>(i) * 105.0f;
        auto& w = add_bld(-382.0f, z, 14.0f, 30.0f, 14.0f, BStyle::Warehouse);
        w.shop_base = false;
        w.tile_u = 20.0f; w.tile_v = 16.0f;
    }
}

void Sim::populate_props_and_pickups() {
    auto add_prop = [&](PKind k, math::Vec3 pos, f32 yaw, f32 scale, int variant,
                        bool solid, bool knockable, f32 radius) {
        Prop p;
        p.kind = k; p.pos = pos; p.yaw = yaw; p.scale = scale; p.variant = variant;
        p.solid = solid; p.knockable = knockable; p.radius = radius;
        props.push_back(p);
    };

    // Sidewalk street lamps & traffic lights on every block perimeter.
    for (int gx = 0; gx < GRID_LINES - 1; ++gx) {
        for (int gz = 0; gz < GRID_LINES - 1; ++gz) {
            const f32 cx = GRID_START + GRID_STEP * (gx + 0.5f);
            const f32 cz = GRID_START + GRID_STEP * (gz + 0.5f);
            const f32 r = 46.5f; // on 4m sidewalk ring
            // Lamps every ~31m along sidewalk edges, arm pointing outward toward adjacent road.
            for (f32 t = -36.0f; t <= 36.0f; t += 24.0f) {
                // North edge (z = cz - r), road to north (-Z): lamp arm local +Z -> rotate PI to point -Z.
                add_prop(PKind::Lamp, {cx + t, SIDEWALK_Y, cz - r}, PI_F, 1.0f, 0, false, true, 0.28f);
                // South edge (z = cz + r), road to south (+Z): arm +Z = yaw 0.
                add_prop(PKind::Lamp, {cx + t, SIDEWALK_Y, cz + r}, 0.0f, 1.0f, 0, false, true, 0.28f);
                // West edge (x = cx - r), road to west (-X): arm local +Z -> -X needs yaw = -PI/2 (sin=-1).
                add_prop(PKind::Lamp, {cx - r, SIDEWALK_Y, cz + t}, -PI_F * 0.5f, 1.0f, 0, false, true, 0.28f);
                // East edge (+X): yaw = +PI/2 (sin=+1).
                add_prop(PKind::Lamp, {cx + r, SIDEWALK_Y, cz + t}, PI_F * 0.5f, 1.0f, 0, false, true, 0.28f);
            }
            // Benches, hydrants & dumpsters on sidewalks.
            for (f32 t : {-26.0f, 26.0f}) {
                add_prop(PKind::Hydrant, {cx + t, SIDEWALK_Y, cz - 45.6f}, 0.0f, 1.0f, 0, false, true, 0.25f);
                add_prop(PKind::Bench, {cx + t + 8.0f, SIDEWALK_Y, cz + 45.5f}, 0.0f, 1.0f, 0, false, true, 0.6f);
            }
            add_prop(PKind::Dumpster, {cx - 45.5f, SIDEWALK_Y, cz + 18.0f}, PI_F * 0.5f, 1.0f, 0, false, true, 0.9f);

            // Bus stops on major avenues.
            if ((gx + gz) % 2 == 0) {
                add_prop(PKind::BusStop, {cx - 46.2f, SIDEWALK_Y, cz - 8.0f}, PI_F * 0.5f, 1.0f, 0, false, true, 1.4f);
            }

            // Traffic lights at the 4 corners of surrounding intersections (arms overhanging roads).
            // Intersection corners at (grid_x +- 10.5, grid_z +- 10.5). Place traffic lights at block corners
            // that sit just outside intersection crosswalks.
            const f32 gx0 = GRID_START + GRID_STEP * gx;
            const f32 gx1 = GRID_START + GRID_STEP * (gx + 1);
            const f32 gz0 = GRID_START + GRID_STEP * gz;
            const f32 gz1 = GRID_START + GRID_STEP * (gz + 1);
            // Corner near (gx0, gz0): pole at (gx0+11.5, gz0+11.5), arm along -X over road (local +X -> -X yaw=PI? For arm along local X, rotate yaw around Y: local +X maps to (cos yaw, 0, -sin yaw)).
            // We orient yaw so local +X (arm direction) points along road cross direction.
            // North-east corner of NW intersection: pole (gx0+11.8, gz0+11.8) arm -> -X (yaw = PI) to span Z-avenue? Actually span arm across avenue along X.
            add_prop(PKind::TrafficLight, {gx0 + 12.2f, SIDEWALK_Y, gz0 + 12.2f}, PI_F, 1.0f, 0, false, true, 0.25f);
            add_prop(PKind::TrafficLight, {gx1 - 12.2f, SIDEWALK_Y, gz1 - 12.2f}, 0.0f, 1.0f, 1, false, true, 0.25f);
        }
    }

    // Intersection corner lights for outer edges too (simplify: ensure every intersection has 4 signals).
    // Remove duplicates closer than 8m:
    {
        std::vector<Prop> filtered;
        for (const auto& p : props) {
            if (p.kind != PKind::TrafficLight) { filtered.push_back(p); continue; }
            bool dup = false;
            for (const auto& q : filtered) {
                if (q.kind == PKind::TrafficLight && dist2_xz(p.pos, q.pos) < 64.0f) { dup = true; break; }
            }
            if (!dup) filtered.push_back(p);
        }
        props = std::move(filtered);
    }

    // Traffic lights on outer perimeter intersections (z0 - 12.2 and x0 - 12.2 corners).
    for (int i = 0; i < GRID_LINES; ++i) {
        for (int j = 0; j < GRID_LINES; ++j) {
            const f32 ix = GRID_START + GRID_STEP * i;
            const f32 iz = GRID_START + GRID_STEP * j;
            auto ensure_tl = [&](math::Vec3 pos, f32 yaw, int var) {
                for (const auto& q : props)
                    if (q.kind == PKind::TrafficLight && dist2_xz(pos, q.pos) < 36.0f) return;
                add_prop(PKind::TrafficLight, pos, yaw, 1.0f, var, false, true, 0.25f);
            };
            ensure_tl({ix - 12.2f, 0.14f, iz - 12.2f}, 0.0f, 0);
            ensure_tl({ix + 12.2f, 0.14f, iz + 12.2f}, PI_F, 1);
            ensure_tl({ix + 12.2f, 0.14f, iz - 12.2f}, PI_F * 0.5f, 0);
            ensure_tl({ix - 12.2f, 0.14f, iz + 12.2f}, -PI_F * 0.5f, 1);
        }
    }

    // Central Park trees, benches & helipad (park block center (-140, 100)).
    {
        const math::Vec3 park_c(-140.0f, 0.0f, 100.0f);
        add_prop(PKind::Helipad, {park_c.x + 28.0f, SIDEWALK_Y, park_c.z + 26.0f}, 0.0f, 1.0f, 0, false, false, 0.0f);
        for (int i = 0; i < 46; ++i) {
            const f32 ang = static_cast<f32>(i) * 2.39996f; // golden-angle scatter
            const f32 rad = 7.0f + std::sqrt(static_cast<f32>(i) / 46.0f) * 34.0f;
            const f32 x = park_c.x + std::cos(ang) * rad;
            const f32 z = park_c.z + std::sin(ang) * rad;
            // Keep helipad plaza clear.
            if (std::abs(x - (park_c.x + 28.0f)) < 14.0f && std::abs(z - (park_c.z + 26.0f)) < 14.0f) continue;
            if (std::abs(x - park_c.x) < 4.0f || std::abs(z - park_c.z) < 4.0f) continue; // cross paths
            add_prop(PKind::ParkTree, {x, 0.10f, z}, rand_range(0.0f, 6.28f), rand_range(0.85f, 1.35f), 0,
                     false, true, 0.45f);
        }
        for (f32 t = -30.0f; t <= 30.0f; t += 15.0f) {
            add_prop(PKind::Bench, {park_c.x + t, 0.1f, park_c.z - 4.2f}, 0.0f, 1.0f, 0, false, true, 0.6f);
            add_prop(PKind::Lamp, {park_c.x - 4.4f, 0.1f, park_c.z + t}, PI_F * 0.5f, 1.0f, 0, false, true, 0.28f);
        }
    }

    // Palm trees along Ocean Drive promenade & beach.
    for (f32 z = -390.0f; z <= 390.0f; z += 19.0f) {
        bool near_street = false;
        for (int s = 0; s < GRID_LINES; ++s)
            if (std::abs(z - (GRID_START + GRID_STEP * s)) < 13.5f) near_street = true;
        if (near_street) continue;
        add_prop(PKind::Palm, {325.0f, 0.14f, z}, rand_range(-0.3f, 0.3f), rand_range(0.95f, 1.25f), 0, false, true, 0.35f);
        add_prop(PKind::Palm, {355.0f, 0.14f, z + 7.0f}, PI_F * 0.5f + rand_range(-0.5f, 0.5f), rand_range(0.9f, 1.2f), 0, false, true, 0.35f);
        if (static_cast<int>((z + 400.0f) / 19.0f) % 2 == 0) {
            add_prop(PKind::Palm, {368.0f + rand_range(-3.0f, 4.0f), ground_height(368.0f, z + 12.0f), z + 12.0f},
                     rand_range(0.0f, 6.28f), rand_range(0.85f, 1.15f), 0, false, true, 0.35f);
        }
    }

    // Beach helipad & speedboat pier props (pier baked by view; add decorative crates).
    add_prop(PKind::Helipad, {368.0f, ground_height(368.0f, -205.0f) - 0.02f, -205.0f}, 0.0f, 1.0f, 0, false, false, 0.0f);

    // Shipping container yard on west docks (stacked pairs).
    for (int row = 0; row < 14; ++row) {
        const f32 z = -315.0f + static_cast<f32>(row) * 45.0f;
        bool near_street = false;
        for (int s = 0; s < GRID_LINES; ++s)
            if (std::abs(z - (GRID_START + GRID_STEP * s)) < 19.0f) near_street = true;
        if (near_street) continue;
        for (int c = 0; c < 3; ++c) {
            const f32 x = -342.0f - static_cast<f32>(c) * 8.5f;
            add_prop(PKind::Container, {x, 0.12f, z}, 0.0f, 1.0f, (row + c) % 3, true, false, 3.2f);
            if ((row + c) % 2 == 0)
                add_prop(PKind::Container, {x, 2.72f, z}, 0.0f, 1.0f, (row + c + 1) % 3, false, false, 0.0f);
        }
        add_prop(PKind::PierCrate, {-334.5f, 0.12f, z + 12.0f}, 0.0f, 1.0f, 0, false, true, 0.7f);
    }

    // Stunt ramps: Stunt Park arena (center -20, 220), port yard, beach, downtown boulevard.
    struct RampSpec { f32 x, z, yaw; };
    const RampSpec ramps[] = {
        // Stunt Park fan (ramp rises toward local +Z: forward_of(yaw)).
        {-38.0f, 196.0f, 0.0f}, {-20.0f, 196.0f, 0.0f}, {-2.0f, 196.0f, 0.0f},
        {-20.0f, 248.0f, PI_F}, {6.0f, 220.0f, -PI_F * 0.5f}, {-46.0f, 220.0f, PI_F * 0.5f},
        // Beach launch ramps along sand (launch east over water or along beach!).
        {368.0f, -40.0f, PI_F * 0.5f}, {368.0f, 95.0f, PI_F * 0.5f}, {366.0f, -145.0f, 0.0f},
        // Downtown street ramps.
        {-74.0f, 20.0f, PI_F}, {48.0f, -60.0f, 0.0f}, {-10.0f, -212.0f, -PI_F * 0.5f},
        // Port dock jump toward water side.
        {-346.0f, -40.0f, -PI_F * 0.5f}, {-346.0f, 155.0f, -PI_F * 0.5f}
    };
    for (const auto& r : ramps) {
        add_prop(PKind::Ramp, {r.x, ground_height(r.x, r.z), r.z}, r.yaw, 1.0f, 0, false, false, 4.0f);
    }

    // Neon billboards on rooftops & promenade frames.
    for (usize i = 0; i < buildings.size(); i += 3) {
        const auto& b = buildings[i];
        if (b.max.y < 20.0f || b.max.y > 95.0f) continue;
        const f32 cx = (b.min.x + b.max.x) * 0.5f;
        add_prop(PKind::Billboard, {cx, b.max.y, b.max.z - 2.0f}, 0.0f, 1.15f, static_cast<int>(i / 3) % 4, false, false, 0.0f);
    }
    for (f32 z : {-250.0f, -110.0f, 30.0f, 170.0f, 300.0f}) {
        add_prop(PKind::Billboard, {322.5f, 0.14f, z}, PI_F * 0.5f, 1.05f, static_cast<int>(std::abs(z)) % 4, false, false, 0.0f);
    }

    // Mission & gameplay pickups scattered through the city.
    auto add_pickup = [&](PickupKind k, math::Vec3 p) {
        Pickup pk; pk.kind = k;
        p.y = surface_height(p.x, p.z) + 0.9f;
        pk.pos = p;
        pickups.push_back(pk);
    };
    add_pickup(PickupKind::Health, {-78.0f, 0.0f, -62.0f});
    add_pickup(PickupKind::Health, {40.0f, 0.0f, 190.0f});
    add_pickup(PickupKind::Health, {325.0f, 0.0f, 50.0f});
    add_pickup(PickupKind::Armor, {-75.0f, 0.0f, -92.0f});
    add_pickup(PickupKind::Armor, {-78.0f, 0.0f, 170.0f});
    add_pickup(PickupKind::Armor, {-140.0f, 0.0f, 96.0f});
    add_pickup(PickupKind::Bribe, {-80.0f, 0.0f, 22.0f});
    add_pickup(PickupKind::Bribe, {340.0f, 0.0f, -95.0f});
    add_pickup(PickupKind::Bribe, {-336.0f, 0.0f, -60.0f});
    add_pickup(PickupKind::Nitro, {0.0f, 0.0f, 220.0f});
    add_pickup(PickupKind::Nitro, {368.0f, 0.0f, 20.0f});
    add_pickup(PickupKind::Nitro, {-78.0f, 0.0f, 110.0f});
    for (int i = 0; i < 18; ++i) {
        const f32 x = GRID_START + GRID_STEP * static_cast<f32>(i % 6) + 8.0f;
        const f32 z = GRID_START + GRID_STEP * static_cast<f32>(i / 6) + 38.0f;
        add_pickup(PickupKind::Cash, {x, 0.0f, z});
    }
}

void Sim::spawn_initial_parked_cars() {
    vehicles.clear();
    next_vehicle_id_ = 1;

    struct Parked { render::VehicleArchetype a; f32 x, z, yaw; math::Vec3 col; };
    // Parked along road curbs (avenues at x=-320..280, streets at z=-320..280, road half width 11m).
    const Parked parked[] = {
        {render::VehicleArchetype::Super, -71.8f, -30.0f, PI_F, {0.95f, 0.12f, 0.14f}},
        {render::VehicleArchetype::Muscle, -71.8f, -45.0f, PI_F, {0.95f, 0.55f, 0.08f}},
        {render::VehicleArchetype::Taxi, -88.2f, 8.0f, 0.0f, {0.98f, 0.78f, 0.05f}},
        {render::VehicleArchetype::Sports, -88.2f, 24.0f, 0.0f, {0.08f, 0.65f, 0.85f}},
        {render::VehicleArchetype::Police, -62.0f, -71.8f, PI_F * 0.5f, {0.08f, 0.09f, 0.12f}},
        {render::VehicleArchetype::Police, 62.0f, 48.2f, -PI_F * 0.5f, {0.08f, 0.09f, 0.12f}},
        {render::VehicleArchetype::Super, 330.0f, -20.0f, PI_F, {1.0f, 0.25f, 0.6f}},
        {render::VehicleArchetype::Super, 330.0f, -28.0f, PI_F, {0.12f, 0.9f, 0.85f}},
        {render::VehicleArchetype::Sports, 330.0f, -36.0f, PI_F, {1.0f, 0.85f, 0.1f}},
        {render::VehicleArchetype::Muscle, -71.8f, 212.0f, 0.0f, {0.2f, 0.9f, 0.3f}},
        {render::VehicleArchetype::Super, -71.8f, 224.0f, 0.0f, {0.7f, 0.15f, 1.0f}},
        {render::VehicleArchetype::Truck, -334.0f, -90.0f, PI_F, {0.9f, 0.3f, 0.1f}},
        {render::VehicleArchetype::Van, 238.0f, 48.2f, -PI_F * 0.5f, {0.85f, 0.86f, 0.9f}}
    };
    for (const auto& p : parked) {
        const f32 y = surface_height(p.x, p.z);
        Vehicle* v = spawn_vehicle(p.a, math::Vec3(p.x, y, p.z), p.yaw, p.col, Vehicle::Ai::Parked);
        if (v) v->occupied = false; // parked cars have empty driver's seat ready to take
    }
}

void Sim::populate_traffic_and_peds() {
    // Ambient traffic along avenues & streets (right-hand lanes).
    const int target_cars = 54;
    int spawned = 0;
    int guard = 0;
    while (spawned < target_cars && guard++ < 500) {
        const bool along_z = (spawned % 2 == 0);
        const int line_idx = rand_int(0, GRID_LINES - 1);
        const f32 line = GRID_START + GRID_STEP * line_idx;
        const f32 along = rand_range(-315.0f, 335.0f);
        const int dir = (rand01() < 0.5f) ? 1 : -1;
        const f32 lane_off = (rand01() < 0.55f) ? 3.8f : 7.8f;

        math::Vec3 pos;
        f32 yaw;
        if (along_z) {
            // forward = (0,0,dir): right = (-dir, 0, 0). Right lane offset moves along right vector.
            pos = math::Vec3(line - static_cast<f32>(dir) * lane_off, 0.0f, along);
            yaw = (dir > 0) ? 0.0f : PI_F;
        } else {
            // forward = (dir,0,0) -> yaw = dir * PI/2 (sin = dir). right = (0, 0, dir).
            pos = math::Vec3(along, 0.0f, line + static_cast<f32>(dir) * lane_off);
            yaw = (dir > 0) ? PI_F * 0.5f : -PI_F * 0.5f;
        }
            // Keep clear of player spawn & initial parked showcase curb cars.
        if (pos.x > -93.0f && pos.x < -67.0f && pos.z > -52.0f && pos.z < 32.0f) continue;
        bool clear = true;
        for (const auto& v : vehicles) {
            if (dist2_xz(v.pos, pos) < 120.0f) { clear = false; break; }
        }
        if (!clear) continue;

        render::VehicleArchetype arch;
        const int r = rand_int(0, 11);
        if (r < 3) arch = render::VehicleArchetype::Sports;
        else if (r < 5) arch = render::VehicleArchetype::Taxi;
        else if (r < 7) arch = render::VehicleArchetype::SUV;
        else if (r < 9) arch = render::VehicleArchetype::Muscle;
        else if (r < 10) arch = render::VehicleArchetype::Van;
        else arch = (rand01() < 0.5f) ? render::VehicleArchetype::Super : render::VehicleArchetype::Truck;

        Vehicle* v = spawn_vehicle(arch, pos, yaw, random_car_color(), Vehicle::Ai::Traffic);
        if (v) {
            v->road_axis = along_z ? 0 : 1;
            v->road_coord = line;
            v->dir = dir;
            v->lane_off = lane_off;
            v->speed = rand_range(10.0f, 15.0f);
            v->vel = forward_of(yaw) * v->speed;
            v->next_node_coord = 0.0f;
            // Set next intersection ahead of the car along its direction.
            if (along_z) {
                for (int j = 0; j < GRID_LINES; ++j) {
                    const f32 iz = GRID_START + GRID_STEP * j;
                    if ((dir > 0 && iz > along + 2.0f) || (dir < 0 && iz < along - 2.0f)) {
                        if (std::abs(iz - along) < std::abs(v->next_node_coord - along) || v->next_node_coord == 0.0f) {
                            if (dir > 0 ? (v->next_node_coord == 0.0f || iz < v->next_node_coord)
                                        : (v->next_node_coord == 0.0f || iz > v->next_node_coord)) {
                                v->next_node_coord = iz;
                            }
                        }
                    }
                }
            } else {
                for (int i = 0; i < GRID_LINES; ++i) {
                    const f32 ix = GRID_START + GRID_STEP * i;
                    if (dir > 0 ? (ix > along + 2.0f) : (ix < along - 2.0f)) {
                        if (v->next_node_coord == 0.0f) v->next_node_coord = ix;
                        else if (dir > 0 ? (ix < v->next_node_coord) : (ix > v->next_node_coord)) v->next_node_coord = ix;
                    }
                }
            }
            if (v->next_node_coord == 0.0f && std::abs(v->next_node_coord - along) > 1.0f) {
                v->next_node_coord = (dir > 0) ? GRID_START + GRID_STEP * (GRID_LINES - 1) : GRID_START;
            }
            spawned++;
        }
    }

    // Pedestrians walking on block sidewalk loops.
    peds.clear();
    static const math::Vec3 shirts[] = {
        {0.9f, 0.2f, 0.2f}, {0.15f, 0.45f, 0.9f}, {0.95f, 0.8f, 0.15f}, {0.2f, 0.75f, 0.4f},
        {0.85f, 0.85f, 0.88f}, {0.6f, 0.2f, 0.8f}, {0.95f, 0.5f, 0.15f}, {0.15f, 0.75f, 0.8f}
    };
    static const math::Vec3 skins[] = {
        {0.82f, 0.62f, 0.48f}, {0.62f, 0.44f, 0.32f}, {0.42f, 0.28f, 0.20f}, {0.88f, 0.70f, 0.56f}
    };
    const int target_peds = 95;
    for (int i = 0; i < target_peds; ++i) {
        const int gx = rand_int(0, GRID_LINES - 2);
        const int gz = rand_int(0, GRID_LINES - 2);
        Ped p;
        p.block_idx = gx * 10 + gz;
        p.path_s = rand_range(0.0f, 4.0f * 94.0f);
        p.path_dir = (rand01() < 0.5f) ? 1 : -1;
        p.shirt = shirts[rand_int(0, 7)];
        p.skin = skins[rand_int(0, 3)];
        p.hair = math::Vec3(rand_range(0.05f, 0.35f), rand_range(0.04f, 0.25f), 0.05f);
        p.speed = 0.0f;
        peds.push_back(p);
    }
}

// ---- Vehicle spawning -----------------------------------------------------------

Vehicle* Sim::spawn_vehicle(render::VehicleArchetype arch, math::Vec3 pos, f32 yaw,
                            math::Vec3 paint, Vehicle::Ai ai) {
    if (vehicles.size() > 240) return nullptr;
    Vehicle v;
    v.id = next_vehicle_id_++;
    v.kind = VKind::Car;
    v.arch = arch;
    v.pos = pos;
    v.pos.y = std::max(pos.y, surface_height(pos.x, pos.z));
    v.yaw = yaw;
    v.paint = paint;
    v.ai = ai;
    v.occupied = (ai != Vehicle::Ai::Parked);
    v.label = arch_label(arch);
    v.dims = arch_dims(arch);
    vehicle_perf(arch, v.max_speed, v.accel);
    if (arch == render::VehicleArchetype::Taxi) v.paint = math::Vec3(0.98f, 0.78f, 0.05f);
    if (arch == render::VehicleArchetype::Police) {
        v.paint = math::Vec3(0.08f, 0.09f, 0.12f);
        v.siren = (ai == Vehicle::Ai::Police);
    }
    vehicles.push_back(v);
    return &vehicles.back();
}

Vehicle* Sim::spawn_helicopter(math::Vec3 pos, f32 yaw, bool police, bool parked) {
    Vehicle v;
    v.id = next_vehicle_id_++;
    v.kind = VKind::Heli;
    v.pos = pos;
    v.yaw = yaw;
    v.dims = math::Vec3(11.0f, 3.9f, 3.2f); // fuselage length, height, width (rotor wider)
    v.max_speed = 46.0f;
    v.accel = 20.0f;
    v.label = police ? "VCPD AIR SUPPORT" : "MAVERICK HELI";
    v.paint = police ? math::Vec3(0.10f, 0.16f, 0.32f) : math::Vec3(0.86f, 0.18f, 0.12f);
    v.ai = (police && !parked) ? Vehicle::Ai::Police : Vehicle::Ai::Parked;
    v.occupied = !parked || police;
    v.siren = false;
    v.rotor = rand_range(0.0f, 6.0f);
    vehicles.push_back(v);
    return &vehicles.back();
}

Vehicle* Sim::spawn_speedboat(math::Vec3 pos, f32 yaw) {
    Vehicle v;
    v.id = next_vehicle_id_++;
    v.kind = VKind::Boat;
    v.pos = pos;
    v.yaw = yaw;
    v.dims = math::Vec3(7.5f, 2.2f, 2.8f);
    v.max_speed = 28.0f;
    v.accel = 14.0f;
    v.label = "JETMAX SPEEDBOAT";
    v.paint = math::Vec3(0.95f, 0.95f, 0.98f);
    v.ai = Vehicle::Ai::Parked;
    v.occupied = false;
    vehicles.push_back(v);
    return &vehicles.back();
}

// ---- Queries --------------------------------------------------------------------

Vehicle* Sim::find_vehicle(int id) {
    for (auto& v : vehicles) if (v.id == id) return &v;
    return nullptr;
}

const Vehicle* Sim::find_vehicle(int id) const {
    for (const auto& v : vehicles) if (v.id == id) return &v;
    return nullptr;
}

int Sim::vehicle_near(const math::Vec3& p, f32 radius) const {
    int best = -1;
    f32 best_d = radius * radius;
    for (const auto& v : vehicles) {
        if (v.kind != VKind::Car && v.kind != VKind::Heli && v.kind != VKind::Boat) continue;
        if (v.destroyed) continue;
        // Distance to oriented vehicle footprint (approx circle chain min distance).
        f32 dmin = 1e30f;
        const f32 L = v.dims.x;
        for (f32 t : {-0.30f, 0.0f, 0.30f}) {
            const math::Vec3 c = v.pos + forward_of(v.yaw) * (L * t);
            const f32 dx = p.x - c.x, dz = p.z - c.z;
            dmin = std::min(dmin, std::sqrt(dx * dx + dz * dz) - v.dims.z * 0.48f);
        }
        // Helicopter body check.
        const f32 d = std::max(0.0f, dmin);
        if (d * d < best_d && std::abs(p.y - v.pos.y) < 4.5f) {
            best_d = d * d;
            best = v.id;
        }
    }
    return best;
}

f32 Sim::ground_height(f32 x, f32 z) const {
    // Beach slope east of promenade, island ground elsewhere, west dock ramp to sea.
    if (x >= BEACH_START_X) {
        return std::max(-3.2f, 0.05f - (x - BEACH_START_X) * 0.018f);
    }
    if (x < -402.0f) {
        return std::max(-3.2f, 0.05f - (-402.0f - x) * 0.035f);
    }
    if (std::abs(z) > 428.0f) {
        const f32 over = std::abs(z) - 428.0f;
        return std::max(-3.2f, -over * 0.05f);
    }
    return 0.0f;
}

f32 Sim::surface_height(f32 x, f32 z) const {
    // Pier deck (wooden boardwalk over ocean) at z in [-74, -56], x in [354, 426].
    if (x >= BEACH_START_X && x <= 426.0f && z >= -74.0f && z <= -56.0f) return 0.36f;

    // Helipads slightly raised: park & beach pads.
    if (dist2_xz(math::Vec3(x, 0, z), math::Vec3(-112.0f, 0, 126.0f)) < 95.0f) return 0.24f;

    const f32 g = ground_height(x, z);
    if (x >= BEACH_START_X - 0.5f || g < -0.05f) return std::max(g, WATER_LEVEL - 0.2f);

    // Grid block sidewalks & lots.
    if (x >= GRID_START - BLOCK_HALF && x <= GRID_START + GRID_STEP * (GRID_LINES - 1) + BLOCK_HALF &&
        z >= GRID_START - BLOCK_HALF && z <= GRID_START + GRID_STEP * (GRID_LINES - 1) + BLOCK_HALF) {
        // Check distance to nearest grid road center along X and Z.
        const f32 fx = (x - GRID_START) / GRID_STEP;
        const f32 fz = (z - GRID_START) / GRID_STEP;
        const f32 dx_road = std::abs(fx - std::round(fx)) * GRID_STEP;
        const f32 dz_road = std::abs(fz - std::round(fz)) * GRID_STEP;
        if (dx_road > ROAD_HALF && dz_road > ROAD_HALF) {
            // Inside a city block parcel -> raised sidewalk / concrete apron.
            return SIDEWALK_Y;
        }
    }
    // Ocean Drive promenade sidewalk.
    if (x > 326.0f && x < 327.0f) return SIDEWALK_Y;
    if (x > 291.0f && x < 295.0f) return SIDEWALK_Y;
    // West port concrete apron.
    if (x < GRID_START - ROAD_HALF && x > -402.0f) return 0.12f;
    return 0.0f;
}

bool Sim::point_in_building(const math::Vec3& p, f32 margin) const {
    for (const auto& b : buildings) {
        if (p.x > b.min.x - margin && p.x < b.max.x + margin &&
            p.z > b.min.z - margin && p.z < b.max.z + margin &&
            p.y > b.min.y - 0.5f && p.y < b.max.y + margin) {
            return true;
        }
    }
    return false;
}

bool Sim::resolve_circle_buildings(math::Vec3& pos, f32 radius) const {
    bool hit = false;
    for (const auto& b : buildings) {
        if (pos.y >= b.max.y - 0.2f) continue; // above roof
        const f32 cx = clampf(pos.x, b.min.x, b.max.x);
        const f32 cz = clampf(pos.z, b.min.z, b.max.z);
        f32 dx = pos.x - cx, dz = pos.z - cz;
        const f32 d2 = dx * dx + dz * dz;
        if (d2 < radius * radius) {
            hit = true;
            if (d2 > 1e-8f) {
                const f32 d = std::sqrt(d2);
                const f32 push = radius - d + 0.001f;
                pos.x += dx / d * push;
                pos.z += dz / d * push;
            } else {
                // Center inside AABB: push along smallest penetration axis.
                const f32 pl = pos.x - b.min.x, pr = b.max.x - pos.x;
                const f32 pn = pos.z - b.min.z, ps = b.max.z - pos.z;
                const f32 m = std::min(std::min(pl, pr), std::min(pn, ps));
                if (m == pl) pos.x = b.min.x - radius;
                else if (m == pr) pos.x = b.max.x + radius;
                else if (m == pn) pos.z = b.min.z - radius;
                else pos.z = b.max.z + radius;
            }
        }
    }
    return hit;
}

math::Vec3 Sim::resolve_camera_boom(const math::Vec3& from, const math::Vec3& to) const {
    // March along camera boom; stop before entering any building AABB (expanded 0.5m).
    math::Vec3 best = to;
    const int steps = 28;
    for (int i = 1; i <= steps; ++i) {
        const f32 t = static_cast<f32>(i) / steps;
        const math::Vec3 p = lerp3(from, to, t);
        bool inside = false;
        for (const auto& b : buildings) {
            if (p.x > b.min.x - 0.5f && p.x < b.max.x + 0.5f &&
                p.z > b.min.z - 0.5f && p.z < b.max.z + 0.5f &&
                p.y > b.min.y && p.y < b.max.y + 0.5f) {
                inside = true; break;
            }
        }
        if (inside) {
            const f32 safe_t = std::max(0.08f, static_cast<f32>(i - 1) / steps);
            best = lerp3(from, to, safe_t);
            break;
        }
    }
    const f32 min_y = surface_height(best.x, best.z) + 0.55f;
    if (best.y < min_y) best.y = min_y;
    return best;
}

bool Sim::has_clear_line(const math::Vec3& a, const math::Vec3& b) const {
    for (const auto& bl : buildings) {
        if (bl.max.y < std::min(a.y, b.y)) continue;
        if (seg_intersects_aabb_2d(a, b, bl.min.x, bl.max.x, bl.min.z, bl.max.z)) return false;
    }
    return true;
}

std::string Sim::district_at(const math::Vec3& p) const {
    if (p.x > 352.0f) return (p.x > 390.0f) ? "ATLANTIC OCEAN" : "VICE BEACH";
    if (p.x > 290.0f) return "OCEAN DRIVE";
    if (p.x < -331.0f) return "PORT AUTHORITY";
    if (dist2_xz(p, math::Vec3(-140.0f, 0, 100.0f)) < 52.0f * 52.0f) return "CENTRAL PARK";
    if (dist2_xz(p, math::Vec3(-20.0f, 0, 220.0f)) < 52.0f * 52.0f) return "STUNT PARK";
    if (p.z < -230.0f) return "NORTH DOWNTOWN";
    if (p.x > 170.0f) return "ART DECO DISTRICT";
    if (p.z > 160.0f) return "SOUTH VICE";
    return "DOWNTOWN NEON";
}

int Sim::light_state(int axis) const {
    const f32 t = std::fmod(traffic_clock, 32.0f);
    if (axis == 0) {
        if (t < 12.0f) return 2;        // green
        if (t < 15.0f) return 1;        // yellow
        return 0;                        // red
    } else {
        if (t >= 16.0f && t < 28.0f) return 2;
        if (t >= 28.0f && t < 31.0f) return 1;
        return 0;
    }
}

// ---- Enter / exit vehicle & carjacking --------------------------------------------

bool Sim::try_enter_or_exit_vehicle() {
    if (wasted || busted) return false;
    if (in_vehicle_id >= 0) {
        Vehicle* v = find_vehicle(in_vehicle_id);
        if (!v) { in_vehicle_id = -1; return false; }
        // Exit on left side (driver side).
        math::Vec3 side = -right_of(v->yaw) * (v->dims.z * 0.5f + 1.1f);
        math::Vec3 p = v->pos + side;
        resolve_circle_buildings(p, 0.45f);
        p.y = std::max(v->pos.y, surface_height(p.x, p.z));
        player_body.pos = p;
        player_body.vel = v->vel * 0.4f;
        player_body.yaw = v->yaw;
        const bool was_flying = (v->kind == VKind::Heli && (v->pos.y - surface_height(p.x, p.z)) > 10.0f);
        v->ai = Vehicle::Ai::Parked;
        v->occupied = false;
        if (v->kind != VKind::Heli) {
            v->speed *= 0.6f;
        }
        in_vehicle_id = -1;
        parachuting = was_flying;
        sounds.push_back({SoundKind::CarDoor, p, 0.6f});
        cam.initialized = false;
        return true;
    }

    const int id = vehicle_near(player_body.pos, 5.2f);
    if (id < 0) return false;
    Vehicle* v = find_vehicle(id);
    if (!v || v->destroyed) return false;

    // Carjacking: if NPC driver inside, pull them out onto pavement!
    if (v->occupied) {
        Ped thief_victim;
        thief_victim.pos = v->pos - right_of(v->yaw) * (v->dims.z * 0.5f + 1.2f);
        resolve_circle_buildings(thief_victim.pos, 0.4f);
        thief_victim.pos.y = surface_height(thief_victim.pos.x, thief_victim.pos.z);
        thief_victim.shirt = math::Vec3(0.3f, 0.5f, 0.8f);
        thief_victim.pants = math::Vec3(0.15f, 0.15f, 0.2f);
        thief_victim.fleeing = true;
        thief_victim.flee_timer = 12.0f;
        thief_victim.yaw = v->yaw + PI_F;
        peds.push_back(thief_victim);
        carjacks_count++;
        sounds.push_back({SoundKind::CarDoor, v->pos, 1.0f});
        if (v->ai == Vehicle::Ai::Traffic || v->ai == Vehicle::Ai::Police) {
            add_crime(v->ai == Vehicle::Ai::Police ? 65.0f : 34.0f, v->pos);
        }
    } else {
        sounds.push_back({SoundKind::CarDoor, v->pos, 0.8f});
    }

    v->occupied = true;
    v->ai = Vehicle::Ai::Parked; // player-controlled flag via in_vehicle_id
    v->turning = false;
    if (v->kind == VKind::Car) {
        // If driverless rolling, take control cleanly.
        v->steer = 0.0f;
    }
    if (v->ai == Vehicle::Ai::Police || v->label.find("VCPD") != std::string::npos) {
        v->siren = true; // cop cars start with lights & sirens ready
    }
    in_vehicle_id = v->id;
    player_body.pos = v->pos;
    cam.initialized = false;
    return true;
}

// ---- Vehicle physics ------------------------------------------------------------

bool Sim::car_on_ramp_surface(const Vehicle& v, f32& out_y) const {
    bool on_any = false;
    f32 best_y = -1e9f;
    for (const auto& p : props) {
        if (p.kind != PKind::Ramp || p.knocked) continue;
        const f32 dx = v.pos.x - p.pos.x, dz = v.pos.z - p.pos.z;
        if (dx * dx + dz * dz > 18.0f * 18.0f) continue;
        const f32 c = std::cos(p.yaw), s = std::sin(p.yaw);
        const f32 lx = c * dx - s * dz;
        const f32 lz = s * dx + c * dz;
        if (std::abs(lx) <= 4.15f * p.scale && lz >= -7.2f * p.scale && lz <= 7.25f * p.scale) {
            const f32 t = clampf((lz + 7.0f * p.scale) / (14.0f * p.scale), 0.0f, 1.08f);
            const f32 ry = p.pos.y + t * 4.2f * p.scale;
            if (v.pos.y >= ry - 0.85f && v.pos.y <= ry + 1.6f) {
                best_y = std::max(best_y, ry);
                on_any = true;
            }
        }
    }
    if (on_any) out_y = best_y;
    return on_any;
}

void Sim::emit_skid(math::Vec3 pos, f32 yaw, f32 len) {
    SkidMark& s = skids[skid_head % skids.size()];
    ++skid_head;
    s.pos = pos;
    s.yaw = yaw;
    s.len = len;
    s.alpha = 0.62f;
}

void Sim::step_car_physics(Vehicle& v, f32 dt, const InputState& in, bool player_controlled) {
    if (v.destroyed) {
        v.wreck_timer += dt;
        v.speed *= std::max(0.0f, 1.0f - 3.0f * dt);
        v.vel = v.vel * std::max(0.0f, 1.0f - 3.0f * dt);
        v.pos.x += v.vel.x * dt; v.pos.z += v.vel.z * dt;
        v.vy -= GRAVITY * dt;
        v.pos.y += v.vy * dt;
        const f32 gy = surface_height(v.pos.x, v.pos.z);
        if (v.pos.y < gy) { v.pos.y = gy; v.vy = 0.0f; }
        if (std::fmod(v.wreck_timer, 0.12f) < dt) {
            fx.push_back({FxKind::Smoke, v.pos + math::Vec3(0, 1.1f, 0), math::Vec3(0, 2.2f, 0), 2.4f, {0.14f, 0.14f, 0.15f}, 1});
            if (v.wreck_timer < 14.0f)
                fx.push_back({FxKind::Fire, v.pos + math::Vec3(0, 0.9f, 0.4f), math::Vec3(0, 1.8f, 0), 1.6f, {1.0f, 0.45f, 0.1f}, 1});
        }
        return;
    }

    v.braking = false;
    v.boosting = false;

    const f32 eff_max = v.max_speed * (v.boosting ? 1.35f : 1.0f); // placeholder updated below
    (void)eff_max;
    bool want_boost = player_controlled && in.sprint && in.move_y > 0.05f && v.nitro > 2.0f;
    if (want_boost) {
        v.boosting = true;
        v.nitro = std::max(0.0f, v.nitro - 28.0f * dt);
        fx.push_back({FxKind::NitroFlame, v.pos - forward_of(v.yaw) * (v.dims.x * 0.48f) + math::Vec3(0, 0.42f, 0),
                      -forward_of(v.yaw) * 8.0f, 0.85f, {0.25f, 0.65f, 1.0f}, 2});
    } else {
        const f32 regen = (v.drifting ? 20.0f : 8.0f);
        v.nitro = std::min(100.0f, v.nitro + regen * dt);
    }
    const f32 max_spd = v.max_speed * (v.boosting ? 1.36f : 1.0f);

    if (player_controlled) {
        const f32 throttle = clampf(in.move_y, -1.0f, 1.0f);
        v.steer = lerp_angle(v.steer, clampf(in.move_x, -1.0f, 1.0f) * 0.56f, 1.0f - std::exp(-11.0f * dt));

        f32 long_a = 0.0f;
        if (throttle > 0.0f) {
            const f32 cap = clampf(1.0f - std::pow(clampf(v.speed / max_spd, 0.0f, 1.2f), 3.0f), 0.0f, 1.0f);
            long_a = v.accel * throttle * cap * (v.boosting ? 1.7f : 1.0f);
            if (v.speed < -0.5f) long_a = v.accel * 1.8f; // braking out of reverse
            v.braking = (v.speed < -1.0f);
        } else if (throttle < 0.0f) {
            if (v.speed > 1.2f) {
                long_a = throttle * 34.0f; // strong brake
                v.braking = true;
            } else {
                long_a = throttle * 12.0f; // reverse
                if (v.speed < -11.5f) long_a = 0.0f;
            }
        } else {
            // Engine braking / rolling resistance.
            const f32 drag = 2.6f + std::abs(v.speed) * 0.14f;
            if (std::abs(v.speed) <= drag * dt) v.speed = 0.0f;
            else v.speed -= (v.speed > 0.0f ? 1.0f : -1.0f) * drag * dt;
        }

        if (in.handbrake) {
            v.braking = true;
            const f32 hb = 15.0f * dt;
            if (std::abs(v.speed) <= hb) v.speed = 0.0f;
            else v.speed -= (v.speed > 0.0f ? 1.0f : -1.0f) * hb;
        }

        v.speed += long_a * dt;

        // Steering angular rate (bicycle model dyaw/dt = -(v/L)*tan(steer_right) + drift boost).
        const f32 abs_sp = std::abs(v.speed);
        f32 yaw_rate = 0.0f; // positive = yaw increases (left turn)
        if (abs_sp > 0.25f) {
            v.drifting = (in.handbrake && abs_sp > 7.0f && std::abs(v.steer) > 0.08f) ||
                         (abs_sp > 20.0f && std::abs(v.steer) > 0.40f);
            const f32 hb_boost = v.drifting ? 1.45f : 1.0f;
            yaw_rate = -(v.speed / 2.7f) * std::tan(v.steer) * hb_boost;
        } else {
            v.drifting = false;
        }
        v.yaw = wrap_angle(v.yaw + yaw_rate * dt);

        // Traction: blend velocity vector toward heading*speed. Low grip during drift.
        const math::Vec3 fwd = forward_of(v.yaw);
        const math::Vec3 desired_vel = fwd * v.speed;
        const f32 grip = v.in_air ? 0.25f : (v.drifting ? 2.35f : 9.5f);
        v.vel.x += (desired_vel.x - v.vel.x) * (1.0f - std::exp(-grip * dt));
        v.vel.z += (desired_vel.z - v.vel.z) * (1.0f - std::exp(-grip * dt));

        // Visual body roll from cornering and pitch from acceleration.
        const f32 target_roll = clampf(yaw_rate * v.speed * 0.012f, -0.12f, 0.12f);
        v.roll = lerp_angle(v.roll, target_roll, 1.0f - std::exp(-8.0f * dt));
    } else {
        // Non-player cars: AI sets v.speed and desired yaw delta through v.steer.
        v.steer = clampf(v.steer, -0.6f, 0.6f);
        const f32 steer_rate = (std::abs(v.speed) > 0.2f) ? (v.speed / 2.9f) * std::tan(v.steer) : 0.0f;
        v.yaw = wrap_angle(v.yaw - steer_rate * dt);
        const math::Vec3 desired_vel = forward_of(v.yaw) * v.speed;
        v.vel.x += (desired_vel.x - v.vel.x) * (1.0f - std::exp(-10.0f * dt));
        v.vel.z += (desired_vel.z - v.vel.z) * (1.0f - std::exp(-10.0f * dt));
        v.drifting = false;
        v.roll = lerp_angle(v.roll, clampf(-steer_rate * v.speed * 0.01f, -0.1f, 0.1f), 1.0f - std::exp(-8.0f * dt));
    }

    // Integrate planar position.
    v.pos.x += v.vel.x * dt;
    v.pos.z += v.vel.z * dt;

    // Ground / ramp / airborne vertical dynamics.
    bool on_ramp = false;
    f32 ramp_surface_y = 0.0f, ramp_local_z = 0.0f, ramp_yaw = 0.0f;
    for (const auto& p : props) {
        if (p.kind != PKind::Ramp || p.knocked) continue;
        const f32 dx = v.pos.x - p.pos.x, dz = v.pos.z - p.pos.z;
        if (dx * dx + dz * dz > 400.0f) continue;
        const f32 c = std::cos(p.yaw), s = std::sin(p.yaw);
        const f32 lx = c * dx - s * dz, lz = s * dx + c * dz;
        if (std::abs(lx) <= 4.15f * p.scale && lz >= -7.2f * p.scale && lz <= 7.6f * p.scale) {
            const f32 t = clampf((lz + 7.0f * p.scale) / (14.0f * p.scale), 0.0f, 1.08f);
            const f32 ry = p.pos.y + t * 4.2f * p.scale;
            if (v.pos.y >= ry - 0.85f && v.pos.y <= ry + 1.35f && v.vy <= 3.0f) {
                if (!on_ramp || ry > ramp_surface_y) {
                    on_ramp = true;
                    ramp_surface_y = ry;
                    ramp_local_z = lz;
                    ramp_yaw = p.yaw;
                }
            }
        }
    }

    if (on_ramp && !v.in_air) {
        const f32 up_along = math::dot(v.vel, forward_of(ramp_yaw));
        if (ramp_local_z > 6.0f && up_along > 8.0f) {
            // Launch off the lip into a ballistic stunt jump!
            v.in_air = true;
            v.jump_start_y = v.pos.y;
            v.vy = up_along * 0.40f + 1.5f;
            v.air_time = 0.0f;
            v.pitch = -0.26f;
            if (player_controlled) ramps_hit++;
        } else {
            v.pos.y = ramp_surface_y;
            v.vy = std::max(0.0f, up_along) * 0.30f;
            const f32 slope_pitch = -0.28f * std::cos(wrap_angle(v.yaw - ramp_yaw));
            v.pitch = lerp_angle(v.pitch, slope_pitch, 1.0f - std::exp(-12.0f * dt));
            v.air_time = 0.0f;
        }
    }

    if (!on_ramp || v.in_air) {
        if (v.in_air) {
            v.pitch = lerp_angle(v.pitch, clampf(v.vy * 0.016f, -0.34f, 0.20f), 1.0f - std::exp(-3.0f * dt));
            // Mild air yaw control so players can line up landings.
            if (player_controlled) v.yaw = wrap_angle(v.yaw - in.move_x * 0.75f * dt);
        } else {
            v.pitch = lerp_angle(v.pitch, 0.0f, 1.0f - std::exp(-8.0f * dt));
        }
        v.vy -= GRAVITY * dt;
        v.pos.y += v.vy * dt;
        const f32 gy = surface_height(v.pos.x, v.pos.z);
        if (v.pos.y > gy + 0.32f) {
            if (!v.in_air) { v.in_air = true; v.jump_start_y = v.pos.y; v.air_time = 0.0f; }
            v.air_time += dt;
            if (player_controlled) last_ramp_air = v.air_time;
            max_altitude_reached = std::max(max_altitude_reached, v.pos.y);
        } else if (v.in_air) {
            const f32 impact = -v.vy;
            v.pos.y = gy;
            v.vy = 0.0f;
            v.in_air = false;
            if (player_controlled && v.air_time > 0.75f && !v.destroyed) {
                const f32 bonus = 120.0f + v.air_time * 150.0f;
                cash += bonus;
                v.last_stunt_bonus = bonus;
                v.stunt_banner_timer = 3.2f;
                last_ramp_air = v.air_time;
            }
            v.air_time = 0.0f;
            v.pitch = 0.06f;
            if (impact > 6.0f) {
                sounds.push_back({SoundKind::JumpLand, v.pos, clampf(impact / 20.0f, 0.3f, 1.5f)});
                fx.push_back({FxKind::Smoke, v.pos, math::Vec3(0, 1.5f, 0), 2.0f, {0.55f, 0.52f, 0.48f}, 8});
                if (impact > 18.0f) apply_damage_to_vehicle(v, (impact - 18.0f) * 1.8f, false);
            }
        } else {
            v.pos.y = gy;
            if (v.vy < 0.0f) v.vy = 0.0f;
        }
    }

    // Wheel rotation & tire smoke / skid marks when drifting or braking hard.
    const f32 wheel_r = 0.36f;
    v.wheel_spin += v.speed * dt / wheel_r;
    const math::Vec3 right = right_of(v.yaw);
    if (!v.in_air && (v.drifting || (v.braking && std::abs(v.speed) > 12.0f))) {
        for (f32 side : {-0.82f, 0.82f}) {
            const math::Vec3 wp = v.pos - forward_of(v.yaw) * (v.dims.x * 0.28f) + right * side;
            if (player_controlled || rand01() < 0.35f) {
                emit_skid(math::Vec3(wp.x, surface_height(wp.x, wp.z) + 0.025f, wp.z), v.yaw, std::max(0.6f, std::abs(v.speed) * dt));
                fx.push_back({FxKind::Smoke, wp + math::Vec3(0, 0.2f, 0), math::Vec3(rand_range(-0.8f, 0.8f), 1.2f, rand_range(-0.8f, 0.8f)),
                              1.4f, {0.78f, 0.78f, 0.80f}, 1});
            }
        }
    }

    // Damage smoke & fire states.
    if (v.health < 38.0f && std::fmod(sim_time + v.id * 0.13f, 0.10f) < dt * 1.5f) {
        const math::Vec3 hood = v.pos + forward_of(v.yaw) * (v.dims.x * 0.32f) + math::Vec3(0, v.dims.y * 0.75f, 0);
        fx.push_back({FxKind::Smoke, hood, math::Vec3(0, 2.6f, 0), 1.6f, {0.18f, 0.18f, 0.19f}, 1});
        if (v.health < 16.0f)
            fx.push_back({FxKind::Fire, hood, math::Vec3(0, 1.6f, 0), 1.1f, {1.0f, 0.5f, 0.1f}, 1});
    }

    // Vehicle vs buildings collision (3-circle footprint).
    f32 impact_speed = 0.0f;
    math::Vec3 total_push(0, 0, 0);
    const f32 L = v.dims.x, R = v.dims.z * 0.47f;
    for (f32 t : {-0.31f, 0.0f, 0.31f}) {
        math::Vec3 cp = v.pos + forward_of(v.yaw) * (L * t);
        math::Vec3 before = cp;
        if (resolve_circle_buildings(cp, R)) {
            const math::Vec3 push = cp - before;
            total_push = total_push + push;
            for (const auto& b : buildings) {
                if (std::abs((before.x) - clampf(before.x, b.min.x, b.max.x)) < R + 0.1f &&
                    std::abs((before.z) - clampf(before.z, b.min.z, b.max.z)) < R + 0.1f) {
                    const f32 nx = push.x, nz = push.z;
                    const f32 nl = std::sqrt(nx * nx + nz * nz);
                    if (nl > 1e-5f) {
                        const f32 vn = -(v.vel.x * (nx / nl) + v.vel.z * (nz / nl));
                        impact_speed = std::max(impact_speed, vn);
                    }
                }
            }
        }
    }
    if (total_push.length_sq() > 1e-8f) {
        v.pos.x += total_push.x * 0.85f;
        v.pos.z += total_push.z * 0.85f;
        // Remove velocity component into walls.
        for (const auto& b : buildings) {
            // Compute closest point normal for velocity reflection.
            if (v.pos.y >= b.max.y) continue;
            const math::Vec3 c(clampf(v.pos.x, b.min.x, b.max.x), 0, clampf(v.pos.z, b.min.z, b.max.z));
            math::Vec3 n = math::Vec3(v.pos.x - c.x, 0, v.pos.z - c.z);
            if (n.length_sq() > 1e-6f && n.length_sq() < (R * 2.2f) * (R * 2.2f)) {
                n.normalize();
                const f32 vn = math::dot(v.vel, n);
                if (vn < 0.0f) v.vel = v.vel - n * (vn * 1.3f); // slight bounce
            }
        }
        v.speed = math::dot(v.vel, forward_of(v.yaw));
        if (impact_speed > 4.5f) {
            const f32 dmg = (impact_speed - 4.5f) * 2.3f;
            apply_damage_to_vehicle(v, dmg, false);
            sounds.push_back({SoundKind::Crash, v.pos, clampf(impact_speed / 25.0f, 0.2f, 1.4f)});
            fx.push_back({FxKind::Spark, v.pos + forward_of(v.yaw) * (L * 0.4f), -v.vel * 0.2f, 1.0f, {1.0f, 0.8f, 0.3f}, 10});
            if (player_controlled) {
                cam.shake = std::min(1.5f, cam.shake + impact_speed * 0.035f);
                add_crime(impact_speed * 0.8f, v.pos);
            }
        }
    }

    // Vehicle vs solid props & knockable props (lamps, trees, benches, hydrants).
    for (auto& p : props) {
        if (p.knocked) continue;
        if (p.kind != PKind::Palm && p.kind != PKind::ParkTree && p.kind != PKind::Lamp &&
            p.kind != PKind::Bench && p.kind != PKind::Hydrant && p.kind != PKind::Dumpster &&
            p.kind != PKind::Container && p.kind != PKind::TrafficLight && p.kind != PKind::BusStop &&
            p.kind != PKind::PierCrate) continue;
        const f32 dx = v.pos.x - p.pos.x, dz = v.pos.z - p.pos.z;
        const f32 min_d = R + p.radius + 0.2f;
        if (dx * dx + dz * dz > min_d * min_d || std::abs(v.pos.y - p.pos.y) > 3.5f) continue;
        const f32 sp = std::sqrt(v.vel.x * v.vel.x + v.vel.z * v.vel.z);
        if (p.knockable && sp > 6.0f && p.kind != PKind::Container) {
            // Knock prop flying!
            p.knocked = true;
            p.knock_time = 0.0f;
            const math::Vec3 dir = (sp > 0.1f) ? math::Vec3(v.vel.x / sp, 0, v.vel.z / sp) : forward_of(v.yaw);
            p.knock_vel = dir * (sp * 0.85f) + math::Vec3(0, 5.0f + sp * 0.15f, 0);
            p.knock_rot_vel = rand_range(4.0f, 11.0f);
            if (p.kind == PKind::Hydrant) {
                fx.push_back({FxKind::WaterJet, math::Vec3(p.pos.x, p.pos.y + 0.2f, p.pos.z), math::Vec3(0, 12.0f, 0), 1.5f, {0.5f, 0.8f, 1.0f}, 40});
            }
            fx.push_back({FxKind::Spark, p.pos + math::Vec3(0, 0.8f, 0), -dir * 3.0f, 1.0f, {1.0f, 0.8f, 0.4f}, 8});
            sounds.push_back({SoundKind::Crash, p.pos, 0.4f});
            if (player_controlled) add_crime(4.0f, p.pos);
        } else if (p.solid || p.kind == PKind::Palm || p.kind == PKind::ParkTree) {
            // Hard stop against trunks / containers (unless fast enough to snap a small palm).
            if (p.kind == PKind::Palm && sp > 24.0f) {
                p.knocked = true;
                p.knock_time = 0.0f;
                const math::Vec3 dir = (sp > 0.1f) ? math::Vec3(v.vel.x / sp, 0, v.vel.z / sp) : forward_of(v.yaw);
                p.knock_vel = dir * sp * 0.6f + math::Vec3(0, 4.5f, 0);
                p.knock_rot_vel = 5.0f;
                apply_damage_to_vehicle(v, sp * 0.6f, false);
                v.vel = v.vel * 0.78f;
                v.speed *= 0.78f;
            } else {
                const f32 d = std::max(0.05f, std::sqrt(dx * dx + dz * dz));
                const f32 pen = min_d - d;
                const math::Vec3 n(dx / d, 0, dz / d);
                v.pos.x += n.x * pen; v.pos.z += n.z * pen;
                const f32 vn = math::dot(v.vel, n);
                if (vn < 0.0f) v.vel = v.vel - n * (vn * 1.25f);
                v.speed = math::dot(v.vel, forward_of(v.yaw));
                if (-vn > 5.0f) {
                    apply_damage_to_vehicle(v, (-vn - 5.0f) * 2.5f, false);
                    fx.push_back({FxKind::Spark, v.pos, -n * 2.0f, 1.0f, {1.0f, 0.8f, 0.3f}, 8});
                    sounds.push_back({SoundKind::Crash, v.pos, 0.6f});
                }
            }
        }
    }

    // Road run-over of pedestrians by any moving vehicle.
    const f32 car_sp = std::sqrt(v.vel.x * v.vel.x + v.vel.z * v.vel.z);
    if (car_sp > 5.0f && !v.in_air) {
        auto hit_ped = [&](Ped& ped) {
            if (ped.dead) return;
            if (std::abs(ped.pos.y - v.pos.y) > 2.2f) return;
            const f32 dx = ped.pos.x - v.pos.x, dz = ped.pos.z - v.pos.z;
            if (dx * dx + dz * dz < (v.dims.z * 0.6f + 0.6f) * (v.dims.z * 0.6f + 0.6f)) {
                knock_ped(ped, math::Vec3(v.vel.x * 0.7f, 4.0f, v.vel.z * 0.7f), player_controlled);
                if (player_controlled) add_crime(ped.police ? 85.0f : 38.0f, ped.pos);
            }
        };
        for (auto& pd : peds) hit_ped(pd);
        if (player_controlled && in_vehicle_id == v.id) {
            // Other vehicles' drivers? no self-hit.
        }
        if (!player_controlled && in_vehicle_id < 0 && !player_body.dead) {
            const f32 dx = player_body.pos.x - v.pos.x, dz = player_body.pos.z - v.pos.z;
            if (dx * dx + dz * dz < (v.dims.z * 0.5f + 0.5f) * (v.dims.z * 0.5f + 0.5f) &&
                std::abs(player_body.pos.y - v.pos.y) < 2.0f) {
                apply_damage_to_player(car_sp * 2.2f);
                player_body.vel = player_body.vel + math::Vec3(v.vel.x * 0.4f, 3.5f, v.vel.z * 0.4f);
            }
        }
    }


    // Deep ocean recovery: if car goes way out into deep water, recover player to shore.
    if (player_controlled && (ground_height(v.pos.x, v.pos.z) < WATER_LEVEL - 2.4f) && (v.pos.x > 435.0f || v.pos.x < -450.0f)) {
        // Car takes water damage rapidly and player auto-exits onto safety after soaking.
        apply_damage_to_vehicle(v, 28.0f * dt, false);
        if (v.health < 20.0f) {
            // Put player on Ocean Drive sidewalk, clear car into wreck.
            in_vehicle_id = -1;
            player_body.pos = math::Vec3(325.0f, 0.14f, clampf(v.pos.z, -360.0f, 360.0f));
            player_body.vel = math::Vec3(0, 0, 0);
            cash = std::max(0.0f, cash - 200.0f);
            parachuting = false;
            cam.initialized = false;
        }
    }
}

void Sim::step_heli_physics(Vehicle& v, f32 dt, const InputState& in, bool player_controlled) {
    if (v.destroyed) {
        v.wreck_timer += dt;
        v.vy -= GRAVITY * dt;
        v.pos.y += v.vy * dt;
        v.yaw = wrap_angle(v.yaw + 3.0f * dt); // tail spin
        const f32 gy = std::max(surface_height(v.pos.x, v.pos.z), WATER_LEVEL - 1.0f);
        if (v.pos.y < gy) {
            v.pos.y = gy; v.vy = 0.0f;
            v.vel = v.vel * 0.9f;
            if (std::fmod(v.wreck_timer, 0.12f) < dt) {
                fx.push_back({FxKind::Fire, v.pos + math::Vec3(0, 1.2f, 0), math::Vec3(0, 2.5f, 0), 2.4f, {1.0f, 0.5f, 0.12f}, 1});
                fx.push_back({FxKind::Smoke, v.pos + math::Vec3(0, 1.8f, 0), math::Vec3(0, 3.5f, 0), 3.2f, {0.16f, 0.16f, 0.16f}, 1});
            }
        }
        return;
    }

    // Police helicopters fly an external chase controller (step_police) and only spin rotors here.
    if (!player_controlled && v.ai == Vehicle::Ai::Police) {
        v.rotor += dt * 34.0f;
        v.tail_rotor += dt * 58.0f;
        v.pitch = lerp_angle(v.pitch, clampf(math::dot(v.vel, forward_of(v.yaw)) * 0.01f, -0.2f, 0.2f), 1.0f - std::exp(-4.0f * dt));
        return;
    }

    v.rotor = std::fmod(v.rotor + dt * (player_controlled ? 40.0f : 8.0f), 2.0f * PI_F);
    v.tail_rotor = std::fmod(v.tail_rotor + dt * (player_controlled ? 66.0f : 14.0f), 2.0f * PI_F);

    // Helipad roof support: landing pads or building rooftops when above them.
    auto heli_floor = [&](f32 x, f32 z, f32 cur_y) -> f32 {
        f32 h = std::max(surface_height(x, z), ground_height(x, z));
        for (const auto& b : buildings) {
            if (cur_y >= b.max.y - 1.2f && x > b.min.x - 1.0f && x < b.max.x + 1.0f &&
                z > b.min.z - 1.0f && z < b.max.z + 1.0f) {
                h = std::max(h, b.max.y);
            }
        }
        return h;
    };

    const f32 gy = heli_floor(v.pos.x, v.pos.z, v.pos.y);
    const bool landed = (v.pos.y <= gy + 0.08f && v.vy <= 0.1f);

    if (player_controlled) {
        v.yaw = wrap_angle(v.yaw - in.move_x * 1.45f * dt);
        const math::Vec3 fwd = forward_of(v.yaw);
        const f32 boost = (in.sprint && v.nitro > 1.0f) ? 1.55f : 1.0f;
        if (in.sprint && in.move_y > 0.05f && v.nitro > 1.0f) v.nitro = std::max(0.0f, v.nitro - 20.0f * dt);
        else v.nitro = std::min(100.0f, v.nitro + 12.0f * dt);

        const f32 thrust = 22.0f * boost * in.move_y;
        v.vel.x += fwd.x * thrust * dt;
        v.vel.z += fwd.z * thrust * dt;
        // Horizontal drag (stronger when hovering with no input).
        const f32 hdrag = (std::abs(in.move_y) < 0.05f) ? 2.2f : 0.65f;
        v.vel.x *= std::exp(-hdrag * dt);
        v.vel.z *= std::exp(-hdrag * dt);

        // Vertical lift.
        if (in.jump) v.vy += 28.0f * dt;
        else if (in.descend || in.handbrake) v.vy -= 26.0f * dt;
        else if (!landed) v.vy -= 4.5f * dt; // gentle sink unless pilot feathers collective
        v.vy *= std::exp(-1.35f * dt);
        v.vy = clampf(v.vy, -14.0f, 13.0f);

        // Soft ceiling.
        if (v.pos.y > 260.0f) v.vy = std::min(v.vy, -6.0f);

        const f32 target_pitch = landed ? 0.0f : clampf(in.move_y * 0.26f, -0.3f, 0.3f);
        const f32 target_roll = landed ? 0.0f : clampf(in.move_x * 0.24f, -0.3f, 0.3f);
        v.pitch = lerp_angle(v.pitch, target_pitch, 1.0f - std::exp(-4.0f * dt));
        v.roll = lerp_angle(v.roll, target_roll, 1.0f - std::exp(-4.0f * dt));
    } else {
        // Parked helicopter settles to ground.
        v.vy -= GRAVITY * dt * 0.5f;
        v.vel = v.vel * std::exp(-4.0f * dt);
        v.pitch = lerp_angle(v.pitch, 0.0f, 1.0f - std::exp(-4.0f * dt));
        v.roll = lerp_angle(v.roll, 0.0f, 1.0f - std::exp(-4.0f * dt));
    }

    v.pos.x += v.vel.x * dt;
    v.pos.z += v.vel.z * dt;
    v.pos.y += v.vy * dt;

    const f32 new_gy = heli_floor(v.pos.x, v.pos.z, v.pos.y);
    if (v.pos.y < new_gy) {
        const f32 impact = -v.vy;
        v.pos.y = new_gy;
        if (v.vy < 0.0f) v.vy = 0.0f;
        v.vel.x *= 0.85f; v.vel.z *= 0.85f;
        if (impact > 8.0f) {
            apply_damage_to_vehicle(v, (impact - 8.0f) * 4.0f, false);
            sounds.push_back({SoundKind::Crash, v.pos, 0.8f});
        }
    }

    // Building side collisions (fuselage hits walls).
    if (v.pos.y > new_gy - 0.2f) {
        for (const auto& b : buildings) {
            if (v.pos.y + 3.6f < b.min.y || v.pos.y + 0.3f > b.max.y) continue;
            const math::Vec3 cp = v.pos;
            if (cp.x > b.min.x - 1.6f && cp.x < b.max.x + 1.6f &&
                cp.z > b.min.z - 1.6f && cp.z < b.max.z + 1.6f) {
                // Push out along minimum penetration axis.
                const f32 pl = cp.x - (b.min.x - 1.6f), pr = (b.max.x + 1.6f) - cp.x;
                const f32 pn = cp.z - (b.min.z - 1.6f), ps = (b.max.z + 1.6f) - cp.z;
                const f32 m = std::min(std::min(pl, pr), std::min(pn, ps));
                if (m == pl) { v.pos.x = b.min.x - 1.6f; v.vel.x = std::min(0.0f, -v.vel.x) * -0.4f; }
                else if (m == pr) { v.pos.x = b.max.x + 1.6f; v.vel.x = std::max(0.0f, -v.vel.x) * 0.4f; }
                else if (m == pn) { v.pos.z = b.min.z - 1.6f; v.vel.z = std::min(0.0f, v.vel.z) * 0.4f; }
                else { v.pos.z = b.max.z + 1.6f; v.vel.z = std::max(0.0f, v.vel.z) * -0.4f; }
                if (player_controlled) {
                    apply_damage_to_vehicle(v, 8.0f, false);
                    cam.shake = std::min(1.5f, cam.shake + 0.4f);
                    sounds.push_back({SoundKind::Crash, v.pos, 0.7f});
                }
            }
        }
    }

    // Keep inside island airspace bounds softly.
    v.pos.x = clampf(v.pos.x, -900.0f, 900.0f);
    v.pos.z = clampf(v.pos.z, -900.0f, 900.0f);

    // Rotor wash on ground / water when hovering low.
    if (player_controlled && (v.pos.y - new_gy) < 14.0f && std::fmod(sim_time, 0.08f) < dt * 1.5f) {
        fx.push_back({FxKind::Smoke, math::Vec3(v.pos.x, new_gy + 0.3f, v.pos.z),
                      math::Vec3(rand_range(-4.0f, 4.0f), 0.4f, rand_range(-4.0f, 4.0f)), 2.8f,
                      {0.62f, 0.60f, 0.56f}, 1});
    }
}

void Sim::step_boat_physics(Vehicle& v, f32 dt, const InputState& in, bool player_controlled) {
    const f32 bob = std::sin(sim_time * 2.2f + v.pos.x * 0.15f) * 0.08f;
    const f32 target_y = WATER_LEVEL - 0.25f + bob;
    v.roll = lerp_angle(v.roll, 0.0f, 1.0f - std::exp(-4.0f * dt));
    v.pitch = lerp_angle(v.pitch, 0.0f, 1.0f - std::exp(-4.0f * dt));

    if (player_controlled) {
        const bool boost = in.sprint && v.nitro > 1.0f;
        const f32 max_sp = v.max_speed * (boost ? 1.35f : 1.0f);
        if (boost) v.nitro = std::max(0.0f, v.nitro - 20.0f * dt);
        else v.nitro = std::min(100.0f, v.nitro + 14.0f * dt);

        const f32 throttle = clampf(in.move_y, -1.0f, 1.0f);
        if (throttle > 0.0f) {
            v.speed += throttle * v.accel * clampf(1.0f - v.speed / max_sp, 0.0f, 1.0f) * dt;
        } else if (throttle < 0.0f) {
            v.speed += throttle * (v.speed > 0.5f ? 20.0f : 8.0f) * dt;
            v.speed = std::max(v.speed, -8.0f);
        } else {
            v.speed *= std::exp(-0.9f * dt);
        }
        v.yaw = wrap_angle(v.yaw - in.move_x * 1.25f * clampf(std::abs(v.speed) / 5.0f + 0.3f, 0.0f, 1.0f) * dt);
        v.roll = lerp_angle(v.roll, in.move_x * 0.18f, 1.0f - std::exp(-5.0f * dt));
        v.pitch = lerp_angle(v.pitch, -clampf(v.speed * 0.004f, 0.0f, 0.1f), 1.0f - std::exp(-3.0f * dt));
    } else {
        v.speed *= std::exp(-1.5f * dt);
    }

    const math::Vec3 fwd = forward_of(v.yaw);
    v.vel.x = fwd.x * v.speed; v.vel.z = fwd.z * v.speed;
    const f32 nx = v.pos.x + v.vel.x * dt, nz = v.pos.z + v.vel.z * dt;
    // Only drive where water is deep enough (unless reversing back to sea).
    if (ground_height(nx, nz) < WATER_LEVEL - 0.25f) {
        v.pos.x = nx; v.pos.z = nz;
    } else {
        v.speed *= -0.3f; // bounce gently off sandbar
    }
    v.pos.y = lerp3(v.pos, math::Vec3(v.pos.x, target_y, v.pos.z), 1.0f - std::exp(-6.0f * dt)).y;

    // Boat vs solid obstacles (pilings ignored, buildings/walls push back).
    math::Vec3 p2 = v.pos;
    if (resolve_circle_buildings(p2, 2.2f)) {
        v.pos.x = p2.x; v.pos.z = p2.z;
        v.speed *= -0.4f;
    }

    // Wake foam particles.
    if (std::abs(v.speed) > 4.0f && std::fmod(sim_time, 0.06f) < dt * 1.5f) {
        const math::Vec3 stern = v.pos - fwd * 3.2f + math::Vec3(0, 0.35f, 0);
        fx.push_back({FxKind::WaterSplash, stern, -fwd * 3.0f + math::Vec3(0, 1.8f, 0), 1.5f, {0.88f, 0.95f, 1.0f}, 2});
    }
}

void Sim::step_props(f32 dt) {
    for (auto& p : props) {
        if (!p.knocked) continue;
        p.knock_time += dt;
        if (p.knock_time < 3.5f) {
            p.knock_vel.y -= GRAVITY * dt;
            p.knock_off = p.knock_off + p.knock_vel * dt;
            p.knock_rot += p.knock_rot_vel * dt;
            // Ground collision relative to original pos ground height.
            if (p.knock_off.y < 0.15f) {
                p.knock_off.y = 0.15f;
                p.knock_vel.y = -p.knock_vel.y * 0.25f;
                p.knock_vel.x *= 0.75f; p.knock_vel.z *= 0.75f;
                p.knock_rot_vel *= 0.7f;
            }
        }
        if (p.kind == PKind::Hydrant && p.knock_time < 12.0f && std::fmod(sim_time, 0.09f) < dt * 1.5f) {
            fx.push_back({FxKind::WaterJet, p.pos + math::Vec3(0, 0.25f, 0), math::Vec3(0, 11.0f, 0), 1.4f, {0.55f, 0.85f, 1.0f}, 3});
        }
    }
}

// ---- On-foot player ----------------------------------------------------------------

void Sim::step_player(f32 dt, const InputState& in) {
    fire_cd = std::max(0.0f, fire_cd - dt);
    melee_cd = std::max(0.0f, melee_cd - dt);

    if (wasted || busted) {
        wasted_timer = std::max(0.0f, wasted_timer - dt);
        busted_timer = std::max(0.0f, busted_timer - dt);
        if ((wasted && wasted_timer <= 0.0f) || (busted && busted_timer <= 0.0f)) {
            // Respawn at hospital (downtown clinic) or police precinct.
            const math::Vec3 spawn_pt = wasted ? math::Vec3(-80.0f + 14.0f, 0.0f, -55.0f) : math::Vec3(40.0f - 14.0f, 0.0f, -15.0f);
            in_vehicle_id = -1;
            wasted = busted = false;
            health = 100.0f; armor = 25.0f;
            cash = std::max(0.0f, cash - (wasted ? 400.0f : 250.0f));
            parachuting = false;
            player_body.pos = spawn_pt;
            player_body.vel = math::Vec3(0, 0, 0);
            player_body.hp = health;
            player_body.dead = false;
            player_body.yaw = 0.0f;
            clear_wanted();
            cam.initialized = false;
        }
        return;
    }

    if (in_vehicle_id >= 0) {
        Vehicle* v = find_vehicle(in_vehicle_id);
        if (!v || v->destroyed) {
            // Vehicle blew up with player inside!
            if (v && v->destroyed && !wasted) {
                in_vehicle_id = -1;
                player_body.pos = v->pos + math::Vec3(1.8f, 1.2f, 0);
                apply_damage_to_player(120.0f);
                if (health <= 0.0f && !wasted) {
                    wasted = true; wasted_timer = 3.2f;
                    player_body.dead = true;
                    mission.banner = "WASTED"; mission.banner_timer = 3.2f; mission.banner_good = false;
                    parachuting = false;
                    cam.initialized = false;
                }
            } else {
                in_vehicle_id = -1;
            }
            return;
        }
        player_body.pos = v->pos;
        player_body.yaw = v->yaw;
        player_body.speed = v->speed;
        player_body.anim += std::abs(v->speed) * dt;

        if (in.enter_exit) {
            // Exiting a flying helicopter triggers parachute.
            try_enter_or_exit_vehicle();
            return;
        }
        return;
    }

    // ---- On foot ----
    if (in.enter_exit) {
        try_enter_or_exit_vehicle();
        if (in_vehicle_id >= 0) return;
    }

    // Camera-relative movement on foot.
    const math::Vec3 cam_fwd(std::sin(cam.yaw), 0.0f, std::cos(cam.yaw));
    const math::Vec3 cam_right = -math::Vec3(std::cos(cam.yaw), 0.0f, -std::sin(cam.yaw)); // right_of(cam.yaw)
    const math::Vec3 right = right_of(cam.yaw);
    (void)cam_right;

    math::Vec3 wish = cam_fwd * in.move_y + right * in.move_x;
    const f32 wish_len = wish.length();
    if (wish_len > 1.0f) wish = wish / wish_len;

    // Swimming in deep ocean.
    const f32 gh = ground_height(player_body.pos.x, player_body.pos.z);
    const bool in_deep_water = (gh < WATER_LEVEL - 1.05f) && (player_body.pos.y < WATER_LEVEL + 0.35f);

    if (in_deep_water) {
        parachuting = false;
        const f32 swim_speed = 3.6f;
        player_body.vel.x = lerp3(player_body.vel, wish * swim_speed, 0.2f).x;
        player_body.vel.z = wish.z * swim_speed;
        player_body.pos.x += wish.x * swim_speed * dt;
        player_body.pos.z += wish.z * swim_speed * dt;
        player_body.pos.y = lerp_angle(player_body.pos.y, WATER_LEVEL - 0.55f, dt * 4.0f);
        player_body.speed = wish.length() * swim_speed;
        player_body.anim += dt * 5.0f;
        if (wish.length_sq() > 0.05f) player_body.yaw = lerp_angle(player_body.yaw, std::atan2(wish.x, wish.z), dt * 8.0f);
        if (std::fmod(sim_time, 0.25f) < dt && wish.length_sq() > 0.05f)
            fx.push_back({FxKind::WaterSplash, player_body.pos, math::Vec3(0, 1.2f, 0), 0.8f, {0.8f, 0.95f, 1.0f}, 2});
        resolve_circle_buildings(player_body.pos, 0.38f);
        return;
    }

    // Parachute descent: auto-opens if falling fast or below 60m when parachuting.
    if (parachuting) {
        player_body.pos.x += (wish.x * 9.0f + player_body.vel.x * 0.25f) * dt;
        player_body.pos.z += (wish.z * 9.0f + player_body.vel.z * 0.25f) * dt;
        player_body.vel.y = std::max(player_body.vel.y - GRAVITY * dt * 0.25f, -6.0f);
        player_body.pos.y += player_body.vel.y * dt;
        player_body.speed = 6.0f;
        player_body.anim += dt * 2.0f;
        if (wish.length_sq() > 0.05f) player_body.yaw = lerp_angle(player_body.yaw, std::atan2(wish.x, wish.z), dt * 3.0f);
        const f32 gy = surface_height(player_body.pos.x, player_body.pos.z);
        if (player_body.pos.y <= gy) {
            player_body.pos.y = gy;
            parachuting = false;
            player_body.vel = math::Vec3(0, 0, 0);
            sounds.push_back({SoundKind::JumpLand, player_body.pos, 0.4f});
        }
        return;
    }

    const f32 sprint_mult = in.sprint ? 1.85f : 1.0f;
    const f32 target_sp = (wish_len > 0.05f ? 4.6f * sprint_mult : 0.0f);
    player_body.speed = lerp_angle(player_body.speed, target_sp, 1.0f - std::exp(-12.0f * dt));

    // Direction of travel vs facing.
    if (wish_len > 0.05f) {
        const f32 want_yaw = std::atan2(wish.x, wish.z);
        player_body.yaw = lerp_angle(player_body.yaw, want_yaw, 1.0f - std::exp(-14.0f * dt));
    }

    const f32 floor_y = surface_height(player_body.pos.x, player_body.pos.z);
    const bool grounded = (player_body.pos.y <= floor_y + 0.05f && player_body.vel.y <= 0.0f);
    if (grounded) {
        player_body.pos.y = floor_y;
        player_body.vel.y = 0.0f;
        if (in.jump) {
            player_body.vel.y = 7.2f;
            player_body.pos.y += 0.05f;
        }
    } else {
        player_body.vel.y -= GRAVITY * 0.72f * dt;
        player_body.pos.y += player_body.vel.y * dt;
        // Auto parachute if falling rapidly from great height.
        if (player_body.vel.y < -14.0f && (player_body.pos.y - floor_y) > 8.0f) {
            parachuting = true;
        }
        if (player_body.pos.y <= floor_y) {
            const f32 fall_speed = -player_body.vel.y;
            player_body.pos.y = floor_y;
            player_body.vel.y = 0.0f;
            if (fall_speed > 22.0f) apply_damage_to_player((fall_speed - 22.0f) * 3.0f);
            if (fall_speed > 8.0f) sounds.push_back({SoundKind::JumpLand, player_body.pos, 0.35f});
        }
    }

    // Planar movement + building collision.
    const math::Vec3 move_dir = (wish_len > 0.05f) ? (wish / std::max(wish_len, 1e-5f)) : forward_of(player_body.yaw);
    const math::Vec3 vel_xz = move_dir * player_body.speed;
    player_body.pos.x += vel_xz.x * dt;
    player_body.pos.z += vel_xz.z * dt;
    player_body.vel.x = vel_xz.x; player_body.vel.z = vel_xz.z;
    resolve_circle_buildings(player_body.pos, 0.38f);

    // Keep off pier sides falling into water handled by surface_height; soft island bounds.
    player_body.pos.x = clampf(player_body.pos.x, -620.0f, 950.0f);
    player_body.pos.z = clampf(player_body.pos.z, -700.0f, 700.0f);

    player_body.anim += player_body.speed * dt * 2.4f;
}

// ---- Traffic AI -------------------------------------------------------------------

namespace {

constexpr f32 NO_NODE = -99999.0f;

f32 grid_line_ahead(f32 from_along, int dir) {
    f32 best = NO_NODE;
    for (int i = 0; i < Sim::GRID_LINES; ++i) {
        const f32 line = Sim::GRID_START + Sim::GRID_STEP * static_cast<f32>(i);
        if (dir > 0 ? (line > from_along + 1.5f) : (line < from_along - 1.5f)) {
            if (best == NO_NODE) best = line;
            else if (dir > 0 ? (line < best) : (line > best)) best = line;
        }
    }
    return best;
}

math::Vec3 lane_point(int axis, f32 road_coord, int dir, f32 lane_off, f32 along_pos) {
    if (axis == 0) return math::Vec3(road_coord - static_cast<f32>(dir) * lane_off, 0.0f, along_pos);
    return math::Vec3(along_pos, 0.0f, road_coord + static_cast<f32>(dir) * lane_off);
}

f32 lane_yaw(int axis, int dir) {
    if (axis == 0) return (dir > 0) ? 0.0f : PI_F;
    return (dir > 0) ? (PI_F * 0.5f) : (-PI_F * 0.5f);
}

f32 lane_axis0_coord_from_point(const math::Vec3& p, int dir, f32 lane_off) {
    return p.x + static_cast<f32>(dir) * lane_off; // p.x = coord - dir*off
}

f32 lane_axis1_coord_from_point(const math::Vec3& p, int dir, f32 lane_off) {
    return p.z - static_cast<f32>(dir) * lane_off; // p.z = coord + dir*off
}

math::Vec3 bezier2(const math::Vec3& p0, const math::Vec3& p1, const math::Vec3& p2, f32 t) {
    const f32 s = 1.0f - t;
    return p0 * (s * s) + p1 * (2.0f * s * t) + p2 * (t * t);
}

} // namespace

void Sim::plan_traffic_turn(Vehicle& v) {
    // Determine intersection center and p0 on entry lane.
    const f32 ic_x = (v.road_axis == 0) ? v.road_coord : v.next_node_coord;
    const f32 ic_z = (v.road_axis == 0) ? v.next_node_coord : v.road_coord;
    const math::Vec3 p0 = lane_point(v.road_axis, v.road_coord, v.dir, v.lane_off,
                                     ((v.road_axis == 0) ? ic_z : ic_x) - v.dir * 10.5f);

    const f32 next_ahead = grid_line_ahead(v.next_node_coord, v.dir);
    const f32 r = rand01();
    int choice = (r < 0.68f) ? 0 : (r < 0.84f ? 1 : 2); // 0 straight, 1 right, 2 left
    if (next_ahead == NO_NODE && choice == 0) choice = (rand01() < 0.5f) ? 1 : 2;

    int new_axis = v.road_axis, new_dir = v.dir;
    f32 new_road_coord = v.road_coord;
    math::Vec3 p2;
    if (choice == 0) {
        p2 = lane_point(v.road_axis, v.road_coord, v.dir, v.lane_off, v.next_node_coord + v.dir * 14.0f);
    } else {
        new_axis = 1 - v.road_axis;
        new_road_coord = v.next_node_coord; // cross street / avenue center line
        const f32 yaw_here = lane_yaw(v.road_axis, v.dir);
        const math::Vec3 dir_w = (choice == 1) ? right_of(yaw_here) : -right_of(yaw_here);
        if (new_axis == 1) new_dir = (dir_w.x >= 0.0f) ? 1 : -1;
        else new_dir = (dir_w.z >= 0.0f) ? 1 : -1;
        const f32 along0 = (new_axis == 0) ? p0.z : p0.x;
        p2 = lane_point(new_axis, new_road_coord, new_dir, v.lane_off, along0 + new_dir * 14.0f);
    }

    math::Vec3 p1;
    if (choice == 0) p1 = (p0 + p2) * 0.5f;
    else {
        const math::Vec3 d0 = forward_of(lane_yaw(v.road_axis, v.dir));
        p1 = p0 + d0 * math::dot(p2 - p0, d0);
    }
    // Exact arc length via 12-segment polyline so curve traversal speed is uniform.
    f32 arc_len = 0.0f;
    math::Vec3 prev = p0;
    for (int k = 1; k <= 12; ++k) {
        const math::Vec3 cur = bezier2(p0, p1, p2, static_cast<f32>(k) / 12.0f);
        arc_len += (cur - prev).length();
        prev = cur;
    }

    v.turn_p0 = p0; v.turn_p1 = p1; v.turn_p2 = p2;
    v.turn_t = 0.0f;                        // arc distance travelled along curve (m)
    v.turn_dur = std::max(6.0f, arc_len);    // total curve length (m)
    v.turning = true;
}

void Sim::step_traffic(f32 dt) {
    for (usize i = 0; i < vehicles.size(); ++i) {
        Vehicle& v = vehicles[i];
        if (v.ai != Vehicle::Ai::Traffic || static_cast<int>(i) == -1) continue;
        if (in_vehicle_id == v.id || v.destroyed) continue;

        InputState ai_in;
        f32 target_speed = 13.5f + static_cast<f32>(v.id % 7) * 0.7f; // varied cruise speeds

        if (v.turning) {
            target_speed = 11.5f;
            // Advance arc length using current forward speed.
            const f32 step_s = std::max(3.5f, v.speed) * dt;
            v.turn_t += step_s;
            const f32 u = clampf(v.turn_t / std::max(1.0f, v.turn_dur), 0.0f, 1.0f);
            const math::Vec3 bp = bezier2(v.turn_p0, v.turn_p1, v.turn_p2, u);
            math::Vec3 tan_v = (v.turn_p1 - v.turn_p0) * (2.0f * (1.0f - u)) +
                               (v.turn_p2 - v.turn_p1) * (2.0f * u);
            f32 desired_yaw = lane_yaw(v.road_axis, v.dir);
            if (tan_v.length_sq() > 1e-5f) desired_yaw = std::atan2(tan_v.x, tan_v.z);
            // Steer gently toward curve tangent.
            const f32 diff = wrap_angle(desired_yaw - v.yaw);
            v.steer = clampf(-diff * 1.8f, -0.5f, 0.5f);

            // Obstacle check while turning (player / car directly ahead).
            const math::Vec3 fwd = forward_of(v.yaw);
            for (const auto& o : vehicles) {
                if (o.id == v.id || o.destroyed) continue;
                const math::Vec3 rel = o.pos - v.pos;
                const f32 ad = math::dot(rel, fwd), sd = std::abs(math::dot(rel, right_of(v.yaw)));
                if (ad > 1.0f && ad < 12.0f && sd < 2.4f) {
                    target_speed = std::min(target_speed, std::max(0.0f, (ad - 6.0f) * 1.4f));
                    break;
                }
            }
            v.speed += clampf(target_speed - v.speed, -22.0f * dt, 12.0f * dt);
            step_car_physics(v, dt, ai_in, false);

            if (u >= 1.0f) {
                // Commit new lane from exit point p2 geometry.
                // Recover target axis/road/dir from exit tangent of p2.
                math::Vec3 tan_end = (v.turn_p2 - v.turn_p1);
                int new_axis = (std::abs(tan_end.x) > std::abs(tan_end.z)) ? 1 : 0;
                int new_dir = (new_axis == 0) ? ((tan_end.z >= 0) ? 1 : -1) : ((tan_end.x >= 0) ? 1 : -1);
                f32 new_road_coord = 0.0f;
                f32 along_now = 0.0f;
                if (new_axis == 0) {
                    new_road_coord = lane_axis0_coord_from_point(v.turn_p2, new_dir, v.lane_off);
                    along_now = v.turn_p2.z;
                } else {
                    new_road_coord = lane_axis1_coord_from_point(v.turn_p2, new_dir, v.lane_off);
                    along_now = v.turn_p2.x;
                }
                v.road_axis = new_axis;
                v.road_coord = new_road_coord;
                v.dir = new_dir;
                v.lane_off = clampf(v.lane_off, 3.0f, 8.5f);
                v.turning = false;
                const math::Vec3 np = lane_point(new_axis, new_road_coord, new_dir, v.lane_off, along_now);
                v.pos.x = np.x; v.pos.z = np.z;
                v.yaw = lane_yaw(new_axis, new_dir);
                v.vel = forward_of(v.yaw) * v.speed;
                v.next_node_coord = grid_line_ahead(along_now, new_dir);
            }
            continue;
        }

        // --- Not turning: follow straight lane toward next_node_coord ---
        const f32 along_pos = (v.road_axis == 0) ? v.pos.z : v.pos.x;

        // U-turn if beyond outer grid bounds (no next node or ran past last road).
        if (v.next_node_coord == NO_NODE || (along_pos - v.next_node_coord) * v.dir > 18.0f) {
            const f32 outer_min = GRID_START, outer_max = GRID_START + GRID_STEP * (GRID_LINES - 1);
            if (along_pos < outer_min - 16.0f || along_pos > outer_max + 16.0f || v.next_node_coord == NO_NODE) {
                v.dir = -v.dir;
                v.yaw = lane_yaw(v.road_axis, v.dir);
                const math::Vec3 np = lane_point(v.road_axis, v.road_coord, v.dir, v.lane_off, along_pos - v.dir * 2.0f);
                v.pos.x = np.x; v.pos.z = np.z;
                v.vel = forward_of(v.yaw) * v.speed;
                v.next_node_coord = grid_line_ahead(along_pos, v.dir);
                if (v.next_node_coord == NO_NODE) v.next_node_coord = (v.dir > 0) ? outer_max : outer_min;
            } else {
                v.next_node_coord = grid_line_ahead(along_pos, v.dir);
                if (v.next_node_coord == NO_NODE) v.next_node_coord = (v.dir > 0) ? outer_max : outer_min;
            }
        }

        const f32 rem = (v.next_node_coord - along_pos) * v.dir;
        // Traffic signal stop line check.
        const int ls = light_state(v.road_axis);
        if (ls != 2 && rem > 12.2f && rem < 42.0f) {
            if (ls == 0 || rem > 17.0f) { // stop on red, or yellow if enough distance
                const f32 d_stop = std::max(0.0f, rem - 13.6f);
                target_speed = std::min(target_speed, std::sqrt(2.0f * 4.5f * d_stop));
                if (d_stop < 0.6f) target_speed = 0.0f;
            }
        }

        // Follow car ahead & avoid player car / peds in lane.
        const math::Vec3 fwd = forward_of(lane_yaw(v.road_axis, v.dir));
        for (const auto& o : vehicles) {
            if (o.id == v.id || o.kind == VKind::Heli) continue;
            const math::Vec3 rel = o.pos - v.pos;
            const f32 ad = math::dot(rel, fwd), sd = std::abs(math::dot(rel, right_of(v.yaw)));
            if (ad > 0.5f && ad < 24.0f && sd < 2.3f && std::abs(o.pos.y - v.pos.y) < 2.5f) {
                target_speed = std::min(target_speed, std::max(0.0f, std::min(o.speed, (ad - 7.5f) * 1.2f)));
            }
        }
        if (in_vehicle_id < 0) {
            const math::Vec3 rel = player_body.pos - v.pos;
            const f32 ad = math::dot(rel, fwd), sd = std::abs(math::dot(rel, right_of(v.yaw)));
            if (ad > 0.0f && ad < 13.0f && sd < 2.6f && std::abs(rel.y) < 2.0f) {
                target_speed = std::min(target_speed, std::max(0.0f, (ad - 5.5f) * 1.5f));
                v.horn_timer = 0.4f;
            }
        }
        for (const auto& pd : peds) {
            if (pd.dead) continue;
            const math::Vec3 rel = pd.pos - v.pos;
            const f32 ad = math::dot(rel, fwd), sd = std::abs(math::dot(rel, right_of(v.yaw)));
            if (ad > 0.0f && ad < 9.5f && sd < 2.0f) {
                target_speed = std::min(target_speed, std::max(0.0f, (ad - 4.0f) * 1.5f));
            }
        }

        // Start turn curve at stop-line-free zone (when entering intersection approach within 10.5m of center).
        if (rem <= 10.6f && rem > -9.0f && ls != 0) {
            plan_traffic_turn(v);
            continue;
        }

        // Longitudinal control (smooth accel/brake).
        const f32 dv = target_speed - v.speed;
        const f32 acc = (dv > 0.0f) ? std::min(dv * 2.0f, 9.0f) : std::max(dv * 3.5f, -26.0f);
        v.speed = std::max(0.0f, v.speed + acc * dt);
        v.braking = (acc < -6.0f);

        // Steer back toward lane line.
        const math::Vec3 lane_p = lane_point(v.road_axis, v.road_coord, v.dir, v.lane_off, along_pos + v.dir * 14.0f);
        const f32 want_yaw = std::atan2(lane_p.x - v.pos.x, lane_p.z - v.pos.z);
        const f32 diff = wrap_angle(want_yaw - v.yaw);
        v.steer = clampf(-diff * 2.2f, -0.45f, 0.45f);
        // Also blend lateral position directly toward lane to avoid residual offset buildup.
        const math::Vec3 on_lane = lane_point(v.road_axis, v.road_coord, v.dir, v.lane_off, along_pos);
        if (v.road_axis == 0) v.pos.x += (on_lane.x - v.pos.x) * (1.0f - std::exp(-4.0f * dt));
        else v.pos.z += (on_lane.z - v.pos.z) * (1.0f - std::exp(-4.0f * dt));

        step_car_physics(v, dt, ai_in, false);
        v.horn_timer = std::max(0.0f, v.horn_timer - dt);
    }
}

// ---- Wanted level & police AI -------------------------------------------------------

int Sim::wanted_stars() const {
    if (heat < 30.0f) return 0;
    if (heat < 90.0f) return 1;
    if (heat < 180.0f) return 2;
    if (heat < 320.0f) return 3;
    if (heat < 500.0f) return 4;
    return 5;
}

void Sim::add_crime(f32 points, math::Vec3 at) {
    if (points <= 0.0f) return;
    const int old_stars = wanted_stars();
    heat = clampf(heat + points, 0.0f, 900.0f);
    evade_timer = 0.0f;
    if (wanted_stars() > old_stars) {
        sounds.push_back({SoundKind::SirenBlip, player_body.pos, 1.0f});
    }
}

void Sim::clear_wanted() {
    heat = 0.0f;
    evade_timer = 0.0f;
    police_sees_player = false;
    arrest_progress = 0.0f;
}

void Sim::update_wanted(f32 dt) {
    const int stars = wanted_stars();
    // Determine if police currently has eyes on player.
    math::Vec3 ppos = player_body.pos;
    if (in_vehicle_id >= 0) {
        const Vehicle* pv = find_vehicle(in_vehicle_id);
        if (pv) ppos = pv->pos;
    }

    bool sees = false;
    bool close_cop = false;
    for (const auto& v : vehicles) {
        if (v.ai != Vehicle::Ai::Police || v.destroyed) continue;
        if (v.kind == VKind::Heli) {
            if (v.searchlight_on) {
                const f32 dx = ppos.x - v.search_target.x, dz = ppos.z - v.search_target.z;
                if (dx * dx + dz * dz < 12.0f * 12.0f && std::abs(v.pos.y - ppos.y) < 80.0f) sees = true;
            }
            continue;
        }
        const f32 d2 = dist2_xz(v.pos, ppos);
        if (d2 < 22.0f * 22.0f) close_cop = true;
        if (d2 < 95.0f * 95.0f && has_clear_line(v.pos + math::Vec3(0, 1.6f, 0), ppos + math::Vec3(0, 1.2f, 0))) sees = true;
    }
    for (const auto& p : peds) {
        if (!p.police || p.dead) continue;
        const f32 d2 = dist2_xz(p.pos, ppos);
        if (d2 < 5.5f * 5.5f) close_cop = true;
        if (d2 < 55.0f * 55.0f && has_clear_line(p.pos + math::Vec3(0, 1.6f, 0), ppos + math::Vec3(0, 1.2f, 0))) sees = true;
    }

    police_sees_player = sees && stars > 0;
    if (stars > 0) {
        if (police_sees_player || close_cop) evade_timer = 0.0f;
        else evade_timer += dt;

        if (evade_timer >= 8.0f) {
            evade_timer = 0.0f;
            // Drop one full star tier cleanly.
            static const f32 tier_floor[6] = {0.0f, 0.0f, 30.0f, 90.0f, 180.0f, 320.0f};
            if (stars <= 1) heat = 0.0f;
            else heat = tier_floor[stars]; // stars=2 -> 30 (1 star), stars=3 -> 90 (2 stars), etc.
        }
    } else {
        evade_timer = 0.0f;
    }

    // Busted progress when cops surround a slow on-foot player.
    if (in_vehicle_id < 0 && !wasted && !busted && stars > 0 && close_cop && player_body.speed < 4.0f &&
        ground_height(ppos.x, ppos.z) > WATER_LEVEL - 1.0f) {
        arrest_progress += dt;
        if (arrest_progress >= 2.8f) {
            busted = true; busted_timer = 3.0f;
            arrest_progress = 0.0f;
            mission.banner = "BUSTED"; mission.banner_timer = 3.0f; mission.banner_good = false;
            sounds.push_back({SoundKind::SirenBlip, ppos, 1.2f});
        }
    } else {
        arrest_progress = std::max(0.0f, arrest_progress - dt * 1.5f);
    }
}

void Sim::step_police(f32 dt) {
    const int stars = wanted_stars();
    const math::Vec3 ppos = player_body.pos;
    const math::Vec3 pvel = (in_vehicle_id >= 0 && find_vehicle(in_vehicle_id)) ? find_vehicle(in_vehicle_id)->vel : player_body.vel;

    police_spawn_cd_ = std::max(0.0f, police_spawn_cd_ - dt);
    foot_cop_spawn_cd_ = std::max(0.0f, foot_cop_spawn_cd_ - dt);

    // Count active pursuit units.
    int police_cars = 0, police_helis = 0;
    for (const auto& v : vehicles) {
        if (v.destroyed || v.ai != Vehicle::Ai::Police) continue;
        if (v.kind == VKind::Car) police_cars++;
        else if (v.kind == VKind::Heli) police_helis++;
    }

    const int desired_cars = (stars == 0) ? 0 : std::min(7, stars * 2 - 1);
    const int desired_helis = (stars < 3) ? 0 : (stars >= 4 ? 2 : 1);

    // Spawn police cruisers on nearby roads outside close view.
    if (police_cars < desired_cars && police_spawn_cd_ <= 0.0f) {
        for (int attempt = 0; attempt < 12; ++attempt) {
            const bool axis_z = (rand01() < 0.5f);
            const int li = rand_int(0, GRID_LINES - 1);
            const f32 line = GRID_START + GRID_STEP * li;
            const f32 p_along = axis_z ? ppos.z : ppos.x;
            const f32 off = rand_range(115.0f, 185.0f) * ((rand01() < 0.5f) ? 1.0f : -1.0f);
            const f32 along = clampf(p_along + off, -308.0f, 328.0f);
            if (std::abs(along - p_along) < 85.0f) continue;
            // Choose direction toward player's general side along the road.
            const int dir = (off > 0) ? -1 : 1; // spawned ahead/behind driving toward player
            const f32 lane_off = 7.8f;
            math::Vec3 pos = lane_point(axis_z ? 0 : 1, line, dir, lane_off, along);
            if (point_in_building(math::Vec3(pos.x, 1.0f, pos.z), 2.0f)) continue;
            pos.y = surface_height(pos.x, pos.z);
            const f32 yaw = lane_yaw(axis_z ? 0 : 1, dir);
            Vehicle* pv = spawn_vehicle(render::VehicleArchetype::Police, pos, yaw,
                                        math::Vec3(0.08f, 0.09f, 0.12f), Vehicle::Ai::Police);
            if (pv) {
                pv->road_axis = axis_z ? 0 : 1;
                pv->road_coord = line;
                pv->dir = dir;
                pv->lane_off = lane_off;
                pv->siren = true;
                pv->occupied = true;
                police_spawn_cd_ = (stars >= 3) ? 1.6f : 2.8f;
                police_cars++;
                break;
            }
        }
    }

    // Spawn police helicopters for 3+ stars.
    if (police_helis < desired_helis && police_spawn_cd_ <= 0.0f) {
        const f32 ox = (rand01() < 0.5f ? -1.0f : 1.0f) * 190.0f;
        const f32 oz = (rand01() < 0.5f ? -1.0f : 1.0f) * 170.0f;
        math::Vec3 hp = math::Vec3(clampf(ppos.x + ox, -360.0f, 400.0f), 92.0f, clampf(ppos.z + oz, -380.0f, 380.0f));
        Vehicle* hv = spawn_helicopter(hp, 0.0f, true, false);
        if (hv) {
            hv->ai = Vehicle::Ai::Police;
            hv->occupied = true;
            hv->searchlight_on = true;
            hv->search_target = ppos;
            police_spawn_cd_ = 3.0f;
            police_helis++;
        }
    }

    // Drive police cars.
    for (usize i = 0; i < vehicles.size(); ++i) {
        Vehicle& v = vehicles[i];
        if (v.destroyed || v.ai != Vehicle::Ai::Police) continue;

        if (v.kind == VKind::Heli) {
            if (stars == 0) {
                // Fly up & away, then despawn when far.
                const math::Vec3 away = (v.pos - ppos).normalized();
                v.vel = math::Vec3(away.x * 26.0f, 8.0f, away.z * 26.0f);
                v.pos = v.pos + v.vel * dt;
                v.searchlight_on = false;
                v.wreck_timer += dt;
                if (dist2_xz(v.pos, ppos) > 320.0f * 320.0f || v.wreck_timer > 22.0f) {
                    v.id = -v.id; // mark removed below
                }
                continue;
            }
            // Orbit & pursue player with searchlight.
            const f32 ang = sim_time * 0.28f + static_cast<f32>(v.id) * 1.7f;
            const math::Vec3 target_pos = math::Vec3(ppos.x + std::cos(ang) * 30.0f,
                                                     std::max(ppos.y + 44.0f, 56.0f),
                                                     ppos.z + std::sin(ang) * 30.0f);
            const math::Vec3 to = target_pos - v.pos;
            math::Vec3 want_v = to * 1.4f;
            if (want_v.length() > 36.0f) want_v = want_v.normalized() * 36.0f;
            v.vel = lerp3(v.vel, want_v, 1.0f - std::exp(-2.2f * dt));
            v.pos = v.pos + v.vel * dt;
            // Keep police heli above rooftops.
            for (const auto& b : buildings) {
                if (v.pos.x > b.min.x - 8.0f && v.pos.x < b.max.x + 8.0f &&
                    v.pos.z > b.min.z - 8.0f && v.pos.z < b.max.z + 8.0f && v.pos.y < b.max.y + 12.0f) {
                    v.pos.y = b.max.y + 12.0f;
                }
            }
            const f32 face_yaw = std::atan2(ppos.x - v.pos.x, ppos.z - v.pos.z);
            v.yaw = lerp_angle(v.yaw, face_yaw, 1.0f - std::exp(-2.0f * dt));
            v.rotor = std::fmod(v.rotor + dt * 38.0f, 2.0f * PI_F);
            v.tail_rotor = std::fmod(v.tail_rotor + dt * 62.0f, 2.0f * PI_F);
            v.searchlight_on = true;
            // Lead moving target slightly.
            math::Vec3 st = ppos + pvel * 0.25f;
            st.y = surface_height(st.x, st.z);
            v.search_target = lerp3(v.search_target, st, 1.0f - std::exp(-4.0f * dt));
            continue;
        }

        // Police cruiser on ground.
        if (in_vehicle_id == v.id) continue; // player hijacked this cruiser -> normal car physics below

        if (stars == 0) {
            // Heat cleared: convert back to regular traffic if sufficiently far, else drive away.
            if (dist2_xz(v.pos, ppos) > 75.0f * 75.0f) {
                v.ai = Vehicle::Ai::Traffic;
                v.siren = false;
                // Snap to nearest avenue/street axis based on position.
                const f32 gx_near = std::round((v.pos.x - GRID_START) / GRID_STEP);
                const f32 gz_near = std::round((v.pos.z - GRID_START) / GRID_STEP);
                const f32 dx_g = std::abs(v.pos.x - (GRID_START + gx_near * GRID_STEP));
                const f32 dz_g = std::abs(v.pos.z - (GRID_START + gz_near * GRID_STEP));
                if (dx_g <= dz_g) {
                    v.road_axis = 0; v.road_coord = GRID_START + gx_near * GRID_STEP;
                    v.dir = (std::cos(v.yaw) >= 0.0f) ? 1 : -1; // forward.z = cos(yaw) on avenue (along Z)
                    v.lane_off = 7.8f;
                    v.yaw = lane_yaw(0, v.dir);
                    v.pos.x = lane_point(0, v.road_coord, v.dir, v.lane_off, v.pos.z).x;
                    v.next_node_coord = grid_line_ahead(v.pos.z, v.dir);
                } else {
                    v.road_axis = 1; v.road_coord = GRID_START + gz_near * GRID_STEP;
                    v.dir = (std::sin(v.yaw) >= 0.0f) ? 1 : -1; // forward.x = sin(yaw) on street (along X)
                    v.lane_off = 7.8f;
                    v.yaw = lane_yaw(1, v.dir);
                    v.pos.z = lane_point(1, v.road_coord, v.dir, v.lane_off, v.pos.x).z;
                    v.next_node_coord = grid_line_ahead(v.pos.x, v.dir);
                }
                if (v.next_node_coord == NO_NODE) v.next_node_coord = (v.dir > 0) ? (GRID_START + GRID_STEP * (GRID_LINES - 1)) : GRID_START;
                continue;
            }
        }

        v.siren = true;
        v.lights_on = true;

        // Pursuit target (lead player).
        const math::Vec3 tgt = ppos + pvel * 0.38f;
        math::Vec3 to = tgt - v.pos;
        to.y = 0.0f;
        const f32 tdist = to.length();

        // Building avoidance probes.
        math::Vec3 desired_dir = (tdist > 0.1f) ? (to / tdist) : forward_of(v.yaw);
        const math::Vec3 fwd0 = forward_of(v.yaw), right0 = right_of(v.yaw);
        const math::Vec3 probe_fwd = v.pos + fwd0 * (11.0f + std::abs(v.speed) * 0.45f);
        if (point_in_building(probe_fwd, 2.5f) || point_in_building(v.pos + fwd0 * 8.0f, 1.5f)) {
            const bool left_ok = !point_in_building(v.pos + fwd0 * 11.0f - right0 * 11.0f, 2.0f);
            const bool right_ok = !point_in_building(v.pos + fwd0 * 11.0f + right0 * 11.0f, 2.0f);
            if (left_ok && !right_ok) desired_dir = (fwd0 * 0.6f - right0 * 0.8f).normalized();
            else if (right_ok && !left_ok) desired_dir = (fwd0 * 0.6f + right0 * 0.8f).normalized();
            else if (left_ok && right_ok) desired_dir = (fwd0 * 0.4f - right0 * 0.9f).normalized();
            else desired_dir = (-fwd0).normalized();
        }

        const f32 want_yaw = std::atan2(desired_dir.x, desired_dir.z);
        const f32 dyaw = wrap_angle(want_yaw - v.yaw);
        v.steer = clampf(-dyaw * 2.4f, -0.58f, 0.58f);

        f32 want_speed = v.max_speed * (0.86f + 0.03f * std::min(stars, 4));
        if (tdist < 42.0f) {
            const f32 pspeed = std::sqrt(pvel.x * pvel.x + pvel.z * pvel.z);
            want_speed = std::min(want_speed, std::max(10.0f, pspeed + 7.0f));
        }
        // Brake near player on foot to arrest rather than endlessly overshooting.
        if (in_vehicle_id < 0 && tdist < 7.5f && (player_body.speed < 4.0f || tdist < 5.0f)) {
            want_speed = (tdist < 4.5f) ? 0.0f : 6.0f;
        }

        // Stuck detection & reverse recovery.
        f32& stuck = police_stuck_[v.id];
        if (std::abs(v.speed) < 2.2f && tdist > 10.0f) stuck += dt;
        else stuck = std::max(0.0f, stuck - dt * 2.0f);
        if (stuck > 1.6f) {
            // Reverse out for ~1.4s (encode via sign of fire_cd? use negative stuck -> handle below).
            v.speed = std::max(v.speed - 26.0f * dt, -10.0f);
            v.steer = (v.steer >= 0.0f) ? -0.55f : 0.55f;
            if (stuck > 3.0f) stuck = 0.0f;
        } else {
            const f32 dv = want_speed - v.speed;
            const f32 acc = (dv > 0.0f) ? std::min(dv * 2.2f, v.accel * 1.15f) : std::max(dv * 3.5f, -28.0f);
            v.speed = v.speed + acc * dt;
        }

        // Unstoppable pushout from building interiors (failsafe).
        resolve_circle_buildings(v.pos, v.dims.z * 0.52f);

        InputState dummy;
        step_car_physics(v, dt, dummy, false);

        // Police gunfire from cruisers at 2+ stars (and 1 star if player shooting).
        v.fire_cd = std::max(0.0f, v.fire_cd - dt);
        if (stars >= 2 && tdist < 58.0f && v.fire_cd <= 0.0f && !wasted && !busted) {
            const math::Vec3 eye = v.pos + math::Vec3(0, 1.5f, 0) - right0 * 1.1f;
            const math::Vec3 target = ppos + math::Vec3(0, 1.15f, 0);
            if (has_clear_line(eye, target)) {
                math::Vec3 dir = (target - eye).normalized();
                dir.x += rand_range(-0.06f, 0.06f);
                dir.y += rand_range(-0.035f, 0.035f);
                dir.z += rand_range(-0.06f, 0.06f);
                fire_bullet(eye, dir.normalized(), false, false, 5.0f);
                v.fire_cd = 0.85f + rand_range(0.0f, 0.65f);
            }
        }

        // Car-to-car damage to player handled in vehicle collision pass.
    }

    // Remove marked police helis that finished leaving.
    vehicles.erase(std::remove_if(vehicles.begin(), vehicles.end(), [](const Vehicle& v) {
        return v.id < 0;
    }), vehicles.end());

    // Spawn foot officers when player is on foot and cops nearby & wanted.
    if (stars >= 1 && in_vehicle_id < 0 && !wasted && !busted && foot_cop_spawn_cd_ <= 0.0f) {
        int foot_cops = 0;
        for (const auto& p : peds) if (p.police && !p.dead) foot_cops++;
        if (foot_cops < std::min(6, stars + 1) && peds.size() < 135) {
            // Spawn from nearest police cruiser if any, else sidewalk 35m away.
            math::Vec3 sp(0, 0, 0);
            bool found_car = false;
            f32 best_d = 70.0f * 70.0f;
            for (const auto& v : vehicles) {
                if (v.ai != Vehicle::Ai::Police || v.kind != VKind::Car || v.destroyed) continue;
                const f32 d = dist2_xz(v.pos, ppos);
                if (d < best_d && d > 8.0f * 8.0f) { best_d = d; sp = v.pos; found_car = true; }
            }
            if (!found_car && stars >= 2) {
                const f32 a = rand_range(0.0f, 2.0f * PI_F);
                sp = ppos + math::Vec3(std::sin(a) * 38.0f, 0, std::cos(a) * 38.0f);
            }
            if (found_car || stars >= 2) {
                resolve_circle_buildings(sp, 0.45f);
                sp.y = surface_height(sp.x, sp.z);
                if (dist2_xz(sp, ppos) > 6.0f * 6.0f) {
                    Ped cop;
                    cop.police = true;
                    cop.pos = sp;
                    cop.shirt = math::Vec3(0.08f, 0.14f, 0.32f);
                    cop.pants = math::Vec3(0.06f, 0.07f, 0.13f);
                    cop.aim_pose = true;
                    cop.shoot_cd = 1.2f;
                    peds.push_back(cop);
                    foot_cop_spawn_cd_ = 3.2f;
                }
            }
        }
    }
}

void Sim::step_peds(f32 dt) {
    const math::Vec3 ppos = (in_vehicle_id >= 0 && find_vehicle(in_vehicle_id)) ? find_vehicle(in_vehicle_id)->pos : player_body.pos;

    for (usize i = 0; i < peds.size(); ++i) {
        Ped& p = peds[i];
        if (p.dead) {
            p.dead_time += dt;
            p.speed = 0.0f;
            continue;
        }

        if (p.police) {
            p.shoot_cd = std::max(0.0f, p.shoot_cd - dt);
            if (wanted_stars() == 0 || wasted || busted) {
                // Stand down & walk off.
                p.aim_pose = false;
                p.speed = 2.0f;
                p.path_s += p.speed * dt;
                p.pos.z += p.speed * dt;
                p.pos.y = surface_height(p.pos.x, p.pos.z);
                p.anim += p.speed * dt * 2.4f;
                p.dead_time += dt; // stand-down timer for clean despawn in maintain_population
                continue;
            }

            math::Vec3 to = ppos - p.pos;
            to.y = 0;
            const f32 d = to.length();
            const math::Vec3 dir = (d > 0.05f) ? (to / d) : forward_of(p.yaw);
            p.yaw = lerp_angle(p.yaw, std::atan2(dir.x, dir.z), 1.0f - std::exp(-10.0f * dt));
            float run_sp = (d > 20.0f) ? 5.6f : (d > 8.5f ? 4.4f : 0.0f);
            // Stop chasing into deep water.
            if (ground_height(p.pos.x + dir.x * 2.0f, p.pos.z + dir.z * 2.0f) < WATER_LEVEL - 0.8f) run_sp = 0.0f;
            p.speed = run_sp;
            p.aim_pose = true;
            math::Vec3 np = p.pos + dir * run_sp * dt;
            if (resolve_circle_buildings(np, 0.36f)) {
                // Slide along wall: try pure X or pure Z.
                math::Vec3 nx = p.pos + math::Vec3(dir.x, 0, 0) * run_sp * dt;
                if (!resolve_circle_buildings(nx, 0.36f)) np = nx;
                else {
                    math::Vec3 nz = p.pos + math::Vec3(0, 0, dir.z) * run_sp * dt;
                    resolve_circle_buildings(nz, 0.36f);
                    np = nz;
                }
            }
            p.pos.x = np.x; p.pos.z = np.z;
            p.pos.y = lerp_angle(p.pos.y, surface_height(p.pos.x, p.pos.z), dt * 10.0f);
            p.anim += p.speed * dt * 2.4f;

            if (d < 52.0f && p.shoot_cd <= 0.0f && !wasted) {
                const math::Vec3 eye = p.pos + math::Vec3(0, 1.45f, 0);
                const math::Vec3 tgt = ppos + math::Vec3(0, 1.1f, 0);
                if (has_clear_line(eye, tgt)) {
                    math::Vec3 bdir = (tgt - eye).normalized();
                    bdir.x += rand_range(-0.07f, 0.07f);
                    bdir.y += rand_range(-0.04f, 0.04f);
                    bdir.z += rand_range(-0.07f, 0.07f);
                    fire_bullet(eye, bdir.normalized(), false, false, 6.0f);
                    p.shoot_cd = 0.85f + rand_range(0.0f, 0.6f);
                }
            }
            continue;
        }

        // ---- Civilian pedestrian ----
        if (p.fleeing) {
            p.flee_timer -= dt;
            math::Vec3 away = p.pos - p.target;
            away.y = 0;
            if (away.length_sq() < 0.01f) away = math::Vec3(1, 0, 0);
            away.normalize();
            const f32 run_sp = 5.8f;
            p.speed = run_sp;
            p.yaw = lerp_angle(p.yaw, std::atan2(away.x, away.z), 1.0f - std::exp(-10.0f * dt));
            math::Vec3 np = p.pos + away * run_sp * dt;
            if (resolve_circle_buildings(np, 0.36f)) {
                // Rotate escape direction along wall.
                const math::Vec3 alt = (away.x >= 0 ? math::Vec3(away.z, 0, -away.x) : math::Vec3(-away.z, 0, away.x));
                np = p.pos + alt * run_sp * dt;
                resolve_circle_buildings(np, 0.36f);
            }
            p.pos.x = np.x; p.pos.z = np.z;
            p.pos.y = surface_height(p.pos.x, p.pos.z);
            p.anim += p.speed * dt * 2.8f;
            if (p.flee_timer <= 0.0f) {
                p.fleeing = false;
                // Reassign nearest block loop.
                int bgx = static_cast<int>(clampf(std::round((p.pos.x - (GRID_START + 60.0f)) / GRID_STEP), 0.0f, static_cast<f32>(GRID_LINES - 2)));
                int bgz = static_cast<int>(clampf(std::round((p.pos.z - (GRID_START + 60.0f)) / GRID_STEP), 0.0f, static_cast<f32>(GRID_LINES - 2)));
                p.block_idx = bgx * 10 + bgz;
                p.path_s = 0.0f;
            }
            continue;
        }

        // Panic near speeding cars or gunfire proximity.
        bool scared = false;
        math::Vec3 threat(0, 0, 0);
        for (const auto& v : vehicles) {
            if (v.destroyed || v.kind != VKind::Car) continue;
            const f32 d2 = dist2_xz(v.pos, p.pos);
            if (d2 < 64.0f && v.vel.length_sq() > 200.0f) { scared = true; threat = v.pos; break; }
        }

        const int gx = p.block_idx / 10;
        const int gz = p.block_idx % 10;
        const f32 cx = GRID_START + GRID_STEP * (gx + 0.5f);
        const f32 cz = GRID_START + GRID_STEP * (gz + 0.5f);
        const f32 half_s = 46.8f;
        const f32 side_len = 2.0f * half_s;
        const f32 perim = 4.0f * side_len;
        p.path_s = std::fmod(p.path_s + p.path_dir * 1.75f * dt + perim, perim);

        f32 x = cx, z = cz, yaw = 0.0f;
        const f32 s = p.path_s;
        if (s < side_len) { // north edge moving +X
            x = cx - half_s + s; z = cz - half_s; yaw = PI_F * 0.5f;
        } else if (s < 2.0f * side_len) { // east edge moving +Z
            const f32 t = s - side_len; x = cx + half_s; z = cz - half_s + t; yaw = 0.0f;
        } else if (s < 3.0f * side_len) { // south edge moving -X
            const f32 t = s - 2.0f * side_len; x = cx + half_s - t; z = cz + half_s; yaw = -PI_F * 0.5f;
        } else { // west edge moving -Z
            const f32 t = s - 3.0f * side_len; x = cx - half_s; z = cz + half_s - t; yaw = PI_F;
        }
        if (p.path_dir < 0) yaw = wrap_angle(yaw + PI_F);
        p.pos = math::Vec3(x, SIDEWALK_Y, z);
        p.yaw = lerp_angle(p.yaw, yaw, 1.0f - std::exp(-8.0f * dt));
        p.speed = 1.75f;
        p.anim += p.speed * dt * 2.4f;

        if (scared) {
            p.fleeing = true;
            p.flee_timer = rand_range(4.0f, 8.0f);
            p.target = threat;
        }
    }
}

// ---- Weapons, damage & explosions ----------------------------------------------------

void Sim::apply_damage_to_player(f32 amount) {
    if (amount <= 0.0f || wasted) return;
    f32 rem = amount;
    if (armor > 0.0f) {
        const f32 absorbed = std::min(armor, rem * 0.8f);
        armor -= absorbed;
        rem -= absorbed;
    }
    health = std::max(0.0f, health - rem);
    player_body.hp = health;
    cam.shake = std::min(1.4f, cam.shake + amount * 0.012f);
    if (health <= 0.0f && !wasted) {
        wasted = true;
        wasted_timer = 3.4f;
        player_body.dead = true;
        parachuting = false;
        mission.banner = "WASTED";
        mission.banner_timer = 3.4f;
        mission.banner_good = false;
        sounds.push_back({SoundKind::MissionFail, player_body.pos, 1.2f});
        if (mission.active) {
            mission.active = false;
            mission.failed_count++;
        }
    }
}

void Sim::knock_ped(Ped& p, math::Vec3 impulse, bool from_player) {
    if (p.dead) return;
    p.hp -= impulse.length() * 9.0f + 10.0f;
    p.pos.x += impulse.x * 0.04f;
    p.pos.z += impulse.z * 0.04f;
    if (p.hp <= 0.0f) {
        p.dead = true;
        p.dead_time = 0.0f;
        fx.push_back({FxKind::Blood, p.pos + math::Vec3(0, 1.0f, 0), math::Vec3(0, 1.5f, 0), 1.0f, {0.75f, 0.05f, 0.08f}, 10});
        // Drop cash.
        Pickup pk;
        pk.kind = PickupKind::Cash;
        pk.pos = math::Vec3(p.pos.x, surface_height(p.pos.x, p.pos.z) + 0.5f, p.pos.z);
        pk.respawn_timer = 0.0f; // one-time drop (no auto respawn)
        pk.active = true;
        if (pickups.size() < 180) pickups.push_back(pk);
        if (from_player) add_crime(p.police ? 68.0f : 34.0f, p.pos);
    } else {
        if (from_player) add_crime(p.police ? 22.0f : 12.0f, p.pos);
    }
    // Panic nearby witnesses.
    for (auto& q : peds) {
        if (q.dead || q.police) continue;
        if (dist2_xz(q.pos, p.pos) < 32.0f * 32.0f) {
            q.fleeing = true; q.flee_timer = rand_range(6.0f, 11.0f); q.target = p.pos;
        }
    }
}

void Sim::apply_damage_to_vehicle(Vehicle& v, f32 amount, bool from_player) {
    if (v.destroyed || amount <= 0.0f) return;
    v.health -= amount;
    if (v.health <= 0.0f) {
        spawn_wreck_explosion(v);
        if (from_player) add_crime(26.0f, v.pos);
    }
}

void Sim::explode_at(math::Vec3 pos, f32 radius, f32 damage, bool from_player) {
    if (explosion_depth_ > 6) return;
    ++explosion_depth_;
    ++explosions_count;

    fx.push_back({FxKind::Explosion, pos, math::Vec3(0, 3.0f, 0), radius * 0.32f, {1.0f, 0.62f, 0.22f}, 28});
    fx.push_back({FxKind::Shockwave, math::Vec3(pos.x, surface_height(pos.x, pos.z) + 0.35f, pos.z),
                  math::Vec3(0, 0, 0), radius * 0.5f, {1.0f, 0.85f, 0.5f}, 1});
    fx.push_back({FxKind::Spark, pos, math::Vec3(0, 4.0f, 0), 1.5f, {1.0f, 0.8f, 0.35f}, 40});
    fx.push_back({FxKind::Smoke, pos + math::Vec3(0, 2.0f, 0), math::Vec3(0, 5.0f, 0), radius * 0.55f, {0.2f, 0.19f, 0.2f}, 22});
    sounds.push_back({SoundKind::Explosion, pos, clampf(radius / 10.0f, 0.5f, 1.6f)});

    // Push & damage vehicles.
    // Collect pointers safely (no vector growth inside).
    for (usize i = 0; i < vehicles.size(); ++i) {
        Vehicle& v = vehicles[i];
        const math::Vec3 c = v.pos + math::Vec3(0, 0.8f, 0);
        const math::Vec3 d = c - pos;
        const f32 dist = d.length();
        if (dist > radius + v.dims.x * 0.35f) continue;
        const f32 f = clampf(1.0f - dist / (radius + 2.0f), 0.08f, 1.0f);
        const math::Vec3 dir = (dist > 0.05f) ? (d / dist) : math::Vec3(0, 1, 0);
        v.vel = v.vel + dir * (f * 22.0f) + math::Vec3(0, f * 7.5f, 0);
        v.vy = std::max(v.vy, f * 7.0f);
        if (v.kind == VKind::Car) v.speed = math::dot(v.vel, forward_of(v.yaw));
        if (v.health > 0.0f) {
            apply_damage_to_vehicle(v, damage * f, from_player);
            if (from_player) add_crime(14.0f, pos);
        }
    }

    // Damage peds.
    for (auto& p : peds) {
        if (p.dead) continue;
        const f32 d = (p.pos + math::Vec3(0, 1.0f, 0) - pos).length();
        if (d < radius) {
            const f32 f = 1.0f - d / radius;
            math::Vec3 imp = (d > 0.05f) ? ((p.pos - pos) / d) * (16.0f * f) + math::Vec3(0, 5.0f, 0) : math::Vec3(0, 8, 0);
            knock_ped(p, imp * (0.4f + damage * 0.02f), from_player);
        }
    }

    // Damage player (rockets & car explosions are dangerous to everyone!).
    const math::Vec3 pp = (in_vehicle_id >= 0 && find_vehicle(in_vehicle_id)) ? find_vehicle(in_vehicle_id)->pos : player_body.pos;
    const f32 pd = (pp + math::Vec3(0, 1.0f, 0) - pos).length();
    if (pd < radius) {
        const f32 f = 1.0f - pd / radius;
        // In-vehicle player is protected unless the car itself explodes (handled in wreck spawn).
        if (in_vehicle_id < 0) apply_damage_to_player(damage * f * 0.85f);
        if (dist2_xz(pos, pp) < 30.0f * 30.0f) cam.shake = std::min(2.0f, cam.shake + f * 1.4f);
    }

    // Nearby pedestrians panic.
    for (auto& q : peds) {
        if (q.dead || q.police) continue;
        if (dist2_xz(q.pos, pos) < 70.0f * 70.0f) { q.fleeing = true; q.flee_timer = rand_range(7.0f, 12.0f); q.target = pos; }
    }

    --explosion_depth_;
}

void Sim::spawn_wreck_explosion(Vehicle& v) {
    if (v.destroyed) return;
    v.destroyed = true;
    v.health = 0.0f;
    v.wreck_timer = 0.0f;
    v.boosting = false;
    v.drifting = false;
    v.siren = false;
    v.searchlight_on = false;
    explode_at(v.pos + math::Vec3(0, 0.7f, 0), 10.5f, 95.0f, true);

    if (in_vehicle_id == v.id) {
        // Eject player in a fiery arc!
        in_vehicle_id = -1;
        player_body.pos = v.pos + math::Vec3(0.0f, 2.0f, 0.0f);
        player_body.vel = math::Vec3(rand_range(-4.0f, 4.0f), 8.5f, rand_range(-4.0f, 4.0f));
        player_body.pos.y += player_body.vel.y * 0.12f;
        apply_damage_to_player(45.0f);
        cam.initialized = false;
    }
}

void Sim::fire_bullet(math::Vec3 origin, math::Vec3 dir, bool from_player, bool rocket, f32 damage) {
    Projectile p;
    p.pos = origin;
    p.vel = dir.normalized() * (rocket ? 58.0f : 185.0f);
    p.life = rocket ? 4.0f : 1.2f;
    p.damage = damage;
    p.rocket = rocket;
    p.from_player = from_player;
    p.ignore_vehicle = from_player ? in_vehicle_id : -1;
    projectiles.push_back(p);
    fx.push_back({FxKind::Muzzle, origin, dir * 2.0f, rocket ? 1.8f : 0.85f, {1.0f, 0.82f, 0.35f}, 3});
    sounds.push_back({rocket ? SoundKind::RocketFire : SoundKind::Gunshot, origin, rocket ? 1.2f : 0.85f});

    // Nearby civilians flee from gunfire.
    if (from_player || rocket) {
        for (auto& q : peds) {
            if (q.dead || q.police) continue;
            if (dist2_xz(q.pos, origin) < 38.0f * 38.0f) {
                q.fleeing = true; q.flee_timer = rand_range(5.0f, 9.0f); q.target = origin;
            }
        }
    }
}

void Sim::step_weapons(f32 dt, const InputState& in) {
    player_body.aim_pose = false;
    if (wasted || busted || !in.shoot || fire_cd > 0.0f) return;

    math::Vec3 muzzle, cam_fwd = (cam.target - cam.pos).normalized();
    f32 aim_yaw = cam.yaw;
    math::Vec3 right = right_of(cam.yaw);
    math::Vec3 fwd = forward_of(cam.yaw);

    if (in_vehicle_id >= 0) {
        Vehicle* pv = find_vehicle(in_vehicle_id);
        if (pv) {
            if (pv->kind != VKind::Car && pv->kind != VKind::Heli) return; // drive-by from cars & helis
            // Heli mounted guns fire rockets with weapon 4 or MG with others!
            muzzle = pv->pos + fwd * (pv->dims.x * 0.3f) + math::Vec3(0, 1.15f, 0) + right * 0.6f;
            if (pv->kind == VKind::Heli) {
                // Helicopter nose cannon / rocket pods aimed along heli forward + camera aim.
                muzzle = pv->pos + forward_of(pv->yaw) * 2.6f + math::Vec3(0, 0.9f, 0);
            }
        }
    } else {
        muzzle = player_body.pos + math::Vec3(0, 1.42f, 0) + fwd * 0.38f + right * 0.18f;
    }

    // Aim toward point under crosshair (ray from camera through center screen).
    math::Vec3 aim_point = cam.target + cam_fwd * 70.0f;
    math::Vec3 dir = (aim_point - muzzle).normalized();
    if (dir.length_sq() < 0.1f) dir = fwd;
    aim_yaw = std::atan2(dir.x, dir.z);

    switch (weapon) {
        case Weapon::Fist: {
            fire_cd = 0.38f;
            player_body.yaw = aim_yaw;
            player_body.aim_pose = true;
            // Melee strike arc in front of player (or ram door from car).
            const math::Vec3 origin = (in_vehicle_id >= 0 && find_vehicle(in_vehicle_id)) ? find_vehicle(in_vehicle_id)->pos : player_body.pos;
            const math::Vec3 face = forward_of(aim_yaw);
            bool hit_any = false;
            for (auto& p : peds) {
                if (p.dead) continue;
                math::Vec3 d = p.pos - origin; d.y = 0;
                if (d.length() < 2.5f && math::dot(d.normalized(), face) > 0.3f) {
                    knock_ped(p, face * 7.0f + math::Vec3(0, 3.5f, 0), true);
                    hit_any = true;
                }
            }
            for (auto& v : vehicles) {
                if (v.id == in_vehicle_id || v.destroyed || v.kind != VKind::Car) continue;
                if (dist2_xz(v.pos, origin) < 13.0f && math::dot((v.pos - origin).normalized(), face) > 0.3f) {
                    apply_damage_to_vehicle(v, 11.0f, true);
                    fx.push_back({FxKind::Spark, v.pos, math::Vec3(0, 2, 0), 0.8f, {1.0f, 0.85f, 0.4f}, 6});
                    hit_any = true;
                    break;
                }
            }
            sounds.push_back({SoundKind::Crash, muzzle, hit_any ? 0.35f : 0.12f});
            break;
        }
        case Weapon::Pistol: {
            fire_cd = 0.25f;
            shots_fired++;
            if (in_vehicle_id < 0) { player_body.yaw = aim_yaw; player_body.aim_pose = true; }
            fire_bullet(muzzle, dir, true, false, 28.0f);
            if (wanted_stars() == 0) add_crime(30.0f, muzzle); else heat = std::min(900.0f, heat + 3.5f);
            break;
        }
        case Weapon::SMG: {
            fire_cd = 0.075f;
            shots_fired++;
            if (in_vehicle_id < 0) { player_body.yaw = aim_yaw; player_body.aim_pose = true; }
            math::Vec3 sdir = dir + math::Vec3(rand_range(-0.028f, 0.028f), rand_range(-0.022f, 0.022f), rand_range(-0.028f, 0.028f));
            fire_bullet(muzzle, sdir.normalized(), true, false, 17.0f);
            if (wanted_stars() == 0) add_crime(32.0f, muzzle); else heat = std::min(900.0f, heat + 2.4f);
            break;
        }
        case Weapon::Rocket: {
            fire_cd = 0.95f;
            shots_fired++;
            if (in_vehicle_id < 0) { player_body.yaw = aim_yaw; player_body.aim_pose = true; }
            fire_bullet(muzzle + dir * 0.8f, dir, true, true, 135.0f);
            fx.push_back({FxKind::Smoke, muzzle, -dir * 3.0f + math::Vec3(0, 1.0f, 0), 2.0f, {0.85f, 0.85f, 0.85f}, 10});
            add_crime(42.0f, muzzle);
            cam.shake = std::min(1.5f, cam.shake + 0.45f);
            break;
        }
    }
}

void Sim::step_projectiles(f32 dt) {
    auto point_hits_vehicle = [](const math::Vec3& p, const Vehicle& v) -> bool {
        const f32 dx = p.x - v.pos.x, dz = p.z - v.pos.z;
        const f32 c = std::cos(v.yaw), s = std::sin(v.yaw);
        const f32 lx = c * dx - s * dz;
        const f32 lz = s * dx + c * dz;
        const f32 ly = p.y - v.pos.y;
        return std::abs(lx) < (v.dims.z * 0.5f + 0.12f) &&
               std::abs(lz) < (v.dims.x * 0.5f + 0.12f) &&
               ly > -0.15f && ly < (v.dims.y + 0.25f);
    };

    for (usize i = 0; i < projectiles.size(); ++i) {
        Projectile& pr = projectiles[i];
        if (pr.life <= 0.0f) continue;
        pr.life -= dt;

        const int sub = 4;
        const f32 sdt = dt / static_cast<f32>(sub);
        bool dead = false;

        for (int k = 0; k < sub && !dead; ++k) {
            if (pr.rocket) {
                pr.vel.y -= 1.8f * sdt;
                if ((k & 1) == 0) {
                    fx.push_back({FxKind::Smoke, pr.pos, math::Vec3(0, 0.8f, 0), 1.25f, {0.78f, 0.76f, 0.74f}, 1});
                    fx.push_back({FxKind::Fire, pr.pos, math::Vec3(0, 0, 0), 0.7f, {1.0f, 0.55f, 0.15f}, 1});
                }
            }
            pr.pos = pr.pos + pr.vel * sdt;

            // Terrain / water hit.
            const f32 sh = surface_height(pr.pos.x, pr.pos.z);
            if (pr.pos.y <= sh) {
                if (pr.rocket) explode_at(pr.pos, 10.0f, pr.damage, pr.from_player);
                else if (sh < WATER_LEVEL + 0.05f && ground_height(pr.pos.x, pr.pos.z) < WATER_LEVEL)
                    fx.push_back({FxKind::WaterSplash, pr.pos, math::Vec3(0, 3.0f, 0), 1.0f, {0.85f, 0.95f, 1.0f}, 4});
                else
                    fx.push_back({FxKind::Spark, pr.pos + math::Vec3(0, 0.1f, 0), math::Vec3(0, 2.0f, 0), 0.7f, {1.0f, 0.8f, 0.4f}, 5});
                dead = true; break;
            }

            // Building impact.
            bool in_b = false;
            for (const auto& b : buildings) {
                if (pr.pos.x > b.min.x && pr.pos.x < b.max.x && pr.pos.z > b.min.z && pr.pos.z < b.max.z &&
                    pr.pos.y > b.min.y && pr.pos.y < b.max.y) { in_b = true; break; }
            }
            if (in_b) {
                if (pr.rocket) explode_at(pr.pos - pr.vel.normalized() * 0.5f, 10.0f, pr.damage, pr.from_player);
                else {
                    fx.push_back({FxKind::Spark, pr.pos, -pr.vel * 0.05f + math::Vec3(0, 1.0f, 0), 0.75f, {1.0f, 0.85f, 0.45f}, 5});
                    if (dist2_xz(pr.pos, player_body.pos) < 2500.0f)
                        sounds.push_back({SoundKind::Ricochet, pr.pos, 0.35f});
                }
                dead = true; break;
            }

            // Vehicle hits.
            for (usize vi = 0; vi < vehicles.size(); ++vi) {
                Vehicle& v = vehicles[vi];
                if (v.id == pr.ignore_vehicle || v.id == in_vehicle_id || v.destroyed) continue;
                if (v.kind == VKind::Heli && !pr.rocket && pr.from_player) {
                    // Bullets still damage helis.
                }
                if (point_hits_vehicle(pr.pos, v)) {
                    if (pr.rocket) explode_at(pr.pos, 10.5f, pr.damage, pr.from_player);
                    else {
                        apply_damage_to_vehicle(v, pr.damage, pr.from_player);
                        fx.push_back({FxKind::Spark, pr.pos, -pr.vel * 0.03f, 0.85f, {1.0f, 0.78f, 0.35f}, 8});
                        sounds.push_back({SoundKind::Crash, pr.pos, 0.22f});
                    }
                    dead = true; break;
                }
            }
            if (dead) break;

            // Pedestrian hits.
            for (auto& p : peds) {
                if (p.dead) continue;
                if (!pr.from_player && p.police) continue; // cops don't gun down fellow officers
                const f32 dx = p.pos.x - pr.pos.x, dz = p.pos.z - pr.pos.z;
                const f32 ly = pr.pos.y - p.pos.y;
                if (dx * dx + dz * dz < 0.32f && ly > 0.0f && ly < 1.85f) {
                    if (pr.rocket) explode_at(pr.pos, 9.0f, pr.damage, pr.from_player);
                    else knock_ped(p, pr.vel.normalized() * (pr.damage * 0.25f) + math::Vec3(0, 1.5f, 0), pr.from_player);
                    dead = true; break;
                }
            }
            if (dead) break;

            // Player hit by hostile bullets.
            if (!pr.from_player && in_vehicle_id < 0 && !player_body.dead) {
                const f32 dx = player_body.pos.x - pr.pos.x, dz = player_body.pos.z - pr.pos.z;
                const f32 ly = pr.pos.y - player_body.pos.y;
                if (dx * dx + dz * dz < 0.30f && ly > 0.0f && ly < 1.85f) {
                    apply_damage_to_player(pr.damage);
                    dead = true; break;
                }
            }
        }
    }

    projectiles.erase(std::remove_if(projectiles.begin(), projectiles.end(),
                                     [](const Projectile& p) { return p.life <= 0.0f; }),
                      projectiles.end());
}

// ---- Missions -----------------------------------------------------------------------

math::Vec3 Sim::mission_marker_pos(int idx) {
    static const math::Vec3 spots[5] = {
        {-83.8f, 0.0f, -36.0f},   // 0: Car Theft - Downtown avenue -80 ahead of spawn
        {340.0f, 0.0f, -32.0f},   // 1: Street Race - Ocean Drive coastal road
        {-74.0f, 0.0f, -92.0f},   // 2: Taxi Fare - Downtown cab rank
        {-20.0f, 0.0f, 182.0f},   // 3: Stunt Challenge - Stunt Park entrance on street z=160..? (-20,182 inside arena edge road? -> use avenue 40 road) adjusted below
        {-75.5f, 0.0f, -138.0f}   // 4: Heist - Bank entrance along avenue -80
    };
    if (idx == 3) return math::Vec3(40.0f, 0.0f, 182.0f); // on avenue 40 right beside Stunt Park
    idx = idx < 0 ? 0 : (idx > 4 ? 4 : idx);
    return spots[idx];
}

const char* Sim::mission_type_name(MissionType t) {
    switch (t) {
        case MissionType::CarTheft: return "HOT WHEELS";
        case MissionType::StreetRace: return "NEON STREET GP";
        case MissionType::TaxiFare: return "CITY CAB";
        case MissionType::StuntRun: return "DAREDEVIL";
        case MissionType::Heist: return "PACIFIC VAULT";
        default: return "FREE ROAM";
    }
}

void Sim::start_next_mission() {
    const MissionType order[5] = {
        MissionType::CarTheft, MissionType::StreetRace, MissionType::TaxiFare,
        MissionType::StuntRun, MissionType::Heist
    };
    MissionType t = order[next_mission_cycle_ % 5];
    next_mission_cycle_++;
    start_mission(t);
}

void Sim::start_mission(MissionType type) {
    mission = Mission{};
    mission.active = true;
    mission.type = type;
    mission.title = mission_type_name(type);
    mission.banner.clear();
    mission.banner_timer = 0.0f;

    switch (type) {
        case MissionType::CarTheft: {
            mission.stage = 0;
            mission.timer = 160.0f;
            mission.reward = 1800.0f;
            // Spawn marked target supercar on avenue 40 curb (open road).
            const math::Vec3 car_pos(42.5f + 30.0f, 0.0f, -95.0f); // adjust to avenue 40 lane below
            (void)car_pos;
            Vehicle* tv = spawn_vehicle(render::VehicleArchetype::Super,
                                        math::Vec3(32.5f, 0.0f, -110.0f), 0.0f,
                                        math::Vec3(0.1f, 0.95f, 0.85f), Vehicle::Ai::Parked);
            if (tv) {
                tv->occupied = false;
                tv->label = "PROTOTYPE GT-X";
                tv->max_speed = 45.0f;
                mission.target_vehicle = tv->id;
                mission.target_pos = tv->pos;
            } else {
                mission.target_pos = math::Vec3(32.5f, 0.0f, -110.0f);
            }
            mission.objective = "Steal the glowing PROTOTYPE GT-X supercar";
            break;
        }
        case MissionType::StreetRace: {
            mission.stage = 0;
            mission.timer = 145.0f;
            mission.reward = 2500.0f;
            mission.checkpoint = 0;
            mission.checkpoints = {
                {-80.0f, 0.0f, -60.0f},
                {-80.0f, 0.0f, -200.0f},
                {40.0f, 0.0f, -200.0f},
                {160.0f, 0.0f, -200.0f},
                {280.0f, 0.0f, -200.0f},
                {340.0f, 0.0f, -80.0f},
                {340.0f, 0.0f, 80.0f},
                {340.0f, 0.0f, 160.0f},
                {160.0f, 0.0f, 160.0f},
                {40.0f, 0.0f, 160.0f}
            };
            mission.target_pos = mission.checkpoints[0];
            mission.objective = "Race through all neon checkpoints! Nitro refills at gates";
            // Spawn rival racers lined up on avenue 40 if player starts at race marker, or place rivals ahead.
            break;
        }
        case MissionType::TaxiFare: {
            mission.stage = 0;
            mission.timer = 85.0f;
            mission.reward = 0.0f;
            mission.target_pos = math::Vec3(-80.0f, 0.0f, 64.0f); // fare 1 on avenue -80
            mission.objective = "Pick up the passenger waiting at the yellow cab beacon";
            break;
        }
        case MissionType::StuntRun: {
            mission.stage = 0;
            mission.timer = 75.0f;
            mission.reward = 2200.0f;
            mission.stunt_air_accum = 0.0f;
            mission.target_pos = math::Vec3(-20.0f, 0.0f, 220.0f); // Stunt Park center
            mission.objective = "Hit stunt ramps! Accumulate 4.5s of air time";
            break;
        }
        case MissionType::Heist: {
            mission.stage = 0;
            mission.timer = 210.0f;
            mission.reward = 6000.0f;
            mission.target_pos = math::Vec3(-75.5f, 0.0f, -138.0f); // bank vault bag on avenue -80 curb
            mission.objective = "Grab the vault cash bag outside NEON BANK";
            break;
        }
        default:
            mission.active = false;
            break;
    }
    sounds.push_back({SoundKind::Checkpoint, player_body.pos, 1.0f});
}

void Sim::fail_mission(const std::string& reason) {
    if (!mission.active) return;
    mission.active = false;
    mission.failed_count++;
    mission_cd_ = 5.0f;
    if (!wasted && !busted) {
        mission.banner = std::string("MISSION FAILED - ") + reason;
        mission.banner_timer = 4.0f;
        mission.banner_good = false;
        sounds.push_back({SoundKind::MissionFail, player_body.pos, 1.0f});
    }
}

math::Vec3 Sim::current_mission_target() const {
    if (!mission.active) return math::Vec3(0, -9999.0f, 0); // y sentinel = none
    if (mission.type == MissionType::CarTheft && mission.stage == 0) {
        if (const Vehicle* tv = find_vehicle(mission.target_vehicle)) return tv->pos;
    }
    return mission.target_pos;
}

void Sim::step_missions(f32 dt) {
    if (mission.banner_timer > 0.0f) mission.banner_timer = std::max(0.0f, mission.banner_timer - dt);
    mission_cd_ = std::max(0.0f, mission_cd_ - dt);

    const math::Vec3 ppos = (in_vehicle_id >= 0 && find_vehicle(in_vehicle_id)) ? find_vehicle(in_vehicle_id)->pos : player_body.pos;

    // Auto-start from glowing world mission corona markers on entry edge.
    if (!mission.active && mission_cd_ <= 0.0f && !wasted && !busted) {
        bool inside_any = false;
        for (int i = 0; i < 5; ++i) {
            const math::Vec3 mp = mission_marker_pos(i);
            if (dist2_xz(mp, ppos) < 5.5f * 5.5f && std::abs(ppos.y - mp.y) < 6.0f) {
                inside_any = true;
                if (!in_mission_marker_) {
                    start_mission(static_cast<MissionType>(i + 1));
                    in_mission_marker_ = true;
                    return;
                }
            }
        }
        if (!inside_any) in_mission_marker_ = false;
    } else {
        in_mission_marker_ = true; // require leaving marker before next auto trigger
    }

    if (!mission.active) return;

    mission.timer -= dt;
    mission.elapsed += dt;
    if (mission.timer <= 0.0f) {
        mission.timer = 0.0f;
        fail_mission("Time ran out");
        return;
    }

    auto complete = [&]() {
        const f32 reward = mission.reward;
        cash += reward;
        mission.completed_count++;
        mission.active = false;
        mission_cd_ = 6.0f;
        char buf[128];
        std::snprintf(buf, sizeof(buf), "MISSION PASSED!  +$%d", static_cast<int>(reward + 0.5f));
        mission.banner = buf;
        mission.banner_timer = 5.0f;
        mission.banner_good = true;
        sounds.push_back({SoundKind::MissionPass, ppos, 1.2f});
    };

    switch (mission.type) {
        case MissionType::CarTheft: {
            Vehicle* tv = find_vehicle(mission.target_vehicle);
            if (!tv || tv->destroyed) {
                fail_mission("The target supercar was destroyed");
                return;
            }
            if (mission.stage == 0) {
                mission.target_pos = tv->pos;
                if (in_vehicle_id == tv->id) {
                    mission.stage = 1;
                    mission.target_pos = math::Vec3(-334.0f, 0.12f, 40.0f); // Port lockup apron
                    mission.reward = 1800.0f;
                    mission.objective = "Deliver the supercar to the PORT lockup marker!";
                    sounds.push_back({SoundKind::Checkpoint, ppos, 1.0f});
                }
            } else {
                // Complete when target car is parked inside drop-off corona (player inside or nearby).
                const f32 car_d = std::sqrt(dist2_xz(tv->pos, mission.target_pos));
                const f32 p_d = std::sqrt(dist2_xz(ppos, mission.target_pos));
                if (car_d < 16.0f && p_d < 22.0f) {
                    complete();
                }
            }
            break;
        }
        case MissionType::StreetRace: {
            if (mission.checkpoint >= static_cast<int>(mission.checkpoints.size())) {
                complete();
                break;
            }
            mission.target_pos = mission.checkpoints[mission.checkpoint];
            if (dist2_xz(ppos, mission.target_pos) < 17.0f * 17.0f && std::abs(ppos.y - mission.target_pos.y) < 14.0f) {
                mission.checkpoint++;
                mission.timer = std::min(mission.timer + 5.0f, 160.0f);
                if (Vehicle* pv = find_vehicle(in_vehicle_id)) pv->nitro = 100.0f;
                sounds.push_back({SoundKind::Checkpoint, ppos, 1.0f});
                fx.push_back({FxKind::Shockwave, math::Vec3(mission.target_pos.x, surface_height(mission.target_pos.x, mission.target_pos.z) + 0.3f, mission.target_pos.z),
                              math::Vec3(0, 0, 0), 10.0f, {0.2f, 1.0f, 0.9f}, 1});
                if (mission.checkpoint >= static_cast<int>(mission.checkpoints.size())) complete();
                else mission.target_pos = mission.checkpoints[mission.checkpoint];
            }
            break;
        }
        case MissionType::TaxiFare: {
            // stage 0: pickup fare 1; stage 1: drop fare 1; stage 2: pickup 2; ... stage 5: drop 3.
            if (dist2_xz(ppos, mission.target_pos) < 14.0f * 14.0f) {
                const Vehicle* pv = find_vehicle(in_vehicle_id);
                const f32 veh_sp = pv ? std::abs(pv->speed) : player_body.speed;
                if (veh_sp < 13.0f || mission.stage == 0) {
                    sounds.push_back({SoundKind::Pickup, ppos, 1.0f});
                    const bool in_taxi = (pv && pv->arch == render::VehicleArchetype::Taxi);
                    if (mission.stage % 2 == 0) {
                        // Picked up a fare -> set destination.
                        static const math::Vec3 drops[3] = {
                            math::Vec3(336.0f, 0.0f, 120.0f),   // Ocean Drive beachfront
                            math::Vec3(-84.0f, 0.0f, 102.0f),   // Central Park curb
                            math::Vec3(-336.0f, 0.12f, -130.0f) // Port Authority docks
                        };
                        const int fare_idx = mission.stage / 2;
                        mission.target_pos = drops[fare_idx % 3];
                        mission.stage++;
                        mission.timer = 85.0f;
                        mission.objective = "Drive the fare to the destination beacon (tip if in a Taxi!)";
                    } else {
                        const int fare_idx = (mission.stage - 1) / 2;
                        const f32 base_tip = 450.0f + fare_idx * 140.0f;
                        const f32 tip = in_taxi ? base_tip * 1.5f : base_tip;
                        mission.reward += tip;
                        cash += tip; // pay fare immediately
                        if (fare_idx >= 2) {
                            // Reward extra completion bonus via complete() using reward differential:
                            mission.reward = 500.0f; // completion bonus on top of 3 fares already paid
                            complete();
                        } else {
                            static const math::Vec3 next_pick[2] = {
                                math::Vec3(331.0f, 0.0f, -120.0f),  // fare 2 on Ocean Drive
                                math::Vec3(-190.0f, 0.0f, 44.0f)    // fare 3 on avenue -200
                            };
                            mission.target_pos = next_pick[fare_idx];
                            mission.stage++;
                            mission.timer = 85.0f;
                            mission.objective = "Pick up the next passenger at the beacon";
                        }
                    }
                }
            }
            break;
        }
        case MissionType::StuntRun: {
            Vehicle* pv = find_vehicle(in_vehicle_id);
            if (pv && pv->in_air && !pv->destroyed) {
                mission.stunt_air_accum += dt;
            }
            char obuf[160];
            std::snprintf(obuf, sizeof(obuf), "Hit stunt ramps! Air time %.1f / 4.5 s (Stunt Park NE)", static_cast<double>(mission.stunt_air_accum));
            mission.objective = obuf;
            if (mission.stunt_air_accum >= 4.5f) complete();
            break;
        }
        case MissionType::Heist: {
            if (mission.stage == 0) {
                if (dist2_xz(ppos, mission.target_pos) < 10.0f * 10.0f) {
                    mission.stage = 1;
                    heat = std::max(heat, 335.0f); // 4-star vault alarm! (320+ => 4 stars)
                    evade_timer = 0.0f;
                    mission.target_pos = math::Vec3(-334.0f, 0.12f, 250.0f); // south docks hideout
                    mission.objective = "HEIST ALARM! Escape to the south docks hideout!";
                    mission.timer = std::max(mission.timer, 170.0f);
                    sounds.push_back({SoundKind::SirenBlip, ppos, 1.3f});
                }
            } else {
                if (dist2_xz(ppos, mission.target_pos) < 17.0f * 17.0f) {
                    clear_wanted();
                    complete();
                }
            }
            break;
        }
        default:
            break;
    }
}

void Sim::step_pickups(f32 dt) {
    const math::Vec3 ppos = (in_vehicle_id >= 0 && find_vehicle(in_vehicle_id)) ? find_vehicle(in_vehicle_id)->pos : player_body.pos;
    for (auto& pk : pickups) {
        if (!pk.active) {
            if (pk.respawn_timer > 0.0f) {
                pk.respawn_timer -= dt;
                if (pk.respawn_timer <= 0.0f) pk.active = true;
            }
            continue;
        }
        const f32 dx = pk.pos.x - ppos.x, dz = pk.pos.z - ppos.z;
        const f32 dy = pk.pos.y - (ppos.y + 0.6f);
        const f32 reach = (in_vehicle_id >= 0) ? 4.2f : 2.4f;
        if (dx * dx + dz * dz < reach * reach && std::abs(dy) < 4.5f) {
            bool take = true;
            switch (pk.kind) {
                case PickupKind::Health:
                    health = std::min(100.0f, health + 40.0f);
                    player_body.hp = health;
                    break;
                case PickupKind::Armor:
                    armor = std::min(100.0f, armor + 55.0f);
                    break;
                case PickupKind::Cash:
                    cash += (pk.respawn_timer > 0.0f || pk.respawn_timer == 40.0f) ? 300.0f : (pk.respawn_timer == 0.0f ? 250.0f : 180.0f);
                    break;
                case PickupKind::Nitro:
                    if (Vehicle* pv = find_vehicle(in_vehicle_id)) pv->nitro = 100.0f;
                    else {
                        // Refill nearest vehicle's nitro too.
                        int nid = vehicle_near(player_body.pos, 20.0f);
                        if (Vehicle* nv = find_vehicle(nid)) nv->nitro = 100.0f;
                        else { armor = std::min(100.0f, armor + 25.0f); }
                    }
                    break;
                case PickupKind::Bribe:
                    clear_wanted();
                    break;
            }
            (void)take;
            pk.active = false;
            pk.respawn_timer = (pk.kind == PickupKind::Cash && pk.respawn_timer <= 0.0f) ? -1.0f : 45.0f;
            fx.push_back({FxKind::Shockwave, math::Vec3(pk.pos.x, pk.pos.y - 0.5f, pk.pos.z), math::Vec3(0, 0, 0), 2.4f, {0.4f, 1.0f, 0.6f}, 1});
            sounds.push_back({SoundKind::Pickup, pk.pos, 1.0f});
        }
    }
}

void Sim::maintain_population() {
    const math::Vec3 ppos = (in_vehicle_id >= 0 && find_vehicle(in_vehicle_id)) ? find_vehicle(in_vehicle_id)->pos : player_body.pos;

    // Remove stood-down foot cops & old inactive one-time drops & ancient distant wrecks.
    peds.erase(std::remove_if(peds.begin(), peds.end(), [&](const Ped& p) {
        if (p.police && p.dead_time > 8.0f) return true;
        return false;
    }), peds.end());

    pickups.erase(std::remove_if(pickups.begin(), pickups.end(), [&](const Pickup& pk) {
        return (!pk.active && pk.respawn_timer < -0.5f);
    }), pickups.end());

    vehicles.erase(std::remove_if(vehicles.begin(), vehicles.end(), [&](const Vehicle& v) {
        return (v.destroyed && v.wreck_timer > 55.0f && v.id != in_vehicle_id && dist2_xz(v.pos, ppos) > 80.0f * 80.0f);
    }), vehicles.end());

    // Traffic count target & distant recycling.
    int traffic_count = 0;
    for (auto& v : vehicles) {
        if (v.ai != Vehicle::Ai::Traffic || v.kind != VKind::Car || v.destroyed || v.id == in_vehicle_id) continue;
        traffic_count++;
        if (dist2_xz(v.pos, ppos) > 280.0f * 280.0f) {
            // Relocate onto a lane 135..205m from player.
            for (int att = 0; att < 10; ++att) {
                const bool az = (rand01() < 0.5f);
                const f32 line = GRID_START + GRID_STEP * rand_int(0, GRID_LINES - 1);
                const f32 p_al = az ? ppos.z : ppos.x;
                const f32 along = p_al + rand_range(135.0f, 205.0f) * ((rand01() < 0.5f) ? 1.0f : -1.0f);
                if (along < -312.0f || along > 332.0f) continue;
                const f32 off = (rand01() < 0.55f) ? 3.8f : 7.8f;
                const int dir = (rand01() < 0.5f) ? 1 : -1;
                math::Vec3 np = lane_point(az ? 0 : 1, line, dir, off, along);
                if (dist2_xz(np, ppos) < 95.0f * 95.0f) continue;
                v.pos = math::Vec3(np.x, surface_height(np.x, np.z), np.z);
                v.yaw = lane_yaw(az ? 0 : 1, dir);
                v.vel = forward_of(v.yaw) * 13.0f;
                v.speed = 13.0f;
                v.road_axis = az ? 0 : 1; v.road_coord = line; v.dir = dir; v.lane_off = off;
                v.turning = false;
                v.next_node_coord = grid_line_ahead(along, dir);
                if (v.next_node_coord == NO_NODE) v.next_node_coord = (dir > 0) ? (GRID_START + GRID_STEP * (GRID_LINES - 1)) : GRID_START;
                break;
            }
        }
    }

    if (traffic_count < 46 && vehicles.size() < 170) {
        for (int n = 0; n < 2 && traffic_count < 46; ++n) {
            const bool az = (rand01() < 0.5f);
            const f32 line = GRID_START + GRID_STEP * rand_int(0, GRID_LINES - 1);
            const f32 p_al = az ? ppos.z : ppos.x;
            const f32 along = p_al + rand_range(125.0f, 195.0f) * ((rand01() < 0.5f) ? 1.0f : -1.0f);
            if (along < -312.0f || along > 332.0f) continue;
            const int dir = (rand01() < 0.5f) ? 1 : -1;
            const f32 off = (rand01() < 0.5f) ? 3.8f : 7.8f;
            math::Vec3 np = lane_point(az ? 0 : 1, line, dir, off, along);
            if (dist2_xz(np, ppos) < 95.0f * 95.0f) continue;
            static const render::VehicleArchetype tmix[] = {
                render::VehicleArchetype::Sports, render::VehicleArchetype::Taxi,
                render::VehicleArchetype::SUV, render::VehicleArchetype::Muscle, render::VehicleArchetype::Van
            };
            Vehicle* tv = spawn_vehicle(tmix[rand_int(0, 4)], math::Vec3(np.x, 0.0f, np.z), lane_yaw(az ? 0 : 1, dir),
                                        random_car_color(), Vehicle::Ai::Traffic);
            if (tv) {
                tv->road_axis = az ? 0 : 1; tv->road_coord = line; tv->dir = dir; tv->lane_off = off;
                tv->speed = 13.0f; tv->vel = forward_of(tv->yaw) * 13.0f;
                tv->next_node_coord = grid_line_ahead(along, dir);
                if (tv->next_node_coord == NO_NODE) tv->next_node_coord = (dir > 0) ? (GRID_START + GRID_STEP * (GRID_LINES - 1)) : GRID_START;
                traffic_count++;
            }
        }
    }

    // Pedestrian population recycling (keep sidewalks lively near player).
    int civ_alive = 0;
    for (auto& p : peds) {
        if (p.police) continue;
        if (!p.dead) civ_alive++;
        const f32 d2 = dist2_xz(p.pos, ppos);
        const bool should_recycle = (p.dead && p.dead_time > 25.0f && d2 > 30.0f * 30.0f) ||
                                    (!p.dead && !p.fleeing && d2 > 210.0f * 210.0f);
        if (should_recycle) {
            const int gx = rand_int(0, GRID_LINES - 2);
            const int gz = rand_int(0, GRID_LINES - 2);
            const f32 cx = GRID_START + GRID_STEP * (gx + 0.5f);
            const f32 cz = GRID_START + GRID_STEP * (gz + 0.5f);
            const f32 r = 46.8f;
            const int side = rand_int(0, 3);
            const f32 t = rand_range(-r, r);
            math::Vec3 np = (side == 0) ? math::Vec3(cx + t, SIDEWALK_Y, cz - r)
                        : (side == 1) ? math::Vec3(cx + r, SIDEWALK_Y, cz + t)
                        : (side == 2) ? math::Vec3(cx + t, SIDEWALK_Y, cz + r)
                                      : math::Vec3(cx - r, SIDEWALK_Y, cz + t);
            if (dist2_xz(np, ppos) < 40.0f * 40.0f || dist2_xz(np, ppos) > 160.0f * 160.0f) continue;
            p.pos = np;
            p.block_idx = gx * 10 + gz;
            p.path_s = std::fmod(t + r, 4.0f * 2.0f * r);
            p.dead = false; p.dead_time = 0.0f; p.hp = 100.0f;
            p.fleeing = false; p.flee_timer = 0.0f;
            p.shirt = random_car_color();
            civ_alive++;
        }
    }
}

// ---- Camera ----------------------------------------------------------------------------

void Sim::step_camera(f32 dt, const InputState& in) {
    CameraState& c = cam;
    if (c.fixed) {
        c.pos = c.fixed_pos;
        c.target = c.fixed_target;
        c.initialized = true;
        c.shake = 0.0f;
        return;
    }
    // Mouse / keyboard look.
    if (in.look_held || std::abs(in.look_dx) > 0.0f) c.yaw = wrap_angle(c.yaw - in.look_dx * 0.0045f);
    if (in.look_held || std::abs(in.look_dy) > 0.0f) c.pitch = clampf(c.pitch + in.look_dy * 0.0038f, -0.35f, 1.35f);
    if (in.cam_left) c.yaw = wrap_angle(c.yaw + 1.9f * dt);
    if (in.cam_right) c.yaw = wrap_angle(c.yaw - 1.9f * dt);
    if (in.cam_up) c.pitch = clampf(c.pitch - 1.2f * dt, -0.35f, 1.35f);
    if (in.cam_down) c.pitch = clampf(c.pitch + 1.2f * dt, -0.35f, 1.35f);

    math::Vec3 focus = player_body.pos + math::Vec3(0, 1.6f, 0);
    math::Vec3 target = focus;
    math::Vec3 desired_pos = focus + math::Vec3(0, 4.0f, -8.0f);
    bool snap = false;

    Vehicle* pv = (in_vehicle_id >= 0) ? find_vehicle(in_vehicle_id) : nullptr;
    const bool manual_look = in.look_held || in.cam_left || in.cam_right || std::abs(in.look_dx) > 0.5f;

    if (pv) {
        focus = pv->pos + math::Vec3(0, pv->kind == VKind::Heli ? 2.6f : 1.45f, 0);
        if (c.mode == 2) {
            // Bumper / hood cam.
            const math::Vec3 f = (pv->kind == VKind::Heli) ? forward_of(pv->yaw) : forward_of(pv->yaw);
            desired_pos = pv->pos + f * (pv->dims.x * 0.40f) + math::Vec3(0, pv->dims.y * 0.88f + 0.15f, 0);
            target = desired_pos + f * 30.0f - math::Vec3(0, 1.5f, 0);
            c.pos = desired_pos; c.target = target;
            c.shake *= std::exp(-5.0f * dt);
            return;
        }
        if (c.mode == 3) {
            // Classic top-down crime-city view.
            const f32 h = pv->kind == VKind::Heli ? 78.0f : 52.0f;
            desired_pos = pv->pos + math::Vec3(0, h, -0.1f);
            target = pv->pos + math::Vec3(0, 0, 2.0f);
            snap = !c.initialized;
            c.pos = lerp3(c.pos, desired_pos, snap ? 1.0f : (1.0f - std::exp(-9.0f * dt)));
            c.target = lerp3(c.target, target, snap ? 1.0f : (1.0f - std::exp(-9.0f * dt)));
            c.initialized = true;
            return;
        }
        if (c.mode == 4) {
            // Cinematic slow orbit.
            if (!manual_look) c.yaw = wrap_angle(c.yaw + dt * 0.32f);
            const f32 d = pv->kind == VKind::Heli ? 17.0f : 8.5f;
            const f32 pitch = 0.18f;
            desired_pos = focus - forward_of(c.yaw) * (std::cos(pitch) * d) + math::Vec3(0, std::sin(pitch) * d + 0.8f, 0);
            target = focus + forward_of(pv->yaw) * 1.5f;
        } else {
            const f32 base_dist = (c.mode == 1) ? 14.5f : (pv->kind == VKind::Heli ? 15.5f : (pv->kind == VKind::Boat ? 11.5f : 8.4f));
            const f32 speed_stretch = clampf(std::abs(pv->speed) * 0.07f, 0.0f, 2.8f);
            const f32 d = base_dist + speed_stretch + pv->nitro * 0.0f;
            const f32 pitch = clampf(c.pitch + (pv->kind == VKind::Heli ? 0.12f : 0.05f), -0.2f, 1.25f);

            if (!manual_look) {
                // Auto-follow behind vehicle when moving (reverse keeps camera behind too unless sharp turn).
                if (std::abs(pv->speed) > 2.0f || pv->kind == VKind::Heli) {
                    c.yaw = lerp_angle(c.yaw, pv->yaw, 1.0f - std::exp(-2.4f * dt));
                }
            }
            desired_pos = focus - forward_of(c.yaw) * (std::cos(pitch) * d) + math::Vec3(0, std::sin(pitch) * d, 0);
            target = focus + forward_of(c.yaw) * 3.5f + math::Vec3(0, -0.4f, 0);
        }
        if (pv->in_air) target.y += 1.0f;
    } else {
        // On foot.
        if (c.mode == 3) {
            desired_pos = player_body.pos + math::Vec3(0, 48.0f, -0.1f);
            target = player_body.pos;
            c.pos = lerp3(c.pos, desired_pos, !c.initialized ? 1.0f : (1.0f - std::exp(-10.0f * dt)));
            c.target = lerp3(c.target, target, !c.initialized ? 1.0f : (1.0f - std::exp(-10.0f * dt)));
            c.initialized = true;
            return;
        }
        if (c.mode == 2) {
            // First-person view.
            desired_pos = player_body.pos + math::Vec3(0, 1.68f, 0);
            target = desired_pos + forward_of(c.yaw) * (std::cos(c.pitch) * 20.0f) + math::Vec3(0, -std::sin(c.pitch) * 20.0f, 0);
            c.pos = desired_pos; c.target = target;
            c.initialized = true;
            return;
        }
        if (c.mode == 4 && !manual_look) c.yaw = wrap_angle(c.yaw + dt * 0.22f);
        const f32 d = (c.mode == 1) ? 8.5f : (in.shoot ? 4.3f : 5.6f);
        const f32 pitch = clampf(c.pitch, -0.3f, 1.2f);
        desired_pos = focus - forward_of(c.yaw) * (std::cos(pitch) * d) + math::Vec3(0, std::sin(pitch) * d, 0);
        // Over-shoulder offset when aiming/shooting.
        if (in.shoot || player_body.aim_pose) desired_pos += right_of(c.yaw) * 0.55f;
        target = focus + forward_of(c.yaw) * 4.0f - math::Vec3(0, std::sin(pitch) * 4.0f, 0);
        if (in.shoot) target = focus + forward_of(c.yaw) * 30.0f - math::Vec3(0, std::sin(c.pitch) * 30.0f, 0);
    }

    desired_pos = resolve_camera_boom(focus, desired_pos);
    if (!c.initialized || snap) {
        c.pos = desired_pos;
        c.target = target;
        c.initialized = true;
    } else {
        c.pos = lerp3(c.pos, desired_pos, 1.0f - std::exp(-12.0f * dt));
        c.target = lerp3(c.target, target, 1.0f - std::exp(-16.0f * dt));
    }

    if (c.shake > 0.001f) {
        c.pos.x += rand_range(-1.0f, 1.0f) * c.shake * 0.22f;
        c.pos.y += rand_range(-1.0f, 1.0f) * c.shake * 0.22f;
        c.pos.z += rand_range(-1.0f, 1.0f) * c.shake * 0.22f;
        c.shake *= std::exp(-4.5f * dt);
    }
}

// ---- Master step --------------------------------------------------------------------

void Sim::step(f32 dt, const InputState& in) {
    if (dt <= 0.0f) return;
    dt = std::min(dt, 0.1f); // guard huge frame spikes

    if (fx.size() > 8000) fx.clear();
    if (sounds.size() > 400) sounds.clear();

    // Camera always updates (even when paused for photo orbiting).
    if (paused) {
        step_camera(dt, in);
        return;
    }

    if (bullet_time > 0.0f) bullet_time = std::max(0.0f, bullet_time - dt);
    const f32 sdt = dt * (bullet_time > 0.0f ? 0.34f : 1.0f);

    sim_time += sdt;
    traffic_clock = std::fmod(traffic_clock + sdt, 32.0f);
    if (time_flow) time_of_day = std::fmod(time_of_day + sdt * 0.016f, 24.0f);
    const f32 target_wet = (rain > 0.05f) ? 0.92f : 0.32f;
    wetness += (target_wet - wetness) * (1.0f - std::exp(-0.6f * dt));
    if (banner_hint_timer > 0.0f) banner_hint_timer = std::max(0.0f, banner_hint_timer - dt);

    step_player(sdt, in);

    // Step player/parked vehicles (traffic & police AI step their own units below).
    InputState dummy;
    for (usize i = 0; i < vehicles.size(); ++i) {
        Vehicle& v = vehicles[i];
        const bool is_player = (v.id == in_vehicle_id);
        if (!is_player && v.ai == Vehicle::Ai::Traffic) continue;
        if (!is_player && v.ai == Vehicle::Ai::Police) continue;
        const InputState& vin = is_player ? in : dummy;
        if (v.kind == VKind::Car) step_car_physics(v, sdt, vin, is_player);
        else if (v.kind == VKind::Heli) step_heli_physics(v, sdt, vin, is_player);
        else if (v.kind == VKind::Boat) step_boat_physics(v, sdt, vin, is_player);

        // Track max altitude of player vehicle for selftest/HUD.
        if (is_player) max_altitude_reached = std::max(max_altitude_reached, v.pos.y);
        if (is_player) {
            v.stunt_banner_timer = std::max(0.0f, v.stunt_banner_timer - dt);
        }
    }

    step_traffic(sdt);
    step_police(sdt);

    // ---- Vehicle-vs-vehicle collisions (2-circle capsule per car) ----
    const usize vn = vehicles.size();
    for (usize i = 0; i < vn; ++i) {
        Vehicle& a = vehicles[i];
        if (a.kind != VKind::Car || a.destroyed) continue;
        for (usize j = i + 1; j < vn; ++j) {
            Vehicle& b = vehicles[j];
            if (b.kind != VKind::Car || b.destroyed) continue;
            const f32 dx0 = a.pos.x - b.pos.x, dz0 = a.pos.z - b.pos.z;
            if (dx0 * dx0 + dz0 * dz0 > 36.0f * 36.0f) continue;
            if (std::abs(a.pos.y - b.pos.y) > 2.6f) continue;

            const f32 ra = a.dims.z * 0.48f, rb = b.dims.z * 0.48f;
            const f32 oa = a.dims.x * 0.28f, ob = b.dims.x * 0.28f;
            math::Vec3 push_a(0, 0, 0);
            f32 total_pen = 0.0f;
            math::Vec3 last_n(0, 0, 0);
            for (f32 ta : {-oa, oa}) {
                const math::Vec3 pa = a.pos + forward_of(a.yaw) * ta;
                for (f32 tb : {-ob, ob}) {
                    const math::Vec3 pb = b.pos + forward_of(b.yaw) * tb;
                    const f32 dx = pa.x - pb.x, dz = pa.z - pb.z;
                    const f32 rsum = ra + rb;
                    const f32 d2 = dx * dx + dz * dz;
                    if (d2 < rsum * rsum && d2 > 1e-6f) {
                        const f32 d = std::sqrt(d2);
                        const f32 pen = rsum - d;
                        math::Vec3 n(dx / d, 0, dz / d);
                        push_a = push_a + n * pen;
                        total_pen += pen;
                        last_n = n;
                    }
                }
            }
            if (total_pen <= 0.0f) continue;

            math::Vec3 n = (total_pen > 0.001f) ? math::Vec3(push_a.x / push_a.length(), 0, push_a.z / push_a.length()) : last_n;
            if (push_a.length_sq() < 1e-8f) n = (math::Vec3(dx0, 0, dz0)).normalized();
            const f32 sep = std::min(total_pen, 3.5f);
            a.pos.x += n.x * sep * 0.5f; a.pos.z += n.z * sep * 0.5f;
            b.pos.x -= n.x * sep * 0.5f; b.pos.z -= n.z * sep * 0.5f;

            // Relative velocity along normal (positive = separating).
            const math::Vec3 rel_v = a.vel - b.vel;
            const f32 vn_rel = math::dot(rel_v, n);
            if (vn_rel < 0.0f) {
                const f32 impact = -vn_rel;
                const f32 j_imp = impact * 1.25f; // impulse with mild restitution
                a.vel = a.vel + n * j_imp * 0.5f;
                b.vel = b.vel - n * j_imp * 0.5f;
                a.speed = math::dot(a.vel, forward_of(a.yaw));
                b.speed = math::dot(b.vel, forward_of(b.yaw));

                if (impact > 3.0f) {
                    const bool a_p = (a.id == in_vehicle_id), b_p = (b.id == in_vehicle_id);
                    const bool player_involved = a_p || b_p;
                    if (impact > 5.0f) {
                        apply_damage_to_vehicle(a, (impact - 4.0f) * (b_p ? 1.1f : 0.95f), b_p);
                        apply_damage_to_vehicle(b, (impact - 4.0f) * (a_p ? 1.1f : 0.95f), a_p);
                        fx.push_back({FxKind::Spark, (a.pos + b.pos) * 0.5f + math::Vec3(0, 0.8f, 0),
                                      -n * 2.0f, 1.0f, {1.0f, 0.82f, 0.4f}, 12});
                        sounds.push_back({SoundKind::Crash, (a.pos + b.pos) * 0.5f, clampf(impact / 22.0f, 0.25f, 1.3f)});
                    }
                    if (player_involved) {
                        cam.shake = std::min(1.6f, cam.shake + impact * 0.035f);
                        add_crime(b.ai == Vehicle::Ai::Police || a.ai == Vehicle::Ai::Police ? impact * 1.8f : impact * 0.9f,
                                  (a.pos + b.pos) * 0.5f);
                    }
                }
            }
        }
    }

    step_peds(sdt);
    step_props(sdt);
    step_weapons(sdt, in);
    step_projectiles(sdt);
    step_pickups(sdt);
    step_missions(sdt);
    update_wanted(sdt);
    maintain_population();
    step_camera(dt, in);
}

// ---- Deterministic scenario presets (screenshots, photo mode & tests) -----------------

void Sim::setup_scenario(const std::string& name) {
    init(2026);
    time_flow = false;
    cam.fixed = false;
    cam.fov_deg = 58.0f;
    cam.pitch = 0.24f;
    cam.mode = 0;

    auto put_in_car = [&](Vehicle* v) -> bool {
        if (!v) return false;
        in_vehicle_id = -1;
        player_body.pos = v->pos + forward_of(v->yaw) * 0.4f;
        player_body.pos.y = v->pos.y;
        return try_enter_or_exit_vehicle();
    };
    auto add_cop_car = [&](math::Vec3 p, f32 yaw, f32 spd) -> Vehicle* {
        Vehicle* v = spawn_vehicle(render::VehicleArchetype::Police, p, yaw, {0.92f, 0.93f, 0.96f}, Vehicle::Ai::Police);
        if (v) { v->siren = true; v->lights_on = true; v->speed = spd; v->occupied = true; }
        return v;
    };

    if (name.empty() || name == "default" || name == "downtown_sunset") {
        time_of_day = 18.12f;
        wetness = 0.32f;
        Vehicle* hero = spawn_vehicle(render::VehicleArchetype::Sports, {-76.2f, 0.0f, -34.0f}, PI_F, {0.95f, 0.16f, 0.12f}, Vehicle::Ai::Parked);
        if (hero) { hero->custom_model = 0; hero->label = "NEON INTERCEPTOR"; hero->max_speed = 42.0f; hero->accel = 24.0f; }
        put_in_car(hero);
        if (auto* pv = find_vehicle(in_vehicle_id)) pv->speed = 14.0f;
        cam.yaw = PI_F;
        cam.pitch = 0.17f;
        cam.mode = 0;
    } else if (name == "downtown_noon") {
        time_of_day = 12.7f;
        wetness = 0.04f;
        Vehicle* c = spawn_vehicle(render::VehicleArchetype::Super, {-134.0f, 0.0f, -76.2f}, PI_F * 0.5f, {0.12f, 0.62f, 0.95f}, Vehicle::Ai::Parked);
        put_in_car(c);
        if (auto* pv = find_vehicle(in_vehicle_id)) pv->speed = 20.0f;
        cam.yaw = PI_F * 0.5f;
        cam.pitch = 0.15f;
        cam.mode = 1;
    } else if (name == "sunset_beach") {
        time_of_day = 18.02f;
        wetness = 0.2f;
        Vehicle* c = spawn_vehicle(render::VehicleArchetype::Sports, {334.0f, 0.0f, 88.0f}, PI_F, {0.98f, 0.28f, 0.10f}, Vehicle::Ai::Parked);
        put_in_car(c);
        if (auto* pv = find_vehicle(in_vehicle_id)) pv->speed = 12.0f;
        cam.yaw = PI_F - 0.18f;
        cam.pitch = 0.13f;
        cam.mode = 1;
    } else if (name == "police_night") {
        time_of_day = 22.55f;
        wetness = 0.78f;
        rain = 0.35f;
        Vehicle* c = spawn_vehicle(render::VehicleArchetype::Super, {-76.2f, 0.0f, -26.0f}, PI_F, {0.95f, 0.55f, 0.08f}, Vehicle::Ai::Parked);
        put_in_car(c);
        if (auto* pv = find_vehicle(in_vehicle_id)) pv->speed = 23.0f;
        heat = 228.0f;
        add_cop_car({-83.5f, 0.0f, -8.0f}, PI_F, 23.0f);
        add_cop_car({-72.8f, 0.0f, 2.0f}, PI_F, 24.0f);
        add_cop_car({-77.0f, 0.0f, 16.0f}, PI_F, 22.0f);
        add_cop_car({-80.0f, 0.0f, -58.0f}, 0.35f, 5.0f);
        Vehicle* heli = spawn_helicopter({-58.0f, 34.0f, -52.0f}, PI_F * 1.15f, true, false);
        if (heli) { heli->searchlight_on = true; heli->search_target = {-76.2f, 0.0f, -26.0f}; }
        cam.yaw = PI_F;
        cam.pitch = 0.20f;
    } else if (name == "street_chase") {
        time_of_day = 17.42f;
        wetness = 0.30f;
        Vehicle* c = spawn_vehicle(render::VehicleArchetype::Muscle, {-106.0f, 0.0f, 43.8f}, PI_F * 0.5f, {0.10f, 0.78f, 0.62f}, Vehicle::Ai::Parked);
        put_in_car(c);
        if (auto* pv = find_vehicle(in_vehicle_id)) { pv->speed = 31.0f; pv->nitro = 100.0f; }
        heat = 128.0f;
        add_cop_car({-121.0f, 0.0f, 39.8f}, PI_F * 0.5f, 30.0f);
        add_cop_car({-131.0f, 0.0f, 44.5f}, PI_F * 0.5f, 31.0f);
        add_cop_car({-143.0f, 0.0f, 40.5f}, PI_F * 0.5f, 29.0f);
        cam.yaw = PI_F * 0.5f;
        cam.pitch = 0.19f;
    } else if (name == "heli_searchlight") {
        time_of_day = 23.35f;
        wetness = 0.62f;
        rain = 0.2f;
        in_vehicle_id = -1;
        player_body.pos = {-77.0f, 0.0f, -81.0f};
        player_body.yaw = PI_F;
        weapon = Weapon::SMG;
        heat = 150.0f;
        Vehicle* heli = spawn_helicopter({-53.0f, 24.0f, -97.0f}, PI_F * 0.82f, true, false);
        if (heli) { heli->searchlight_on = true; heli->search_target = player_body.pos; }
        add_cop_car({-83.8f, 0.0f, -105.0f}, 0.0f, 0.0f);
        add_cop_car({-72.0f, 0.0f, -56.0f}, PI_F, 0.0f);
        cam.fixed = true;
        cam.fixed_pos = {-104.0f, 6.8f, -50.0f};
        cam.fixed_target = {-72.0f, 7.5f, -84.0f};
        cam.fov_deg = 56.0f;
    } else if (name == "drift_nitro") {
        time_of_day = 18.22f;
        wetness = 0.52f;
        Vehicle* c = spawn_vehicle(render::VehicleArchetype::Super, {14.0f, 0.0f, 43.0f}, PI_F * 0.5f - 0.42f, {0.62f, 0.10f, 0.98f}, Vehicle::Ai::Parked);
        put_in_car(c);
        if (auto* pv = find_vehicle(in_vehicle_id)) {
            pv->speed = 26.0f;
            pv->vel = {25.0f, 0.0f, -8.0f};
            pv->steer = 0.52f;
            pv->drifting = true;
            pv->nitro = 90.0f;
        }
        for (int i = 0; i < 26; ++i) {
            const f32 t = static_cast<f32>(i) * 0.65f;
            emit_skid({14.0f - t * 1.05f, 0.0f, 41.0f + t * 0.22f}, PI_F * 0.5f, 1.4f);
            FxEvent sm; sm.kind = FxKind::Smoke; sm.pos = {14.0f - t, 0.35f, 41.0f + t * 0.25f};
            sm.scale = 1.6f; sm.count = 3; fx.push_back(sm);
        }
        cam.fixed = true;
        cam.fixed_pos = {28.0f, 3.4f, 28.5f};
        cam.fixed_target = {10.0f, 1.2f, 42.0f};
        cam.fov_deg = 54.0f;
    } else if (name == "showcase_cars") {
        time_of_day = 16.85f;
        wetness = 0.38f;
        // Remove default parked cars near Ocean Drive for a clean hero lineup.
        vehicles.erase(std::remove_if(vehicles.begin(), vehicles.end(), [](const Vehicle& v) {
            return v.kind == VKind::Car && v.pos.x > 315.0f && v.pos.x < 360.0f && std::abs(v.pos.z) < 80.0f;
        }), vehicles.end());
        struct Entry { render::VehicleArchetype arch; math::Vec3 paint; };
        const Entry lineup[8] = {
            {render::VehicleArchetype::Super,  {0.95f, 0.14f, 0.12f}},
            {render::VehicleArchetype::Sports, {0.08f, 0.58f, 0.95f}},
            {render::VehicleArchetype::Muscle, {0.95f, 0.62f, 0.06f}},
            {render::VehicleArchetype::Police, {0.94f, 0.95f, 0.98f}},
            {render::VehicleArchetype::Taxi,   {0.98f, 0.80f, 0.08f}},
            {render::VehicleArchetype::SUV,    {0.10f, 0.12f, 0.16f}},
            {render::VehicleArchetype::Van,    {0.18f, 0.72f, 0.58f}},
            {render::VehicleArchetype::Truck,  {0.86f, 0.22f, 0.14f}},
        };
        for (int i = 0; i < 8; ++i) {
            const f32 x = 345.5f - static_cast<f32>(i % 2) * 7.5f;
            const f32 z = 22.0f - static_cast<f32>(i) * 8.2f;
            spawn_vehicle(lineup[i].arch, {x, 0.0f, z}, PI_F * 0.5f + 0.42f, lineup[i].paint, Vehicle::Ai::Parked);
        }
        Vehicle* hero = spawn_vehicle(render::VehicleArchetype::Sports, {351.0f, 0.0f, 25.0f}, PI_F * 0.5f + 0.38f, {0.12f, 0.95f, 0.85f}, Vehicle::Ai::Parked);
        if (hero) { hero->custom_model = 0; hero->label = "NEON INTERCEPTOR"; }
        in_vehicle_id = -1;
        player_body.pos = {353.0f, 0.0f, 19.0f};
        player_body.yaw = -PI_F * 0.5f;
        cam.fixed = true;
        cam.fixed_pos = {374.0f, 5.2f, 37.0f};
        cam.fixed_target = {341.0f, 2.4f, -4.0f};
        cam.fov_deg = 56.0f;
        paused = true;
    } else if (name == "heli_air") {
        time_of_day = 18.15f;
        Vehicle* h = spawn_helicopter({105.0f, 56.0f, -32.0f}, -PI_F * 0.66f, false, false);
        put_in_car(h);
        if (auto* pv = find_vehicle(in_vehicle_id)) pv->vy = 0.5f;
        cam.mode = 1;
        cam.yaw = -PI_F * 0.66f;
        cam.pitch = 0.12f;
    }
}

} // namespace gcity
} // namespace neon
