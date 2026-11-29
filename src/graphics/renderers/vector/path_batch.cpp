#include <graphics/renderers/vector/path_batch.hpp>

namespace graphics::renderers::vector {

u32 PathBatch::add(const Shape& shape, const primitives::scene::DrawItem& item) {
    m_instances.push_back({item.transform, shape, item.paint, item.opacity});
    return static_cast<u32>(m_instances.size() - 1);
}

void PathBatch::upload() {
    // TODO: tessellate fills and strokes into one vertex buffer, recording each instance's vertex range.
}

void PathBatch::draw(u32 first, u32 count, const BatchFrame& frame) {
    (void)first;
    (void)count;
    (void)frame;
    // TODO: apply the path pipeline, draw the vertex ranges of instances [first, first + count).
}

} // namespace graphics::renderers::vector
