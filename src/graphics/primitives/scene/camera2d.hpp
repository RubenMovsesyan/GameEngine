#pragma once

#include <common.h>

#include <Eigen/Dense>

namespace graphics::primitives::scene {

// An orthographic 2D camera: which rectangle of the 2D world fills the target. World units
// are arbitrary; +x right, +y up. Plain data plus one matrix -- no GPU ownership.
struct Camera2D {
        Eigen::Vector2f center = Eigen::Vector2f::Zero();
        // World units from the bottom edge of the target to the top. Width follows the aspect.
        f32 view_height = 2.0f;
        f32 rotation = 0.0f; // radians, counter-clockwise

        // World -> clip space (x, y in [-1, 1], +y up) for a width x height pixel target.
        Eigen::Matrix3f viewProjection(int width, int height) const;
};

} // namespace graphics::primitives::scene
