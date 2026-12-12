#pragma once

// Include the caller's buildcpp/build.hpp and buildcpp/cuda.hpp before this recipe. A recipe
// must not pull in its own nested copy of buildcpp. The caller registers the libraries first
// (gameengine::libraries(), recipes/libraries.hpp) and passes them in Options.
#include "../../recipes/idl.hpp"
#include "../../recipes/libraries.hpp"

#include <array>
#include <cstdlib>
#include <functional>
#include <string_view>
#include <vector>

namespace gameengine {

// A node's include view: <build>/views/<node>/<node> -> <source>/src/<node>, one symlink. A group
// that adds the view's root to its include path can write #include <node/...> and nothing else
// under src/ -- that is how a node only sees itself and the nodes it declares (AGENTS.md, "The
// dependency rule"). Returns the root to add.
inline std::filesystem::path nodeIncludeView(const Component& component, std::string_view node) {
    const std::filesystem::path root = component.buildDir() / "views" / node;
    const std::filesystem::path link = root / node;
    const std::filesystem::path target = std::filesystem::absolute(component.sourceRoot() / "src" / node);
    std::error_code error;
    if (!std::filesystem::is_symlink(link, error) || std::filesystem::read_symlink(link, error) != target) {
        std::filesystem::create_directories(link.parent_path());
        std::filesystem::remove(link, error);
        std::filesystem::create_directory_symlink(target, link);
    }
    return root;
}

struct GameEngine {
        static constexpr std::string_view id = "gameengine";

        // What this node may use (tools/check_deps.py reads these two lists; keep them literal).
        // nodes: other src/ nodes -- none, the engine depends on no node. externals: include
        // directories under external/ that engine code may #include from; each is provided by
        // a library in recipes/libraries.hpp, which gives the include path (and, for imgui,
        // the objects to link).
        static constexpr std::array<std::string_view, 0> nodes = {};
        static constexpr std::array<std::string_view, 10> externals = {
            "sokol", "sokol/util", "imgui", "devtools", "Eigen", "cgltf", "stb",
            "VulkanMemoryAllocator/include", // gpu::ResourceAllocator; Vulkan builds only
            "rapidyaml/src", "rapidyaml/ext/c4core.src", // config::Document (YAML)
        };

        // Backend per platform: Metal on macOS, Vulkan on Linux. src/engine/gpu/sokol.cpp turns the
        // GAMEENGINE_METAL define into SOKOL_METAL (Vulkan otherwise); Vulkan-only engine code
        // (the CUDA interop layer, BufferReadback) is left out of the Metal build entirely.
#if defined(__APPLE__)
        static constexpr bool metal = true;
#else
        static constexpr bool metal = false;
#endif

        struct Options {
                // Optimization, sanitizers, CUDA: the same for every component in the build.
                // optimize = false (-O0) also turns the Vulkan validation layer on by default
                // (app::Context::Config::vulkan_validation).
                Toolchain toolchain;
                // Every library, registered once by the caller (gameengine::libraries()). Must
                // outlive the build.
                const Libraries* libraries = nullptr;
        };
        struct Exports {
                BuildGroup& group;
                // The engine's own objects, without its libraries' (link() adds both).
                std::vector<std::reference_wrapper<Task>> objects;
                // Gives another group what code using the engine needs: the engine's include view
                // (<engine/...>), its externals' include paths, its defines and flags, and its
                // links. A node that depends on the engine calls this on its own group.
                std::function<void(BuildGroup&)> use;
                // Links the engine into a binary: `objects`, plus the compiled libraries the
                // engine uses (imgui). A node with libraries of its own links those with
                // Libraries::link(binary, {GameEngine::externals, Node::externals}) instead of
                // its own list alone, so a library both name is linked once.
                std::function<void(Task&)> link;
        };

