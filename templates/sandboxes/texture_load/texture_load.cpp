#define RLOG_IMPLEMENTATION
#include <rlog.h>

#include <engine/app/application.hpp>
#include <engine/app/cli_parser.hpp>
#include <engine/assets/asset_library.hpp>
#include <engine/assets/loaders/defaults.hpp>
#include <engine/assets/loaders/image.hpp>
#include <engine/graphics/presenter.hpp>
#include <engine/graphics/primitives/scene/texture.hpp>
#include <engine/graphics/renderers/clear_renderer.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Load time, source vs. cooked: every image under a directory, loaded into one Scope by one
// AssetLibrary in AssetMode::Source, then again in AssetMode::Cooked. Each mode loads twice --
// a warm-up, then the measured run -- so the files are in the page cache both times.
//
//   ./run texture_load                    the images under textures/ (sandbox.yaml: test_assets/textures)
//   ./run texture_load --dir <name>       another directory, an asset name under assets.source
//   ./run texture_load --json <file>      also write the numbers as JSON
//
// Cook the textures first, both ways (the lookup takes the colour space from the name, below):
//   ./run cooker --cook test_assets --out test_assets/.cooked --color srgb
//   ./run cooker --cook test_assets --out test_assets/.cooked --color linear
//
// A texture whose file name has "_diff" is colour (sRGB); anything else is data (linear). Good
// enough to measure with until per-texture cook settings exist.

namespace {

namespace fs = std::filesystem;
using graphics::primitives::scene::Texture;

double cpuSeconds() {
    timespec now{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &now);
    return static_cast<double>(now.tv_sec) + static_cast<double>(now.tv_nsec) * 1e-9;
}

struct Result {
        const char* mode = "";
        double wall_ms = 0;
        double cpu_ms = 0;     // the whole process: decode workers, the library, the frame thread
        double update_ms = 0;  // in update(): uploads on the frame thread
        u64 read_bytes = 0;    // the files the run read: the source or the cooked file
        usize gpu_bytes = 0;   // resident once loaded
        usize failed = 0;
        assets::loaders::CookedStats cooked;
};

struct Run {
        assets::AssetMode mode;
        bool measured;
};

struct TextureLoad {
        assets::LibraryConfig config;
        std::vector<assets::AssetPath> names;
        std::vector<Run> runs = {{assets::AssetMode::Source, false}, {assets::AssetMode::Source, true}, {assets::AssetMode::Cooked, false}, {assets::AssetMode::Cooked, true}};
        usize run = 0;
        std::unique_ptr<assets::AssetLibrary> library;
        std::unique_ptr<assets::Scope> scope;
        std::chrono::steady_clock::time_point start;
        double cpu_start = 0;
        double update_ms = 0;
        std::vector<Result> results;
        std::string json;
        graphics::Presenter presenter;
        graphics::renderers::ClearRenderer renderer;

        explicit TextureLoad(app::Context& app) : config(assets::libraryConfig(app.project())) {
            app::CliParser cli{app.argc(), app.argv()};
            cli.defineArg<std::string>("dir");
            cli.defineArg<std::string>("json");
            cli.parse();
            json = cli.arg<std::string>("json").value_or("");
            const fs::path dir = config.names.source(cli.arg<std::string>("dir").value_or("textures"));
            for (const auto& entry : fs::recursive_directory_iterator(dir)) {
                const std::string extension = entry.path().extension().string();
                if (entry.is_regular_file() && (extension == ".jpg" || extension == ".png" || extension == ".tga")) {
                    const auto name = config.names.name(entry.path());
                    if (name) {
                        const bool colour = entry.path().filename().string().find("_diff") != std::string::npos;
                        names.push_back({*name, colour ? "srgb" : "linear"});
                    }
                }
            }
            std::ranges::sort(names, {}, &assets::AssetPath::file);
            std::printf("texture_load: %zu textures under %s\n", names.size(), dir.string().c_str());
            if (names.empty()) {
                app.quit();
            }
        }

