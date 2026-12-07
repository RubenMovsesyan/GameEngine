#pragma once

#include <imgui.h>

#include <algorithm>

namespace cooker::gui {

struct Rect {
        float x = 0, y = 0, w = 0, h = 0;
};

// The window's fixed split, in ImGui units (logical pixels):
//
//   +----------+----------------+----------+
//   | browser  |  preview       | settings |
//   +----------+----------------+----------+
//   | log                                  |
//   +--------------------------------------+
//
// Recomputed every frame from the display size, so it follows window resizes. No docking.
struct Layout {
        Rect browser, preview, settings, log;
};

inline Layout computeLayout(float width, float height) {
    const float side = std::clamp(width * 0.2f, 200.0f, 360.0f);
    const float log = std::clamp(height * 0.2f, 100.0f, 240.0f);
    const float top = height - log;
    return {
        .browser = {0, 0, side, top},
        .preview = {side, 0, width - 2 * side, top},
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
