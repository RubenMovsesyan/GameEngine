#pragma once

#include <common.h>

#include <functional>

namespace assets {

// Names an asset without owning it: 8 bytes, copyable, usable before the asset has loaded.
// Residency comes from a Scope (or AssetLibrary::load), never from holding a handle.
template <typename T>
struct AssetHandle {
        u32 index = 0;
        u32 generation = 0; // 0 = null

        explicit operator bool() const { return generation != 0; }
        bool operator==(const AssetHandle&) const = default;
};

} // namespace assets

template <typename T>
struct std::hash<assets::AssetHandle<T>> {
        usize operator()(const assets::AssetHandle<T>& h) const {
            return std::hash<u64>{}((static_cast<u64>(h.generation) << 32) | h.index);
        }
};
