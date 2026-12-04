#pragma once

#include <assets/asset_library.hpp>
#include <graphics/primitives/scene/texture.hpp>

#include <span>

namespace assets::loaders {

enum class ColorSpace {
    Srgb,   // colour: base colour, UI
    Linear, // data: metallic-roughness, normals
};

// stb_image decode to RGBA8 with a full mip chain. Any thread.
Result<graphics::primitives::scene::PixelData> decodeImage(std::span<const u8> encoded, ColorSpace space);

// Replaces `pixels`' levels with a box-filtered chain down to 1x1, averaging in linear light
// for sRGB. RGBA8 and SRGB8A8 only.
void buildMipChain(graphics::primitives::scene::PixelData& pixels);

// Decoder for image files. Label: "" or "srgb", or "linear".
Result<graphics::primitives::scene::PixelData> decodeImageFile(DecodeContext& context);

Result<graphics::primitives::scene::Texture> uploadTexture(UploadContext& context, graphics::primitives::scene::PixelData&& pixels);

} // namespace assets::loaders