        // Everything a group compiling or linking against engine headers needs (Exports::use).
        static void usage(BuildGroup& group, const Component& component, const Options& options) {
            options.toolchain.apply(group);
            if (!options.toolchain.optimize) {
                group.addCompileFlag("-DGAMEENGINE_VK_VALIDATION_DEFAULT");
            }

            group.addInclude(Include<Direct>(nodeIncludeView(component, "engine"))); // <engine/...>
            group.addInclude(Include<Direct>(component.buildDir() / "idl")); // <idl/engine.hpp>, generated from engine.idl
            options.libraries->use(group, externals);
            group.addLink(Link<Dependency>("pthread"));

#if defined(__APPLE__)
            group.addCompileFlag("-DGAMEENGINE_METAL");
            // Only sokol_metal.mm is Objective-C++; clang ignores ARC for the C++ TUs.
            group.addCompileFlag("-fobjc-arc");
            group.addLink(Link<Framework>("Metal"));
            group.addLink(Link<Framework>("MetalKit"));
            group.addLink(Link<Framework>("QuartzCore"));
            group.addLink(Link<Framework>("Cocoa"));
#else
            group.addLink(Link<Dependency>("vulkan"));
            // sokol_app on Linux: X11 windowing plus dlopen for the Vulkan loader.
            group.addLink(Link<Dependency>("X11"));
            group.addLink(Link<Dependency>("Xi"));
            group.addLink(Link<Dependency>("Xcursor"));
            group.addLink(Link<Dependency>("dl"));
            group.addLink(Link<Dependency>("m"));
#endif
            if (!metal && options.toolchain.cuda) {
                group.addCompileFlag("-DGAMEENGINE_CUDA");
                options.toolchain.cuda->configureDriver(group);
            }
        }

