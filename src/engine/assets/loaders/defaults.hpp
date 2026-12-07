#pragma once

#include <engine/assets/asset_library.hpp>

namespace assets::loaders {

// Image files, glTF, and the loading/error fallbacks. Call again after AssetLibrary::clear().
void registerDefaultLoaders(AssetLibrary& library);

} // namespace assets::loaders
