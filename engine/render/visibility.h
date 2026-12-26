#pragma once

#include "core/math/mat.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace neon::render {

struct MeshBounds {
    math::Vec3 minimum{}, maximum{};
    bool valid = false;

    void include(math::Vec3 p) {
        if (!valid) {
            minimum = maximum = p;
            valid = true;
        }
        for (int axis = 0; axis < 3; ++axis) {
            minimum[axis] = std::min(minimum[axis], p[axis]);
            maximum[axis] = std::max(maximum[axis], p[axis]);
        }
    }

    // Test the local box against all six OpenGL clip planes. Transforming
    // planes into local space also handles mirrored and nonuniform scales.
    bool visible(const math::Mat4& clip_from_local) const {
        if (!valid) return true;
        const auto center = (minimum + maximum) * 0.5f;
        const auto half = (maximum - minimum) * 0.5f;
        for (int axis = 0; axis < 3; ++axis) {
            for (float sign : {-1.0f, 1.0f}) {
                float distance = 0, extent = 0;
                for (int j = 0; j < 3; ++j) {
                    const float n = clip_from_local(3,j) + sign * clip_from_local(axis,j);
                    distance += n * center[j];
                    extent += std::abs(n) * half[j];
                }
                distance += clip_from_local(3,3) + sign * clip_from_local(axis,3);
                if (distance + extent < -0.0001f) return false;
            }
        }
        return true;
    }
};

} // namespace neon::render
