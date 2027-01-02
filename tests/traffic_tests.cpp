#include "catch_amalgamated.hpp"
#include "ai/traffic.h"
#include <cmath>
#include <string>
#include <vector>
using namespace neon;
using namespace neon::ai;
namespace {
bool approx(double a, double b, double eps = 1e-3) { return std::fabs(a - b) <= eps; }
bool has_event(const std::vector<CityEvent>& evs, CityEventKind k) {
    for (const auto& e : evs) if (e.kind == k) return true;
    return false;
}
CityInputs inp_at(f32 clock, f32 dt = 0.1f) {
    CityInputs in;
    in.clock = clock;
    in.dt = dt;
    return in;
}
} // namespace

TEST_CASE("Traffic presets round-trip and validate", "[traffic]") {
    TrafficCollection c;
    c.configs = TrafficCollection::presets();
    REQUIRE_FALSE(c.has_errors());
    REQUIRE(c.configs.size() == 3);
    const auto j = c.to_json();
    REQUIRE(j["format"].as_string() == "neon.traffic.v1");
    TrafficCollection back;
    REQUIRE(back.from_json(j));
    REQUIRE(back.configs.size() == 3);
    const TrafficConfig* dt = back.config("downtown");
    REQUIRE(dt != nullptr);
    REQUIRE(dt->lights.size() == 2);
    REQUIRE(dt->lanes.size() == 3);
    REQUIRE(dt->crosswalks.size() == 2);
    REQUIRE(approx(dt->lights[0].red_secs, 14.0));
    REQUIRE(approx(dt->lights[0].cycle_secs(), 31.0));
    // Bare-config shape also parses.
    TrafficCollection bare;
    REQUIRE(bare.from_json(dt->to_json()));
    REQUIRE(bare.configs.size() == 1);
    // Duplicate id is an error.
    back.configs.push_back(back.configs.front());
    REQUIRE(back.has_errors());
}

TEST_CASE("Traffic light cycle green amber red with phase offset", "[traffic]") {
    TrafficLight l;
    l.id = "l";
    l.green_secs = 10.0f; l.amber_secs = 2.0f; l.red_secs = 8.0f; l.phase_offset = 0.0f;
    REQUIRE(approx(l.cycle_secs(), 20.0));
    REQUIRE(std::string(l.state_at(0.0f)) == "green");
    REQUIRE(std::string(l.state_at(9.9f)) == "green");
    REQUIRE(std::string(l.state_at(10.0f)) == "amber");
    REQUIRE(std::string(l.state_at(11.9f)) == "amber");
    REQUIRE(std::string(l.state_at(12.0f)) == "red");
    REQUIRE(std::string(l.state_at(19.9f)) == "red");
    REQUIRE(std::string(l.state_at(20.0f)) == "green");
    REQUIRE(std::string(l.state_at(100.0f)) == "green");
    l.phase_offset = 5.0f;
    REQUIRE(std::string(l.state_at(7.0f)) == "red");   // local 12
    REQUIRE(std::string(l.state_at(15.0f)) == "green"); // local 0 (wraps)
    // The downtown pair alternates: when NS is green, EW is not.
    const TrafficConfig dt = TrafficCollection::make_preset("downtown");
    const TrafficLight& ns = dt.lights[0];
    const TrafficLight& ew = dt.lights[1];
    REQUIRE(std::string(ns.state_at(5.0f)) == "green");
    REQUIRE(std::string(ew.state_at(5.0f)) != "green");
    REQUIRE(std::string(ew.state_at(20.0f)) == "green");
    REQUIRE(std::string(ns.state_at(20.0f)) != "green");
}

TEST_CASE("Cars stop at red light, queue, and go on green", "[traffic]") {
    const TrafficConfig cfg = TrafficCollection::make_preset("downtown");
    const Lane& lane = cfg.lanes[0]; // main_ns guarded by light_ns
    REQUIRE(std::string(cfg.lights[0].state_at(20.0f)) == "red");
    REQUIRE(std::string(cfg.lights[0].state_at(15.0f)) == "amber");
    REQUIRE(std::string(cfg.lights[0].state_at(1.0f)) == "green");
    CarAgent car;
    car.id = "car_1";
    car.lane_id = lane.id;
    car.s = lane.length() - 8.0f; // 8m before the stop line (brake distance 12)
    car.speed = 8.0f;
    car.pos = lane.point_at(car.s);
    car.horn_timer = 99.0f;
    std::vector<CityEvent> ev;
    tick_car(cfg, car, lane, -1.0f, inp_at(20.0f), ev); // red
    REQUIRE(car.state == CarState::WaitingLight);
    car.state = CarState::Driving;
    car.speed = 8.0f;
    tick_car(cfg, car, lane, -1.0f, inp_at(15.0f), ev); // amber still stops
    REQUIRE(car.state == CarState::WaitingLight);
    tick_car(cfg, car, lane, 2.0f, inp_at(15.0f), ev); // car ahead -> queued
    REQUIRE(car.state == CarState::Queued);
    car.state = CarState::Driving;
    car.speed = 0.0f;
    tick_car(cfg, car, lane, -1.0f, inp_at(1.0f), ev); // green pulls away
    REQUIRE(car.state == CarState::Driving);
    REQUIRE(car.speed > 0.0f);
}

