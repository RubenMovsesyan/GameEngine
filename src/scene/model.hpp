#pragma once

#include <graphics/primitives/scene/material.hpp>
#include <graphics/primitives/scene/mesh.hpp>

#include <Eigen/Dense>

#include <vector>

namespace scene {

struct ModelPart {
    graphics::primitives::scene::StandardMesh mesh;
    Eigen::Matrix4f transform; // glTF node transform, local to the model's own origin
    graphics::primitives::scene::Material material;
    Eigen::AlignedBox3f local_bounds; // mesh-space AABB (pre-transform); for frustum culling
};

// Transform the 8 local corners and re-fit; loose for a rotated box but never smaller than true.
Eigen::AlignedBox3f worldBounds(const Eigen::Matrix4f& world_matrix, const Eigen::AlignedBox3f& local);

// An asset: a flat collection of meshes, each with its local (glTF node) transform. Holds no
// placement -- where a copy of it sits in the world is the caller's business (see
// world::World / world::RenderSystem). One Model can back any number of world entities.
class Model {
    public:
        void addPart(graphics::primitives::scene::StandardMesh mesh, Eigen::Matrix4f transform,
                     graphics::primitives::scene::Material material, Eigen::AlignedBox3f local_bounds);

        u32 partCount() const { return static_cast<u32>(m_parts.size()); }
        const std::vector<ModelPart>& parts() const { return m_parts; }

    private:
        std::vector<ModelPart> m_parts;
};

} // namespace scene
