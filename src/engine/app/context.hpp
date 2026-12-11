#pragma once

#include <engine/app/debug_ui.hpp>
#include <engine/app/input_state.hpp>
#include <engine/app/worker.hpp>
#include <engine/utils/frame_hooks.hpp>

#if !defined(GAMEENGINE_METAL)
#include <engine/gpu/resource_allocator.hpp>
#endif

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

struct sapp_event;

namespace config {
class Project;
}

namespace app {

// Everything an app can reach while it runs: the window, input, the debug UI, workers, and
// the command line. The non-template half of Application<S> -- the State, workers and
// helpers all take a Context&, so none of them need to know the State's type.
//
// sokol_gfx is single-threaded and sokol_app owns the loop, so the State's constructor,
// frame() and destructor all run on the thread that called run() -- the ONLY thread that
// renders. A Worker runs off that thread and must never call sg_* (see addWorker); it may
// drive CUDA / other GPU compute.
class Context {
    public:
        // sokol_gfx resource pools. Fixed for the run; 65535 is sokol's ceiling for each.
        struct GpuLimits {
                int buffers = 16384; // two per mesh
                int images = 8192;
                int views = 16384; // one per texture, more per render target
                int samplers = 64;
                // Vulkan: per-frame staging for uploads (two of these, host memory). New
                // buffers and textures whose data fits in what's left this frame upload
                // without waiting for the GPU; larger ones still wait. Keep it at least as
                // large as assets::LibraryConfig::upload_bytes.
                int upload_staging_mb = 64;
        };

        // How often frames run, for tools and editors that mostly sit still. The default (both
        // 0) is every vsync, as games want. Otherwise frame() runs at most `active_fps` times a
        // second, dropping to `idle_fps` once nothing has happened -- no input event, no
        // keepAwake() -- for `idle_after_seconds`. The wait is a sleep before the frame, so
        // input that arrives while idle is handled up to 1/idle_fps late. See
        // src/engine/docs/app/application.html#pacing.
        struct FramePacing {
                float active_fps = 0.0f; // 0: no cap
                float idle_fps = 0.0f;   // 0: never idle
                float idle_after_seconds = 0.5f;
        };

        struct Config {
                int width = 1280;
                int height = 720;
                const char* title = "GameEngine";
                // false asks the window manager to keep the window at width x height (min
                // and max size hints both that size). X11 only, no-op elsewhere. A hint, not
                // a guarantee: Hyprland floats the window at that size but still honours an
                // explicit X11 resize request. See src/engine/docs/app/application.html.
                bool resizable = true;
                GpuLimits gpu = {};
                // false presents immediately (tearing) -- for benchmarks, where vsync would
                // cap every frame at the display's refresh. GAMEENGINE_VSYNC=0/1 overrides.
                bool vsync = true;
                FramePacing pacing = {};
                // Vulkan only: load VK_LAYER_KHRONOS_validation. Several times slower per
                // frame and per upload, so it defaults on only in GAMEENGINE_DEBUG (-O0)
                // builds; GAMEENGINE_VK_VALIDATION=0/1 overrides. Warns and continues when
                // the layer isn't installed.
#if defined(GAMEENGINE_VK_VALIDATION_DEFAULT)
                bool vulkan_validation = true;
#else
                bool vulkan_validation = false;
#endif
                // The project file (config::Project), read before the State is built. Empty:
                // the one the build baked in (-DGAMEENGINE_PROJECT="<path>", which Application
                // fills in), else none. --project on the command line wins; see
                // config::Project::parseArguments for the order.
                std::filesystem::path project;
        };

        ~Context();

        Context(Context&&) = delete;
        Context& operator=(Context&&) = delete;
        Context(const Context&) = delete;
        Context& operator=(const Context&) = delete;

        // Asks for a clean shutdown; the current frame still finishes.
        void quit();

        // Counts as activity for Config::pacing: call it every frame while something changes
        // on screen without input (a background job's progress, an animation).
        void keepAwake();

        InputState& input() { return m_input; }