        void startRun() {
            assets::LibraryConfig run_config = config;
            run_config.mode = runs[run].mode;
            run_config.memory_budget = usize{16} << 30; // everything stays resident: we measure loading, not eviction
            run_config.hot_reload = false;
            scope.reset();
            library.reset();
            library = std::make_unique<assets::AssetLibrary>(run_config);
            assets::loaders::registerDefaultLoaders(*library);
            assets::loaders::resetCookedStats();
            update_ms = 0;
            start = std::chrono::steady_clock::now();
            cpu_start = cpuSeconds();
            scope = std::make_unique<assets::Scope>(library->createScope());
            for (const assets::AssetPath& name : names) {
                (void)scope->load<Texture>(name);
            }
        }

        // Bytes the run read: per texture, its cooked file when the lookup took it, else its source.
        u64 readBytes() const {
            u64 total = 0;
            std::error_code error;
            for (const assets::AssetPath& name : names) {
                const fs::path source = config.names.source(name.file);
                const auto cooked = config.names.cooked(name.file, name.label);
                const bool used_cooked = runs[run].mode == assets::AssetMode::Cooked && cooked && fs::exists(*cooked, error);
                total += fs::file_size(used_cooked ? *cooked : source, error);
            }
            return total;
        }

        void finishRun() {
            const auto stats = library->stats();
            Result result{
                .mode = runs[run].mode == assets::AssetMode::Cooked ? "cooked" : "source",
                .wall_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
                .cpu_ms = (cpuSeconds() - cpu_start) * 1000.0,
                .update_ms = update_ms,
                .read_bytes = readBytes(),
                .gpu_bytes = stats.resident_bytes,
                .failed = scope->progress().failed,
                .cooked = assets::loaders::cookedStats(),
            };
            if (runs[run].measured) {
                results.push_back(result);
            }
        }

        void report() const {
            std::printf("\n%-8s %10s %10s %10s %12s %12s  %s\n", "mode", "wall ms", "cpu ms", "update ms", "read MB", "GPU MB", "lookup");
            for (const Result& r : results) {
                std::printf("%-8s %10.0f %10.0f %10.1f %12.1f %12.1f  cooked %llu, missing %llu, stale %llu, unusable %llu%s\n", r.mode, r.wall_ms, r.cpu_ms, r.update_ms, static_cast<double>(r.read_bytes) / 1e6,
                            static_cast<double>(r.gpu_bytes) / 1e6, static_cast<unsigned long long>(r.cooked.cooked), static_cast<unsigned long long>(r.cooked.missing), static_cast<unsigned long long>(r.cooked.stale),
                            static_cast<unsigned long long>(r.cooked.unusable), r.failed != 0 ? "  FAILED LOADS" : "");
            }
            if (results.size() == 2 && results[1].wall_ms > 0) {
                std::printf("cooked vs source: %.1fx faster to load, %.1fx less GPU memory\n", results[0].wall_ms / results[1].wall_ms,
                            results[1].gpu_bytes == 0 ? 0.0 : static_cast<double>(results[0].gpu_bytes) / static_cast<double>(results[1].gpu_bytes));
            }
            if (!json.empty()) {
                std::ofstream out(json);
                out << "{\n";
                for (usize i = 0; i < results.size(); ++i) {
                    const Result& r = results[i];
                    out << "  \"" << r.mode << "\": {\"wall_ms\": " << r.wall_ms << ", \"cpu_ms\": " << r.cpu_ms << ", \"update_ms\": " << r.update_ms << ", \"read_bytes\": " << r.read_bytes
                        << ", \"gpu_bytes\": " << r.gpu_bytes << ", \"failed\": " << r.failed << ", \"cooked\": " << r.cooked.cooked << ", \"missing\": " << r.cooked.missing
                        << ", \"stale\": " << r.cooked.stale << ", \"unusable\": " << r.cooked.unusable << "}" << (i + 1 < results.size() ? ",\n" : "\n");
                }
                out << "}\n";
            }
        }

        void frame(app::Context& app) {
            app.keepAwake();
            if (names.empty()) {
                return;
            }
            if (!library) {
                startRun();
            }
            const auto before = std::chrono::steady_clock::now();
            library->update();
            update_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before).count();
            if (scope->progress().complete()) {
                finishRun();
                if (++run == runs.size()) {
                    report();
                    scope.reset();
                    library.reset();
                    app.quit();
                } else {
                    startRun();
                }
            }
            presenter.present(renderer);
        }
};

} // namespace

int main(int argc, char** argv) {
    initLog(1024 * 1024);
    app::Application<TextureLoad> app{{.title = "texture_load"}, argc, argv};
    app.run();
    return 0;
}
