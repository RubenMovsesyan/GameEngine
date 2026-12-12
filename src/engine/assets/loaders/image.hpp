#pragma once

#include <engine/assets/asset_library.hpp>
#include <engine/graphics/primitives/scene/texture.hpp>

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

// A cooked texture, parsed in place (assets::ktx2::parse): the file's bytes become the pixels,
// each level an offset into them, so nothing is copied or decoded. The format (and so the
// colour space) is the file's; a label, if any, must still be "srgb" or "linear".
Result<graphics::primitives::scene::PixelData> decodeKtx2(std::vector<u8>&& file);

// Decoder for .ktx2 files (decodeKtx2).
Result<graphics::primitives::scene::PixelData> decodeKtx2File(DecodeContext& context);

// Decode-worker side of an upload: writes the pixels into a GPU image now when the device
// allows it (graphics::primitives::scene::prepareUpload), so the frame thread only wraps it.
graphics::primitives::scene::PixelData prepared(graphics::primitives::scene::PixelData pixels);

Result<graphics::primitives::scene::Texture> uploadTexture(UploadContext& context, graphics::primitives::scene::PixelData&& pixels);

} // namespace assets::loaders
