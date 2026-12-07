#define RLOG_IMPLEMENTATION
#include <rlog.h>

#include <engine/app/application.hpp>
#include <engine/app/cli_parser.hpp>
#include <engine/assets/asset_library.hpp>
#include <engine/assets/loaders/defaults.hpp>
#include <engine/graphics/presenter.hpp>
#if !defined(GAMEENGINE_METAL)
#include <engine/gpu/resource_allocator.hpp>
#endif
#include <engine/graphics/primitives/pass/light_manager.hpp>
#include <engine/graphics/primitives/scene/camera.hpp>
#include <engine/graphics/renderers/deferred_renderer.hpp>
#include <engine/scene/draw.hpp>

#include <engine/sandbox/common/generated_assets.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <sys/resource.h>

// Streams "levels" of unique models and textures in and out of a live frame loop, checking that
// every level loads, that nothing leaks, and what it does to frame time.
//
//   ./run asset_stress [--models N] [--texture N] [--levels N] [--upload-ms X] [--upload-mb N] [--csv]
//                      [--evict-assets N] [--threading frame|own] [--request-thread] [--json path]
//                      [--churn N]
//
// --json writes the run's timings (level load times, frame-time percentiles per phase, time in
// AssetLibrary::update() and in present()) for ./check perf to compare against a baseline. Run
// with GAMEENGINE_VSYNC=0 when timing, or every frame measures the display's refresh.
//
// --threading picks assets::Threading (default frame). --request-thread makes each level's
// load() calls from a thread of its own instead of the frame thread, as a game's streaming
// thread would; the frame loop keeps drawing meanwhile. The JSON also has the time spent making
// each level's requests, and the process's CPU time for the whole run.
//
// --churn N adds N frames after the levels in which models are evicted and reloaded while
// drawing: every frame a random 1/16 of them lose their scope (and are evicted, while frames
// that drew them may still be on the GPU) and come back 1-8 frames later, into memory that may
// just have been freed. Run it with GAMEENGINE_VK_VALIDATION=1 to catch a GPU resource freed or
// reused too early. Its frames are left out of the timings.
//
// The asset files are generated into the temp directory. Exits by itself; non-zero on failure.

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr int kWarmup = 60;

f64 msSince(Clock::time_point start) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - start).count();
}

int g_exit_code = 0;

// Before the CLI parser runs: the library is a member, and its threading is fixed at construction.
assets::LibraryConfig libraryConfig(const app::Context& app) {
    assets::LibraryConfig config{.memory_budget = 0};
    for (int i = 1; i + 1 < app.argc(); i++) {
        if (std::string_view(app.argv()[i]) == "--threading" && std::string_view(app.argv()[i + 1]) == "own") {
            config.threading = assets::Threading::OwnThread;
        }
    }
    return config;
}

f64 cpuMs() {
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    const auto ms = [](const timeval& t) { return static_cast<f64>(t.tv_sec) * 1000.0 + static_cast<f64>(t.tv_usec) / 1000.0; };
    return ms(usage.ru_utime) + ms(usage.ru_stime);
}

struct Stress {
        u32 models = 200;
        u32 texture = 1024;
        u32 levels = 4;
        bool csv = false;
        std::string json;

        fs::path dir;
        std::optional<graphics::renderers::DeferredRenderer> renderer;
        std::optional<graphics::Presenter> presenter;
        std::optional<graphics::primitives::pass::LightManager> lights;
        std::optional<graphics::primitives::scene::Camera> camera;
        assets::AssetLibrary assets;
        usize baseline_bytes = 0;

        assets::Scope level;
        std::vector<assets::AssetHandle<scene::Model>> handles;
        bool request_thread = false;
        std::thread requester;              // --request-thread: owns `level` and `handles` until `requested`
        std::atomic<bool> requested{false};
        bool level_active = false;
        u32 level_index = 0;
        int frame_number = 0;
        int idle_frames = 0;
        Clock::time_point level_start;
        Clock::time_point last_frame = Clock::now();
        std::vector<f64> baseline_ms;
        std::vector<f64> loading_ms;
        std::vector<f64> release_ms;
        std::vector<f64> update_ms;  // AssetLibrary::update() while loading or releasing
        std::vector<f64> present_ms; // present() (sokol's commit frees GPU memory) while loading or releasing
        std::vector<f64> level_ms;   // request to fully loaded, per level
        std::vector<f64> request_ms; // making the level's load() calls, per level
        f64 cpu_start_ms = 0.0;
        bool draining = false;
        int drain_frames = 0;
        int settling = 0; // frames still counted as releasing

