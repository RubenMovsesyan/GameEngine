#pragma once

// What an asset's name means on disk: the source file it names, and the name and place of each
// file cooked from it. One definition, shared by the engine (AssetLibrary resolves names with
// it) and the tools (the cooker writes cooked files where it says). Configured by the project
// file's assets: section (src/engine/config/schema/engine.idl):
//
//   assets:
//     source: assets                    # "textures/wood.png" is assets/textures/wood.png
//     cooked:
//       dir: .cooked                    # cooked files go here...
//       name: "{path}@{variant}.ktx2"   # ...named this: .cooked/textures/wood.png@srgb.ktx2
//
// See src/engine/docs/assets/asset_names.html.

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace engine {
struct Assets; // <idl/engine.hpp>
}

namespace assets {

class AssetNames {
    public:
        struct Layout {
                // What a relative name is relative to. Empty: the working directory.
                std::filesystem::path source_root;
                // Where cooked files go. The source root itself puts them next to their sources.
                std::filesystem::path cooked_root = ".cooked";
                // A cooked file's path under cooked_root, from its source's name. For the name
                // "textures/wood.png" cooked as srgb:
                //   {path} textures/wood.png   {dir} textures   {file} wood.png
                //   {stem} wood                {ext} png        {variant} srgb
                // Must contain {variant}: one source cooks to a file per variant. Empty parts
                // collapse ("{dir}/{file}" at the top level is "wood.png", not "/wood.png").
                std::string cooked_name = "{path}@{variant}.ktx2";
        };

        // The default layout: names relative to the working directory, cooked into .cooked/.
        AssetNames();
        // An error (the pattern's mistake, in words) if the layout's cooked_name is unusable.
        static std::expected<AssetNames, std::string> make(Layout layout);
        // The project file's assets: section; relative directories are relative to root, the
        // project file's directory. Both come out absolute.
        static std::expected<AssetNames, std::string> fromSection(const engine::Assets& section, const std::filesystem::path& root);

        const Layout& layout() const { return layout_; }

        // The file a name stands for: relative names under the source root; absolute ones as they
        // are. Not made canonical (AssetLibrary does that).
        std::filesystem::path source(const std::filesystem::path& name) const;
        // The name of a file under the source root ("textures/wood.png"); nullopt outside it.
        std::optional<std::filesystem::path> name(const std::filesystem::path& file) const;
        // Where the variant of the source called `name` is cooked to. A name that isn't under the
        // source root (an absolute path outside it, or one that climbs out with "..") has no
        // cooked file: nullopt.
        std::optional<std::filesystem::path> cooked(const std::filesystem::path& name, std::string_view variant) const;

    private:
        explicit AssetNames(Layout layout) : layout_(std::move(layout)) {}
        Layout layout_;
};

} // namespace assets
