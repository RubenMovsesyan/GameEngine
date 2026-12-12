#pragma once

#include <engine/gpu/handle.hpp>

#include <Eigen/Dense>

namespace graphics::primitives::scene {

// What a renderer draws with: glTF metallic-roughness factors plus the texture views to bind.
// Non-owning and good for one frame; the asset that owns the textures is ::scene::Material.
struct Material {
    sg_view base_color = {}; // invalid id = no texture
    sg_view metallic_roughness = {};
    Eigen::Vector4f base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    f32 metallic_factor = 1.0f;
    f32 roughness_factor = 1.0f;
};

} // namespace graphics::primitives::scene
