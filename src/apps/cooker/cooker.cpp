#include <apps/cooker/cooker.hpp>

#include <engine/app/cli_parser.hpp>
#include <engine/assets/loaders/defaults.hpp>

#include <imgui.h>
#include <sokol_app.h>

#include <optional>
#include <string>

namespace cooker {

namespace {

struct Args {
        std::filesystem::path root;
        std::optional<u32> frames;
};

Args parseArgs(app::Context& context) {
    app::CliParser cli{context.argc(), context.argv()};
    cli.defineArg<std::string>("root");
    cli.defineArg<u32>("frames");
    cli.parse();
    return {std::filesystem::absolute(cli.arg<std::string>("root").value_or(".")), cli.arg<u32>("frames")};
}

} // namespace

Cooker::Cooker(app::Context& context) : m_assets(context.frameHooks()) {
    const Args args = parseArgs(context);
    m_root = args.root;
    m_quit_after = args.frames;
    assets::loaders::registerDefaultLoaders(m_assets);
    // The whole window is GUI: DebugUI is the engine's ImGui, so it stays on.
    context.debugUI().setVisible(true);

    if (!std::filesystem::is_directory(m_root)) {
        m_log.add(gui::LogPanel::Level::Error, "--root %s is not a directory", m_root.string().c_str());
        return;
    }
    const std::size_t count = m_browser.scan(m_root);
    m_log.add(gui::LogPanel::Level::Info, "found %zu source image(s) under %s", count, m_root.string().c_str());
    m_log.add(gui::LogPanel::Level::Warning, "cooking isn't implemented yet: this is the application skeleton");
}

void Cooker::frame(app::Context& context) {
    if (m_quit_after && m_frames++ == *m_quit_after) {
        context.quit();
    }
    m_presenter.present(m_renderer, [&]() {
        context.debugUI().draw(context.width(), context.height(), sapp_frame_duration(), sapp_dpi_scale(), [&]() {
            const ImVec2 display = ImGui::GetIO().DisplaySize;
            const gui::Layout layout = gui::computeLayout(display.x, display.y);

            if (m_browser.draw(layout.browser)) {
                m_log.add(gui::LogPanel::Level::Info, "selected %s", m_browser.selected()->string().c_str());
            }
            const auto selected = m_browser.selected();
            m_preview_panel.draw(layout.preview, selected);
            m_settings_panel.draw(layout.settings, selected, m_settings);
            m_log.draw(layout.log);
        });
    });
}

} // namespace cooker
