// The template game: the screen fades through the colours in project.yaml's game: section.
//
//   ./run                          the game
//   ./run --profile fast           with the fast profile laid over project.yaml
//   ./run --set game.fade_seconds=5
//   ./run --frames 60              quit after 60 frames
//   ./run --check-config           read every section, print what's wrong, exit (no window)
//
// It also loads game.logo, an asset name (relative to the project's assets.source), and exits
// with 1 if that fails: names are resolved the way the project says.

#define RLOG_IMPLEMENTATION // the engine logs through devtools' rlog: one program, one implementation
#include <rlog.h>

#include <engine/app/application.hpp>
#include <engine/app/cli_parser.hpp>
#include <engine/assets/asset_library.hpp>
#include <engine/assets/loaders/defaults.hpp>
#include <engine/graphics/primitives/scene/texture.hpp>
#include <engine/config/project.hpp>
#include <engine/graphics/presenter.hpp>
#include <engine/graphics/renderers/clear_renderer.hpp>
#include <idl/engine.hpp>
#include <idl/game.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>

namespace {

bool g_failed = false; // an asset the game needs didn't load: exit 1

// The game's State: app::Application builds it once the window and GPU are up (the project
// is read by then) and destroys it before they go down.
struct GameState {
        game::Game settings;
        assets::AssetLibrary assets;
        assets::AssetHandle<graphics::primitives::scene::Texture> logo;
        graphics::Presenter presenter;
        graphics::renderers::ClearRenderer renderer;
        std::optional<u32> frames_left;
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

        explicit GameState(app::Context& app)
            : settings(app.project().section<game::Game>("game")), assets(app.frameHooks(), assets::libraryConfig(app.project())) {
            assets::loaders::registerDefaultLoaders(assets);
            if (!settings.logo.empty()) {
                logo = assets.load<graphics::primitives::scene::Texture>(settings.logo);
            }
            app::CliParser cli{app.argc(), app.argv()}; // the project's flags are already taken out
            cli.defineArg<u32>("frames");
            cli.parse();
            frames_left = cli.arg<u32>("frames");
        }

        void frame(app::Context& app) {
            renderer.setColor(color());
            presenter.present(renderer);
            if (frames_left && (*frames_left)-- <= 1) {
                if (logo) {
                    assets.waitAll();
                    g_failed = assets.state(logo) != assets::AssetState::Ready; // the library logged why
                }
                app.quit();
            }
        }

        // Where the fade is now: between colors[i] and colors[i + 1], looping.
        sg_color color() const {
            if (settings.colors.empty()) {
                return {0.0f, 0.0f, 0.0f, 1.0f};
            }
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            const double position = seconds / settings.fade_seconds;
            const std::size_t count = settings.colors.size();
            const std::size_t i = static_cast<std::size_t>(position) % count;
            const game::Color& a = settings.colors[i];
            const game::Color& b = settings.colors[(i + 1) % count];
            const float t = static_cast<float>(position - std::floor(position));
            return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, 1.0f};
        }
};

// --check-config: every section this game reads, read once; what's wrong is printed. Add a
// line here for each section the game uses.
int checkConfig(int argc, char** argv) {
    const config::ProjectArguments arguments = config::Project::parseArguments(argc, argv, GAMEENGINE_PROJECT);
    const config::Project project(arguments.options);
    const assets::LibraryConfig library = assets::libraryConfig(project); // the assets: section
    const game::Game game = project.section<game::Game>("game");
    // Packed (a packaged game): no sources to look for; the packs were checked opening.
    if (library.mode != assets::AssetMode::Packed && !game.logo.empty() && !std::filesystem::is_regular_file(library.names.source(game.logo))) {
        project.report("game.logo", "no file " + library.names.source(game.logo).string());
    }
    const std::size_t errors = arguments.errors.size() + project.errors().size();
    std::printf("%s: %s\n", project.file().string().c_str(), errors == 0 ? "ok" : "has errors (above)");
    return errors == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    initLog(64 * 1024);
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--check-config") == 0) {
            return checkConfig(argc, argv);
        }
    }
    app::Application<GameState> app{{.title = "game"}, argc, argv};
    app.run();
    return g_failed ? 1 : 0;
}
