#pragma once

// The engine's sandboxes: test and demo executables that use the engine the way a game does
// (AGENTS.md here). A project, not part of the engine node: it reaches the engine only through
// <engine/...> and the engine recipe's Exports, plus the testing lib.
//
// Built from the repo root's build.cpp (sharing the engine's objects), or on its own with
// templates/sandboxes/build.cpp. Include buildcpp (build.hpp, cuda.hpp) and the engine's recipe
// before this one.
#include "../../recipes/idl.hpp"

#include <array>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sandboxes {
struct Sandboxes {
        static constexpr std::string_view id = "sandboxes";

        // What this project may use (tools/check_deps.py reads these two lists; keep them literal).
        static constexpr std::array<std::string_view, 2> nodes = {"engine", "libs/testing"};
        static constexpr std::array<std::string_view, 5> externals = {"sokol", "sokol/util", "imgui", "devtools", "stb"}; // sokol/util: texture_test's ImGui images

        struct Options {
                // The engine (build.component<GameEngine>) and every library (gameengine::libraries()).
                const gameengine::GameEngine::Exports* engine = nullptr;
                const gameengine::Libraries* libraries = nullptr;
                // The CUDA toolkit, if any: the CUDA sandboxes are only built with one.
                std::optional<buildcpp::cuda::Toolkit> cuda;
                // Where the binaries go: <bin_dir>/<sandbox>, with a CUDA sandbox's PTX next to it.
                std::filesystem::path bin_dir;
        };
        struct Exports {
                BuildGroup& group;
        };

        static Exports configure(Component& component, const Options& options) {
            BuildGroup& group = component.addGroup();
            options.engine->use(group); // <engine/...>, the engine's externals, defines, links
            options.libraries->use(group, externals);
            group.addInclude(Include<Direct>(gameengine::nodeIncludeView(component, "libs/testing"))); // <libs/testing/...>
            // The project file every sandbox reads at startup (app::Context::project()), baked in
            // as a full path so ./run works from anywhere. Single-quoted: buildcpp's commands go
            // through the shell.
            group.addCompileFlag("'-DGAMEENGINE_PROJECT=\"" +
                                 std::filesystem::absolute(component.source("templates/sandboxes/sandbox.yaml")).lexically_normal().string() + "\"'");

            // One binary per sandbox: the engine + that sandbox's own entry point. Each entry
            // file is named after its directory (not a shared "main.cpp"): buildcpp's
            // dependency map is keyed by file stem.
            std::vector<std::string> names = {"model_test", "point_test", "asset_test", "asset_stress", "config_test", "texture_test", "texture_load"};
            if (!gameengine::GameEngine::metal) {
                names.insert(names.end(), {"recorder_test", "render_test"}); // render_test captures through Recorder
            }
            // Each CUDA sandbox's kernels: nvcc compiles them to PTX, which the sandbox
            // JIT-loads at run time from next to its executable (cuModuleLoad), keeping nvcc out
            // of the C++ link. { sandbox, its .cu }
            const std::vector<std::pair<std::string, std::string>> cuda_sandboxes = {
                {"cuda_points_test", "integrate.cu"},
                {"galaxy_sim", "nbody.cu"},
            };
            if (options.cuda) {
                for (const auto& [name, kernel] : cuda_sandboxes) {
                    names.push_back(name);
                }
            }

            // Config schemas (tools/idl): C++ generated from each .idl, its object linked into
            // the sandbox the schema belongs to. { sandbox, its .idl }
            const std::vector<std::pair<std::string, std::string>> schemas = {
                {"config_test", "config_test.idl"},
            };
            std::map<std::string, Task*> schema_objects;
            for (const auto& [name, schema] : schemas) {
                const auto outputs = gameengine::idl(component, group, {
                    .engine = component.source("."),
                    .schemas = {component.source(std::filesystem::path("templates/sandboxes") / name / schema)},
                });
                schema_objects[name] = outputs.objects.front();
            }

            std::filesystem::create_directories(options.bin_dir);
            for (const std::string& name : names) {
                const std::filesystem::path dir = std::filesystem::path("templates/sandboxes") / name;
                Task& main_object = group.addTask(Output(Object(component.source(dir / (name + ".cpp")))));
                if (options.cuda) {
                    for (const auto& [cuda_name, kernel] : cuda_sandboxes) {
                        if (cuda_name != name) {
                            continue;
                        }
                        // A Command Output always counts as stale, so only add it when the PTX is
                        // missing or older than its source.
                        const std::filesystem::path source = component.source(dir / kernel);
                        const std::filesystem::path ptx = options.bin_dir / (name + ".ptx");
                        if (!std::filesystem::exists(ptx) || std::filesystem::last_write_time(source) > std::filesystem::last_write_time(ptx)) {
                            main_object.depends_on(group.addTask(Output(Command({
                                options.cuda->root.string() + "/bin/nvcc", "--ptx", "-arch=sm_89", "-O3",
                                "-I" + component.source("external/devtools").string(), source.string(), "-o", ptx.string(),
                            }))));
                        }
                    }
                }
                Task& binary = group.addTask(Output(Binary(options.bin_dir / name)));
                options.engine->link(binary);
                binary.depends_on(main_object);
                if (const auto it = schema_objects.find(name); it != schema_objects.end()) {
                    binary.depends_on(*it->second);
                }
            }
            return {group};
        }
};
static_assert(BuildRecipe<Sandboxes>);
} // namespace sandboxes
