#include <apps/cooker/cooker.hpp>

#include <apps/cooker/cook/decode.hpp>

#include <engine/app/cli_parser.hpp>
#include <engine/assets/asset_library.hpp>
#include <engine/assets/ktx2.hpp>
#include <engine/config/project.hpp>
#include <engine/assets/loaders/image.hpp>

#include <imgui.h>
#include <sokol_app.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace cooker {

namespace {

using graphics::primitives::scene::PixelData;
using graphics::primitives::scene::Texture;

std::string megabytes(u64 bytes) {
    char text[32];
    if (bytes < 1000 * 1000) {
        std::snprintf(text, sizeof(text), "%.1f KB", static_cast<double>(bytes) / 1e3);
    } else {
        std::snprintf(text, sizeof(text), "%.2f MB", static_cast<double>(bytes) / 1e6);
    }
    return text;
}

// The format the preview uploads `format` as: the UNORM twin of an sRGB format, so the stored
// bytes reach the (non-sRGB) swapchain unchanged. See gui::PreviewPanel.
sg_pixel_format displayFormat(sg_pixel_format format) {
    switch (format) {
        case SG_PIXELFORMAT_SRGB8A8:
            return SG_PIXELFORMAT_RGBA8;
        case SG_PIXELFORMAT_BC7_SRGBA:
            return SG_PIXELFORMAT_BC7_RGBA;
        default:
            return format;
    }
}

std::string formatName(sg_pixel_format format) {
    const auto info = assets::ktx2::formatInfo(format);
    return info ? std::string(info->name) : std::to_string(static_cast<int>(format));
}

} // namespace

Cooker::Cooker(app::Context& context) {
    app::CliParser cli{context.argc(), context.argv()};
    cli.defineArg<std::string>("root");
    cli.defineArg<std::string>("out");
    cli.defineArg<std::string>("select");
    cli.defineArg<u32>("frames");
    cli.parse();
    // The project's naming (its assets: section), if there is a project file; --root and --out
    // override its source and cooked directories.
    if (!context.project().file().empty()) {
        m_names = assets::libraryConfig(context.project()).names;
    }
    assets::AssetNames::Layout layout = m_names.layout();
    if (const auto out = cli.arg<std::string>("out")) {
        layout.cooked_root = *out;
    }
    layout.cooked_root = std::filesystem::absolute(layout.cooked_root).lexically_normal();
    m_names = *assets::AssetNames::make(layout);
    m_quit_after = cli.arg<u32>("frames");
    if (const auto select = cli.arg<std::string>("select")) {
        m_select_on_scan = *select;
    }
    // The whole window is GUI: DebugUI is the engine's ImGui, so it stays on.
    context.debugUI().setVisible(true);
    m_preview_panel.source().empty = "select an image on the left";
    m_preview_panel.cooked().empty = "press Cook";
    const std::filesystem::path project_root = m_names.layout().source_root.empty() ? std::filesystem::path(".") : m_names.layout().source_root;
    setRoot(std::filesystem::absolute(cli.arg<std::string>("root").value_or(project_root.string())));
}

// --- the folder -----------------------------------------------------------------------------------

void Cooker::setRoot(const std::filesystem::path& root) {
    m_root = root.lexically_normal();
    assets::AssetNames::Layout layout = m_names.layout();
    layout.source_root = m_root;
    m_names = *assets::AssetNames::make(layout); // the pattern was already accepted
    m_browser.setScanning(m_root);
    m_preview_panel.source() = {.empty = "select an image on the left"};
    m_preview_panel.cooked() = {.empty = "press Cook"};
    m_cooked_for.reset();
    if (!std::filesystem::is_directory(m_root)) {
        m_log.add(gui::LogPanel::Level::Error, "%s is not a directory", m_root.string().c_str());
        m_browser.setFiles({});
        return;
    }
    if (m_scan.running()) { // let it finish, then scan again
        m_scan.requestStop();
        m_rescan = true;
        return;
    }
    m_scan.start([root = m_root](std::stop_token stop) { return cook::listSourceImages(root, gui::AssetBrowser::kMaxFiles + 1, stop); });
}

bool Cooker::pollScan() {
    auto files = m_scan.take();
    if (!files) {
        return false;
    }
    if (m_rescan) {
        m_rescan = false;
        setRoot(m_root);
        return false;
    }
    m_log.add(gui::LogPanel::Level::Info, "%zu source image(s) under %s", files->size(), m_root.string().c_str());
    m_browser.setFiles(std::move(*files));
    return true;
}

// --- the source pane ------------------------------------------------------------------------------

void Cooker::select(const std::filesystem::path& relative) {
    m_preview_panel.source() = {.empty = "loading..."};
    m_preview_panel.cooked() = {.empty = "press Cook"};
    m_cooked_for.reset();
    if (m_load.running()) {
        m_load_next = relative;
        return;
    }
    m_load.start([path = m_root / relative, relative, space = m_settings.color_space](std::stop_token) {
        LoadedSource loaded{.relative = relative, .pixels = std::unexpected(std::string("can't read the file"))};
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            return loaded;
        }
        const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        loaded.file_bytes = bytes.size();
        loaded.pixels = assets::loaders::decodeImage(bytes, space);
        return loaded;
    });
}

