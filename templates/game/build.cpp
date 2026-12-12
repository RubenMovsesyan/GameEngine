// The game's build, run from the game's root:
//
//   clang++ -std=c++23 build.cpp -o build   # once; ./build rebuilds itself after that
//   ./build [--debug] [--sanitize address|thread] [--engine <dir>]
//   ./build cook [<profile>]            cook the textures that are missing or out of date
//   ./build check-config [<profile>]    check project.yaml, every profile; list what cook would do
//   ./build help                        the targets
//
// Output goes to .build/ (the game in .build/bin/game, the packager in .build/bin/tools/). The engine's location is in engine.hpp.
#include "engine.hpp"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>

// What the game's own code may use: the engine, and these external/ libraries (beyond what the
// engine brings). In the engine's repo, tools/check_deps.py reads these two lists; keep them literal.
static constexpr std::array<std::string_view, 1> nodes = {"engine"};
static constexpr std::array<std::string_view, 1> externals = {"devtools"};

int main(int argc, char** argv) {
    initLog(4096);
    gameengine::Toolchain toolchain = gameengine::Toolchain::fromArguments(argc, argv);
    toolchain.cuda = gameengine::GameEngine::metal ? std::nullopt : buildcpp::cuda::find();
    Build build(toolchain.buildDir(), "clang++", argc, argv);
    gameengine::Toolchain::defineArgs(build);
    build.defineArg<std::string>("engine");
    build.parseArgs();
    const std::filesystem::path engine_root = build.arg<std::string>("engine").value_or(game_build::kEngineRoot);

    // Every library the engine knows, registered once; then the engine, then the game on it.
    const gameengine::Libraries libraries = gameengine::libraries(build, engine_root, toolchain);
    auto engine = build.component<gameengine::GameEngine>({.root = engine_root, .options = {.toolchain = toolchain, .libraries = &libraries}});
    const auto game = build.component<gameengine::Game>({.root = ".", .options = {
        .engine = &engine,
        .libraries = &libraries,
        .engine_root = engine_root,
        .name = "game",
        .sources = {"src/main.cpp"},
        .project = "project.yaml",         // baked in: the game finds it from anywhere
        .schemas = {"schema/game.idl"},    // the game's own sections, beside the engine's
        .externals = {externals.begin(), externals.end()},
    }});
    // The packager, built with the game's schemas, and the targets that run it: ./build cook,
    // ./build check-config (each takes a profile: ./build cook release).
    gameengine::tools(build, {.engine = &engine, .libraries = &libraries, .engine_root = engine_root, .game = &game});

    build.build();
    return 0;
}