        // Run every frame, on the frame thread, before the State's frame() -- in the order
        // added. Systems register here and hold the Handle (assets::AssetLibrary does when
        // built with this: its update() then runs by itself). Outlives the State.
        utils::FrameHooks& frameHooks() { return m_frame_hooks; }
        // Constructed before the State (needs sg_setup() to already be up). Owned here, not
        // by a renderer -- a debug panel toggling engine-wide features isn't tied to one
        // render target.
        DebugUI& debugUI() { return *m_debug_ui; }

        // The command line Application was given, for the State to parse with CliParser,
        // without the project's flags (--project, --profile, --set). argc is 0 and argv null
        // when none was passed.
        int argc() const { return m_args.empty() ? 0 : static_cast<int>(m_args.size()) - 1; }
        char** argv() const { return m_args.empty() ? nullptr : const_cast<char**>(m_args.data()); }

        // The project file, read before the State is built: settings by section, as
        // project().section<engine::Assets>("assets") (include <engine/config/project.hpp>
        // and the section's <idl/...> header). With no project file, every section is its
        // defaults. Its errors are logged once read; project().errors() lists them.
        const config::Project& project() const { return *m_project; }

        // Framebuffer size in pixels. Only meaningful once the State exists.
        int width() const;
        int height() const;

        bool isCursorCaptured() const;
        void setCursorCaptured(bool captured);
        void toggleCursorCapture() { setCursorCaptured(!isCursorCaptured()); }

        // Registers `work` to run on its own thread. Call from the State's constructor; every
        // worker starts once the constructor returns and, on shutdown, workerShouldStop()
        // goes true and they are all joined before the State is destroyed (so a worker's own
        // teardown finishes while sokol/Vulkan are still up).
        //
        // `work` has signature void(Context&, UserData&). It must never call sg_* --
        // rendering stays on the frame thread -- but driving CUDA or another GPU compute API
        // from here is fine (see gpu::SharedInstanceBuffer). UserData is inferred from the
        // second parameter; args construct it.
        template <typename F, typename... Args>
        void addWorker(F&& work, Args&&... args) {
            using UserData = typename detail::WorkerCallableTraits<std::decay_t<F>>::UserData;
            m_workers.push_back(std::make_unique<Worker<UserData>>(*this, std::function<void(Context&, UserData&)>(std::forward<F>(work)), UserData(std::forward<Args>(args)...)));
        }

        // A worker's loop should poll this and exit when it returns true.
        bool workerShouldStop() const { return m_workers_should_stop.load(std::memory_order_acquire); }

    protected:
        using Callback = std::function<void(Context&)>;

        // Only Application<S> builds a Context.
        Context(Config config, int argc, char** argv);

        // Blocks until the window closes. `init` runs once after the GPU is up, `frame` once
        // per presented frame, `cleanup` once after the workers are joined and before the GPU
        // is torn down.
        void runLoop(Callback init, Callback frame, Callback cleanup);

    private:
        static void initCallback(void* user_data);
        static void frameCallback(void* user_data);
        static void eventCallback(const sapp_event* event, void* user_data);
        static void cleanupCallback(void* user_data);

        Config m_config;
        std::vector<char*> m_args; // argv without the project's flags, null-terminated; empty: none given
        std::unique_ptr<config::Project> m_project;
        Callback m_init;
        Callback m_frame;
        Callback m_cleanup;
        InputState m_input;
        utils::FrameHooks m_frame_hooks;
        std::optional<DebugUI> m_debug_ui;
#if !defined(GAMEENGINE_METAL)
        // Sub-allocated memory for immutable buffers/images; made after sg_setup(), destroyed
        // after sg_shutdown() (which runs its last deferred releases). GAMEENGINE_VMA=0: off.
        std::optional<gpu::ResourceAllocator> m_resource_allocator;
#endif

        std::vector<std::unique_ptr<WorkerBase>> m_workers;
        std::atomic<bool> m_workers_should_stop{false};

        // Config::pacing: when the last frame started, when something last happened.
        std::chrono::steady_clock::time_point m_last_frame{};
        std::chrono::steady_clock::time_point m_last_activity = std::chrono::steady_clock::now();
        // Sleeps until the next frame is due under Config::pacing.
        void pace();
};

} // namespace app