void Cooker::pollLoad() {
    auto loaded = m_load.take();
    if (!loaded) {
        return;
    }
    if (m_load_next) { // the selection moved on while this decoded
        const std::filesystem::path next = *std::exchange(m_load_next, std::nullopt);
        select(next);
        return;
    }
    if (loaded->relative != m_browser.selected()) {
        return;
    }
    gui::PreviewPanel::Pane& pane = m_preview_panel.source();
    if (!loaded->pixels) {
        pane = {.empty = "can't decode: " + loaded->pixels.error()};
        m_log.add(gui::LogPanel::Level::Error, "%s: %s", loaded->relative.string().c_str(), loaded->pixels.error().c_str());
        return;
    }
    PixelData& pixels = *loaded->pixels;
    const std::string info = std::to_string(pixels.width) + "x" + std::to_string(pixels.height) + " source, " + megabytes(loaded->file_bytes) +
                             " on disk, " + megabytes(pixels.bytes.size()) + " as RGBA8 with " + std::to_string(pixels.levels.size()) + " mips";
    pixels.format = displayFormat(pixels.format);
    pane = {.texture = Texture::tryCreate(std::move(pixels)), .info = info, .empty = "the GPU refused the texture (see stdout)"};
}

// --- cooking --------------------------------------------------------------------------------------

bool Cooker::busy() const {
    return m_cook.running() || m_cook_all.running();
}

void Cooker::cookSelected() {
    const auto selected = m_browser.selected();
    if (!selected || busy()) {
        return;
    }
    m_preview_panel.cooked() = {.empty = "cooking..."};
    m_cook.start([root = m_root, names = m_names, relative = *selected, settings = m_settings](std::stop_token) {
        SingleCook job{.relative = relative, .settings = settings, .result = std::unexpected(std::string())};
        const auto start = std::chrono::steady_clock::now();
        auto cooked = cook::cookSource(root / relative, settings);
        if (!cooked) {
            job.result = std::unexpected(cooked.error());
            return job;
        }
        const auto output = cook::cookedPath(names, relative, settings);
        if (!output) {
            job.result = std::unexpected("has no cooked name (assets.cooked.name)");
            return job;
        }
        CookedPreview preview{.format = cooked->cooked.format, .output = *output};
        if (auto written = cook::writeKtx2(cooked->cooked, preview.output); !written) {
            job.result = std::unexpected(written.error());
            return job;
        }
        preview.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::error_code error;
        preview.output_bytes = std::filesystem::file_size(preview.output, error);

        // What the cook lost: level 0 decoded on the CPU against the decoded source.
        const PixelData& source = cooked->source;
        const auto decoded = cook::decodeLevel(cooked->cooked.format, cooked->cooked.levels[0], source.width, source.height);
        if (decoded) {
            const auto level0 = std::span(source.bytes).subspan(source.levels[0].offset, source.levels[0].size);
            preview.psnr = cook::psnr(level0, *decoded, cook::storedChannels(cooked->cooked.format));
        }

        PixelData& pixels = preview.pixels;
        pixels.format = displayFormat(cooked->cooked.format);
        pixels.width = cooked->cooked.width;
        pixels.height = cooked->cooked.height;
        for (const std::vector<u8>& level : cooked->cooked.levels) {
            pixels.levels.push_back({pixels.bytes.size(), level.size()});
            pixels.bytes.insert(pixels.bytes.end(), level.begin(), level.end());
        }
        job.result = std::move(preview);
        return job;
    });
}

void Cooker::pollCook() {
    auto job = m_cook.take();
    if (!job) {
        return;
    }
    if (!job->result) {
        m_log.add(gui::LogPanel::Level::Error, "cook %s: %s", job->relative.string().c_str(), job->result.error().c_str());
        if (job->relative == m_browser.selected()) {
            m_preview_panel.cooked() = {.empty = "failed: " + job->result.error()};
        }
        return;
    }
    CookedPreview& cooked = *job->result;
    char psnr[32];
    std::snprintf(psnr, sizeof(psnr), std::isinf(cooked.psnr) ? "lossless" : "PSNR %.1f dB", cooked.psnr);
    m_log.add(gui::LogPanel::Level::Info, "cooked %s -> %s (%s, %s, %.2f s)", job->relative.string().c_str(), cooked.output.string().c_str(), megabytes(cooked.output_bytes).c_str(), psnr, cooked.seconds);
    if (job->relative != m_browser.selected()) {
        return;
    }
    m_cooked_for = job->relative;
    m_cooked_with = job->settings;
    m_cooked_info = formatName(cooked.format) + ", " + std::to_string(cooked.pixels.levels.size()) + " mips, " + megabytes(cooked.output_bytes) +
                    " on disk, " + psnr + ", " + std::to_string(static_cast<int>(cooked.seconds * 1000.0)) + " ms";
    const char* channels = cooked.format == SG_PIXELFORMAT_BC4_R ? " (R only)" : cooked.format == SG_PIXELFORMAT_BC5_RG ? " (R, G only)"
                                                                                                                        : "";
    m_cooked_info += channels;
    m_preview_panel.cooked() = {.texture = Texture::tryCreate(std::move(cooked.pixels)), .info = m_cooked_info, .empty = "this GPU can't sample " + formatName(cooked.format)};
}

