#define RLOG_IMPLEMENTATION
#include <rlog.h>

#include <engine/app/application.hpp>
#include <engine/app/cli_parser.hpp>
#include <engine/assets/asset_library.hpp>
#include <engine/assets/ktx2.hpp>
#include <engine/assets/loaders/defaults.hpp>
#include <engine/graphics/presenter.hpp>
#include <engine/graphics/primitives/scene/texture.hpp>
#include <engine/graphics/renderers/clear_renderer.hpp>

#include <imgui.h>
#include <sokol_app.h>
#include <sokol_gfx.h>
#include <sokol_imgui.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

// Loads textures through the AssetLibrary -- cooked .ktx2 files by default -- uploads them and
// draws each, full size and minified (so every mip level is sampled), then quits. It fails
// (exit 1) if any texture doesn't load or comes out a different size than its file says.
//
//   ./run texture_test                     the checked-in fixtures (asset_test/fixtures/*.ktx2)
//   ./run texture_test --dir <dir>         every .ktx2 under <dir> instead
//   ./run texture_test --frames 60         quit after 60 frames once everything is loaded (default 30)
//
// ./check gpu runs it under the Vulkan validation layer, uploading three ways: on decode
// workers (the default), on the frame thread (GAMEENGINE_WORKER_UPLOADS=0), and through
// sokol's own allocation (GAMEENGINE_VMA=0).

namespace {

namespace fs = std::filesystem;
using graphics::primitives::scene::Texture;

int g_exit = 0;

struct Loaded {
        fs::path file;
        assets::AssetHandle<Texture> handle;
};

struct TextureTest {
        assets::AssetLibrary library;
        graphics::Presenter presenter;
        graphics::renderers::ClearRenderer renderer;
        std::vector<Loaded> textures;
        sg_sampler sampler{};
        u32 frames_after_load = 30;
        bool checked = false;

        explicit TextureTest(app::Context& app) : library(app.frameHooks(), assets::libraryConfig(app.project())) {
            app::CliParser cli{app.argc(), app.argv()};
            cli.defineArg<std::string>("dir");
            cli.defineArg<u32>("frames");
            cli.parse();
            frames_after_load = cli.arg<u32>("frames").value_or(30);
            const fs::path dir = cli.arg<std::string>("dir").value_or((fs::path(GAMEENGINE_PROJECT).parent_path() / "asset_test" / "fixtures").string());

            assets::loaders::registerDefaultLoaders(library);
            std::vector<fs::path> files;
            for (const auto& entry : fs::recursive_directory_iterator(dir)) {
                if (entry.is_regular_file() && entry.path().extension() == ".ktx2") {
                    files.push_back(entry.path());
                }
            }
            std::ranges::sort(files);
            if (files.empty()) {
                RLOG(LL_ERROR, "texture_test: no .ktx2 files under %s", dir.string().c_str());
                g_exit = 1;
            }
            for (const fs::path& file : files) {
                textures.push_back({file, library.load<Texture>(fs::absolute(file))});
            }

            sg_sampler_desc desc = {};
            desc.min_filter = SG_FILTER_LINEAR;
            desc.mag_filter = SG_FILTER_LINEAR;
            desc.mipmap_filter = SG_FILTER_LINEAR;
            desc.label = "texture_test";
            sampler = sg_make_sampler(&desc);
            app.debugUI().setVisible(true);
        }

        ~TextureTest() { sg_destroy_sampler(sampler); }

        // Once nothing is loading: every texture Ready, the size and mip count its file has.
        void check() {
            for (const Loaded& loaded : textures) {
                const auto texture = library.get(loaded.handle);
                if (library.state(loaded.handle) != assets::AssetState::Ready || texture == nullptr) {
                    RLOG(LL_ERROR, "texture_test: %s did not load", loaded.file.string().c_str());
                    g_exit = 1;
                    continue;
                }
                std::printf("texture_test: %s: %ux%u, %u levels, %zu bytes\n", loaded.file.filename().string().c_str(), texture->width(), texture->height(), texture->mipLevels(), texture->byteSize());
                std::ifstream in(loaded.file, std::ios::binary);
                const std::vector<u8> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
                const auto view = assets::ktx2::parse(bytes);
                if (!view || texture->width() != view->width || texture->height() != view->height || texture->mipLevels() != view->levels.size()) {
                    RLOG(LL_ERROR, "texture_test: %s: the texture isn't the file's size and mip count", loaded.file.string().c_str());
                    g_exit = 1;
                }
            }
        }

        void frame(app::Context& app) {
            app.keepAwake();
            const bool loading = std::ranges::any_of(textures, [&](const Loaded& loaded) {
                const assets::AssetState state = library.state(loaded.handle);
                return state == assets::AssetState::Loading || state == assets::AssetState::Uploading;
            });
            if (!loading && !checked) {
                check();
                checked = true;
            }
            if (checked && frames_after_load-- == 0) {
                app.quit();
            }
            presenter.present(renderer, [&] {
                app.debugUI().draw(app.width(), app.height(), sapp_frame_duration(), sapp_dpi_scale(), [&] {
                    ImGui::Begin("textures");
                    for (const Loaded& loaded : textures) {
                        const auto texture = library.get(loaded.handle);
                        if (texture == nullptr) {
                            continue;
                        }
                        const ImTextureID id = simgui_imtextureid_with_sampler(texture->view(), sampler);
                        const ImVec2 full(static_cast<float>(texture->width()), static_cast<float>(texture->height()));
                        ImGui::TextUnformatted(loaded.file.filename().string().c_str());
                        ImGui::Image(id, full);
                        ImGui::SameLine();
                        ImGui::Image(id, ImVec2(full.x / 4, full.y / 4)); // minified: the small levels
                    }
                    ImGui::End();
                });
            });
        }
};

} // namespace

int main(int argc, char** argv) {
    initLog(1024 * 1024);
    app::Application<TextureTest> app{{.title = "texture_test"}, argc, argv};
    app.run();
    return g_exit;
}
