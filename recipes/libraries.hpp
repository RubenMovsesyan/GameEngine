#pragma once

// Every third-party library under external/, registered once per build. Any build -- this
// repo's build.cpp, or a game's with the engine at external/GameEngine -- calls libraries()
// first, then hands the result to the engine's recipe (and the apps', and its own code).
// A node recipe asks for what its literal `externals` list names: use() adds the include
// directories, link() adds the compiled libraries' objects, each library once.
//
// Include the caller's buildcpp/build.hpp before this recipe.

#include "library.hpp"
#include "libraries/bc7enc_rdo.hpp"
#include "libraries/imgui.hpp"
#include "libraries/rapidyaml.hpp"

#include <filesystem>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace gameengine {

class Libraries {
    public:
        std::vector<Library> all;

        // The library that provides include directory `external` (a node's `externals` entry).
        const Library& forExternal(std::string_view external) const {
            for (const Library& library : all) {
                if (std::ranges::find(library.externals, external) != library.externals.end()) {
                    return library;
                }
            }
            throw std::invalid_argument("no library provides external/" + std::string(external) + " (recipes/libraries.hpp)");
        }

        // The include directories of every library `externals` names, each library once.
        void use(BuildGroup& group, std::span<const std::string_view> externals) const {
            std::unordered_set<std::string> done;
            for (std::string_view external : externals) {
                const Library& library = forExternal(external);
                if (done.insert(library.name).second) {
                    library.use(group);
                }
            }
        }

        // Links the compiled libraries the lists name into `binary`, each library once however
        // many lists name it (the engine's and an app's both name imgui).
        void link(Task& binary, std::initializer_list<std::span<const std::string_view>> uses) const {
            std::unordered_set<std::string> done;
            for (std::span<const std::string_view> externals : uses) {
                for (std::string_view external : externals) {
                    const Library& library = forExternal(external);
                    if (!done.insert(library.name).second) {
                        continue;
                    }
                    for (Task& object : library.objects) {
                        binary.depends_on(object);
                    }
                }
            }
        }
};

// Registers every library: the compiled ones as components (built with `toolchain`), the
// header-only ones as include directories. `root` is the engine's root ("." here,
// "external/GameEngine" in a game). Call it once per build: buildcpp refuses a component
// registered twice.
inline Libraries libraries(Build& build, const std::filesystem::path& root, const Toolchain& toolchain) {
    Libraries libs;
    libs.all.push_back(build.component<CompiledLibrary<"imgui">>({.root = root, .options = {toolchain, lib::imgui()}}));
    libs.all.push_back(build.component<CompiledLibrary<"rapidyaml">>({.root = root, .options = {toolchain, lib::rapidyaml()}}));
    libs.all.push_back(build.component<CompiledLibrary<"bc7enc_rdo">>({.root = root, .options = {toolchain, lib::bc7encRdo()}}));

    // Header-only. sokol, cgltf, stb and VMA are implemented inside the engine's own sources
    // (SOKOL_IMPL, CGLTF_IMPLEMENTATION, STB_IMAGE_IMPLEMENTATION, VMA_IMPLEMENTATION).
    const std::vector<LibrarySpec> header_only = {
        {.name = "sokol", .externals = {"sokol", "sokol/util"}, .sources = {}},
        {.name = "devtools", .externals = {"devtools"}, .sources = {}},
        {.name = "eigen", .externals = {"Eigen"}, .sources = {}},
        {.name = "cgltf", .externals = {"cgltf"}, .sources = {}},
        {.name = "stb", .externals = {"stb"}, .sources = {}},
        {.name = "vma", .externals = {"VulkanMemoryAllocator/include"}, .sources = {}},
    };
    for (const LibrarySpec& spec : header_only) {
        libs.all.push_back(headerOnlyLibrary(root, spec));
    }
    return libs;
}

} // namespace gameengine
