#pragma once

// The cooker node: an application that turns source assets into cooked ones (AGENTS.md here).
// Include the engine's recipe (src/engine/build_recipe.hpp) and buildcpp before this one.
#include <array>
#include <filesystem>
#include <string_view>
#include <vector>

namespace cooker {
struct Cooker {
        static constexpr std::string_view id = "cooker";

        // What this node may use (tools/check_deps.py reads these two lists; keep them literal).
        static constexpr std::array<std::string_view, 1> nodes = {"engine"};
        static constexpr std::array<std::string_view, 3> externals = {"sokol", "imgui", "devtools"};

        struct Options {
                // The engine this app builds on: its use() and objects (build.component<GameEngine>).
                const gameengine::GameEngine::Exports* engine = nullptr;
                // Where the binary goes: <build dir>/bin/apps/cooker.
                std::filesystem::path binary;
        };
        struct Exports {
                BuildGroup& group;
                Task& binary;
        };

        static Exports configure(Component& component, const Options& options) {
            BuildGroup& group = component.addGroup();
            options.engine->use(group); // <engine/...>, the engine's externals, defines, links
            group.addInclude(Include<Direct>(gameengine::nodeIncludeView(component, "apps/cooker"))); // <apps/cooker/...>

            const std::vector<std::string> sources = {
                "src/apps/cooker/cooker_main.cpp",
                "src/apps/cooker/cooker.cpp",
                "src/apps/cooker/gui/asset_browser.cpp",
                "src/apps/cooker/gui/preview_panel.cpp",
                "src/apps/cooker/gui/settings_panel.cpp",
                "src/apps/cooker/gui/log_panel.cpp",
                "src/apps/cooker/preview/preview_renderer.cpp",
            };
            Task& binary = group.addTask(Output(Binary(options.binary)));
            for (const auto& source : sources) {
                binary.depends_on(group.addTask(Output(Object(component.source(source)))));
            }
            for (Task& object : options.engine->objects) {
                binary.depends_on(object);
            }
            return {group, binary};
        }
};
static_assert(BuildRecipe<Cooker>);
} // namespace cooker
