#pragma once

// The incremental cook: what a project's cook: section (engine.idl's engine::Cook) says each
// source texture becomes, which of those files are out of date, and cooking only those. The
// packager's `cook` and the cooker's `--cook --project` run it. See docs/index.html#plan.

#include <libs/cook/cook.hpp>

#include <engine/assets/asset_names.hpp>
#include <idl/engine.hpp>

#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cook {

// Whether the asset name `name` ("textures/wood_nor.png") matches the glob `pattern`: `*` is any
// run of characters but `/`, `**` any run including `/` (and "**/" also matches no directory at
// all), `?` one character but `/`. Everything else matches itself.
bool matchName(std::string_view pattern, std::string_view name);

// The settings cook.textures gives the texture `name`: its defaults, then every rule that
// matches, in order. One per colour space: two for `color: both`. An error, naming the
// setting, for a combination that can't be cooked (BC5 or BC4 in sRGB).
std::expected<std::vector<CookSettings>, std::string> textureSettings(const engine::TextureCooking& textures, std::string_view name);

// One cooked file the project wants.
struct PlannedFile {
        std::filesystem::path name;   // the source's asset name: "textures/wood.png"
        std::filesystem::path source; // the source file
        std::filesystem::path output; // the cooked file (assets::AssetNames::cooked)
        CookSettings settings;
        // Why it needs cooking ("missing", "the source changed since it was cooked", "cooked
        // with format=BC7 ..., now format=BC5 ..."); empty when it's current.
        std::string reason;

        bool current() const { return reason.empty(); }
};

struct CookPlan {
        std::vector<PlannedFile> files; // sorted by name, then colour space
        // Sources that can't be cooked as configured (a bad combination, no cooked name, two
        // sources given one cooked name): the name, and why.
        std::vector<std::pair<std::filesystem::path, std::string>> failed;

        std::size_t stale() const;
};

// Every source image under the names' source root, with the settings `cook` gives it, and for
// each cooked file whether it's current: it exists, records these settings, this encoder's
// version and kCookVersion (cookMetadata), and its source is unchanged since
// (assets::cooked::checkSource). Reads only each cooked file's header and metadata.
CookPlan planCook(const assets::AssetNames& names, const engine::Cook& cook, std::stop_token stop = {});

// The same, with one `settings` for every source and every file marked to cook: what
// cookDirectory() cooks.
CookPlan planAll(const assets::AssetNames& names, const CookSettings& settings);

// Cooks the plan's files that aren't current, `threads` at a time (0: one per hardware thread).
// `progress` counts those. The plan's own failures are carried into the summary.
CookSummary cookPlan(const CookPlan& plan, unsigned threads = 0, const CookProgress& progress = {}, std::stop_token stop = {});

} // namespace cook
