#pragma once

#include <apps/cooker/gui/layout.hpp>

#include <engine/gpu/handle.hpp>
#include <engine/graphics/primitives/scene/texture.hpp>

#include <filesystem>
#include <optional>
#include <string>

namespace cooker::gui {

// The centre panel: the selected texture as its source (left) and as cooked (right), side by
// side at the same zoom and scroll, each with a line of facts under it.
//
// The textures are shown as stored, without sRGB decoding (the Cooker uploads SRGB8A8 and
// BC7_SRGBA under their UNORM twins): the swapchain isn't sRGB, so the stored bytes are what
// should reach the screen. Filtering at Fit is therefore done on gamma-encoded values --
// fine for a preview. Zooms of 1x and up sample nearest, so BC blocks are visible.
// Frame thread only (holds GPU textures and samplers).
class PreviewPanel {
    public:
        struct Pane {
                std::optional<graphics::primitives::scene::Texture> texture;
                std::string info;  // under the image
                std::string empty; // centred, when there's no texture
        };

        PreviewPanel();

        Pane& source() { return m_source; }
        Pane& cooked() { return m_cooked; }

        void draw(const Rect& rect, const std::optional<std::filesystem::path>& selected);

    private:
        enum class Zoom {
            Fit,
            X1,
            X2,
            X4,
            X8,
        };

        void drawPane(const char* id, const Pane& pane, ImVec2 size, bool leader);

        Pane m_source;
        Pane m_cooked;
        Zoom m_zoom = Zoom::Fit;
        ImVec2 m_scroll{}; // the source pane's, copied to the cooked one
        gpu::SamplerHandle m_linear;
        gpu::SamplerHandle m_nearest;
};

} // namespace cooker::gui
