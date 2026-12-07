#pragma once

#include <engine/assets/loaders/image.hpp>

#include <array>
#include <string_view>

namespace cooker {

// How one texture gets cooked: what the settings panel edits and `--cook` takes, and part of
// what a cooked file records about itself (its metadata), so a changed setting can be told
// from a stale one.
enum class TextureFormat {
    BC7,   // colour, with or without alpha (1 byte/pixel)
    BC5,   // two channels (R, G): normal maps (1 byte/pixel); data only, never sRGB
    BC4,   // one channel (R): roughness, AO, masks (0.5 byte/pixel); data only, never sRGB
    RGBA8, // uncompressed: UI, pixel art, anything block compression would visibly hurt
};

enum class CookQuality {
    Fast, // quick encoder settings, for iterating
    Normal,
    High, // slowest, best; for shipping
};

// Which block-compression library encodes. One per library; see cook/encoder.hpp.
enum class EncoderId {
    Bc7encRdo, // external/bc7enc_rdo: bc7enc (BC7) + rgbcx (BC4, BC5)
};

struct CookSettings {
        TextureFormat format = TextureFormat::BC7;
        CookQuality quality = CookQuality::Normal;
        EncoderId encoder = EncoderId::Bc7encRdo;
        // How the source is decoded and which format variant is written (BC7_SRGBA vs.
        // BC7_RGBA): colour textures are sRGB, data textures linear.
        assets::loaders::ColorSpace color_space = assets::loaders::ColorSpace::Srgb;

        bool operator==(const CookSettings&) const = default;
};

inline constexpr std::array<std::string_view, 4> kTextureFormatNames = {"BC7", "BC5", "BC4", "RGBA8"};
inline constexpr std::array<std::string_view, 3> kCookQualityNames = {"fast", "normal", "high"};
inline constexpr std::array<std::string_view, 1> kEncoderNames = {"bc7enc_rdo"};
inline constexpr std::array<std::string_view, 2> kColorSpaceNames = {"srgb", "linear"};

} // namespace cooker