        // --churn: one scope per model; a released one comes back at reload_at[i] (frame number).
        u32 churn_frames = 0;
        int churn_left = 0;
        bool churning = false;   // churn frames running, or waiting for the last reloads
        bool churn_done = false; // the churn's release is draining
        std::vector<assets::Scope> churn_scopes;
        std::vector<int> reload_at;
        std::mt19937 rng{20261203};
        u64 churn_evictions_start = 0;
        u64 churn_releases = 0;

        explicit Stress(app::Context& app);
        ~Stress();
        void frame(app::Context& app);

        Stress(const Stress&) = delete;
        Stress& operator=(const Stress&) = delete;

        void startLevel();
        void finishLevel();
        void drain(app::Context& app);
        void finish(app::Context& app);
        void startChurn();
        void churn();
        fs::path modelPath(u32 i) const { return dir / ("m" + std::to_string(i) + ".gltf"); }
        void check(bool ok, const char* what);
};

// The library is built without frameHooks(): update() is called by hand in frame(), so it can
// be timed on its own -- the manual mode a tool or custom loop would use.
Stress::Stress(app::Context& app) : assets(libraryConfig(app)) {
    app::CliParser cli{app.argc(), app.argv()};
    cli.defineArg<std::string>("threading");
    cli.defineArg<bool>("request-thread");
    cli.defineArg<u32>("models");
    cli.defineArg<u32>("texture");
    cli.defineArg<u32>("levels");
    cli.defineArg<f32>("upload-ms");
    cli.defineArg<u32>("upload-mb");
    cli.defineArg<u32>("evict-assets");
    cli.defineArg<bool>("csv");
    cli.defineArg<std::string>("json");
    cli.defineArg<u32>("churn");
    cli.parse();
    models = cli.arg<u32>("models").value_or(models);
    texture = cli.arg<u32>("texture").value_or(texture);
    levels = cli.arg<u32>("levels").value_or(levels);
    csv = cli.arg<bool>("csv").value_or(false);
    request_thread = cli.arg<bool>("request-thread").value_or(false);
    json = cli.arg<std::string>("json").value_or("");
    churn_frames = cli.arg<u32>("churn").value_or(0);
    assets::LibraryConfig config = assets.config();
    if (const auto ms = cli.arg<f32>("upload-ms")) {
        config.upload_ms = *ms;
    }
    config.evict_assets = cli.arg<u32>("evict-assets").value_or(config.evict_assets);
    if (const auto mb = cli.arg<u32>("upload-mb")) {
        config.upload_bytes = usize{*mb} << 20;
    }
    assets.setConfig(config);

    dir = fs::temp_directory_path() / ("asset_stress_" + std::to_string(Clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    for (u32 i = 0; i < models; i++) {
        sandbox::writeModel(dir, i);
        sandbox::writeTga(dir / ("t" + std::to_string(i) + ".tga"), texture, i);
    }

    renderer.emplace();
    renderer->setSkybox(graphics::primitives::scene::Skybox{});
    presenter.emplace();
    lights.emplace();
    lights->build();
    camera.emplace(
        1.0472f, static_cast<f32>(app.width()) / static_cast<f32>(app.height()), 0.1f, 200.0f, Eigen::Vector3f{0.0f, 14.0f, 14.0f},
        Eigen::Vector3f{0.0f, -0.8f, -0.8f}, Eigen::Vector3f{0.0f, 1.0f, 0.0f}
    );
    assets::loaders::registerDefaultLoaders(assets);
    baseline_bytes = assets.stats().resident_bytes;
    cpu_start_ms = cpuMs();
}

Stress::~Stress() {
    if (requester.joinable()) {
        requester.join();
    }
    level.release();
    churn_scopes.clear();
    assets.clear();
    std::error_code error;
    fs::remove_all(dir, error);
}

void Stress::check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL level %u: %s\n", level_index, what);
        g_exit_code = 1;
    }
}

void Stress::startLevel() {
    level = assets.createScope();
    handles.clear();
    level_active = true;
    level_start = Clock::now();
    const auto request = [this] {
        const Clock::time_point start = Clock::now();
        for (u32 i = 0; i < models; i++) {
            handles.push_back(level.load<scene::Model>(dir / ("m" + std::to_string(i) + ".gltf")));
        }
        request_ms.push_back(msSince(start));
        requested = true;
    };
    if (request_thread) {
        requested = false;
        requester = std::thread(request);
        return;
    }
    request();
    if (level_index == 0) {
        std::printf("requested %u models in %.2f ms\n", models, msSince(level_start));
    }
}

