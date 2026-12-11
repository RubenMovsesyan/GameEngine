#include <engine/app/context.hpp>

#include <engine/config/project.hpp>

#include <rlog.h>

#include <sokol_app.h>

#include <sokol_gfx.h>
#include <sokol_glue.h>
#include <sokol_log.h>

// Last: Xlib defines macros (None, Bool, Status, ...) that would leak into anything after it.
#if defined(__linux__)
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#endif

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace app {

namespace {

// An environment variable set to "0" or "1" overrides `fallback`; anything else keeps it.
bool envFlag(const char* name, bool fallback) {
    const char* value = std::getenv(name);
    if (value == nullptr) {
        return fallback;
    }
    if (std::strcmp(value, "0") == 0) {
        return false;
    }
    if (std::strcmp(value, "1") == 0) {
        return true;
    }
    return fallback;
}

// sokol_app has no "not resizable" option, so tell the window manager directly: minimum and
// maximum size both width x height. Keeps the hints sokol already set (centre gravity).
void lockWindowSize(int width, int height) {
#if defined(__linux__)
    Display* display = static_cast<Display*>(const_cast<void*>(sapp_x11_get_display()));
    const Window window = static_cast<Window>(reinterpret_cast<std::uintptr_t>(sapp_x11_get_window()));
    if (display == nullptr || window == 0) {
        return;
    }

    XSizeHints* hints = XAllocSizeHints();
    long supplied = 0;
    XGetWMNormalHints(display, window, hints, &supplied);
    hints->flags |= PMinSize | PMaxSize;
    hints->min_width = hints->max_width = width;
    hints->min_height = hints->max_height = height;
    XSetWMNormalHints(display, window, hints);
    XFree(hints);

    // The window is already mapped at whatever size the WM gave it; ask for ours back.
    XResizeWindow(display, window, static_cast<unsigned int>(width), static_cast<unsigned int>(height));
    XFlush(display);
#else
    (void)width;
    (void)height;
#endif
}

} // namespace

Context::Context(Config config, int argc, char** argv) : m_config(std::move(config)) {
    config::ProjectArguments arguments = config::Project::parseArguments(argc, argv, m_config.project);
    for (const config::Error& error : arguments.errors.list()) {
        RLOG(LL_ERROR, "config: %s", error.format().c_str());
    }
    if (argc > 0) {
        m_args = std::move(arguments.rest);
    }
    m_project = std::make_unique<config::Project>(arguments.options);
}

Context::~Context() {
    for (auto& worker : m_workers) {
        worker->join();
    }
}

void Context::initCallback(void* user_data) {
    Context& app = *static_cast<Context*>(user_data);

    // sokol_app has created and mapped the window by the time it calls init.
    if (!app.m_config.resizable) {
        lockWindowSize(app.m_config.width, app.m_config.height);
    }

    sg_desc desc = {};
    desc.environment = sglue_environment();
    desc.logger.func = slog_func;
    desc.buffer_pool_size = app.m_config.gpu.buffers;
    desc.image_pool_size = app.m_config.gpu.images;
    desc.view_pool_size = app.m_config.gpu.views;
    desc.sampler_pool_size = app.m_config.gpu.samplers;
    // Vulkan: new buffers and textures upload through this per-frame staging buffer without
    // stalling the GPU (sokol fork); what doesn't fit takes sokol's blocking path.
    desc.vulkan.transient_staging_buffer_size = app.m_config.gpu.upload_staging_mb << 20;
    sg_setup(&desc);
#if !defined(GAMEENGINE_METAL)
    if (envFlag("GAMEENGINE_VMA", true)) {
        // Worker uploads: assets' GPU memory is created and filled by the decode workers, and
        // the frame thread only wraps it (gpu::prepare*). Off = everything uploads in update().
        app.m_resource_allocator.emplace(gpu::ResourceAllocator::Options{.prepare = envFlag("GAMEENGINE_WORKER_UPLOADS", true), .host_image_copy = sapp_get_environment().vulkan.host_image_copy});
    }
#endif

    // Needs sg_setup() to already be up; constructed here rather than in the Context ctor
    // so debugUI() is valid by the time the State's constructor runs.
    app.m_debug_ui.emplace();

    if (app.m_init) {
        app.m_init(app);
    }

    // Workers are registered from the State's constructor; start them now that it is done.
    for (auto& worker : app.m_workers) {
        worker->run();
    }
}

void Context::frameCallback(void* user_data) {
    Context& app = *static_cast<Context*>(user_data);

    app.pace();
    app.m_input.beginFrame();
    app.m_frame_hooks.run(); // e.g. AssetLibrary::update(): before frame() draws anything
    if (app.m_frame) {
        app.m_frame(app);
    }
}

void Context::eventCallback(const sapp_event* event, void* user_data) {
    Context& app = *static_cast<Context*>(user_data);
    app.keepAwake(); // any event, even one ImGui consumes, is activity for Config::pacing

    // ImGui-consumed events (a click on the debug panel, etc.) never reach InputState.
    if (app.m_debug_ui && app.m_debug_ui->handleEvent(*event)) {
        return;
    }

    switch (event->type) {
        case SAPP_EVENTTYPE_KEY_DOWN:
            // Auto-repeat would re-fire isKeyPressed for a held key.
            if (!event->key_repeat) {
                app.m_input.handleKey(event->key_code, true);
            }
            break;
        case SAPP_EVENTTYPE_KEY_UP:
            app.m_input.handleKey(event->key_code, false);
            break;
        case SAPP_EVENTTYPE_MOUSE_DOWN:
            app.m_input.handleMouseButton(event->mouse_button, true);
            break;
        case SAPP_EVENTTYPE_MOUSE_UP:
            app.m_input.handleMouseButton(event->mouse_button, false);
            break;
        case SAPP_EVENTTYPE_MOUSE_MOVE:
            app.m_input.handleMouseMove(event->mouse_x, event->mouse_y, event->mouse_dx, event->mouse_dy);
            break;
        case SAPP_EVENTTYPE_MOUSE_SCROLL:
            app.m_input.handleScroll(event->scroll_x, event->scroll_y);
            break;
        default:
            break;
    }
}

void Context::cleanupCallback(void* user_data) {
    Context& app = *static_cast<Context*>(user_data);

    // Stop and join workers first: one may hold GPU resources (a CUDA context aliasing
    // Vulkan memory) that its own teardown must release while sokol/Vulkan are still up.
    app.m_workers_should_stop.store(true, std::memory_order_release);
    for (auto& worker : app.m_workers) {
        worker->join();
    }

    // Destroys the State: release GPU-owning state while sokol is still up; sg_destroy_*
    // asserts after shutdown.
    if (app.m_cleanup) {
        app.m_cleanup(app);
    }
    app.m_debug_ui.reset();
    sg_shutdown();
#if !defined(GAMEENGINE_METAL)
    app.m_resource_allocator.reset(); // after sg_shutdown(): it ran the last deferred releases
#endif
}

void Context::runLoop(Callback init, Callback frame, Callback cleanup) {
    m_init = std::move(init);
    m_frame = std::move(frame);
    m_cleanup = std::move(cleanup);

    sapp_desc desc = {};
    desc.user_data = this;
    desc.init_userdata_cb = initCallback;
    desc.frame_userdata_cb = frameCallback;
    desc.event_userdata_cb = eventCallback;
    desc.cleanup_userdata_cb = cleanupCallback;
    desc.width = m_config.width;
    desc.height = m_config.height;
    desc.window_title = m_config.title;
    desc.logger.func = slog_func;
    desc.disable_vsync = !envFlag("GAMEENGINE_VSYNC", m_config.vsync);
    desc.vulkan_validation = envFlag("GAMEENGINE_VK_VALIDATION", m_config.vulkan_validation);
    desc.vulkan_host_image_copy = true; // used only if the driver has it (gpu::ResourceAllocator)

    sapp_run(&desc);
}

void Context::keepAwake() {
    m_last_activity = std::chrono::steady_clock::now();
}

void Context::pace() {
    using clock = std::chrono::steady_clock;
    const FramePacing& pacing = m_config.pacing;
    const clock::time_point now = clock::now();
    const bool idle = pacing.idle_fps > 0.0f && now - m_last_activity > std::chrono::duration<float>(pacing.idle_after_seconds);
    const float fps = idle ? pacing.idle_fps : pacing.active_fps;
    if (fps > 0.0f) {
        const auto due = m_last_frame + std::chrono::duration_cast<clock::duration>(std::chrono::duration<float>(1.0f / fps));
        if (now < due) {
            std::this_thread::sleep_until(due);
        }
    }
    m_last_frame = clock::now();
}

void Context::quit() {
    sapp_request_quit();
}

int Context::width() const {
    return sapp_width();
}

int Context::height() const {
    return sapp_height();
}

bool Context::isCursorCaptured() const {
    return sapp_mouse_locked();
}

void Context::setCursorCaptured(bool captured) {
    sapp_lock_mouse(captured);
}

} // namespace app
