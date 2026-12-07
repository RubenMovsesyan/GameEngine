#pragma once

#include <engine/assets/asset_library.hpp>
#include <engine/graphics/primitives/scene/frustum.hpp>
#include <engine/graphics/primitives/scene/material.hpp>
#include <engine/scene/model.hpp>

namespace scene {

// This frame's bindings for a material asset; loading/error fallbacks already applied.
graphics::primitives::scene::Material resolve(const assets::AssetLibrary& library, assets::AssetHandle<Material> material);

// Culls and submits every part of `model` that has a mesh right now, placed at `placement`.
// Renderer: anything with DeferredRenderer's submit().
template <typename Renderer>
void submitModel(
    Renderer& renderer, const assets::AssetLibrary& library, assets::AssetHandle<Model> model, const Eigen::Matrix4f& placement,
    const graphics::primitives::scene::Frustum& frustum
) {
    const assets::AssetRef<Model> parts = library.get(model);
    if (!parts) {
        return;
    }
    for (const ModelPart& part : parts->parts) {
        const assets::AssetRef<graphics::primitives::scene::StandardMesh> mesh = library.get(part.mesh);
        if (!mesh) {
            continue; // not uploaded yet
        }
        const Eigen::Matrix4f world_matrix = placement * part.transform;
        const Eigen::AlignedBox3f world_bounds = worldBounds(world_matrix, part.local_bounds);
        const bool camera_visible = frustum.intersects(world_bounds); // culled parts still cast shadows
        renderer.submit(*mesh, resolve(library, part.material), world_matrix, world_bounds, camera_visible);
    }
}

} // namespace scene
