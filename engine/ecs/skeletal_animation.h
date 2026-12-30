// =============================================================================
// NEON Engine - skeletal animation, pose blending, and state machines
// =============================================================================
// Supports joint hierarchies, inverse bind matrices, TRS keyframe clips
// (linear lerp + shortest-path quaternion slerp), zero-allocation dual-pose
// cross-fade blending, GPU skinning matrix palettes, CPU vertex skinning
// for verification/software rendering, and a parameter-driven state machine.
// =============================================================================
#pragma once

#include "core/math/mat.h"
#include "core/math/quat.h"
#include "core/math/vec.h"
#include "core/types.h"

#include <array>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace ecs {

struct JointTransform {
    math::Vec3 translation{0, 0, 0};
    math::Quat rotation{}; // identity (0,0,0,1)
    math::Vec3 scale{1, 1, 1};

    math::Mat4 to_matrix() const;
};

struct Joint {
    std::string name;
    int parent_index = -1; // -1 for root joint
    JointTransform bind_local{};
    math::Mat4 inverse_bind = math::Mat4::identity();
};

struct Skeleton {
    std::string name;
    std::vector<Joint> joints;

    usize joint_count() const { return joints.size(); }
    int find_joint(const std::string& name) const;
};

template <typename T>
struct Keyframe {
    f32 time = 0.0f;
    T value{};
};

struct AnimationChannel {
    int joint_index = -1;
    std::vector<Keyframe<math::Vec3>> translations;
    std::vector<Keyframe<math::Quat>> rotations;
    std::vector<Keyframe<math::Vec3>> scales;
};

struct AnimationClip {
    std::string name;
    f32 duration = 0.0f;
    bool looping = true;
    std::vector<AnimationChannel> channels;

    // Sample this clip at `time_seconds` into `out_pose` (sized to skeleton).
    void sample(const Skeleton& skeleton, f32 time_seconds,
                std::vector<JointTransform>& out_locals) const;
};

struct SkeletonPose {
    std::vector<JointTransform> locals;
    std::vector<math::Mat4> globals;
    std::vector<math::Mat4> skin_matrices; // global * inverse_bind

    void resize(usize joint_count);
    void reset_to_bind(const Skeleton& skeleton);
    void evaluate_globals_and_skin(const Skeleton& skeleton);
};

// Blend pose A and pose B with `weight` in [0, 1] (0 = A, 1 = B).
void blend_poses(const std::vector<JointTransform>& a,
                 const std::vector<JointTransform>& b,
                 f32 weight,
                 std::vector<JointTransform>& out);

struct SkinnedVertex {
    math::Vec3 position{0, 0, 0};
    math::Vec3 normal{0, 1, 0};
    std::array<u16, 4> joints{0, 0, 0, 0};
    std::array<f32, 4> weights{1, 0, 0, 0};
};

// Apply linear blend skinning (LBS) on the CPU (for validation or software renderers).
void skin_vertices_cpu(const std::vector<SkinnedVertex>& in_verts,
                       const std::vector<math::Mat4>& skin_matrices,
                       std::vector<math::Vec3>& out_positions,
                       std::vector<math::Vec3>& out_normals);

enum class ConditionOp : u8 {
    Equal = 0,
    NotEqual,
    Greater,
    GreaterOrEqual,
    Less,
    LessOrEqual,
};

struct AnimState {
    std::string name;
    const AnimationClip* clip = nullptr;
    f32 speed = 1.0f;
    bool looping = true;
};

struct AnimTransition {
    std::string from_state; // "*" matches any state
    std::string to_state;
    f32 blend_duration = 0.2f;
    std::string param_name; // empty = automatic on clip end (for non-looping)
    bool is_trigger = false;
    bool is_bool = false;
    bool bool_value = true;
    f32 threshold = 0.0f;
    ConditionOp op = ConditionOp::Greater;
};

class AnimStateMachine {
public:
    void add_state(AnimState state);
    void add_transition(AnimTransition transition);

    void set_float(const std::string& name, f32 value);
    void set_bool(const std::string& name, bool value);
    void fire_trigger(const std::string& name);
    f32 get_float(const std::string& name, f32 fallback = 0.0f) const;
    bool get_bool(const std::string& name, bool fallback = false) const;

    bool set_state(const std::string& state_name, f32 blend_duration = 0.0f);
    const std::string& current_state() const { return current_state_; }
    const std::string& previous_state() const { return prev_state_; }
    f32 current_time() const { return current_time_; }
    f32 blend_alpha() const { return blend_active_ ? blend_alpha_ : 1.0f; }
    bool is_blending() const { return blend_active_; }

    // Advance state machine clock, evaluate transitions, blend poses, and
    // compute final skinning palette matrices for `skeleton`.
    void update(const Skeleton& skeleton, f32 dt, SkeletonPose& out_pose);

private:
    const AnimState* find_state(const std::string& name) const;
    bool condition_met(const AnimTransition& tr, bool current_finished);

    std::map<std::string, AnimState> states_;
    std::vector<AnimTransition> transitions_;
    std::unordered_map<std::string, f32> floats_;
    std::unordered_map<std::string, bool> bools_;
    std::unordered_map<std::string, bool> triggers_;

    std::string current_state_;
    std::string prev_state_;
    f32 current_time_ = 0.0f;
    f32 prev_time_ = 0.0f;
    bool blend_active_ = false;
    f32 blend_elapsed_ = 0.0f;
    f32 blend_duration_ = 0.0f;
    f32 blend_alpha_ = 1.0f;

    std::vector<JointTransform> scratch_a_;
    std::vector<JointTransform> scratch_b_;
};

} // namespace ecs
} // namespace neon
