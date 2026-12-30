#include "ecs/skeletal_animation.h"

#include <algorithm>
#include <cmath>

namespace neon {
namespace ecs {

namespace {

math::Vec3 sample_vec3(const std::vector<Keyframe<math::Vec3>>& keys, f32 t,
                       const math::Vec3& fallback) {
    if (keys.empty()) return fallback;
    if (keys.size() == 1 || t <= keys.front().time) return keys.front().value;
    if (t >= keys.back().time) return keys.back().value;
    const auto it = std::upper_bound(
        keys.begin(), keys.end(), t,
        [](f32 value, const Keyframe<math::Vec3>& kf) { return value < kf.time; });
    const auto& k1 = *it;
    const auto& k0 = *(it - 1);
    const f32 span = k1.time - k0.time;
    const f32 a = span > 1e-6f ? std::clamp((t - k0.time) / span, 0.0f, 1.0f) : 0.0f;
    return math::lerp(k0.value, k1.value, a);
}

math::Quat sample_quat(const std::vector<Keyframe<math::Quat>>& keys, f32 t,
                       const math::Quat& fallback) {
    if (keys.empty()) return fallback;
    if (keys.size() == 1 || t <= keys.front().time) return keys.front().value;
    if (t >= keys.back().time) return keys.back().value;
    const auto it = std::upper_bound(
        keys.begin(), keys.end(), t,
        [](f32 value, const Keyframe<math::Quat>& kf) { return value < kf.time; });
    const auto& k1 = *it;
    const auto& k0 = *(it - 1);
    const f32 span = k1.time - k0.time;
    const f32 a = span > 1e-6f ? std::clamp((t - k0.time) / span, 0.0f, 1.0f) : 0.0f;
    return math::Quat::slerp(k0.value, k1.value, a);
}

bool compare_float(f32 lhs, f32 rhs, ConditionOp op) {
    switch (op) {
        case ConditionOp::Equal: return std::fabs(lhs - rhs) < 1e-4f;
        case ConditionOp::NotEqual: return std::fabs(lhs - rhs) >= 1e-4f;
        case ConditionOp::Greater: return lhs > rhs;
        case ConditionOp::GreaterOrEqual: return lhs >= rhs;
        case ConditionOp::Less: return lhs < rhs;
        case ConditionOp::LessOrEqual: return lhs <= rhs;
    }
    return false;
}

} // namespace

math::Mat4 JointTransform::to_matrix() const {
    math::Mat4 r = rotation.to_matrix();
    r(0, 0) *= scale.x; r(1, 0) *= scale.x; r(2, 0) *= scale.x;
    r(0, 1) *= scale.y; r(1, 1) *= scale.y; r(2, 1) *= scale.y;
    r(0, 2) *= scale.z; r(1, 2) *= scale.z; r(2, 2) *= scale.z;
    r(0, 3) = translation.x;
    r(1, 3) = translation.y;
    r(2, 3) = translation.z;
    return r;
}

int Skeleton::find_joint(const std::string& name) const {
    for (usize i = 0; i < joints.size(); ++i) {
        if (joints[i].name == name) return static_cast<int>(i);
    }
    return -1;
}

void AnimationClip::sample(const Skeleton& skeleton, f32 time_seconds,
                           std::vector<JointTransform>& out_locals) const {
    const usize n = skeleton.joint_count();
    out_locals.resize(n);
    for (usize i = 0; i < n; ++i) out_locals[i] = skeleton.joints[i].bind_local;

    f32 t = std::max(0.0f, time_seconds);
    if (duration > 1e-6f) {
        t = looping ? std::fmod(t, duration) : std::min(t, duration);
    } else {
        t = 0.0f;
    }

    for (const auto& ch : channels) {
        if (ch.joint_index < 0 || static_cast<usize>(ch.joint_index) >= n) continue;
        JointTransform& dst = out_locals[static_cast<usize>(ch.joint_index)];
        if (!ch.translations.empty()) {
            dst.translation = sample_vec3(ch.translations, t, dst.translation);
        }
        if (!ch.rotations.empty()) {
            dst.rotation = sample_quat(ch.rotations, t, dst.rotation);
        }
        if (!ch.scales.empty()) {
            dst.scale = sample_vec3(ch.scales, t, dst.scale);
        }
    }
}

void SkeletonPose::resize(usize joint_count) {
    locals.resize(joint_count);
    globals.resize(joint_count, math::Mat4::identity());
    skin_matrices.resize(joint_count, math::Mat4::identity());
}

void SkeletonPose::reset_to_bind(const Skeleton& skeleton) {
    const usize n = skeleton.joint_count();
    resize(n);
    for (usize i = 0; i < n; ++i) locals[i] = skeleton.joints[i].bind_local;
    evaluate_globals_and_skin(skeleton);
}

void SkeletonPose::evaluate_globals_and_skin(const Skeleton& skeleton) {
    const usize n = skeleton.joint_count();
    if (locals.size() < n) locals.resize(n);
    globals.resize(n);
    skin_matrices.resize(n);

    for (usize i = 0; i < n; ++i) {
        const Joint& j = skeleton.joints[i];
        const math::Mat4 local_m = locals[i].to_matrix();
        if (j.parent_index >= 0 && static_cast<usize>(j.parent_index) < i) {
            globals[i] = globals[static_cast<usize>(j.parent_index)] * local_m;
        } else if (j.parent_index >= 0 && static_cast<usize>(j.parent_index) < n) {
            // Non-topological fallback (rare malformed glTF joint order).
            globals[i] = locals[static_cast<usize>(j.parent_index)].to_matrix() * local_m;
        } else {
            globals[i] = local_m;
        }
        skin_matrices[i] = globals[i] * j.inverse_bind;
    }
}

void blend_poses(const std::vector<JointTransform>& a,
                 const std::vector<JointTransform>& b,
                 f32 weight,
                 std::vector<JointTransform>& out) {
    const usize n = std::min(a.size(), b.size());
    const f32 w = std::clamp(weight, 0.0f, 1.0f);
    out.resize(n);
    for (usize i = 0; i < n; ++i) {
        out[i].translation = math::lerp(a[i].translation, b[i].translation, w);
        out[i].rotation = math::Quat::slerp(a[i].rotation, b[i].rotation, w);
        out[i].scale = math::lerp(a[i].scale, b[i].scale, w);
    }
}

void skin_vertices_cpu(const std::vector<SkinnedVertex>& in_verts,
                       const std::vector<math::Mat4>& skin_matrices,
                       std::vector<math::Vec3>& out_positions,
                       std::vector<math::Vec3>& out_normals) {
    out_positions.resize(in_verts.size());
    out_normals.resize(in_verts.size());
    if (skin_matrices.empty()) {
        for (usize i = 0; i < in_verts.size(); ++i) {
            out_positions[i] = in_verts[i].position;
            out_normals[i] = in_verts[i].normal;
        }
        return;
    }

    for (usize i = 0; i < in_verts.size(); ++i) {
        const SkinnedVertex& v = in_verts[i];
        f32 wsum = 0.0f;
        for (int k = 0; k < 4; ++k) wsum += std::max(0.0f, v.weights[k]);
        const f32 inv_w = wsum > 1e-6f ? (1.0f / wsum) : 0.0f;

        if (inv_w == 0.0f) {
            out_positions[i] = v.position;
            out_normals[i] = v.normal;
            continue;
        }

        math::Vec3 pos{0, 0, 0};
        math::Vec3 nrm{0, 0, 0};
        for (int k = 0; k < 4; ++k) {
            const f32 w = std::max(0.0f, v.weights[k]) * inv_w;
            if (w <= 0.0f) continue;
            const usize ji = std::min<usize>(v.joints[k], skin_matrices.size() - 1);
            const math::Mat4& m = skin_matrices[ji];
            pos = pos + m.transform_point(v.position) * w;
            nrm = nrm + m.transform_dir(v.normal) * w;
        }
        out_positions[i] = pos;
        const f32 nl = nrm.length();
        out_normals[i] = nl > 1e-6f ? nrm / nl : v.normal;
    }
}

void AnimStateMachine::add_state(AnimState state) {
    if (state.name.empty()) return;
    const bool first = states_.empty();
    const std::string name = state.name;
    states_[name] = std::move(state);
    if (first && current_state_.empty()) current_state_ = name;
}

void AnimStateMachine::add_transition(AnimTransition transition) {
    transitions_.push_back(std::move(transition));
}

void AnimStateMachine::set_float(const std::string& name, f32 value) {
    floats_[name] = value;
}

void AnimStateMachine::set_bool(const std::string& name, bool value) {
    bools_[name] = value;
}

void AnimStateMachine::fire_trigger(const std::string& name) {
    triggers_[name] = true;
}

f32 AnimStateMachine::get_float(const std::string& name, f32 fallback) const {
    const auto it = floats_.find(name);
    return it == floats_.end() ? fallback : it->second;
}

bool AnimStateMachine::get_bool(const std::string& name, bool fallback) const {
    const auto it = bools_.find(name);
    return it == bools_.end() ? fallback : it->second;
}

const AnimState* AnimStateMachine::find_state(const std::string& name) const {
    const auto it = states_.find(name);
    return it == states_.end() ? nullptr : &it->second;
}

bool AnimStateMachine::set_state(const std::string& state_name, f32 blend_duration) {
    if (!find_state(state_name)) return false;
    if (state_name == current_state_) return true;
    if (blend_duration > 1e-4f && !current_state_.empty()) {
        prev_state_ = current_state_;
        prev_time_ = current_time_;
        blend_active_ = true;
        blend_elapsed_ = 0.0f;
        blend_duration_ = blend_duration;
        blend_alpha_ = 0.0f;
    } else {
        prev_state_.clear();
        blend_active_ = false;
        blend_alpha_ = 1.0f;
    }
    current_state_ = state_name;
    current_time_ = 0.0f;
    return true;
}

bool AnimStateMachine::condition_met(const AnimTransition& tr, bool current_finished) {
    if (tr.param_name.empty()) return current_finished;
    if (tr.is_trigger) {
        auto it = triggers_.find(tr.param_name);
        if (it != triggers_.end() && it->second) {
            it->second = false; // consume trigger on transition
            return true;
        }
        return false;
    }
    if (tr.is_bool) {
        return get_bool(tr.param_name, false) == tr.bool_value;
    }
    return compare_float(get_float(tr.param_name, 0.0f), tr.threshold, tr.op);
}

void AnimStateMachine::update(const Skeleton& skeleton, f32 dt, SkeletonPose& out_pose) {
    if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
    const AnimState* cur = find_state(current_state_);
    if (!cur) {
        out_pose.reset_to_bind(skeleton);
        return;
    }

    const f32 cur_dur = cur->clip ? cur->clip->duration : 0.0f;
    current_time_ += dt * cur->speed;
    bool finished = false;
    if (cur_dur > 1e-6f) {
        if (cur->looping) {
            current_time_ = std::fmod(current_time_, cur_dur);
            if (current_time_ < 0.0f) current_time_ += cur_dur;
        } else if (current_time_ >= cur_dur) {
            current_time_ = cur_dur;
            finished = true;
        }
    }

    // Evaluate transitions (first matching rule wins).
    for (const auto& tr : transitions_) {
        if (tr.from_state != "*" && tr.from_state != current_state_) continue;
        if (tr.to_state == current_state_) continue;
        if (!find_state(tr.to_state)) continue;
        if (condition_met(tr, finished)) {
            set_state(tr.to_state, tr.blend_duration);
            cur = find_state(current_state_);
            break;
        }
    }

    if (blend_active_) {
        const AnimState* prev = find_state(prev_state_);
        prev_time_ += dt * (prev ? prev->speed : 1.0f);
        blend_elapsed_ += dt;
        blend_alpha_ = blend_duration_ > 1e-5f
            ? std::clamp(blend_elapsed_ / blend_duration_, 0.0f, 1.0f)
            : 1.0f;

        if (prev && prev->clip) {
            prev->clip->sample(skeleton, prev_time_, scratch_a_);
        } else {
            scratch_a_.resize(skeleton.joint_count());
            for (usize i = 0; i < skeleton.joint_count(); ++i) scratch_a_[i] = skeleton.joints[i].bind_local;
        }

        if (cur && cur->clip) {
            cur->clip->sample(skeleton, current_time_, scratch_b_);
        } else {
            scratch_b_.resize(skeleton.joint_count());
            for (usize i = 0; i < skeleton.joint_count(); ++i) scratch_b_[i] = skeleton.joints[i].bind_local;
        }

        blend_poses(scratch_a_, scratch_b_, blend_alpha_, out_pose.locals);
        if (blend_elapsed_ >= blend_duration_) {
            blend_active_ = false;
            prev_state_.clear();
            blend_alpha_ = 1.0f;
        }
    } else if (cur && cur->clip) {
        cur->clip->sample(skeleton, current_time_, out_pose.locals);
    } else {
        out_pose.reset_to_bind(skeleton);
        return;
    }

    out_pose.evaluate_globals_and_skin(skeleton);
}

} // namespace ecs
} // namespace neon
