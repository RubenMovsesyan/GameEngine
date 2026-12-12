#pragma once

// Dear ImGui (MIT): the debug UI and the tools' windows. Its sokol backend (sokol_imgui.h) is
// implemented in the engine's gpu/sokol.cpp, not here.

#include "../library.hpp"

namespace gameengine::lib {

inline LibrarySpec imgui() {
    return {
        .name = "imgui",
        .externals = {"imgui"},
        .sources = {
            "external/imgui/imgui.cpp",
            "external/imgui/imgui_draw.cpp",
            "external/imgui/imgui_tables.cpp",
            "external/imgui/imgui_widgets.cpp",
        },
    };
}

} // namespace gameengine::lib
