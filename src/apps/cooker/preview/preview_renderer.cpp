#include <apps/cooker/preview/preview_renderer.hpp>

namespace cooker::preview {

sg_view PreviewRenderer::render(int width, int height) {
    if (width <= 0 || height <= 0) {
        return sg_view{};
    }
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        m_target = graphics::primitives::pass::makeColorTarget(width, height, SG_PIXELFORMAT_RGBA8, "cooker preview target");
    }

    sg_pass pass = {};
    pass.action.colors[0].load_action = SG_LOADACTION_CLEAR;
    pass.action.colors[0].clear_value = {0.11f, 0.11f, 0.13f, 1.0f};
    pass.attachments.colors[0] = *m_target.attachment;
    pass.label = "cooker preview background";
    sg_begin_pass(&pass);
    sg_end_pass();

    return *m_target.texture;
}

} // namespace cooker::preview
