#pragma once

// What a cooked file records about its source, and whether it still stands for it. One
// definition for both sides: libs/cook writes these keys (sourceMetadata), the engine checks
// them when it loads a cooked file in a source's place (checkSource). Where a cooked file is,
// and what it's called, is assets::AssetNames. See docs/assets/asset_names.html#cooked.

#include <engine/assets/ktx2.hpp>

#include <common.h>

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace assets::cooked {

// The cooked file's key/value metadata about its source.
inline constexpr std::string_view kSource = "gameengine.source";               // the path it was cooked from, as given
inline constexpr std::string_view kSourceSize = "gameengine.source.size";      // bytes
inline constexpr std::string_view kSourceMtime = "gameengine.source.mtime";    // file_time_type ticks
inline constexpr std::string_view kSourceHash = "gameengine.source.fnv1a64";   // 16 hex digits

u64 fnv1a64(std::span<const u8> bytes);
std::string hex64(u64 value); // 16 lowercase hex digits

// The four keys above for `bytes`, read from `source`, last written at `modified`.
std::vector<std::pair<std::string, std::string>> sourceMetadata(const std::filesystem::path& source, std::span<const u8> bytes, std::filesystem::file_time_type modified);

enum class Freshness {
    Fresh,    // the source is what was cooked: same size and time, or the same bytes
    Stale,    // the source changed since (or the file doesn't say what it was cooked from)
    NoSource, // there's no source to compare with: a shipped game; the cooked file is trusted
};

struct SourceCheck {
        Freshness freshness = Freshness::Stale;
        std::string reason; // for Stale, in words
};

// Whether a cooked file -- its metadata, or parsed -- still stands for `source`. Size and modification
// time first; when only the time differs (a checkout, a copy), the source's bytes are hashed --
// read, not decoded. Any thread.
SourceCheck checkSource(std::span<const std::pair<std::string, std::string>> metadata, const std::filesystem::path& source);
inline SourceCheck checkSource(const ktx2::View& cooked, const std::filesystem::path& source) {
    return checkSource(cooked.metadata, source);
}

} // namespace assets::cooked
