#pragma once

// Where the engine is, for this game's build.cpp: the one file to change when the engine moves.
// Here, in the engine's own repo, the template sits two levels below the engine's root. A game
// of its own has the engine at external/GameEngine (a clone or a submodule): replace "../../"
// below with "external/GameEngine/", and kEngineRoot with "external/GameEngine".
#include "../../buildcpp/build.hpp"
#include "../../buildcpp/cuda.hpp"
#include "../../recipes/libraries.hpp"
#include "../../recipes/toolchain.hpp"
#include "../../src/engine/build_recipe.hpp"
#include "../../recipes/game.hpp" // after the engine's recipe, which it builds on
#include "../../recipes/tools.hpp" // the packager, with the game's schemas: ./build cook, ./build check-config

namespace game_build {
// The engine's root, as the #includes above spell it (./build --engine <dir> overrides it).
inline constexpr const char* kEngineRoot = "../..";
} // namespace game_build
