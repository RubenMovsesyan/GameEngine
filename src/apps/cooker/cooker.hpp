#pragma once

#include <libs/cook/cook.hpp>
#include <libs/cook/settings.hpp>
#include <apps/cooker/gui/asset_browser.hpp>
#include <apps/cooker/gui/folder_picker.hpp>
#include <apps/cooker/gui/log_panel.hpp>
#include <apps/cooker/gui/preview_panel.hpp>
#include <apps/cooker/gui/settings_panel.hpp>
#include <apps/cooker/job.hpp>
#include <apps/cooker/preview/preview_renderer.hpp>

#include <engine/app/application.hpp>
#include <engine/assets/asset_names.hpp>
#include <engine/graphics/presenter.hpp>

#include <common.h>

#include <atomic>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace cooker {

// The cooker application's State (app::Application<Cooker>): a window with an asset browser,
// the selected image as source and as cooked, the cook settings, and a log. Listing a folder,
// decoding the selected image and cooking all run on background Jobs; the frame thread only
// polls them and uploads what they made. See src/apps/cooker/docs/index.html.
//
//   ./run cooker [--root <dir>] [--out <dir>]   browse <dir> (default .), cook into <out> (default .cooked)
//   ./run cooker --select <file>                 once listed, select <file> (relative to the root) and cook it
//   ./run cooker --frames N                      quit N frames after the last job finished (./check gpu)
class Cooker {
    public:
        // The window's frame pacing: 60 fps while used, 20 when idle (app::Context::FramePacing).
        static constexpr app::Context::FramePacing kPacing = {.active_fps = 60.0f, .idle_fps = 20.0f, .idle_after_seconds = 0.5f};

        explicit Cooker(app::Context& context);

        void frame(app::Context& context);

    private:
        // What the jobs hand back to the frame thread. PixelData is ready to upload as is.
        struct LoadedSource {
                std::filesystem::path relative;
                std::expected<graphics::primitives::scene::PixelData, std::string> pixels;
                u64 file_bytes = 0;
        };
        struct CookedPreview {
                graphics::primitives::scene::PixelData pixels; // the cooked levels, as the GPU shows them
                sg_pixel_format format = SG_PIXELFORMAT_NONE;  // as written
                std::filesystem::path output;
                u64 output_bytes = 0;
                double psnr = 0.0; // level 0 against the decoded source
                double seconds = 0.0;
        };
        struct SingleCook {
                std::filesystem::path relative;
                cook::CookSettings settings;
                std::expected<CookedPreview, std::string> result;
        };

        void setRoot(const std::filesystem::path& root);
        bool pollScan();
        void select(const std::filesystem::path& relative);
        void pollLoad();
        void cookSelected();
        void pollCook();
        void cookAll();
        void pollCookAll();
        bool busy() const;

        std::filesystem::path m_root;  // the folder shown: the source root
        assets::AssetNames m_names;    // where cooked files go, and their names: m_root's, with the project's layout
        std::optional<std::filesystem::path> m_select_on_scan; // --select
        std::optional<u32> m_quit_after;
        u32 m_idle_frames = 0;

        cook::CookSettings m_settings;

        gui::AssetBrowser m_browser;
        gui::FolderPicker m_picker;
        gui::PreviewPanel m_preview_panel;
        gui::SettingsPanel m_settings_panel;
        gui::LogPanel m_log;

        // Which source / settings the cooked pane shows, to mark it stale when they change.
        std::optional<std::filesystem::path> m_cooked_for;
        cook::CookSettings m_cooked_with;
        std::string m_cooked_info;

        std::atomic<std::size_t> m_all_done{0};
        std::atomic<std::size_t> m_all_total{0};
        bool m_rescan = false;                            // the root changed during a scan
        std::optional<std::filesystem::path> m_load_next; // the selection changed during a load
        Job<std::vector<std::filesystem::path>> m_scan;
        Job<LoadedSource> m_load;
        Job<SingleCook> m_cook;
        Job<cook::CookSummary> m_cook_all;

        preview::PreviewRenderer m_renderer;
        graphics::Presenter m_presenter;
};

static_assert(app::AppState<Cooker>);

} // namespace cooker
