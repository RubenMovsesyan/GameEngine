#pragma once

// Include the caller's buildcpp/cuda.hpp before this recipe. A recipe must not
// pull in its own nested copy of buildcpp.
#include <cstdlib>
#include <vector>

namespace gameengine {
struct GameEngine {
        static constexpr std::string_view id = "gameengine";

        // Backend per platform: Metal on macOS, Vulkan on Linux. src/engine/gpu/sokol.cpp turns the
        // GAMEENGINE_METAL define into SOKOL_METAL (Vulkan otherwise); Vulkan-only engine code
        // (the CUDA interop layer, BufferReadback) is left out of the Metal build entirely.
#if defined(__APPLE__)
        static constexpr bool metal = true;
#else
        static constexpr bool metal = false;
#endif

        struct Options {
                std::optional<buildcpp::cuda::Toolkit> cuda;
                // Asserts and sokol's own checks stay on either way. false (-O0) also turns the
                // Vulkan validation layer on by default (app::Context::Config::vulkan_validation).
                bool optimize = true;
                // Compile and link flags: "-fsanitize=address,undefined" (ASan + UBSan) or
                // "-fsanitize=thread" (TSan). Empty = none.
                std::string sanitize;
        };
        struct Exports {
                BuildGroup& group;
                std::vector<std::reference_wrapper<Task>> objects;
        };

        static Exports configure(Component& component, const Options& options) {
            std::filesystem::create_directories(component.buildDir() / "shaders");
            BuildGroup& engine = component.addGroup();
            engine.addCompileFlag("-std=c++23");
            if (options.optimize) {
                engine.addCompileFlag("-O2");
            } else {
                engine.addCompileFlag("-DGAMEENGINE_VK_VALIDATION_DEFAULT");
            }
            engine.addCompileFlag("-g");
            if (!options.sanitize.empty()) {
                for (const std::string& flag : {options.sanitize, std::string("-fno-omit-frame-pointer")}) {
                    engine.addCompileFlag(flag);
                    engine.addLinkFlag(flag);
                }
            }
            engine.addLinkFlag("-std=c++23");

            engine.addInclude(Include<Direct>(component.source("external/sokol")));
            engine.addInclude(Include<Direct>(component.source("external/sokol/util")));
            engine.addInclude(Include<Direct>(component.source("external/imgui")));
            engine.addInclude(Include<Direct>(component.source("external/devtools")));
            engine.addInclude(Include<Direct>(component.source("external/Eigen")));
            engine.addInclude(Include<Direct>(component.source("external/cgltf")));
            engine.addInclude(Include<Direct>(component.source("external/stb")));
            engine.addInclude(Include<Direct>(component.source("src"))); // <engine/...>
            engine.addInclude(Include<Direct>(component.buildDir() / "shaders"));

            engine.addLink(Link<Dependency>("pthread"));

#if defined(__APPLE__)
            engine.addCompileFlag("-DGAMEENGINE_METAL");
            // Only sokol_metal.mm is Objective-C++; clang ignores ARC for the C++ TUs.
            engine.addCompileFlag("-fobjc-arc");
            engine.addLink(Link<Framework>("Metal"));
            engine.addLink(Link<Framework>("MetalKit"));
            engine.addLink(Link<Framework>("QuartzCore"));
            engine.addLink(Link<Framework>("Cocoa"));
#if defined(__aarch64__)
            const std::string shdc_platform = "osx_arm64";
#else
            const std::string shdc_platform = "osx";
#endif
            const std::string shader_lang = "metal_macos";
#else
            engine.addLink(Link<Dependency>("vulkan"));
            engine.addInclude(Include<Direct>(component.source("external/VulkanMemoryAllocator/include"))); // gpu::ResourceAllocator

            // sokol_app on Linux: X11 windowing plus dlopen for the Vulkan loader.
            engine.addLink(Link<Dependency>("X11"));
            engine.addLink(Link<Dependency>("Xi"));
            engine.addLink(Link<Dependency>("Xcursor"));
            engine.addLink(Link<Dependency>("dl"));
            engine.addLink(Link<Dependency>("m"));
            const std::string shdc_platform = "linux";
            const std::string shader_lang = "spirv_vk";
#endif

            if (!metal && options.cuda) {
                engine.addCompileFlag("-DGAMEENGINE_CUDA");
                options.cuda->configureDriver(engine);
            }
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
                "src/engine/gpu/handle.cpp",

                "external/imgui/imgui.cpp",
                "external/imgui/imgui_draw.cpp",
                "external/imgui/imgui_tables.cpp",
                "external/imgui/imgui_widgets.cpp",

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

            std::vector<std::reference_wrapper<Task>> engine_objects;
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

            return {engine, std::move(engine_objects)};
        }
};
static_assert(BuildRecipe<GameEngine>);
} // namespace gameengine
