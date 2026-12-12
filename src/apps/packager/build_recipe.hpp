#pragma once

// The packager node: the headless tool that cooks a project's assets (and, later, packs them).
// AGENTS.md here. Include the engine's recipe (src/engine/build_recipe.hpp), the cook lib's
// (src/libs/cook/build_recipe.hpp) and buildcpp before this one.
//
// Built twice over: by this repo's build.cpp, knowing the engine's sections only, and by a game's
// build (recipes/tools.hpp, gameengine::tools()) with the game's generated schema code linked in,
// so `packager check` reads and checks the game's own sections too (config::sections()).
#include <array>
#include <filesystem>
#include <string_view>
#include <vector>

namespace packager {
struct Packager {
        static constexpr std::string_view id = "packager";

        // What this node may use (tools/check_deps.py reads these two lists; keep them literal).
        static constexpr std::array<std::string_view, 2> nodes = {"engine", "libs/cook"};
        static constexpr std::array<std::string_view, 2> externals = {"sokol", "devtools"};

        struct Options {
                const gameengine::GameEngine::Exports* engine = nullptr;
                const cook_lib::Cook::Exports* cook = nullptr;
                const gameengine::Libraries* libraries = nullptr;
                // Objects generated from a game's own schemas (gameengine::Game::Exports::schemas):
                // linked in, each registers its sections. Empty in the engine's own build.
                std::vector<Task*> schemas = {};
                std::filesystem::path bin_dir; // where `packager` goes
        };
        struct Exports {
                BuildGroup& group;
                Task& binary;
                std::filesystem::path binary_path;
        };

        static Exports configure(Component& component, const Options& options) {
            BuildGroup& group = component.addGroup();
            options.engine->use(group);
            options.cook->use(group);
            group.addInclude(Include<Direct>(gameengine::nodeIncludeView(component, "apps/packager"))); // <apps/packager/...>
            options.libraries->use(group, externals);

            const std::vector<std::string> sources = {
                "src/apps/packager/packager_main.cpp",
                "src/apps/packager/package.cpp",
            };
            std::filesystem::create_directories(options.bin_dir);
            const std::filesystem::path binary_path = options.bin_dir / "packager";
            Task& binary = group.addTask(Output(Binary(binary_path)));
            for (const auto& source : sources) {
                binary.depends_on(group.addTask(Output(Object(component.source(source)))));
            }
            for (Task* object : options.schemas) {
                binary.depends_on(*object);
            }
            for (Task& object : options.cook->objects) {
                binary.depends_on(object);
            }
            for (Task& object : options.engine->objects) {
                binary.depends_on(object);
            }
            options.libraries->link(binary, {gameengine::GameEngine::externals, cook_lib::Cook::externals, externals});
            return {group, binary, binary_path};
        }
};
static_assert(BuildRecipe<Packager>);
} // namespace packager
