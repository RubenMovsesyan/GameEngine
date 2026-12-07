#define RLOG_IMPLEMENTATION
#include <rlog.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <engine/app/application.hpp>
#include <engine/app/cli_parser.hpp>
#include <engine/assets/asset_library.hpp>
#include <engine/assets/loaders/defaults.hpp>
#include <engine/graphics/primitives/pass/light_manager.hpp>
#include <engine/graphics/primitives/scene/camera.hpp>
#include <engine/graphics/recorder.hpp>
#include <engine/graphics/renderers/deferred_renderer.hpp>
#include <engine/scene/draw.hpp>

#include <stb_image.h>

#include <engine/sandbox/common/generated_assets.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// Renders a fixed scene with the DeferredRenderer and compares the frame with a saved image, so a
// change that alters what is drawn shows up as a failure.
//
//   ./run render_test             compare with src/engine/sandbox/render_test/golden/<scene>.png
//   ./run render_test --update    save this frame as the new golden image
//
// The scene: a 3 x 3 grid of generated textured models (src/engine/sandbox/common/generated_assets.hpp)
// under the default sky and sun, from a fixed camera, nothing animated. The frame is captured
// with graphics::Recorder (Vulkan only). A pixel differs when a channel is off by more than
// kChannelTolerance; the test fails when more than kMaxDifferingFraction of pixels differ, and
// then writes the frame and a difference image next to the build (.build/render_test/).
// Drivers and GPUs round differently, so a new machine may need --update once.

namespace {

namespace fs = std::filesystem;

constexpr u32 kWidth = 480;
constexpr u32 kHeight = 270;
constexpr u32 kModels = 9;
constexpr int kSettleFrames = 3; // after everything loads, before the captured frame
constexpr int kChannelTolerance = 8;
constexpr f64 kMaxDifferingFraction = 0.002;
constexpr const char* kScene = "deferred_grid";

int g_exit_code = 0;

struct RenderTest {
        bool update = false;
        fs::path dir;
        fs::path golden;
        std::optional<graphics::renderers::DeferredRenderer> renderer;
        std::optional<graphics::Recorder> recorder;
        std::optional<graphics::primitives::pass::LightManager> lights;
        std::optional<graphics::primitives::scene::Camera> camera;
        assets::AssetLibrary assets; // updates itself each frame (Context::frameHooks())
        assets::Scope scope;
        std::vector<assets::AssetHandle<scene::Model>> models;

        int settle = 0;
        u64 capture_index = 0; // the presented frame to keep; 0 = not chosen yet
        u64 received = 0;
        std::vector<u8> captured;
        int frames = 0;

        explicit RenderTest(app::Context& app);
        ~RenderTest();
        void frame(app::Context& app);
        void finish(app::Context& app);

