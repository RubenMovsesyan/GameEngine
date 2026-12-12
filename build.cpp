#include "buildcpp/build.hpp"
#include "buildcpp/cuda.hpp"
#include "recipes/libraries.hpp"
#include "recipes/toolchain.hpp"
#include "src/engine/build_recipe.hpp"
#include "src/libs/cook/build_recipe.hpp"
#include "src/apps/cooker/build_recipe.hpp"
#include "src/apps/packager/build_recipe.hpp"
#include "templates/sandboxes/recipe.hpp"

#include <filesystem>

int main(int argc, char** argv) {
	initLog(4096);
	// GAMEENGINE_DEBUG=1: -O0. GAMEENGINE_SANITIZE=1: AddressSanitizer + UBSan, into .build-asan;
	// =thread: ThreadSanitizer, into .build-tsan. Separate directories, so switching rebuilds nothing.
	// The same as --debug / --sanitize address|thread on the command line, which win.
	gameengine::Toolchain toolchain = gameengine::Toolchain::fromArguments(argc, argv);
	// CUDA is optional (the engine's interop layer, the CUDA sandboxes). The Metal build has none.
	const bool metal = gameengine::GameEngine::metal;
	toolchain.cuda = metal ? std::nullopt : buildcpp::cuda::find();
	Build build(toolchain.buildDir(), "clang++", argc, argv);
	gameengine::Toolchain::defineArgs(build);
	build.parseArgs();

	// Every library under external/, once: the engine, the apps and the sandboxes take what they name.
	const gameengine::Libraries libraries = gameengine::libraries(build, ".", toolchain);
	auto engine = build.component<gameengine::GameEngine>({.root = ".", .options = {.toolchain = toolchain, .libraries = &libraries}});
	const std::filesystem::path bin = std::filesystem::absolute(build.buildDir() / "bin");

	// The engine's sandboxes (templates/sandboxes): a project using the engine as a game does.
	build.component<sandboxes::Sandboxes>({.root = ".", .options = {.engine = &engine, .libraries = &libraries, .cuda = toolchain.cuda, .bin_dir = bin / "sandboxes"}});

	// Applications (src/apps/<name>): each its own component, built on the engine's exports.
	auto cook = build.component<cook_lib::Cook>({.root = ".", .options = {.engine = &engine, .libraries = &libraries}});
	build.component<cooker::Cooker>({.root = ".", .options = {.engine = &engine, .cook = &cook, .libraries = &libraries, .bin_dir = bin / "apps"}});
	build.component<packager::Packager>({.root = ".", .options = {.engine = &engine, .cook = &cook, .libraries = &libraries, .bin_dir = bin / "apps"}});

	build.build();

	return 0;
}
