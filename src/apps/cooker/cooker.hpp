#pragma once

#include <apps/cooker/cook_settings.hpp>
#include <apps/cooker/gui/asset_browser.hpp>
#include <apps/cooker/gui/log_panel.hpp>
#include <apps/cooker/gui/preview_panel.hpp>
#include <apps/cooker/gui/settings_panel.hpp>
#include <apps/cooker/preview/preview_renderer.hpp>

#include <engine/app/application.hpp>
#include <engine/assets/asset_library.hpp>
#include <engine/graphics/presenter.hpp>

#include <common.h>

#include <filesystem>
#include <optional>

namespace cooker {

// The cooker application's State (app::Application<Cooker>): a window with an asset browser,
// a source/cooked preview, the cook settings for the selected texture, and a log.
//
// Skeleton only: the panels and the preview are wired, nothing cooks yet. See
// src/apps/cooker/docs/index.html.
//
//   ./run cooker [--root <dir>]     browse <dir> (default: the current directory)
//   ./run cooker --frames N         quit after N frames (./check gpu's smoke test)
class Cooker {
    public:
        explicit Cooker(app::Context& context);

        void frame(app::Context& context);

    private:
        std::filesystem::path m_root;
        std::optional<u32> m_quit_after;
        u32 m_frames = 0;
        // Source images for the preview, once it draws them. Updates itself every frame.
        assets::AssetLibrary m_assets;

        CookSettings m_settings;

        gui::AssetBrowser m_browser;
        gui::PreviewPanel m_preview_panel;
        gui::SettingsPanel m_settings_panel;
        gui::LogPanel m_log;

        preview::PreviewRenderer m_renderer;
        graphics::Presenter m_presenter;
};

static_assert(app::AppState<Cooker>);

} // namespace cooker