        RenderTest(const RenderTest&) = delete;
        RenderTest& operator=(const RenderTest&) = delete;
};

RenderTest::RenderTest(app::Context& app) : assets(app.frameHooks()) {
    app::CliParser cli{app.argc(), app.argv()};
    cli.defineArg<bool>("update");
    cli.parse();
    update = cli.arg<bool>("update").value_or(false);
    golden = fs::path(__FILE__).parent_path() / "golden" / (std::string(kScene) + ".png");

    dir = fs::temp_directory_path() / ("render_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    for (u32 i = 0; i < kModels; i++) {
        sandbox::writeModel(dir, i);
        sandbox::writeTga(dir / ("t" + std::to_string(i) + ".tga"), 64, i);
    }

    renderer.emplace();
    renderer->setSkybox(graphics::primitives::scene::Skybox{});
    lights.emplace();
    lights->build();
    camera.emplace(
        1.0472f, static_cast<f32>(kWidth) / static_cast<f32>(kHeight), 0.1f, 100.0f, Eigen::Vector3f{0.0f, 2.6f, 3.4f},
        Eigen::Vector3f{0.0f, -0.6f, -0.8f}, Eigen::Vector3f{0.0f, 1.0f, 0.0f}
    );
    recorder.emplace(graphics::Recorder::Config{
        .width = kWidth,
        .height = kHeight,
        .on_frame =
            [this](std::span<const u8> rgba) {
                received++;
                if (received == capture_index) {
                    captured.assign(rgba.begin(), rgba.end());
                }
            },
    });

    assets::loaders::registerDefaultLoaders(assets);
    scope = assets.createScope();
    for (u32 i = 0; i < kModels; i++) {
        models.push_back(scope.load<scene::Model>(dir / ("m" + std::to_string(i) + ".gltf")));
    }
}

RenderTest::~RenderTest() {
    scope.release();
    assets.clear();
    std::error_code error;
    fs::remove_all(dir, error);
}

void RenderTest::finish(app::Context& app) {
    recorder->finish(); // reads back every frame still in flight
    app.quit();
    if (captured.size() != usize{kWidth} * kHeight * 4) {
        std::printf("FAIL render_test: no frame captured\n");
        g_exit_code = 1;
        return;
    }
    if (update) {
        fs::create_directories(golden.parent_path());
        stbi_write_png(golden.c_str(), kWidth, kHeight, 4, captured.data(), kWidth * 4);
        std::printf("render_test: saved %s\n", golden.c_str());
        return;
    }

    int w = 0, h = 0, channels = 0;
    u8* expected = stbi_load(golden.c_str(), &w, &h, &channels, 4);
    if (expected == nullptr || w != static_cast<int>(kWidth) || h != static_cast<int>(kHeight)) {
        std::printf("FAIL render_test: no golden image %s at %ux%u (run with --update to save one)\n", golden.c_str(), kWidth, kHeight);
        stbi_image_free(expected);
        g_exit_code = 1;
        return;
    }
    std::vector<u8> diff(captured.size());
    usize differing = 0;
    int worst = 0;
    for (usize p = 0; p < usize{kWidth} * kHeight; p++) {
        int pixel_worst = 0;
        for (usize c = 0; c < 3; c++) {
            pixel_worst = std::max(pixel_worst, std::abs(static_cast<int>(captured[p * 4 + c]) - static_cast<int>(expected[p * 4 + c])));
        }
        worst = std::max(worst, pixel_worst);
        const bool differs = pixel_worst > kChannelTolerance;
        differing += differs ? 1 : 0;
        const u8 shade = static_cast<u8>(std::min(255, pixel_worst * 8));
        diff[p * 4 + 0] = differs ? 255 : shade;
        diff[p * 4 + 1] = differs ? 0 : shade;
        diff[p * 4 + 2] = differs ? 0 : shade;
        diff[p * 4 + 3] = 255;
    }
    stbi_image_free(expected);

    const f64 fraction = static_cast<f64>(differing) / static_cast<f64>(usize{kWidth} * kHeight);
    std::printf("render_test %s: %zu pixels differ (%.3f%%), largest channel difference %d\n", kScene, differing, fraction * 100.0, worst);
    if (fraction > kMaxDifferingFraction) {
        const fs::path out = fs::path(".build") / "render_test";
        fs::create_directories(out);
        const std::string actual_path = (out / (std::string(kScene) + "_actual.png")).string();
        const std::string diff_path = (out / (std::string(kScene) + "_diff.png")).string();
        stbi_write_png(actual_path.c_str(), kWidth, kHeight, 4, captured.data(), kWidth * 4);
        stbi_write_png(diff_path.c_str(), kWidth, kHeight, 4, diff.data(), kWidth * 4);
        std::printf("FAIL render_test: over %.1f%% of pixels differ; see %s and %s\n", kMaxDifferingFraction * 100.0, actual_path.c_str(), diff_path.c_str());
        g_exit_code = 1;
    }
}

void RenderTest::frame(app::Context& app) {
    if (++frames > 600) {
        std::printf("FAIL render_test: assets did not load within 600 frames\n");
        g_exit_code = 1;
        recorder->finish();
        app.quit();
        return;
    }
    if (recorder->finished()) {
        return;
    }

    renderer->beginFrame(*camera);
    renderer->setLights(*lights);
    for (u32 i = 0; i < models.size(); i++) {
        Eigen::Matrix4f placement = Eigen::Matrix4f::Identity();
        const u32 column = i % 3;
        const u32 row = i / 3;
        placement(0, 3) = (static_cast<f32>(column) - 1.0f) * 1.1f;
        placement(2, 3) = (static_cast<f32>(row) - 1.0f) * 1.1f;
        scene::submitModel(*renderer, assets, models[i], placement, camera->frustum());
    }
    recorder->present(*renderer);

    const bool loaded = scope.progress().complete();
    if (capture_index == 0 && loaded && ++settle > kSettleFrames) {
        capture_index = recorder->framesPresented(); // the frame just presented
        if (scope.progress().failed != 0) {
            std::printf("FAIL render_test: %zu assets failed to load\n", scope.progress().failed);
            g_exit_code = 1;
        }
        finish(app);
    }
}

} // namespace

int main(int argc, char** argv) {
    initLog(1024 * 1024);
    app::Application<RenderTest> app{{.width = static_cast<int>(kWidth), .height = static_cast<int>(kHeight), .title = "render_test", .resizable = false}, argc, argv};
    app.run();
    return g_exit_code;
}
