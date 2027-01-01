// =============================================================================
// NEON Engine - Pet & Companion AI (neon.pets.v1)
// =============================================================================
// Tameable pets and companions: follow, sit, stay, fetch items, ride vehicles,
// or attack on command. Fully data-driven (loyalty, speed, sounds, reactions,
// emotions), and pets write the same flags dialogue/quests use
// (pet_<id>_state, pet_<id>_loyalty, pet_<id>_emotion, pet_<id>_tamed, ...).
//
// Performance first (weak PCs / iGPU laptops): the brain makes decisions on a
// throttled think timer, steers with plain seek/arrive (no per-frame
// pathfinding), sleeps decisions when the owner is far away, and catches up
// with a cheap teleport beyond teleport_range instead of burning CPU running.
// Pair with Navigation2D when you need real pathfinding around obstacles.
// Mirrors crates/neon-core/src/pets.rs.
// =============================================================================
#pragma once
#include "core/types.h"
#include "core/math/vec.h"
#include "serialization/json.h"
#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace ai {

using FlagMap = std::unordered_map<std::string, std::string>;

// Per-pet tuning. Loyalty is 0..1 (1 = perfectly obedient best friend).
struct PetConfig {
    std::string id;            // unique id, also used in flag names
    std::string name;
    std::string species = "dog"; // dog|cat|wolf|robot|dragon|custom
    std::string npc_id;        // scene NPC this pet is attached to (optional)
    f32 loyalty = 0.75f;       // starting loyalty 0..1
    f32 speed = 5.0f;          // m/s
    f32 follow_distance = 2.2f;
    f32 teleport_range = 30.0f; // beyond this, catch up instantly (cheap!)
    f32 attack_damage = 12.0f;
    f32 attack_range = 2.0f;
    f32 attack_cooldown = 1.0f;
    f32 tame_threshold = 0.7f;  // trust needed to tame
    f32 tame_gain = 0.25f;      // trust per feed/pet
    f32 loyalty_decay = 0.004f; // per second when ignored
    bool tameable = true;
    bool can_fetch = true;
    bool can_ride = true;
    bool can_attack = true;
    std::string tame_item;      // inventory item that tames faster (optional)
    std::string tame_flag;      // quest flag that must be set to tame (optional)
    // Sounds (project-relative media paths, may be empty).
    std::string sound_idle;
    std::string sound_happy;
    std::string sound_alert;
    std::string sound_attack;
    std::string sound_fetch;
    std::string sound_return;
    std::string sound_sit;
    // Reactions: flags written when the pet does something (dialogue/quests!).
    std::string flag_tamed;     // set to "true" on tame (default pet_<id>_tamed)
    std::string flag_fetched;   // set when a fetch completes
    std::string flag_attacked;  // set when an attack lands
    // Emotion thresholds.
    f32 happy_above = 0.75f;    // loyalty above -> happy
    f32 scared_below = 0.3f;    // loyalty below -> scared
    f32 hungry_below = 0.35f;   // trust below -> hungry/attention-seeking

    json::Value to_json() const;
    static PetConfig from_json(const json::Value& value);
};

enum class PetState {
    Wild,        // not tamed yet: wanders near home, reacts to the player
    Idle,        // tamed, no command: stays close, relaxes
    Follow,      // follow the owner at follow_distance
    Sit,         // sit still where told
    Stay,        // stay at this exact spot until called
    FetchGo,     // running to the item
    FetchReturn, // carrying the item back
    Ride,        // riding a vehicle seat
    Attack,      // chasing/attacking the commanded target
    Sleep,       // far from owner / resting (decisions paused = cheap)
};

enum class PetEmotion { Calm, Happy, Scared, Hungry, Sleepy, Excited };
enum class PetEventKind { Tamed, CommandAccepted, CommandRefused, Fetched, AttackHit, Teleported, EmotionChanged };

struct PetEvent {
    PetEventKind kind = PetEventKind::CommandAccepted;
    std::string detail; // sound path, flag name, emotion name, ...
};