TEST_CASE("Car follows lane, wraps on loop lanes, parks at lane end", "[traffic]") {
    const TrafficConfig cfg = TrafficCollection::make_preset("downtown");
    const Lane& ring = cfg.lanes[2];
    REQUIRE(ring.loop_lane);
    REQUIRE(approx(ring.length(), 320.0, 1.0));
    CarAgent car;
    car.id = "car_1";
    car.lane_id = ring.id;
    car.s = ring.length() - 1.0f;
    car.speed = ring.speed_limit;
    car.pos = ring.point_at(car.s);
    std::vector<CityEvent> ev;
    tick_car(cfg, car, ring, -1.0f, inp_at(0.0f, 0.5f), ev);
    REQUIRE(car.s >= 0.0f);
    REQUIRE(car.s < ring.length());
    REQUIRE(car.state == CarState::Driving);
    // Non-loop lane end -> parked + arrived event.
    const Lane& main_ns = cfg.lanes[0];
    CarAgent ender;
    ender.id = "car_2";
    ender.lane_id = main_ns.id;
    ender.s = main_ns.length() - 0.1f;
    ender.speed = main_ns.speed_limit;
    ender.pos = main_ns.point_at(ender.s);
    tick_car(cfg, ender, main_ns, -1.0f, inp_at(1.0f, 0.5f), ev); // green
    REQUIRE(ender.state == CarState::Parked);
    REQUIRE(has_event(ev, CityEventKind::Arrived));
}

TEST_CASE("Pedestrians wait at the curb then cross on green man", "[traffic]") {
    const TrafficConfig cfg = TrafficCollection::make_preset("downtown");
    const Crosswalk& xw = cfg.crosswalks[0]; // light_ew green for clock in [14,28)
    PedAgent ped;
    ped.id = "ped_1";
    ped.crosswalk_id = xw.id;
    ped.pos = xw.points.front();
    ped.anchor = xw.points.front();
    ped.wander_target = xw.points.front();
    ped.jitter = 0.5f;
    std::vector<CityEvent> ev;
    tick_ped(cfg, ped, &xw, inp_at(20.0f), ev);
    REQUIRE(ped.state == PedState::WaitingCurb);
    REQUIRE(has_event(ev, CityEventKind::WaitCurb));
    ped.wait_timer = 0.05f;
    tick_ped(cfg, ped, &xw, inp_at(20.0f), ev);
    REQUIRE(ped.state == PedState::Crossing);
    for (int i = 0; i < 200 && ped.state != PedState::Walking; ++i) {
        tick_ped(cfg, ped, &xw, inp_at(20.0f, 0.2f), ev);
    }
    REQUIRE(ped.state == PedState::Walking);
    REQUIRE(has_event(ev, CityEventKind::CrossDone));
    // On red for pedestrians (light_ew red at clock 5), they keep waiting.
    ped.state = PedState::WaitingCurb;
    ped.wait_timer = 0.0f;
    tick_ped(cfg, ped, &xw, inp_at(5.0f), ev);
    REQUIRE(ped.state == PedState::WaitingCurb);
}

TEST_CASE("Crowd flees danger then calms down", "[traffic]") {
    const TrafficConfig cfg = TrafficCollection::make_preset("downtown");
    PedAgent ped;
    ped.id = "crowd_1";
    ped.pos = math::Vec3(5, 0, 5);
    ped.anchor = ped.pos;
    ped.wander_target = ped.pos;
    ped.jitter = 0.3f;
    CityInputs danger;
    danger.dt = 0.5f;
    danger.danger = math::Vec3(6, 0, 5);
    danger.has_danger = true;
    std::vector<CityEvent> ev;
    tick_ped(cfg, ped, nullptr, danger, ev);
    REQUIRE(ped.state == PedState::Fleeing);
    REQUIRE(has_event(ev, CityEventKind::FleeStart));
    REQUIRE(ped.pos.x < 5.0f); // ran away from danger at x=6
    CityInputs calm;
    calm.dt = 0.5f;
    for (int i = 0; i < 40 && ped.state != PedState::Walking; ++i) {
        tick_ped(cfg, ped, nullptr, calm, ev);
    }
    REQUIRE(ped.state == PedState::Walking);
    REQUIRE(has_event(ev, CityEventKind::FleeEnd));
}

