#pragma once

#include <engine/assets/handle.hpp>
#include <engine/graphics/primitives/scene/texture.hpp>

#include <Eigen/Dense>

namespace scene {

// The material asset: texture handles plus glTF metallic-roughness factors. resolve() turns it
// into the graphics::primitives::scene::Material a renderer takes.
struct Material {
    assets::AssetHandle<graphics::primitives::scene::Texture> base_color_texture; // null = none
    assets::AssetHandle<graphics::primitives::scene::Texture> metallic_roughness_texture;
    Eigen::Vector4f base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    f32 metallic_factor = 1.0f;
    f32 roughness_factor = 1.0f;
};

} // namespace scene