void Cooker::cookAll() {
    if (busy()) {
        return;
    }
    m_all_done = 0;
    m_all_total = 0;
    m_log.add(gui::LogPanel::Level::Info, "cooking every image under %s into %s, as %s", m_root.string().c_str(), m_names.layout().cooked_root.string().c_str(),
              m_names.layout().cooked_name.c_str());
    m_cook_all.start([this, names = m_names, settings = m_settings](std::stop_token stop) {
        return cook::cookDirectory(names, settings, 0, [this](std::size_t done, std::size_t total) {
            m_all_total.store(total, std::memory_order_relaxed);
            m_all_done.store(done, std::memory_order_relaxed); }, stop);
    });
}

void Cooker::pollCookAll() {
    auto summary = m_cook_all.take();
    if (!summary) {
        return;
    }
    u64 source_bytes = 0;
    u64 output_bytes = 0;
    for (const auto& file : summary->cooked) {
        source_bytes += file.source_bytes;
        output_bytes += file.output_bytes;
    }
    for (const auto& [source, error] : summary->failed) {
        m_log.add(gui::LogPanel::Level::Error, "cook %s: %s", source.string().c_str(), error.c_str());
    }
    const std::size_t skipped = m_all_total.load() - summary->cooked.size() - summary->failed.size();
    m_log.add(summary->failed.empty() ? gui::LogPanel::Level::Info : gui::LogPanel::Level::Warning, "cook all: %zu cooked, %zu failed%s (%s of sources -> %s cooked)", summary->cooked.size(), summary->failed.size(), skipped > 0 ? ", cancelled" : "", megabytes(source_bytes).c_str(), megabytes(output_bytes).c_str());
}

// --- the frame ------------------------------------------------------------------------------------

void Cooker::frame(app::Context& context) {
    if (pollScan() && m_select_on_scan) {
        const std::filesystem::path wanted = *std::exchange(m_select_on_scan, std::nullopt);
        if (m_browser.select(wanted)) {
            select(wanted);
            cookSelected();
        } else {
            m_log.add(gui::LogPanel::Level::Error, "--select %s: not in the list", wanted.string().c_str());
        }
    }
    pollLoad();
    pollCook();
    pollCookAll();

    const bool working = m_scan.running() || m_load.running() || busy();
    if (working || m_quit_after) {
        context.keepAwake(); // progress to show; and --frames runs flat out
    }
    if (m_quit_after) {
        m_idle_frames = working ? 0 : m_idle_frames + 1;
        if (m_idle_frames == *m_quit_after) {
            context.quit();
        }
    }

    m_presenter.present(m_renderer, [&]() {
        context.debugUI().draw(context.width(), context.height(), sapp_frame_duration(), sapp_dpi_scale(), [&]() {
            const ImVec2 display = ImGui::GetIO().DisplaySize;
            const gui::Layout layout = gui::computeLayout(display.x, display.y, m_browser.width());

            const gui::AssetBrowser::Events events = m_browser.draw(layout.browser, gui::maxBrowserWidth(display.x));
            if (events.selection_changed) {
                select(*m_browser.selected());
            }
            if (events.choose_folder) {
                m_picker.open(m_root);
            }
            if (events.rescan) {
                setRoot(m_root);
            }
            if (const auto folder = m_picker.draw()) {
                setRoot(*folder);
            }

            const auto selected = m_browser.selected();
            if (m_cooked_for && m_cooked_for == selected) {
                m_preview_panel.cooked().info = m_cooked_with == m_settings ? m_cooked_info : m_cooked_info + "  [settings changed: Cook again]";
            }
            m_preview_panel.draw(layout.preview, selected);

            gui::SettingsPanel::Status status{.has_selection = selected.has_value(), .busy = busy()};
            if (m_cook_all.running()) {
                status.progress = {m_all_done.load(std::memory_order_relaxed), m_all_total.load(std::memory_order_relaxed)};
            }
            if (const auto format = cook::cookedFormat(m_settings); !format) {
                status.invalid = format.error();
            }
            std::filesystem::path out = m_names.layout().cooked_root;
            const auto action = m_settings_panel.draw(layout.settings, m_settings, out, status);
            if (out != m_names.layout().cooked_root) {
                assets::AssetNames::Layout changed = m_names.layout();
                changed.cooked_root = out;
                m_names = *assets::AssetNames::make(changed);
            }
            switch (action) {
                case gui::SettingsPanel::Action::Cook:
                    cookSelected();
                    break;
                case gui::SettingsPanel::Action::CookAll:
                    cookAll();
                    break;
                case gui::SettingsPanel::Action::Cancel:
                    m_cook_all.requestStop();
                    break;
                case gui::SettingsPanel::Action::None:
                    break;
            }
            m_log.draw(layout.log);
        });
    });
}

} // namespace cooker
