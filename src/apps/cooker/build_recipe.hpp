#pragma once

// The cooker node: an application that turns source assets into cooked ones (AGENTS.md here).
// Include the engine's recipe (src/engine/build_recipe.hpp), the cook lib's
// (src/libs/cook/build_recipe.hpp) and buildcpp before this one.
#include <array>
#include <filesystem>
#include <string_view>
#include <vector>

namespace cooker {
struct Cooker {
        static constexpr std::string_view id = "cooker";

        // What this node may use (tools/check_deps.py reads these two lists; keep them literal).
        static constexpr std::array<std::string_view, 3> nodes = {"engine", "libs/cook", "libs/testing"}; // libs/testing: cooker_test only
        static constexpr std::array<std::string_view, 4> externals = {"sokol", "sokol/util", "imgui", "devtools"};

        struct Options {
                // The engine this app builds on: its use() and link() (build.component<GameEngine>).
                const gameengine::GameEngine::Exports* engine = nullptr;
                // The cook lib: what the window and --cook run (build.component<cook_lib::Cook>).
                const cook_lib::Cook::Exports* cook = nullptr;
                // Every library, registered once by the caller (gameengine::libraries()).
                const gameengine::Libraries* libraries = nullptr;
                // Where the binaries go (<build dir>/bin/apps): cooker and cooker_test.
                std::filesystem::path bin_dir;
        };
        struct Exports {
                BuildGroup& group;
                Task& binary;
                Task& test;
        };

        static Exports configure(Component& component, const Options& options) {
            BuildGroup& group = component.addGroup();
            options.engine->use(group); // <engine/...>, the engine's externals, defines, links
            options.cook->use(group);   // <libs/cook/...>, bc7enc_rdo
            group.addInclude(Include<Direct>(gameengine::nodeIncludeView(component, "apps/cooker"))); // <apps/cooker/...>
            group.addInclude(Include<Direct>(gameengine::nodeIncludeView(component, "libs/testing"))); // <libs/testing/...>, for cooker_test

            // Our own externals' include paths (the engine's come with use()).
            options.libraries->use(group, externals);

            // The window.
            const std::vector<std::string> app_sources = {
                "src/apps/cooker/cooker_main.cpp",
                "src/apps/cooker/cooker.cpp",
                "src/apps/cooker/gui/asset_browser.cpp",
                "src/apps/cooker/gui/preview_panel.cpp",
                "src/apps/cooker/gui/settings_panel.cpp",
                "src/apps/cooker/gui/log_panel.cpp",
                "src/apps/cooker/gui/folder_picker.cpp",
                "src/apps/cooker/preview/preview_renderer.cpp",
            };
            // Headless checks of libs/cook (./check): round trips through the decoders, the KTX2 layout.
            const std::vector<std::string> test_sources = {
                "src/apps/cooker/tests/cooker_test.cpp",
            };

            const auto link = [&](const std::string& name, const std::vector<std::string>& sources) -> Task& {
                Task& binary = group.addTask(Output(Binary(options.bin_dir / name)));
                for (const auto& source : sources) {
                    binary.depends_on(group.addTask(Output(Object(component.source(source)))));
                }
                for (Task& object : options.cook->objects) {
                    binary.depends_on(object);
                }
                for (Task& object : options.engine->objects) {
                    binary.depends_on(object);
                }
                // The engine's libraries, the cook lib's and ours, each once (several name imgui, sokol).
                options.libraries->link(binary, {gameengine::GameEngine::externals, cook_lib::Cook::externals, externals});
                return binary;
            };
            Task& binary = link("cooker", app_sources);
            Task& test = link("cooker_test", test_sources);
            return {group, binary, test};
        }
};
static_assert(BuildRecipe<Cooker>);
} // namespace cooker
