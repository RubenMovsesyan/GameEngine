#include "buildcpp/build.hpp"
#include "buildcpp/cuda.hpp"
#include "src/engine/build_recipe.hpp"
#include "src/apps/cooker/build_recipe.hpp"

#include <cstdlib>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

int main(int argc, char** argv) {
	initLog(4096);
	// GAMEENGINE_SANITIZE=1: AddressSanitizer + UBSan, into .build-asan. GAMEENGINE_SANITIZE=thread:
	// ThreadSanitizer, into .build-tsan. Separate directories, so switching rebuilds nothing.
	const char* sanitize_env = std::getenv("GAMEENGINE_SANITIZE");
	const bool tsan = sanitize_env != nullptr && std::string_view(sanitize_env) == "thread";
	const std::string sanitize = sanitize_env == nullptr ? "" : tsan ? "-fsanitize=thread" : "-fsanitize=address,undefined";
	const std::string build_dir = sanitize_env == nullptr ? ".build" : tsan ? ".build-tsan" : ".build-asan";
	Build build(build_dir, "clang++", argc, argv);

    // Interop is optional; sandbox kernels still use nvcc. The Metal build has no CUDA path.
    const bool metal = gameengine::GameEngine::metal;
    const auto toolkit = metal ? std::nullopt : buildcpp::cuda::find();
    const bool cuda = toolkit.has_value();
    const std::string cuda_dir = toolkit ? toolkit->root.string() : "";
    auto engine_build = build.component<gameengine::GameEngine>({.root = ".", .options = {.cuda = toolkit, .optimize = std::getenv("GAMEENGINE_DEBUG") == nullptr, .sanitize = sanitize}});
    BuildGroup& engine = engine_build.group;

	// Each CUDA sandbox's kernels: nvcc compiles them to PTX that the sandbox JIT-loads at
	// runtime with cuModuleLoad -- keeps nvcc out of the C++ link entirely. Output is
	// .build/cuda/<sandbox dir name>.ptx. Guarded like the shader task since a Command
	// Output is always considered stale.
	//   { .cu source, sandbox directory }
	const std::vector<std::pair<std::string, std::string>> cuda_kernels = {
	    {"src/engine/sandbox/cuda_points_test/integrate.cu", "src/engine/sandbox/cuda_points_test"},
	    {"src/engine/sandbox/galaxy_sim/nbody.cu", "src/engine/sandbox/galaxy_sim"},
	};
	std::map<std::string, Task*> cuda_ptx_task; // sandbox dir -> its nvcc task (absent if up to date)
	if (cuda) {
	    Command mkdir_cuda({"mkdir", "-p", ".build/cuda"}); // the sandboxes load PTX from here in every build
	    mkdir_cuda.exec();
	    for (const auto& [cuda_src, sandbox_dir] : cuda_kernels) {
	        const std::string cuda_ptx =
	            ".build/cuda/" + std::filesystem::path(sandbox_dir).filename().string() + ".ptx";
	        const bool stale = !std::filesystem::exists(cuda_ptx) ||
	                           std::filesystem::last_write_time(cuda_src) > std::filesystem::last_write_time(cuda_ptx);
	        if (stale) {
	            cuda_ptx_task[sandbox_dir] = &engine.addTask(Output(Command({cuda_dir + "/bin/nvcc", "--ptx", "-arch=sm_89",
	                                                                         "-O3", "-Iexternal/devtools", cuda_src, "-o",
	                                                                         cuda_ptx})));
	        }
	    }
	}

	// One binary per sandbox: the shared engine objects + that sandbox's own entry point.
	// Each entry file is named after its directory (not a shared "main.cpp") so the build
	// system's stem-keyed dependency map keeps the two binaries' objects separate.
	std::vector<std::string> sandbox_mains = {
	    "src/engine/sandbox/model_test/model_test.cpp",
	    "src/engine/sandbox/point_test/point_test.cpp",
	    "src/engine/sandbox/asset_test/asset_test.cpp",
	    "src/engine/sandbox/asset_stress/asset_stress.cpp",
	};
	if (!metal) {
	    sandbox_mains.push_back("src/engine/sandbox/recorder_test/recorder_test.cpp");
	    sandbox_mains.push_back("src/engine/sandbox/render_test/render_test.cpp"); // captures through Recorder
	}
	if (cuda) {
	    sandbox_mains.push_back("src/engine/sandbox/cuda_points_test/cuda_points_test.cpp");
	    sandbox_mains.push_back("src/engine/sandbox/galaxy_sim/galaxy_sim.cpp");
	}

	for (const auto& main_source : sandbox_mains) {
	    Task& main_object = engine.addTask(Output(Object(main_source)));
	    // .build/bin/engine/<sandbox>; the CUDA lookup below is keyed by the sandbox's source dir.
	    const std::filesystem::path sandbox_dir = std::filesystem::path(main_source).parent_path();
	    const std::filesystem::path binary_name = std::filesystem::path("engine") / sandbox_dir.filename();
	    // If this sandbox has a .cu, order its main compile after nvcc has produced the PTX
	    // (the runtime cuModuleLoad path is baked into the source).
	    if (auto it = cuda_ptx_task.find(sandbox_dir.string()); it != cuda_ptx_task.end() && it->second != nullptr) {
	        main_object.depends_on(*it->second);
	    }
	    Task& exe = engine.addTask(Output(Binary(std::filesystem::absolute(build.buildDir() / "bin" / binary_name))));
	    for (Task& object : engine_build.objects) {
	        exe.depends_on(object);
	    }
	    exe.depends_on(main_object);
	}

	// Applications (src/apps/<name>): each its own component, built on the engine's exports.
	build.component<cooker::Cooker>({.root = ".", .options = {.engine = &engine_build, .binary = std::filesystem::absolute(build.buildDir() / "bin" / "apps" / "cooker")}});

	build.build();

	return 0;
}
