#include <graphics/renderers/vector_renderer.hpp>

namespace graphics::renderers {

void VectorRenderer::submit(const primitives::scene::DrawList& list) {
    m_background = list.background;
    m_runs.clear();
    forEachBatch([](auto& batch) { batch.clear(); });

    for (const primitives::scene::DrawItem& item : list.items) {
        std::visit(
            [&]<typename S>(const S& shape) {
                constexpr std::size_t index = batchIndexFor<S>();
                const u32 instance = std::get<index>(m_batches).add(shape, item);
                if (!m_runs.empty() && m_runs.back().batch == index) {
                    m_runs.back().count++;
                } else {
                    m_runs.push_back({index, instance, 1});
                }
            },
            item.shape
        );
    }

    forEachBatch([](auto& batch) { batch.upload(); });
}

sg_view VectorRenderer::render(int width, int height) {
    if (width <= 0 || height <= 0) {
        return sg_view{};
    }
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        m_target = primitives::pass::makeColorTarget(width, height, SG_PIXELFORMAT_RGBA8, "vector renderer target");
    }

    sg_pass pass = {};
    pass.action.colors[0].load_action = SG_LOADACTION_CLEAR;
    pass.action.colors[0].clear_value = {m_background.x(), m_background.y(), m_background.z(), m_background.w()};
    pass.attachments.colors[0] = *m_target.attachment;
    pass.label = "vector pass";
    sg_begin_pass(&pass);

    const vector::BatchFrame frame{m_camera.viewProjection(width, height), width, height};
    for (const Run& run : m_runs) {
        drawRun(run, frame, std::make_index_sequence<std::tuple_size_v<Batches>>{});
    }

    sg_end_pass();
    return *m_target.texture;
}

} // namespace graphics::renderers
