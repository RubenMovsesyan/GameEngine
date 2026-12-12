#pragma once

// The cook lib node: turning source assets into cooked ones, with no window -- the encoders,
// the KTX2 writer, cookSource/cookDirectory (AGENTS.md here). Shared by the cooker app and,
// later, the packager: an app never uses another app, so this is a lib.
// Include the engine's recipe (src/engine/build_recipe.hpp) and buildcpp before this one.
#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace cook_lib {
struct Cook {
        static constexpr std::string_view id = "cook";

        // What this node may use (tools/check_deps.py reads these two lists; keep them literal).
        static constexpr std::array<std::string_view, 1> nodes = {"engine"};
        static constexpr std::array<std::string_view, 3> externals = {"sokol", "devtools", "bc7enc_rdo"};

        struct Options {
                // The engine the lib builds on (build.component<GameEngine>).
                const gameengine::GameEngine::Exports* engine = nullptr;
                // Every library, registered once by the caller (gameengine::libraries()).
                const gameengine::Libraries* libraries = nullptr;
        };
        struct Exports {
                BuildGroup& group;
                // The lib's own objects, compiled once. A binary using it depends on each, and
                // links its libraries by naming Cook::externals in its Libraries::link() lists:
                //   libraries->link(binary, {GameEngine::externals, cook_lib::Cook::externals, externals});
                std::vector<std::reference_wrapper<Task>> objects;
                // What a group compiling against <libs/cook/...> needs: the lib's include view
                // and its externals' include paths. The engine's come from the engine's use().
                std::function<void(BuildGroup&)> use;
        };

        static Exports configure(Component& component, const Options& options) {
            const auto usage = [&component, libraries = options.libraries](BuildGroup& group) {
                group.addInclude(Include<Direct>(gameengine::nodeIncludeView(component, "libs/cook"))); // <libs/cook/...>
                libraries->use(group, externals);
            };
            BuildGroup& group = component.addGroup();
            options.engine->use(group);
            usage(group);

            const std::vector<std::string> sources = {
                "src/libs/cook/cook.cpp",
                "src/libs/cook/plan.cpp",
                "src/libs/cook/pack_writer.cpp",
                "src/libs/cook/encoder.cpp",
                "src/libs/cook/bc7enc_rdo_encoder.cpp",
                "src/libs/cook/ktx2_writer.cpp",
                "src/libs/cook/decode.cpp",
            }; // + bc7enc_rdo's BC7/BC4/BC5 encoders and decoders, a library (recipes/libraries/)
            std::vector<std::reference_wrapper<Task>> objects;
            for (const auto& source : sources) {
                objects.push_back(group.addTask(Output(Object(component.source(source)))));
            }
            return {group, std::move(objects), usage};
        }
};
static_assert(BuildRecipe<Cook>);
} // namespace cook_lib
