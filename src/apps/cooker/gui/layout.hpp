#pragma once

#include <imgui.h>

#include <algorithm>

namespace cooker::gui {

struct Rect {
        float x = 0, y = 0, w = 0, h = 0;
};

// The window's split, in ImGui units (logical pixels):
//
//   +----------+----------------+----------+
//   | browser  |  preview       | settings |
//   +----------+----------------+----------+
//   | log                                  |
//   +--------------------------------------+
//
// Recomputed every frame from the display size, so it follows window resizes. The browser's
// width is the user's (drag its right edge; AssetBrowser keeps it), clamped so the preview
// keeps kMinPreview. No docking.
struct Layout {
        Rect browser, preview, settings, log;
};

inline constexpr float kMinBrowser = 160.0f;
inline constexpr float kMinPreview = 200.0f;

// The browser's widest allowed width in a window `width` wide.
inline float maxBrowserWidth(float width) {
    const float side = std::clamp(width * 0.2f, 220.0f, 360.0f);
    return std::max(kMinBrowser, width - side - kMinPreview);
}

// `browser_width` 0: the default (a quarter of the window).
inline Layout computeLayout(float width, float height, float browser_width) {
    const float side = std::clamp(width * 0.2f, 220.0f, 360.0f);
    const float browser = std::clamp(browser_width > 0.0f ? browser_width : width * 0.25f, kMinBrowser, maxBrowserWidth(width));
    const float log = std::clamp(height * 0.2f, 100.0f, 240.0f);
    const float top = height - log;
    return {
        .browser = {0, 0, browser, top},
        .preview = {browser, 0, std::max(width - browser - side, 1.0f), top},
        .settings = {width - side, 0, side, top},
        .log = {0, top, width, log},
    };
}

// ImGui::Begin for a panel pinned to `rect`: no title-bar dragging, resizing or collapsing.
// Always pair with ImGui::End(), whatever this returns.
inline bool beginPanel(const char* name, const Rect& rect, ImGuiWindowFlags extra = 0) {
    ImGui::SetNextWindowPos({rect.x, rect.y});
    ImGui::SetNextWindowSize({rect.w, rect.h});
    return ImGui::Begin(name, nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus | extra);
}

} // namespace cooker::gui
