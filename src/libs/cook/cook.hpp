#pragma once

#include <libs/cook/ktx2_writer.hpp>
#include <libs/cook/settings.hpp>

#include <engine/assets/asset_names.hpp>
#include <engine/graphics/primitives/scene/texture.hpp>

#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace cook {

// Bump when what a cook writes changes for the same source, settings and encoder (layout,
// metadata, mip filtering): cooked files record it, so old ones can be told apart.
inline constexpr u32 kCookVersion = 1;

// The KTX2 sg_pixel_format a texture is cooked to: `format` in `settings.color_space`
// (BC7 + sRGB -> BC7_SRGBA, ...). An error for a combination that doesn't exist -- BC4 and BC5
// hold data, so they are never sRGB.
std::expected<sg_pixel_format, std::string> cookedFormat(const CookSettings& settings);

// What a cooked file records about how it was cooked: gameengine.cook.settings, .encoder and
// .version. A file whose values differ was cooked another way (planCook re-cooks it).
std::vector<std::pair<std::string, std::string>> cookMetadata(const CookSettings& settings);

// Encodes every mip level of `pixels` (RGBA8 or SRGB8A8 with its chain built, as the engine's
// image decoder returns it) with the settings' encoder. Any thread.
std::expected<Ktx2Texture, std::string> cookPixels(const graphics::primitives::scene::PixelData& pixels, const CookSettings& settings);

// One source image, cooked in memory: what cookFile() writes, plus the decoded source (to
// compare against). `cooked.metadata` already names the source.
struct CookedTexture {
        graphics::primitives::scene::PixelData source;
        Ktx2Texture cooked;
        u64 source_bytes = 0;
};

// Reads `source`, decodes it with the engine's image decoder in `settings.color_space` and
// cooks it, adding metadata naming the source (its path as given, size, modification time,
// FNV-1a hash). Writes nothing. Never throws; a bad source is an error. Any thread.
std::expected<CookedTexture, std::string> cookSource(const std::filesystem::path& source, const CookSettings& settings);

// One source file, cooked.
struct CookedFile {
        std::filesystem::path source;
        std::filesystem::path output;
        u64 source_bytes = 0;
        u64 output_bytes = 0;
};

// cookSource(), then writes `output` (writeKtx2: through a temporary and a rename). Any thread.
std::expected<CookedFile, std::string> cookFile(const std::filesystem::path& source, const std::filesystem::path& output, const CookSettings& settings);

// Where a source's cooked file goes, as the project names it (assets::AssetNames, the project
// file's assets.cooked): the variant is the colour space, srgb or linear, since one image can be
// cooked both ways (glTF asks for an image as colour in one material and as data in another).
// `source` is a name, or a file under the names' source root; nullopt for one outside it.
std::optional<std::filesystem::path> cookedPath(const assets::AssetNames& names, const std::filesystem::path& source, const CookSettings& settings);

// The source images under `root`, recursively, sorted, relative to it: the extensions the
// engine's image loader reads. Skips hidden directories (.git, .build, .cooked, ...). Stops
// after `limit` files, or early (with what it has) on a stop request.
std::vector<std::filesystem::path> listSourceImages(const std::filesystem::path& root, std::size_t limit = 100000, std::stop_token stop = {});

bool isSourceImage(const std::filesystem::path& path);

struct CookSummary {
        std::vector<CookedFile> cooked;
        // source (relative to root) and why it failed
        std::vector<std::pair<std::filesystem::path, std::string>> failed;
};

// Called once per finished file (cooked or failed), on a cooking thread, one call at a time:
// how many are done of how many in all.
using CookProgress = std::function<void(std::size_t done, std::size_t total)>;

// Cooks every source image under the names' source root to where cookedPath() puts it, `threads`
// at a time (0: one per hardware thread), all with `settings`. Always cooks: the incremental,
// per-texture cook is planCook() + cookPlan() (plan.hpp). One bad file fails alone; so does a
// source whose cooked name another already has (a flat pattern, "{stem}_{variant}.ktx2", and
// two "wood.png"s). A stop request (`stop`) lets the files already started finish and skips
// the rest.
CookSummary cookDirectory(const assets::AssetNames& names, const CookSettings& settings, unsigned threads = 0, const CookProgress& progress = {}, std::stop_token stop = {});

} // namespace cook
