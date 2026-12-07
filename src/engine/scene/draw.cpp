#include <engine/scene/draw.hpp>

namespace scene {

graphics::primitives::scene::Material resolve(const assets::AssetLibrary& library, assets::AssetHandle<Material> material) {
    const assets::AssetRef<Material> asset = library.get(material);
    if (!asset) {
        return {};
    }
    const auto view = [&library](assets::AssetHandle<graphics::primitives::scene::Texture> handle) {
        const assets::AssetRef<graphics::primitives::scene::Texture> texture = library.get(handle);
        return texture ? texture->view() : sg_view{};
    };
    return {
        .base_color = view(asset->base_color_texture),
        .metallic_roughness = view(asset->metallic_roughness_texture),
        .base_color_factor = asset->base_color_factor,
        .metallic_factor = asset->metallic_factor,
        .roughness_factor = asset->roughness_factor,
    };
}

} // namespace scene