        static Exports configure(Component& component, const Options& options) {
            if (options.libraries == nullptr) {
                throw std::invalid_argument("gameengine: Options::libraries is required (gameengine::libraries(), recipes/libraries.hpp)");
            }
            std::filesystem::create_directories(component.buildDir() / "shaders");
            BuildGroup& engine = component.addGroup();
            usage(engine, component, options);
            engine.addInclude(Include<Direct>(component.buildDir() / "shaders")); // engine.glsl.h, engine TUs only

#if defined(__APPLE__)
#if defined(__aarch64__)
            const std::string shdc_platform = "osx_arm64";
#else
            const std::string shdc_platform = "osx";
#endif
            const std::string shader_lang = "metal_macos";
#else
            const std::string shdc_platform = "linux";
            const std::string shader_lang = "spirv_vk";
#endif

            const std::string shader_source = component.source("src/engine/graphics/shaders/engine.glsl").string();
            const std::string shader_header = (component.buildDir() / "shaders/engine.glsl.h").string();

            // A Command Output is always considered stale (see Output::isStale), so guard the
            // sokol-shdc invocation ourselves: only add the Task when the header is missing or older
            // than its source.
            const bool shader_stale = !std::filesystem::exists(shader_header) ||
                                      std::filesystem::last_write_time(shader_source) > std::filesystem::last_write_time(shader_header);

            Task* shader_task = nullptr;
            if (shader_stale) {
                shader_task = &engine.addTask(Output(Command({component.source("external/sokol-tools-bin/bin/" + shdc_platform + "/sokol-shdc").string(), "-i", shader_source, "-o", shader_header, "-l", shader_lang, "-f", "sokol"})));
            }

            std::vector<std::string> engine_sources = {
                "src/engine/config/document.cpp",
                "src/engine/config/sections.cpp",
                "src/engine/config/project.cpp",

                "src/engine/gpu/handle.cpp",

                "src/engine/graphics/primitives/scene/camera.cpp",
                "src/engine/graphics/primitives/scene/frustum.cpp",
                "src/engine/graphics/primitives/scene/light.cpp",
                "src/engine/graphics/primitives/scene/mesh.cpp",
                "src/engine/graphics/primitives/scene/texture.cpp",

                "src/engine/graphics/primitives/pass/shadow.cpp",
                "src/engine/graphics/primitives/pass/light_manager.cpp",
                "src/engine/graphics/primitives/pass/debug_draw.cpp",
                "src/engine/graphics/primitives/pass/render_target.cpp",
                "src/engine/graphics/primitives/pass/fullscreen_pass.cpp",
                "src/engine/graphics/primitives/pass/post.cpp",

                "src/engine/graphics/renderers/deferred_renderer.cpp",
                "src/engine/graphics/renderers/point_renderer.cpp",
                "src/engine/graphics/renderers/clear_renderer.cpp",

                "src/engine/graphics/presenter.cpp",

                "src/engine/scene/model.cpp",
                "src/engine/scene/draw.cpp",

                "src/engine/assets/asset_library.cpp",
                "src/engine/assets/asset_names.cpp",
                "src/engine/assets/ktx2.cpp",
                "src/engine/assets/cooked.cpp",
                "src/engine/assets/pack.cpp",
                "src/engine/assets/job_pool.cpp",
                "src/engine/assets/loaders/defaults.cpp",
                "src/engine/assets/loaders/gltf.cpp",
                "src/engine/assets/loaders/image.cpp",

                "src/engine/app/context.cpp",
                "src/engine/app/cli_parser.cpp",
                "src/engine/app/input_state.cpp",
                "src/engine/app/debug_ui.cpp",

                "src/engine/utils/video_encoder.cpp",
            };
            if (metal) {
                engine_sources.push_back("src/engine/gpu/sokol_metal.mm"); // sokol.cpp, compiled as Objective-C++
            } else {
                // Vulkan-only: the interop layer and BufferReadback (and so the Recorder) reach into
                // Vulkan directly. Metal versions are roadmap/metal-backend.md work.
                engine_sources.insert(engine_sources.end(), {
                    "src/engine/gpu/sokol.cpp",
                    "src/engine/gpu/resource_allocator.cpp", // VMA: sub-allocated memory for immutable buffers/images
                    "src/engine/gpu/external_buffer.cpp",
                    "src/engine/gpu/cross_semaphore.cpp",
                    "src/engine/gpu/cuda_interop.cpp", // fully #ifdef GAMEENGINE_CUDA -- compiles to nothing without it
                    "src/engine/gpu/shared_instance_buffer.cpp",
                    "src/engine/gpu/buffer_readback.cpp",
                    "src/engine/graphics/recorder.cpp",
                });
            }

            // The engine's config sections (config/schema/engine.idl) into C++, before anything
            // compiles: <idl/engine.hpp>, for the engine and everything using it.
            const IdlOutputs schemas = idl(component, engine, {
                .engine = component.source("."),
                .schemas = {component.source("src/engine/config/schema/engine.idl")},
            });

            std::vector<std::reference_wrapper<Task>> engine_objects;
            for (Task* object : schemas.objects) {
                engine_objects.push_back(*object);
            }
            for (const auto& source : engine_sources) {
                Task& task = engine.addTask(Output(Object(component.source(source))));
                // Every TU that includes the generated engine.glsl.h must rebuild when a shader changes.
                const bool includes_shader_header = source == "src/engine/graphics/renderers/deferred_renderer.cpp" ||
                                                    source == "src/engine/graphics/renderers/point_renderer.cpp" ||
                                                    source == "src/engine/graphics/primitives/pass/post.cpp" ||
                                                    source == "src/engine/graphics/presenter.cpp" ||
                                                    source == "src/engine/graphics/recorder.cpp";
                if (includes_shader_header && shader_task != nullptr) {
                    task.depends_on(*shader_task);
                }
                engine_objects.push_back(task);
            }

            const Libraries* libraries = options.libraries;
            return {
                engine,
                engine_objects,
                [&component, options](BuildGroup& group) { usage(group, component, options); },
                [engine_objects, libraries](Task& binary) {
                    for (Task& object : engine_objects) {
                        binary.depends_on(object);
                    }
                    libraries->link(binary, {externals});
                },
            };
        }
};
static_assert(BuildRecipe<GameEngine>);
} // namespace gameengine
