#pragma once

#include <array>
#include <string_view>

namespace cooker {

// How one texture gets cooked: what the settings panel edits, and (later) part of the cook
// cache key, so changing a setting re-cooks. Nothing reads it yet.
enum class TextureFormat {
    BC7,   // colour, with or without alpha (1 byte/pixel)
    BC5,   // two channels: normal maps (1 byte/pixel)
    BC4,   // one channel: roughness, AO, masks (0.5 byte/pixel)
    RGBA8, // uncompressed: UI, pixel art, anything block compression would visibly hurt
};

enum class CookQuality {
    Fast, // quick encoder settings, for iterating
    Normal,
    High, // slowest, best; for shipping
};

struct CookSettings {
        TextureFormat format = TextureFormat::BC7;
        CookQuality quality = CookQuality::Normal;
};

inline constexpr std::array<std::string_view, 4> kTextureFormatNames = {"BC7", "BC5", "BC4", "RGBA8"};
inline constexpr std::array<std::string_view, 3> kCookQualityNames = {"fast", "normal", "high"};

} // namespace cooker