TEST_CASE("Rush windows multiply density and wrap past midnight", "[traffic]") {
    TrafficConfig cfg = TrafficCollection::make_preset("downtown");
    REQUIRE(in_rush_hour(cfg, 8.0f));
    REQUIRE_FALSE(in_rush_hour(cfg, 12.0f));
    REQUIRE(in_rush_hour(cfg, 17.5f));
    REQUIRE(approx(rush_multiplier(cfg, 17.5f), 1.8));
    REQUIRE(approx(effective_density(cfg, 17.5f), 1.0)); // 0.6 * 1.8 clamped
    cfg.rush_windows = {RushWindow{22.0f, 2.0f, 0.5f, "night"}};
    REQUIRE(in_rush_hour(cfg, 23.0f));
    REQUIRE(in_rush_hour(cfg, 1.0f));
    REQUIRE_FALSE(in_rush_hour(cfg, 12.0f));
}

TEST_CASE("City sim LOD sleeps far agents and wakes them near the player", "[traffic]") {
    const TrafficConfig cfg = TrafficCollection::make_preset("downtown");
    REQUIRE(lod_tier(10.0f, cfg) == 0);
    REQUIRE(lod_tier(120.0f, cfg) == 1);
    REQUIRE(lod_tier(500.0f, cfg) == 2);
    i64 cx = 0, cz = 0;
    chunk_coord(math::Vec3(10, 0, 70), 64.0f, cx, cz);
    REQUIRE((cx == 0 && cz == 1));
    chunk_coord(math::Vec3(-10, 0, -70), 64.0f, cx, cz);
    REQUIRE((cx == -1 && cz == -2));
    CitySim sim(cfg);
    REQUIRE_FALSE(sim.cars().empty());
    REQUIRE_FALSE(sim.peds().empty());
    std::vector<CityEvent> ev;
    std::vector<std::string> sounds;
    CityInputs far;
    far.player = math::Vec3(5000, 0, 5000);
    far.dt = 0.1f;
    sim.tick(far, ev, sounds);
    for (const auto& c : sim.cars()) {
        REQUIRE(c.lod == 2);
        REQUIRE(c.state == CarState::Sleeping);
    }
    for (const auto& p : sim.peds()) REQUIRE(p.lod == 2);
    REQUIRE(sim.sleeping_agents() == sim.cars().size() + sim.peds().size());
    CityInputs near;
    near.player = math::Vec3(0, 0, 0);
    near.dt = 0.1f;
    sim.tick(near, ev, sounds);
    bool any_awake = false;
    for (const auto& c : sim.cars()) if (c.lod < 2) any_awake = true;
    REQUIRE(any_awake);
    const auto summary = sim.summary_json();
    REQUIRE(summary["format"].as_string() == "neon.traffic.simulate.v1");
    REQUIRE(summary["chunk_agents"].is_array());
    REQUIRE_FALSE(summary["chunk_agents"].empty());
}

TEST_CASE("City sim flags drive dialogue and quest logic", "[traffic]") {
    CitySim sim(TrafficCollection::make_preset("downtown")); // starts 8.0 = morning rush
    FlagMap flags;
    sim.write_flags(flags);
    REQUIRE(flags["city_rush_hour"] == "true");
    REQUIRE(flags["city_traffic_density"] == "96"); // 0.6 * 1.6 = 0.96
    REQUIRE(flags.count("city_light_light_ns") == 1);
    REQUIRE(flags.count("city_light_light_ew") == 1);
    REQUIRE(flags.count("city_ped_ped_1_state") == 1);
}

TEST_CASE("City sim crowd flees when danger drops nearby", "[traffic]") {
    CitySim sim(TrafficCollection::make_preset("downtown"));
    std::vector<CityEvent> ev;
    std::vector<std::string> sounds;
    CityInputs in;
    in.player = math::Vec3(0, 0, 0);
    in.dt = 0.5f;
    in.danger = math::Vec3(-2, 0, -9); // right at the first crosswalk anchor
    in.has_danger = true;
    sim.tick(in, ev, sounds);
    REQUIRE(has_event(ev, CityEventKind::FleeStart));
    bool any_fleeing = false;
    for (const auto& p : sim.peds()) if (p.state == PedState::Fleeing) any_fleeing = true;
    REQUIRE(any_fleeing);
}
