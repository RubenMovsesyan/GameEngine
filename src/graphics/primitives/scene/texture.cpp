#include <graphics/primitives/scene/texture.hpp>

#include <rlog.h>

namespace graphics::primitives::scene {

std::optional<Texture> Texture::tryCreate(const PixelData& pixels) {
    const u32 max_size = static_cast<u32>(sg_query_limits().max_image_size_2d);
    if (pixels.width == 0 || pixels.height == 0 || pixels.width > max_size || pixels.height > max_size) {
        RLOG(LL_ERROR, "texture: %ux%u is outside 1..%u", pixels.width, pixels.height, max_size);
        return std::nullopt;
    }
    if (pixels.levels.empty() || pixels.levels.size() > SG_MAX_MIPMAPS || !sg_query_pixelformat(pixels.format).sample) {
        RLOG(LL_ERROR, "texture: %zu mip levels, format %d: not supported", pixels.levels.size(), static_cast<int>(pixels.format));
        return std::nullopt;
    }

    sg_image_desc desc = {};
    desc.width = static_cast<int>(pixels.width);
    desc.height = static_cast<int>(pixels.height);
    desc.pixel_format = pixels.format;
    desc.num_mipmaps = static_cast<int>(pixels.levels.size());
    for (usize i = 0; i < pixels.levels.size(); i++) {
        desc.data.mip_levels[i] = sg_range{pixels.bytes.data() + pixels.levels[i].offset, pixels.levels[i].size};
    }
    desc.label = "texture";

    Texture texture;
    texture.m_image = gpu::tryMakeImage(desc);
    if (texture.m_image == nullptr) {
        return std::nullopt;
    }
    sg_view_desc view_desc = {};
    view_desc.texture.image = *texture.m_image;
    view_desc.label = "texture";
    texture.m_view = gpu::tryMakeView(view_desc);
    if (texture.m_view == nullptr) {
        return std::nullopt;
    }
    texture.m_width = pixels.width;
    texture.m_height = pixels.height;
    texture.m_mip_levels = static_cast<u32>(pixels.levels.size());
    texture.m_byte_size = pixels.byteSize();
    return texture;
}

Texture Texture::create(std::span<const u8> pixels, u32 width, u32 height, sg_pixel_format format) {
    const PixelData data{
        .format = format, .width = width, .height = height, .bytes = {pixels.begin(), pixels.end()}, .levels = {{0, pixels.size()}}
    };
    std::optional<Texture> texture = tryCreate(data);
    if (!texture) {
        RLOG(LL_FATAL, "texture: could not create a %ux%u texture", width, height);
    }
    return std::move(*texture);
}

Texture Texture::solid(std::array<u8, 4> rgba) {
    return create(rgba, 1, 1);
}

Texture Texture::checkerboard() {
    constexpr u8 kPixels[2 * 2 * 4] = {255, 0, 255, 255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 0, 255, 255};
    return create(kPixels, 2, 2);
}

} // namespace graphics::primitives::scene