// Where the GPU memory came from: VMA blocks shared by many resources, or none (GAMEENGINE_VMA=0,
// Metal: sokol's own allocation per resource).
void printGpuMemory() {
#if !defined(GAMEENGINE_METAL)
    if (const gpu::ResourceAllocator* allocator = gpu::ResourceAllocator::active()) {
        const gpu::ResourceAllocator::Stats stats = allocator->stats();
        std::printf(
            "gpu memory: %llu resources in %llu VMA blocks, %.1f of %.1f MB used\n", static_cast<unsigned long long>(stats.allocations),
            static_cast<unsigned long long>(stats.blocks), static_cast<f64>(stats.allocated_bytes) / 1e6, static_cast<f64>(stats.block_bytes) / 1e6
        );
        return;
    }
#endif
    std::printf("gpu memory: one allocation per resource (no VMA)\n");
}

void Stress::finishLevel() {
    const assets::LibraryStats stats = assets.stats();
    const assets::Scope::Progress progress = level.progress();
    std::printf(
        "level %u: %zu assets in %.0f ms, %.1f MB resident, %zu failed\n", level_index, progress.total, msSince(level_start),
        static_cast<f64>(stats.resident_bytes) / 1e6, progress.failed
    );
    printGpuMemory();
    level_ms.push_back(msSince(level_start));
    level_active = false;
    check(progress.failed == 0, "assets failed to load");
    check(stats.evictable_bytes == 0, "in-use assets are evictable");

    level.release();
    draining = true;
}

// Eviction is budgeted too, so memory comes back over several frames.
void Stress::drain(app::Context& app) {
    if (assets.stats().resident_bytes > baseline_bytes && ++drain_frames < 600) {
        return;
    }
    check(assets.stats().resident_bytes == baseline_bytes, "memory did not return to the baseline");
    check(assets.state(handles[0]) == assets::AssetState::Unloaded, "released asset still loaded");
    if (churn_done) {
        std::printf("churn: released over %d frames\n", drain_frames);
    } else {
        std::printf("level %u: released over %d frames\n", level_index, drain_frames);
    }
    printGpuMemory();
    draining = false;
    drain_frames = 0;
    handles.clear();

    if (churn_done) {
        finish(app);
    } else if (++level_index == levels) {
        if (churn_frames > 0) {
            startChurn();
        } else {
            finish(app);
        }
    } else {
        idle_frames = 0;
    }
}

void Stress::startChurn() {
    churning = true;
    churn_left = static_cast<int>(churn_frames);
    churn_evictions_start = assets.stats().evictions;
    churn_scopes.resize(models);
    reload_at.assign(models, -1);
    for (u32 i = 0; i < models; i++) {
        churn_scopes[i] = assets.createScope();
        handles.push_back(churn_scopes[i].load<scene::Model>(modelPath(i)));
    }
    std::printf("churn: %u models, %u frames\n", models, churn_frames);
}

// Once per frame, before drawing, while churning.
void Stress::churn() {
    for (u32 i = 0; i < models; i++) {
        if (reload_at[i] >= 0 && (reload_at[i] <= frame_number || churn_left == 0)) {
            churn_scopes[i] = assets.createScope();
            handles[i] = churn_scopes[i].load<scene::Model>(modelPath(i));
            reload_at[i] = -1;
        }
    }
    if (churn_left > 0) {
        churn_left--;
        std::uniform_int_distribution<u32> pick(0, models - 1);
        std::uniform_int_distribution<int> delay(1, 8);
        for (u32 n = 0; n < std::max(models / 16, 1u); n++) {
            const u32 i = pick(rng);
            if (reload_at[i] < 0) {
                churn_scopes[i].release(); // memory_budget is 0: evicted within a frame or two
                reload_at[i] = frame_number + delay(rng);
                churn_releases++;
            }
        }
        return;
    }
    // Done churning: wait for the last reloads, check them, then release everything.
    usize failed = 0;
    for (const assets::Scope& scope : churn_scopes) {
        const assets::Scope::Progress progress = scope.progress();
        if (!progress.complete()) {
            return;
        }
        failed += progress.failed;
    }
    const u64 evictions = assets.stats().evictions - churn_evictions_start;
    std::printf("churn: %llu releases, %llu assets evicted and reloaded, %zu failed\n", static_cast<unsigned long long>(churn_releases),
                static_cast<unsigned long long>(evictions), failed);
    check(failed == 0, "assets failed to load while churning");
    check(evictions > 0, "churn evicted nothing");
    churn_scopes.clear();
    churning = false;
    churn_done = true;
    draining = true;
}

