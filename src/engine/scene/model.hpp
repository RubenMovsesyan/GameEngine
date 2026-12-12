#pragma once

#include <engine/assets/handle.hpp>
#include <engine/graphics/primitives/scene/mesh.hpp>
#include <engine/scene/material.hpp>

#include <Eigen/Dense>

#include <vector>

namespace scene {

struct ModelPart {
    assets::AssetHandle<graphics::primitives::scene::StandardMesh> mesh;
    assets::AssetHandle<Material> material;
    Eigen::Matrix4f transform = Eigen::Matrix4f::Identity(); // local to the model's own origin
    Eigen::AlignedBox3f local_bounds;                        // mesh-space AABB (pre-transform); for frustum culling
};

// Flat list of mesh + material pairs, shared by everything that draws it: placement is the
// caller's. Handles only, so it is cheap to copy and owns no GPU memory.
struct Model {
    std::vector<ModelPart> parts;
};

// Transform the 8 local corners and re-fit; loose for a rotated box but never smaller than true.
Eigen::AlignedBox3f worldBounds(const Eigen::Matrix4f& world_matrix, const Eigen::AlignedBox3f& local);

} // namespace scene
