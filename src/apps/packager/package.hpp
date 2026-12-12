#pragma once

// `packager package`: the game laid out in package.output, ready to ship. See docs/index.html#package.

#include <engine/assets/asset_names.hpp>
#include <engine/config/project.hpp>

#include <filesystem>

namespace packager {

struct PackageOptions {
        std::filesystem::path game;   // the game's binary, copied in; empty: none
        std::filesystem::path output; // overrides package.output; empty: package.output
};

// The project's asset names (assets.source, assets.cooked). An unusable assets.cooked.name is
// reported to the project, and the default pattern used. Never opens the packs: a release
// profile's don't exist until `package` writes them.
assets::AssetNames assetNames(const config::Project& project);

// Packs the cooked tree and the other assets as package.packs says, into
// <output>/packs/<name>.pack; copies the game in; writes the project file, merged for this
// profile, with assets.mode packed. Run after the cook: a texture with no current cooked file
// fails it. Exit code: 0, 1 for a failure, 2 for a bad project.
int package(const config::ProjectOptions& options, const PackageOptions& package);

} // namespace packager