void Stress::finish(app::Context& app) {
    {
        struct Summary {
                f64 median = 0, p99 = 0, max = 0;
        };
        const auto summarize = [](std::vector<f64> ms) {
            if (ms.empty()) {
                return Summary{}; // e.g. a small level released within one frame
            }
            std::ranges::sort(ms);
            const auto at = [&ms](f64 p) { return ms[std::min(ms.size() - 1, static_cast<usize>(p * static_cast<f64>(ms.size())))]; };
            return Summary{at(0.5), at(0.99), ms.back()};
        };
        const std::pair<const char*, std::vector<f64>*> phases[] = {
            {"idle", &baseline_ms}, {"loading", &loading_ms}, {"releasing", &release_ms}, {"update", &update_ms}, {"present", &present_ms},
        };
        for (const auto& [name, ms] : phases) {
            const Summary sum = summarize(*ms);
            std::printf("%s frames: %zu, median %.2f ms, p99 %.2f ms, max %.2f ms\n", name, ms->size(), sum.median, sum.p99, sum.max);
        }
        if (!json.empty()) {
            std::ofstream out(json);
            out << "{\n  \"models\": " << models << ", \"texture\": " << texture << ", \"levels\": " << levels << ",\n  \"level_ms\": [";
            for (usize i = 0; i < level_ms.size(); i++) {
                out << (i ? ", " : "") << level_ms[i];
            }
            out << "],\n  \"request_ms\": [";
            for (usize i = 0; i < request_ms.size(); i++) {
                out << (i ? ", " : "") << request_ms[i];
            }
            out << "],\n  \"cpu_ms\": " << cpuMs() - cpu_start_ms;
            out << ",\n  \"threading\": \"" << (assets.config().threading == assets::Threading::OwnThread ? "own" : "frame") << "\"";
            for (const auto& [name, ms] : phases) {
                const Summary sum = summarize(*ms);
                out << ",\n  \"" << name << "\": {\"median\": " << sum.median << ", \"p99\": " << sum.p99 << ", \"max\": " << sum.max << "}";
            }
            out << ",\n  \"failed\": " << g_exit_code << "\n}\n";
        }
        std::fflush(stdout);
        app.quit();
    }
}

void Stress::frame(app::Context& app) {
    const f64 frame_ms = msSince(last_frame);
    last_frame = Clock::now();
    frame_number++;

    if (requester.joinable() && requested) {
        requester.join(); // `level` and `handles` are the frame's again
    }
    const bool requesting = requester.joinable();
    const bool loading = level_active && !draining;
    const Clock::time_point update_start = Clock::now();
    assets.update();
    const f64 update_time = msSince(update_start);
    const bool busy = loading || settling > 0;
    if (frame_number > kWarmup && !churning && !churn_done) {
        if (busy) {
            update_ms.push_back(update_time);
        }
        (loading ? loading_ms : settling > 0 ? release_ms : baseline_ms).push_back(frame_ms);
        if (csv) {
            const assets::LibraryStats stats = assets.stats();
            std::printf(
                "csv,%d,%d,%.3f,%.3f,%zu,%.2f,%.2f,%zu\n", frame_number, loading ? 1 : settling > 0 ? 2 : 0, frame_ms, stats.upload_ms_last_update, stats.uploads_last_update,
                static_cast<f64>(stats.resident_bytes) / 1e6, static_cast<f64>(stats.decoded_bytes_waiting) / 1e6, stats.loading
            );
        }
    }

    settling = draining ? 10 : std::max(settling - 1, 0); // sokol frees a few frames later
    if (draining) {
        drain(app);
    } else if (churning) {
        churn();
    } else if (loading && !requesting && level.progress().complete()) {
        finishLevel();
    } else if (!loading && level_index < levels && frame_number > kWarmup && ++idle_frames > 30) {
        startLevel();
    }

    renderer->beginFrame(*camera);
    renderer->setLights(*lights);
    const u32 columns = static_cast<u32>(std::ceil(std::sqrt(static_cast<f32>(models))));
    for (u32 i = 0; !requesting && i < handles.size() && !draining; i++) {
        Eigen::Matrix4f placement = Eigen::Matrix4f::Identity();
        placement(0, 3) = (static_cast<f32>(i % columns) - static_cast<f32>(columns) * 0.5f) * 1.1f;
        placement(2, 3) = (static_cast<f32>(i / columns) - static_cast<f32>(columns) * 0.5f) * 1.1f;
        scene::submitModel(*renderer, assets, handles[i], placement, camera->frustum());
    }
    const Clock::time_point present_start = Clock::now();
    presenter->present(*renderer);
    if (frame_number > kWarmup && busy && !churning && !churn_done) {
        present_ms.push_back(msSince(present_start));
    }
}

} // namespace

int main(int argc, char** argv) {
    initLog(1024 * 1024);
    app::Application<Stress> app{{.title = "asset stress"}, argc, argv};
    app.run();
    return g_exit_code;
}
