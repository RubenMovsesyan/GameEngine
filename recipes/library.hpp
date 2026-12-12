#pragma once

// One third-party library under external/, as a build sees it: the include directories code
// using it needs, plus, for a compiled library, its object files. A compiled library is a
// buildcpp component of its own (built once, under <build>/<name>/, with the build's
// Toolchain), and every node or game that uses it links the same objects.
//
// Include the caller's buildcpp/build.hpp before this recipe.

#include "toolchain.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace gameengine {

// What a library is, before it's registered. Paths are relative to the engine's root.
struct LibrarySpec {
        std::string name;
        // Include directories under external/, spelled as node recipes list them in their
        // `externals` (tools/check_deps.py reads those): "imgui", "sokol/util", ...
        std::vector<std::string> externals;
        // Sources to compile, relative to the engine root. Empty: header-only (whatever
        // implementation it has is compiled by the code using it, e.g. SOKOL_IMPL in the engine).
        std::vector<std::string> sources;
};

struct Library {
        std::string name;
        std::vector<std::string> externals;
        std::vector<std::filesystem::path> includes; // as the compiler sees them
        std::vector<std::reference_wrapper<Task>> objects;

        void use(BuildGroup& group) const {
            for (const std::filesystem::path& include : includes) {
                group.addInclude(Include<Direct>(include));
            }
        }
};

// A string usable as a template argument, so each compiled library gets its own recipe type
// (buildcpp keys components by the recipe's id).
template <std::size_t N>
struct FixedString {
        char data[N]{};
        constexpr FixedString(const char (&text)[N]) { std::copy_n(text, N, data); }
        constexpr std::string_view view() const { return {data, N - 1}; }
};

// The buildcpp recipe for a compiled library: `build.component<CompiledLibrary<"imgui">>(...)`.
template <FixedString Id>
struct CompiledLibrary {
        static constexpr std::string_view id = Id.view();

        struct Options {
                Toolchain toolchain;
                LibrarySpec spec;
        };
        using Exports = Library;

        static Exports configure(Component& component, const Options& options) {
            BuildGroup& group = component.addGroup();
            options.toolchain.apply(group);
            Library library{.name = options.spec.name, .externals = options.spec.externals, .includes = {}, .objects = {}};
            for (const std::string& external : options.spec.externals) {
                library.includes.push_back(component.source(std::filesystem::path("external") / external));
            }
            library.use(group);
            for (const std::string& source : options.spec.sources) {
                library.objects.push_back(group.addTask(Output(Object(component.source(source)))));
            }
            return library;
        }
};

// A header-only library needs no component: only its include directories.
inline Library headerOnlyLibrary(const std::filesystem::path& root, const LibrarySpec& spec) {
    Library library{.name = spec.name, .externals = spec.externals, .includes = {}, .objects = {}};
    for (const std::string& external : spec.externals) {
        // Relative to where the build runs, as Component::source() spells paths.
        library.includes.push_back(std::filesystem::relative(std::filesystem::absolute(root) / "external" / external, std::filesystem::current_path()));
    }
    return library;
}

} // namespace gameengine
