#include "ai/pet_companion.h"
#include "core/platform/fs.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace neon {
namespace ai {
namespace {
f32 clamp01(f32 v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
f32 dist(const math::Vec3& a, const math::Vec3& b) { return (a - b).length(); }
} // namespace

const char* pet_state_name(PetState s) {
    switch (s) {
        case PetState::Wild: return "wild";
        case PetState::Idle: return "idle";
        case PetState::Follow: return "follow";
        case PetState::Sit: return "sit";
        case PetState::Stay: return "stay";
        case PetState::FetchGo: return "fetch_go";
        case PetState::FetchReturn: return "fetch_return";
        case PetState::Ride: return "ride";
        case PetState::Attack: return "attack";
        case PetState::Sleep: return "sleep";
    }
    return "idle";
}
const char* pet_emotion_name(PetEmotion e) {
    switch (e) {
        case PetEmotion::Calm: return "calm";
        case PetEmotion::Happy: return "happy";
        case PetEmotion::Scared: return "scared";
        case PetEmotion::Hungry: return "hungry";
        case PetEmotion::Sleepy: return "sleepy";
        case PetEmotion::Excited: return "excited";
    }
    return "calm";
}

// ------------------------------------------------------------------ PetConfig
json::Value PetConfig::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["name"] = json::Value(name);
    o["species"] = json::Value(species);
    o["npc_id"] = json::Value(npc_id);
    o["loyalty"] = json::Value(static_cast<double>(loyalty));
    o["speed"] = json::Value(static_cast<double>(speed));
    o["follow_distance"] = json::Value(static_cast<double>(follow_distance));
    o["teleport_range"] = json::Value(static_cast<double>(teleport_range));
    o["attack_damage"] = json::Value(static_cast<double>(attack_damage));
    o["attack_range"] = json::Value(static_cast<double>(attack_range));
    o["attack_cooldown"] = json::Value(static_cast<double>(attack_cooldown));
    o["tame_threshold"] = json::Value(static_cast<double>(tame_threshold));
    o["tame_gain"] = json::Value(static_cast<double>(tame_gain));
    o["loyalty_decay"] = json::Value(static_cast<double>(loyalty_decay));
    o["tameable"] = json::Value(tameable);
    o["can_fetch"] = json::Value(can_fetch);
    o["can_ride"] = json::Value(can_ride);
    o["can_attack"] = json::Value(can_attack);
    o["tame_item"] = json::Value(tame_item);
    o["tame_flag"] = json::Value(tame_flag);
    json::Value s(json::Type::Object);
    s["idle"] = json::Value(sound_idle);
    s["happy"] = json::Value(sound_happy);
    s["alert"] = json::Value(sound_alert);
    s["attack"] = json::Value(sound_attack);
    s["fetch"] = json::Value(sound_fetch);
    s["return"] = json::Value(sound_return);
    s["sit"] = json::Value(sound_sit);
    o["sounds"] = std::move(s);
    json::Value r(json::Type::Object);
    r["tamed"] = json::Value(flag_tamed);
    r["fetched"] = json::Value(flag_fetched);
    r["attacked"] = json::Value(flag_attacked);
    o["reactions"] = std::move(r);
    json::Value e(json::Type::Object);
    e["happy_above"] = json::Value(static_cast<double>(happy_above));
    e["scared_below"] = json::Value(static_cast<double>(scared_below));
    e["hungry_below"] = json::Value(static_cast<double>(hungry_below));
    o["emotions"] = std::move(e);
    return o;
}
PetConfig PetConfig::from_json(const json::Value& v) {
    PetConfig c;
    if (!v.is_object()) return c;
    c.id = v["id"].as_string();
    c.name = v["name"].as_string();
    if (!v["species"].as_string().empty()) c.species = v["species"].as_string();
    c.npc_id = v["npc_id"].as_string();
    c.loyalty = clamp01(static_cast<f32>(v["loyalty"].as_number(0.75)));
    c.speed = static_cast<f32>(v["speed"].as_number(5.0));
    c.follow_distance = static_cast<f32>(v["follow_distance"].as_number(2.2));
    c.teleport_range = static_cast<f32>(v["teleport_range"].as_number(30.0));
    c.attack_damage = static_cast<f32>(v["attack_damage"].as_number(12.0));
    c.attack_range = static_cast<f32>(v["attack_range"].as_number(2.0));
    c.attack_cooldown = static_cast<f32>(v["attack_cooldown"].as_number(1.0));
    c.tame_threshold = clamp01(static_cast<f32>(v["tame_threshold"].as_number(0.7)));
    c.tame_gain = static_cast<f32>(v["tame_gain"].as_number(0.25));
    c.loyalty_decay = static_cast<f32>(v["loyalty_decay"].as_number(0.004));
    c.tameable = v["tameable"].as_bool(true);
    c.can_fetch = v["can_fetch"].as_bool(true);
    c.can_ride = v["can_ride"].as_bool(true);
    c.can_attack = v["can_attack"].as_bool(true);
    c.tame_item = v["tame_item"].as_string();
    c.tame_flag = v["tame_flag"].as_string();
    const auto& s = v["sounds"];
    if (s.is_object()) {
        c.sound_idle = s["idle"].as_string();
        c.sound_happy = s["happy"].as_string();
        c.sound_alert = s["alert"].as_string();
        c.sound_attack = s["attack"].as_string();
        c.sound_fetch = s["fetch"].as_string();
        c.sound_return = s["return"].as_string();
        c.sound_sit = s["sit"].as_string();
    }
    const auto& r = v["reactions"];
    if (r.is_object()) {
        c.flag_tamed = r["tamed"].as_string();
        c.flag_fetched = r["fetched"].as_string();
        c.flag_attacked = r["attacked"].as_string();
    }
    const auto& e = v["emotions"];
    if (e.is_object()) {
        c.happy_above = clamp01(static_cast<f32>(e["happy_above"].as_number(0.75)));
        c.scared_below = clamp01(static_cast<f32>(e["scared_below"].as_number(0.3)));
        c.hungry_below = clamp01(static_cast<f32>(e["hungry_below"].as_number(0.35)));
    }
    return c;
}

// ------------------------------------------------------------------- PetBrain
PetBrain::PetBrain(const PetConfig& config) : cfg_(config) {
    loyalty_ = clamp01(cfg_.loyalty);
    if (!cfg_.tameable) { // robots/dragons born tame
        tamed_ = true;
        state_ = PetState::Idle;
    }
}

void PetBrain::set_state(PetState s, PetAction& out) {
    if (state_ != s) {
        state_ = s;
        out.state = s;
    }
}
void PetBrain::set_emotion(PetEmotion e, PetAction& out) {
    if (emotion_ != e) {
        emotion_ = e;
        out.events.push_back(PetEvent{PetEventKind::EmotionChanged, pet_emotion_name(e)});
    }
}
void PetBrain::seek(PetAction& out, const math::Vec3& dest, f32 arrive_radius, f32 speed_mult) {
    const f32 d = dist(pos_, dest);
    if (d <= arrive_radius) {
        out.moving = false;
        out.speed = 0.0f;
        out.target = dest;
        return;
    }
    if (cfg_.teleport_range > 0.0f && d > cfg_.teleport_range && state_ == PetState::Follow) {
        out.teleport = true;
        out.moving = false;
        out.target = dest;
        out.events.push_back(PetEvent{PetEventKind::Teleported, pet_state_name(state_)});
        return;
    }
    out.moving = true;
    out.target = dest;
    out.speed = cfg_.speed * speed_mult;
}

bool PetBrain::cmd_follow() {
    if (!obedient()) {
        pending_events_.push_back(PetEvent{PetEventKind::CommandRefused, "follow"});
        return false;
    }
    state_ = PetState::Follow;
    pending_events_.push_back(PetEvent{PetEventKind::CommandAccepted, "follow"});
    return true;
}
bool PetBrain::cmd_sit() {
    if (!obedient()) {
        pending_events_.push_back(PetEvent{PetEventKind::CommandRefused, "sit"});
        return false;
    }
    state_ = PetState::Sit;
    pending_sound_ = cfg_.sound_sit;
    pending_events_.push_back(PetEvent{PetEventKind::CommandAccepted, "sit"});
    return true;
}
bool PetBrain::cmd_stay() {
    if (!obedient()) {
        pending_events_.push_back(PetEvent{PetEventKind::CommandRefused, "stay"});
        return false;
    }
    state_ = PetState::Stay;
    stay_pos_ = pos_;
    pending_events_.push_back(PetEvent{PetEventKind::CommandAccepted, "stay"});
    return true;
}
bool PetBrain::cmd_fetch(const math::Vec3& item_pos) {
    if (!obedient() || !cfg_.can_fetch) {
        pending_events_.push_back(PetEvent{PetEventKind::CommandRefused, "fetch"});
        return false;
    }
    item_pos_ = item_pos;
    state_ = PetState::FetchGo;
    pending_sound_ = cfg_.sound_fetch;
    pending_events_.push_back(PetEvent{PetEventKind::CommandAccepted, "fetch"});
    return true;
}
bool PetBrain::cmd_ride(const math::Vec3& vehicle_pos, const math::Vec3& seat_offset) {
    if (!tamed_ || !cfg_.can_ride) {
        pending_events_.push_back(PetEvent{PetEventKind::CommandRefused, "ride"});
        return false;
    }
    vehicle_pos_ = vehicle_pos;
    seat_offset_ = seat_offset;
    state_ = PetState::Ride;
    pending_events_.push_back(PetEvent{PetEventKind::CommandAccepted, "ride"});
    return true;
}
bool PetBrain::cmd_attack(const math::Vec3& target_pos) {
    if (!obedient() || !cfg_.can_attack) {
        pending_events_.push_back(PetEvent{PetEventKind::CommandRefused, "attack"});
        return false;
    }
    target_pos_ = target_pos;
    state_ = PetState::Attack;
    attack_timer_ = 0.0f;
    pending_sound_ = cfg_.sound_alert;
    pending_events_.push_back(PetEvent{PetEventKind::CommandAccepted, "attack"});
    return true;
}
bool PetBrain::cmd_release() {
    state_ = tamed_ ? PetState::Idle : PetState::Wild;
    pending_events_.push_back(PetEvent{PetEventKind::CommandAccepted, "release"});
    return true;
}

bool PetBrain::interact_feed(bool with_tame_item) {
    if (tamed_) {
        loyalty_ = clamp01(loyalty_ + 0.05f);
        return false;
    }
    if (!cfg_.tameable) return false;
    trust_ = clamp01(trust_ + cfg_.tame_gain * (with_tame_item ? 1.5f : 1.0f));
    if (trust_ >= cfg_.tame_threshold) {
        tamed_ = true;
        state_ = PetState::Idle;
        loyalty_ = clamp01(loyalty_ + 0.2f);
        pending_events_.push_back(PetEvent{PetEventKind::Tamed, cfg_.id});
        if (!pending_sound_.empty()) pending_sound_ = cfg_.sound_happy;
        else pending_sound_ = cfg_.sound_happy;
        return true;
    }
    return false;
}
bool PetBrain::interact_pet() {
    if (tamed_) {
        loyalty_ = clamp01(loyalty_ + 0.02f);
        return false;
    }
    if (!cfg_.tameable) return false;
    trust_ = clamp01(trust_ + cfg_.tame_gain * 0.6f);
    if (trust_ >= cfg_.tame_threshold) {
        tamed_ = true;
        state_ = PetState::Idle;
        loyalty_ = clamp01(loyalty_ + 0.15f);
        pending_events_.push_back(PetEvent{PetEventKind::Tamed, cfg_.id});
        pending_sound_ = cfg_.sound_happy;
        return true;
    }
    return false;
}
void PetBrain::interact_ignore(f32 seconds) {
    if (tamed_ && seconds > 0.0f) loyalty_ = clamp01(loyalty_ - cfg_.loyalty_decay * seconds);
}

void PetBrain::write_flags(FlagMap& flags) const {
    const std::string p = "pet_" + cfg_.id + "_";
    flags[p + "state"] = pet_state_name(state_);
    flags[p + "emotion"] = pet_emotion_name(emotion_);
    flags[p + "loyalty"] = std::to_string(static_cast<int>(loyalty_ * 100.0f + 0.5f));
    flags[p + "tamed"] = tamed_ ? "true" : "false";
}

PetAction PetBrain::tick(f32 dt, const PetInputs& in, FlagMap* flags) {
    PetAction out;
    out.state = state_;
    out.emotion = emotion_;
    if (dt < 0.0f) dt = 0.0f;

    // Flush command results queued between ticks.
    if (!pending_sound_.empty()) { out.sound = pending_sound_; pending_sound_.clear(); }
    for (auto& e : pending_events_) out.events.push_back(std::move(e));
    pending_events_.clear();

    // Home anchor for wild pets: first tick position.
    if (!has_home_) { home_ = pos_; has_home_ = true; }

    // Cheap sleep: owner very far away in Idle/Sit -> stop thinking entirely.
    const f32 owner_dist = dist(pos_, in.owner);
    if (owner_dist > 60.0f && (state_ == PetState::Idle || state_ == PetState::Sit || state_ == PetState::Wild)) {
        set_state(PetState::Sleep, out);
        set_emotion(PetEmotion::Sleepy, out);
        out.moving = false;
        out.state = state_;
        out.emotion = emotion_;
        if (flags) write_flags(*flags);
        return out;
    }
    if (state_ == PetState::Sleep) {
        // Wake when the owner comes back (or on any command, handled by cmd_*).
        if (owner_dist <= 60.0f) set_state(tamed_ ? PetState::Idle : PetState::Wild, out);
        else {
            out.moving = false;
            out.state = state_;
            out.emotion = emotion_;
            if (flags) write_flags(*flags);
            return out;
        }
    }

    // Loyalty slowly decays when ignored (not while riding/sitting happily).
    if (tamed_ && state_ != PetState::Ride) {
        loyalty_ = clamp01(loyalty_ - cfg_.loyalty_decay * dt);
    }
    if (attack_timer_ > 0.0f) attack_timer_ -= dt;

    // --- Decisions on a throttled timer (0.25s): cheap on weak laptops. ---
    think_timer_ -= dt;
    const bool think = think_timer_ <= 0.0f;
    if (think) think_timer_ = 0.25f;

    // Emotion from loyalty/trust/state.
    PetEmotion want = PetEmotion::Calm;
    if (state_ == PetState::FetchGo || state_ == PetState::Attack) want = PetEmotion::Excited;
    else if (!tamed_ && trust_ < cfg_.hungry_below) want = PetEmotion::Hungry;
    else if (loyalty_ >= cfg_.happy_above) want = PetEmotion::Happy;
    else if (loyalty_ < cfg_.scared_below) want = PetEmotion::Scared;
    if (want != emotion_) {
        set_emotion(want, out);
        if (want == PetEmotion::Happy && out.sound.empty()) out.sound = cfg_.sound_happy;
    }

    // Low loyalty breaks commands: pet stops obeying and wanders off.
    if (tamed_ && loyalty_ < 0.2f &&
        (state_ == PetState::Follow || state_ == PetState::Attack || state_ == PetState::FetchGo || state_ == PetState::FetchReturn)) {
        set_state(PetState::Idle, out);
        out.events.push_back(PetEvent{PetEventKind::CommandRefused, "loyalty_too_low"});
    }

    switch (state_) {
        case PetState::Wild: {
            // Wander near home; come closer when the owner approaches.
            if (think) {
                if (owner_dist < 6.0f) seek(out, in.owner, cfg_.follow_distance);
                else seek(out, home_, 1.0f, 0.5f);
            } else if (out.moving) { /* keep last target */ }
            break;
        }
        case PetState::Idle: {
            // Relax near the owner.
            if (owner_dist > cfg_.follow_distance + 1.0f) seek(out, in.owner, cfg_.follow_distance);
            break;
        }
        case PetState::Follow: {
            if (owner_dist > cfg_.follow_distance) {
                const f32 mult = owner_dist > cfg_.follow_distance * 3.0f ? 1.6f : 1.0f;
                seek(out, in.owner, cfg_.follow_distance, mult);
            }
            break;
        }
        case PetState::Sit: {
            out.sit_pose = true;
            out.moving = false;
            break;
        }
        case PetState::Stay: {
            if (dist(pos_, stay_pos_) > 0.4f) seek(out, stay_pos_, 0.3f, 1.2f);
            break;
        }
        case PetState::FetchGo: {
            const math::Vec3 item = in.has_item ? in.item : item_pos_;
            if (dist(pos_, item) <= 1.2f) {
                set_state(PetState::FetchReturn, out);
                out.sound = cfg_.sound_return;
                loyalty_ = clamp01(loyalty_ + 0.03f);
            } else {
                seek(out, item, 1.0f, 1.3f);
            }
            break;
        }
        case PetState::FetchReturn: {
            if (dist(pos_, in.owner) <= cfg_.follow_distance + 0.6f) {
                set_state(PetState::Idle, out);
                out.events.push_back(PetEvent{PetEventKind::Fetched, cfg_.flag_fetched.empty() ? std::string("pet_") + cfg_.id + "_fetched" : cfg_.flag_fetched});
                out.sound = cfg_.sound_happy;
                if (flags) {
                    const std::string fname = cfg_.flag_fetched.empty() ? ("pet_" + cfg_.id + "_fetched") : cfg_.flag_fetched;
                    (*flags)[fname] = "true";
                }
            } else {
                seek(out, in.owner, cfg_.follow_distance, 1.3f);
            }
            break;
        }
        case PetState::Ride: {
            const math::Vec3 seat = (in.has_vehicle ? in.vehicle : vehicle_pos_) + seat_offset_;
            out.target = seat;
            out.teleport = dist(pos_, seat) > 0.05f;
            out.moving = false;
            break;
        }
        case PetState::Attack: {
            const math::Vec3 tgt = in.has_target ? in.target : target_pos_;
            const f32 d = dist(pos_, tgt);
            if (d > cfg_.attack_range) {
                seek(out, tgt, cfg_.attack_range * 0.8f, 1.4f);
            } else if (attack_timer_ <= 0.0f) {
                attack_timer_ = cfg_.attack_cooldown > 0.0f ? cfg_.attack_cooldown : 0.5f;
                out.attack_hit = true;
                out.damage = cfg_.attack_damage;
                out.sound = cfg_.sound_attack;
                out.events.push_back(PetEvent{PetEventKind::AttackHit, cfg_.id});
                if (flags) {
                    const std::string fname = cfg_.flag_attacked.empty() ? ("pet_" + cfg_.id + "_attacked") : cfg_.flag_attacked;
                    (*flags)[fname] = "true";
                }
            }
            break;
        }
        case PetState::Sleep:
            break;
    }

    // Alert bark when an enemy is near the owner and the pet is tamed.
    if (in.owner_near_enemy && tamed_ && think && out.sound.empty()) {
        out.sound = cfg_.sound_alert;
        if (emotion_ != PetEmotion::Excited) set_emotion(PetEmotion::Excited, out);
    }

    // Occasional idle sound (throttled, only when calm/happy).
    idle_sound_timer_ -= dt;
    if (idle_sound_timer_ <= 0.0f) {
        idle_sound_timer_ = 6.0f;
        if (out.sound.empty() && (emotion_ == PetEmotion::Calm || emotion_ == PetEmotion::Happy)) {
            out.sound = cfg_.sound_idle;
        }
    }

    out.state = state_;
    out.emotion = emotion_;
    if (flags) write_flags(*flags);
    return out;
}

// ------------------------------------------------------------- PetCollection
const PetConfig* PetCollection::pet(const std::string& pid) const {
    for (const auto& p : pets) if (p.id == pid) return &p;
    return nullptr;
}
std::vector<std::string> PetCollection::validate() const {
    std::vector<std::string> issues;
    std::unordered_set<std::string> seen;
    for (const auto& p : pets) {
        if (p.id.empty()) issues.push_back("error: pet without an id");
        else if (!seen.insert(p.id).second) issues.push_back("error: duplicate pet id '" + p.id + "'");
        if (p.speed < 0.0f) issues.push_back("error: pet '" + p.id + "' speed must be >= 0");
        if (p.loyalty < 0.0f || p.loyalty > 1.0f) issues.push_back("warning: pet '" + p.id + "' loyalty must be 0..1");
        if (p.tame_threshold < 0.0f || p.tame_threshold > 1.0f) issues.push_back("warning: pet '" + p.id + "' tame_threshold must be 0..1");
        if (p.follow_distance < 0.0f) issues.push_back("warning: pet '" + p.id + "' follow_distance must be >= 0");
    }
    return issues;
}
bool PetCollection::has_errors() const {
    for (const auto& i : validate()) if (i.rfind("error:", 0) == 0) return true;
    return false;
}
json::Value PetCollection::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.pets.v1");
    o["id"] = json::Value(id);
    json::Value pa(json::Type::Array);
    for (const auto& p : pets) pa.push_back(p.to_json());
    o["pets"] = std::move(pa);
    return o;
}
bool PetCollection::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "pet config must be a JSON object";
        return false;
    }
    *this = PetCollection();
    if (!v["id"].as_string().empty()) id = v["id"].as_string();
    const auto& pa = v["pets"];
    if (pa.is_array()) for (usize i = 0; i < pa.size(); ++i) pets.push_back(PetConfig::from_json(pa[i]));
    return true;
}
bool PetCollection::save(const std::string& path) const {
    return fs::write_file(path, json::stringify(to_json(), 2) + "\n");
}
bool PetCollection::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read " + path;
        return false;
    }
    return from_json(json::parse(text), error);
}

