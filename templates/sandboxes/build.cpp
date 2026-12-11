// The sandboxes on their own, the way a game builds against the engine: from this directory,
//
//   clang++ -std=c++23 build.cpp -o build   # once
//   ./build [--engine <dir>] [--debug] [--sanitize address|thread]
//
// into this directory's .build/ (binaries in .build/bin/sandboxes/). --engine is the engine's
// root, ../.. by default (this repo); a game has it at external/GameEngine. The #includes
// below spell the same root, so they change with it. The repo root's ./build builds the
// sandboxes too, sharing its engine objects: that's what ./run and ./check use.
#include "../../buildcpp/build.hpp"
#include "../../buildcpp/cuda.hpp"
#include "../../recipes/libraries.hpp"
#include "../../recipes/toolchain.hpp"
#include "../../src/engine/build_recipe.hpp"
#include "recipe.hpp"

#include <filesystem>
#include <string>

int main(int argc, char** argv) {
    initLog(4096);
    gameengine::Toolchain toolchain = gameengine::Toolchain::fromArguments(argc, argv);
    toolchain.cuda = gameengine::GameEngine::metal ? std::nullopt : buildcpp::cuda::find();
    Build build(toolchain.buildDir(), "clang++", argc, argv);
    gameengine::Toolchain::defineArgs(build);
    build.defineArg<std::string>("engine");
    build.parseArgs();
    const std::filesystem::path root = build.arg<std::string>("engine").value_or("../..");

    const gameengine::Libraries libraries = gameengine::libraries(build, root, toolchain);
    auto engine = build.component<gameengine::GameEngine>({.root = root, .options = {.toolchain = toolchain, .libraries = &libraries}});
    build.component<sandboxes::Sandboxes>({
        .root = root,
        .options = {.engine = &engine, .libraries = &libraries, .cuda = toolchain.cuda, .bin_dir = std::filesystem::absolute(build.buildDir() / "bin" / "sandboxes")},
    });
    build.build();
    return 0;
}
