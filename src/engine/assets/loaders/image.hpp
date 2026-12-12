#pragma once

#include <engine/assets/asset_library.hpp>
#include <engine/assets/ktx2.hpp>
#include <engine/graphics/primitives/scene/texture.hpp>

#include <array>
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

// Where decodeImageFile() looks for a cooked file to load in a source image's place
// (AssetMode::Cooked): names.cooked(source, "srgb" or "linear", from the label).
struct CookedLookup {
        AssetNames names;
        // By ktx2::kFormats index: whether the GPU can sample it. A cooked file in a format it
        // can't is passed over for its source.
        std::array<bool, ktx2::kFormats.size()> sampleable{};

        // Asks sokol which formats sample (sg_query_pixelformat): frame thread, after sg_setup.
        static CookedLookup query(const AssetNames& names);
};

// What the lookups found, since the last reset: for benchmarks and tests. Process-wide.
struct CookedStats {
        u64 cooked = 0;    // loaded the cooked file
        u64 missing = 0;   // no cooked file: the source
        u64 stale = 0;     // its source changed since the cook: the source (warned once a file)
        u64 unusable = 0;  // unreadable, the wrong colour space, or a format the GPU can't sample: the source
};
CookedStats cookedStats();
void resetCookedStats();

// Decoder for image files. Label: "" or "srgb", or "linear". With a lookup, a fresh cooked file
// is loaded in the source's place; both files are watched either way, so hot reload sees an
// edit to the source and a recook alike.
Result<graphics::primitives::scene::PixelData> decodeImageFile(DecodeContext& context, const CookedLookup* cooked = nullptr);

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