PetConfig PetCollection::make_preset(const std::string& name) {
    for (const auto& p : presets()) if (p.id == name || p.species == name) return p;
    return presets().front();
}
std::vector<PetConfig> PetCollection::presets() {
    std::vector<PetConfig> out;
    {
        PetConfig d;
        d.id = "buddy"; d.name = "Buddy"; d.species = "dog";
        d.loyalty = 0.8f; d.speed = 5.5f; d.follow_distance = 2.0f;
        d.attack_damage = 10.0f; d.tame_item = "bone";
        d.sound_idle = "assets/sounds/dog_idle.wav";
        d.sound_happy = "assets/sounds/dog_happy.wav";
        d.sound_alert = "assets/sounds/dog_bark.wav";
        d.sound_attack = "assets/sounds/dog_bite.wav";
        d.sound_fetch = "assets/sounds/dog_fetch.wav";
        d.sound_return = "assets/sounds/dog_return.wav";
        d.sound_sit = "assets/sounds/dog_sit.wav";
        out.push_back(d);
    }
    {
        PetConfig c;
        c.id = "miso"; c.name = "Miso"; c.species = "cat";
        c.loyalty = 0.55f; c.speed = 4.5f; c.follow_distance = 1.6f;
        c.attack_damage = 7.0f; c.tame_threshold = 0.8f; c.tame_gain = 0.2f;
        c.tame_item = "fish";
        c.sound_idle = "assets/sounds/cat_idle.wav";
        c.sound_happy = "assets/sounds/cat_purr.wav";
        c.sound_alert = "assets/sounds/cat_hiss.wav";
        c.sound_attack = "assets/sounds/cat_scratch.wav";
        c.sound_fetch = "assets/sounds/cat_fetch.wav";
        c.sound_return = "assets/sounds/cat_return.wav";
        c.sound_sit = "assets/sounds/cat_sit.wav";
        out.push_back(c);
    }
    {
        PetConfig w;
        w.id = "fang"; w.name = "Fang"; w.species = "wolf";
        w.loyalty = 0.6f; w.speed = 7.0f; w.follow_distance = 2.6f;
        w.attack_damage = 18.0f; w.tame_threshold = 0.85f;
        w.tame_item = "meat";
        w.sound_idle = "assets/sounds/wolf_idle.wav";
        w.sound_happy = "assets/sounds/wolf_happy.wav";
        w.sound_alert = "assets/sounds/wolf_howl.wav";
        w.sound_attack = "assets/sounds/wolf_bite.wav";
        w.sound_fetch = "assets/sounds/wolf_fetch.wav";
        w.sound_return = "assets/sounds/wolf_return.wav";
        w.sound_sit = "assets/sounds/wolf_sit.wav";
        out.push_back(w);
    }
    {
        PetConfig r;
        r.id = "bolt"; r.name = "Bolt"; r.species = "robot";
        r.tameable = false; r.loyalty = 0.95f; r.speed = 6.0f;
        r.follow_distance = 1.8f; r.attack_damage = 14.0f;
        r.sound_idle = "assets/sounds/robot_idle.wav";
        r.sound_happy = "assets/sounds/robot_happy.wav";
        r.sound_alert = "assets/sounds/robot_alert.wav";
        r.sound_attack = "assets/sounds/robot_zap.wav";
        r.sound_fetch = "assets/sounds/robot_fetch.wav";
        r.sound_return = "assets/sounds/robot_return.wav";
        r.sound_sit = "assets/sounds/robot_sit.wav";
        out.push_back(r);
    }
    {
        PetConfig g;
        g.id = "ember"; g.name = "Ember"; g.species = "dragon";
        g.tameable = false; g.loyalty = 0.85f; g.speed = 8.0f;
        g.follow_distance = 3.0f; g.attack_damage = 26.0f; g.attack_range = 3.0f;
        g.can_ride = true; g.can_fetch = true;
        g.sound_idle = "assets/sounds/dragon_idle.wav";
        g.sound_happy = "assets/sounds/dragon_happy.wav";
        g.sound_alert = "assets/sounds/dragon_roar.wav";
        g.sound_attack = "assets/sounds/dragon_fire.wav";
        g.sound_fetch = "assets/sounds/dragon_fetch.wav";
        g.sound_return = "assets/sounds/dragon_return.wav";
        g.sound_sit = "assets/sounds/dragon_sit.wav";
        out.push_back(g);
    }
    return out;
}

} // namespace ai
} // namespace neon
