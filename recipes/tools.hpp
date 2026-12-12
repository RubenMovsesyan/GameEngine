#pragma once

// A game's tools, for a game's own build.cpp (templates/game/build.cpp is one):
//
//   auto game = build.component<gameengine::Game>({...});
//   gameengine::tools(build, {.engine = &engine, .libraries = &libraries, .engine_root = engine_root, .game = &game});
//
// Builds the packager (src/apps/packager) from the engine's sources into .build/bin/tools/, with
// the game's generated schema code linked in, so it reads and checks the game's own sections.
// And names two targets that run it on the game's project file:
//
//   ./build cook [<profile>]           packager cook: cook what's missing or out of date
//   ./build check-config [<profile>]   packager check: every section of every profile (or one),
//                                      and what cook would do
//   ./build package [<profile>]        packager package: cook, then lay out package.output
//                                      (default profile: release) with the game in it
//
// Include buildcpp, the engine's recipe and game.hpp first.

#include "../src/libs/cook/build_recipe.hpp"
#include "../src/apps/packager/build_recipe.hpp"

#include <filesystem>
#include <stdexcept>
#include <string>

namespace gameengine {

struct ToolsOptions {
        const GameEngine::Exports* engine = nullptr;
        const Libraries* libraries = nullptr;
        std::filesystem::path engine_root;     // the engine's repo: external/GameEngine
        const Game::Exports* game = nullptr;   // its schemas and project file
        std::filesystem::path bin_dir = {};    // default: <build dir>/bin/tools
};

struct ToolsExports {
        Task& packager;
        std::filesystem::path packager_path;
};

inline ToolsExports tools(Build& build, const ToolsOptions& options) {
    if (options.engine == nullptr || options.libraries == nullptr || options.game == nullptr) {
        throw std::invalid_argument("gameengine::tools: engine, libraries and game are required");
    }
    if (options.game->project.empty()) {
        throw std::invalid_argument("gameengine::tools: the game has no project file (Game::Options::project)");
    }
    const std::filesystem::path bin_dir = options.bin_dir.empty() ? std::filesystem::absolute(options.game->binary_path.parent_path() / "tools") : options.bin_dir;
    auto cook = build.component<cook_lib::Cook>({.root = options.engine_root, .options = {.engine = options.engine, .libraries = options.libraries}});
    const auto packager = build.component<packager::Packager>({.root = options.engine_root, .options = {
        .engine = options.engine,
        .cook = &cook,
        .libraries = options.libraries,
        .schemas = options.game->schemas,
        .bin_dir = bin_dir,
    }});

    // Single-quoted: target commands go through the shell. `./build cook release`: the word
    // after the target is the profile.
    const auto quoted = [](const std::filesystem::path& path) { return "'" + path.string() + "'"; };
    const auto command = [&](const std::string& verb, const std::string& default_profile = {}) {
        Command run({quoted(packager.binary_path), verb, "--project", quoted(options.game->project)});
        const std::vector<std::string> words = build.targetArgs();
        const std::string profile = words.empty() ? default_profile : words.front();
        if (!profile.empty()) {
            run.push_back(std::string("--profile"));
            run.push_back(quoted(profile));
        }
        if (verb == "package") {
            run.push_back(std::string("--game"));
            run.push_back(quoted(options.game->binary_path));
        }
        return run;
    };
    build.target("cook", "cook the project's textures that are missing or out of date; [profile]").depends_on(packager.binary).run(command("cook"));
    build.target("check-config", "check every section of the project file, and list what cook would do; [profile]").depends_on(packager.binary).run(command("check"));
    build.target("package", "cook, then lay out the packaged game in package.output; [profile], default release")
        .depends_on(packager.binary)
        .depends_on(options.game->binary)
        .run(command("package", "release"));
    return {packager.binary, packager.binary_path};
}

} // namespace gameengine
