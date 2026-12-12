#pragma once

// A game built on the engine, for a game's own build.cpp (templates/game/build.cpp is one):
//
//   auto game = build.component<gameengine::Game>({.root = ".", .options = {
//       .engine = &engine, .libraries = &libraries, .engine_root = "external/GameEngine",
//       .name = "my_game", .sources = {"src/main.cpp"},
//       .project = "project.yaml", .schemas = {"schema/game.idl"},
//   }});
//
// One binary, .build/bin/<name>: the game's sources, the engine, and C++ generated from the
// game's own schemas (if any; <idl/<stem>.hpp>). The project file's full path is baked in
// (-DGAMEENGINE_PROJECT), so the game finds it from any directory (app::Context::project()).
// The game's src/ is on the include path. Paths in Options are relative to the component's
// root, the game's repo. Include buildcpp and the engine's recipe first.

#include "idl.hpp"

#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace gameengine {

struct Game {
        static constexpr std::string_view id = "game";

        struct Options {
                const GameEngine::Exports* engine = nullptr;
                const Libraries* libraries = nullptr;
                std::filesystem::path engine_root;           // where tools/idl/ is: external/GameEngine
                std::string name;                            // the binary's name
                std::vector<std::filesystem::path> sources;  // the game's .cpp files
                std::filesystem::path project;               // the project file; empty: none baked in
                std::vector<std::filesystem::path> schemas;  // the game's own .idl sections (optional)
                std::vector<std::string_view> externals = {}; // external/ libraries the game's own code includes
                std::filesystem::path bin_dir = {};          // default: <build dir>/bin
        };

        struct Exports {
                BuildGroup& group;
                Task& binary;
                std::filesystem::path binary_path;
                std::vector<Task*> schemas;   // the objects generated from options.schemas: the tools link them too
                std::filesystem::path project; // the project file, absolute; empty: none
        };

        static Exports configure(Component& component, const Options& options) {
            if (options.engine == nullptr || options.libraries == nullptr || options.name.empty()) {
                throw std::invalid_argument("gameengine::Game: engine, libraries and name are required");
            }
            BuildGroup& group = component.addGroup();
            options.engine->use(group); // <engine/...>, <idl/engine.hpp>, the engine's externals and links
            options.libraries->use(group, options.externals);
            group.addInclude(Include<Direct>(component.source("src")));
            std::filesystem::path project;
            if (!options.project.empty()) {
                // Single-quoted: buildcpp's commands go through the shell.
                project = std::filesystem::absolute(component.source(options.project)).lexically_normal();
                group.addCompileFlag("'-DGAMEENGINE_PROJECT=\"" + project.string() + "\"'");
            }

            std::vector<std::filesystem::path> schemas;
            for (const std::filesystem::path& schema : options.schemas) {
                schemas.push_back(component.source(schema));
            }
            const IdlOutputs generated = idl(component, group, {.engine = options.engine_root, .schemas = schemas});

            const std::filesystem::path bin_dir = options.bin_dir.empty() ? std::filesystem::absolute(component.buildDir().parent_path() / "bin") : options.bin_dir;
            std::filesystem::create_directories(bin_dir);
            const std::filesystem::path binary_path = bin_dir / options.name;
            Task& binary = group.addTask(Output(Binary(binary_path)));
            for (const std::filesystem::path& source : options.sources) {
                binary.depends_on(group.addTask(Output(Object(component.source(source)))));
            }
            for (Task* object : generated.objects) {
                binary.depends_on(*object);
            }
            // The engine's objects, and each library once: the engine's and the game's lists may share some.
            for (Task& object : options.engine->objects) {
                binary.depends_on(object);
            }
            options.libraries->link(binary, {GameEngine::externals, options.externals});
            return {group, binary, binary_path, generated.objects, project};
        }
};

} // namespace gameengine