// One brain tick result. `moving`/`target`/`speed` tell the movement code
// (or Navigation2D) where to go this frame; empty sound = stay silent.
struct PetAction {
    PetState state = PetState::Idle;
    PetEmotion emotion = PetEmotion::Calm;
    bool moving = false;
    math::Vec3 target{};
    f32 speed = 0.0f;
    bool teleport = false;     // snap to target instead of walking (catch-up)
    bool sit_pose = false;     // play sit animation state
    bool attack_hit = false;   // an attack landed this tick
    f32 damage = 0.0f;
    std::string sound;         // sound to play this tick (may be empty)
    std::vector<PetEvent> events;
};

struct PetInputs {
    math::Vec3 owner{};      // owner/player position
    math::Vec3 target{};     // attack target position (when commanded)
    math::Vec3 item{};       // fetch item position
    math::Vec3 vehicle{};    // vehicle position (ride)
    math::Vec3 seat_offset{0.0f, 1.0f, 0.0f}; // where on the vehicle to ride
    bool has_target = false;
    bool has_item = false;
    bool has_vehicle = false;
    bool owner_near_enemy = false; // pet goes alert (and may guard)
};

class PetBrain {
public:
    explicit PetBrain(const PetConfig& config);
    const PetConfig& config() const { return cfg_; }
    PetState state() const { return state_; }
    PetEmotion emotion() const { return emotion_; }
    f32 loyalty() const { return loyalty_; }
    f32 trust() const { return trust_; }
    bool tamed() const { return tamed_; }
    math::Vec3 position() const { return pos_; }
    void set_position(const math::Vec3& p) { pos_ = p; }

    // Commands (return false when refused: wild pet, low loyalty, species
    // cannot do it...). Refusals still emit a CommandRefused event + sound.
    bool cmd_follow();
    bool cmd_sit();
    bool cmd_stay();
    bool cmd_fetch(const math::Vec3& item_pos);
    bool cmd_ride(const math::Vec3& vehicle_pos, const math::Vec3& seat_offset);
    bool cmd_attack(const math::Vec3& target_pos);
    bool cmd_release(); // back to Idle (or Wild if never tamed)

    // Interactions: feed/pet raise trust (and loyalty a little). Returns true
    // when this interaction completed taming.
    bool interact_feed(bool with_tame_item);
    bool interact_pet();
    void interact_ignore(f32 seconds); // loyalty decay hook for tests/tools

    // Advance the brain by dt seconds. Decisions are throttled internally
    // (think_interval); movement steering is pure math, no allocations.
    PetAction tick(f32 dt, const PetInputs& in, FlagMap* flags = nullptr);
    void write_flags(FlagMap& flags) const;

    // Debug/testing helper: loyalty 0..1.
    void set_loyalty(f32 v) { loyalty_ = clamp01(v); }

private:
    static f32 clamp01(f32 v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
    bool obedient() const { return tamed_ && loyalty_ >= 0.35f; }
    void set_state(PetState s, PetAction& out);
    void set_emotion(PetEmotion e, PetAction& out);
    void seek(PetAction& out, const math::Vec3& dest, f32 arrive_radius, f32 speed_mult = 1.0f);

    PetConfig cfg_;
    PetState state_ = PetState::Wild;
    PetEmotion emotion_ = PetEmotion::Calm;
    f32 loyalty_ = 0.75f;
    f32 trust_ = 0.0f;
    bool tamed_ = false;
    math::Vec3 pos_{};
    math::Vec3 home_{};
    math::Vec3 stay_pos_{};
    math::Vec3 item_pos_{};
    math::Vec3 vehicle_pos_{};
    math::Vec3 seat_offset_{0.0f, 1.0f, 0.0f};
    math::Vec3 target_pos_{};
    f32 think_timer_ = 0.0f;
    f32 attack_timer_ = 0.0f;
    f32 idle_sound_timer_ = 0.0f;
    bool has_home_ = false;
    std::string pending_sound_;
    std::vector<PetEvent> pending_events_;
};

struct PetCollection {
    std::string id = "pets";
    std::vector<PetConfig> pets;
    const PetConfig* pet(const std::string& pid) const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static PetConfig make_preset(const std::string& name);
    static std::vector<PetConfig> presets();
};

const char* pet_state_name(PetState s);
const char* pet_emotion_name(PetEmotion e);

} // namespace ai
} // namespace neon
