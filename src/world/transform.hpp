#pragma once

#include <common.h>

#include <Eigen/Dense>
#include <Eigen/Geometry>

namespace world {

// Local placement of an entity, relative to its parent (or the world origin for a root).
// Stored as translation / rotation / scale rather than a matrix: physics and UI edit these
// components directly; compose() builds the matrix when it's needed.
struct Transform {
    Eigen::Vector3f position = Eigen::Vector3f::Zero();
    Eigen::Quaternionf rotation = Eigen::Quaternionf::Identity();
    Eigen::Vector3f scale = Eigen::Vector3f::Ones();
};

// T * R * S.
inline Eigen::Matrix4f compose(const Transform& t) {
    Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
    m.block<3, 3>(0, 0) = t.rotation.normalized().toRotationMatrix() * t.scale.asDiagonal();
    m.block<3, 1>(0, 3) = t.position;
    return m;
}

} // namespace world
