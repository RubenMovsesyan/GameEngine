#pragma once

#include <engine/graphics/primitives/pass/render_target.hpp>
#include <engine/graphics/renderer.hpp>

#include <sokol_gfx.h>

namespace cooker::preview {

// The cooker's renderer (a graphics::Renderer): the image behind the GUI. For now one pass
// that clears to the background colour -- the shape of engine's ClearRenderer, kept as the
// cooker's own type because it will grow cooker-specific passes: drawing the source and the
// cooked texture into the preview panel's rectangle, and a difference image between them.
//
// sokol_gfx is single-threaded: call every method from the frame thread.
class PreviewRenderer {
    public:
        // Records this frame's passes at width x height pixels and returns the image. Does not
        // call sg_commit() (the Presenter does).
        sg_view render(int width, int height);

    private:
        int m_width = 0;
        int m_height = 0;
        graphics::primitives::pass::RenderTarget m_target;
};

static_assert(graphics::Renderer<PreviewRenderer>);

} // namespace cooker::preview
