#include <graphics/renderers/vector/ellipse_batch.hpp>

namespace graphics::renderers::vector {

u32 EllipseBatch::add(const Shape& shape, const primitives::scene::DrawItem& item) {
    m_instances.push_back({item.transform, shape, item.paint, item.opacity});
    return static_cast<u32>(m_instances.size() - 1);
}

void EllipseBatch::upload() {
    // TODO: pack m_instances into a per-instance vertex buffer (sg_update_buffer).
}

void EllipseBatch::draw(u32 first, u32 count, const BatchFrame& frame) {
    (void)first;
    (void)count;
    (void)frame;
    // TODO: apply the ellipse pipeline + bindings, draw `count` instanced quads from `first`.
}

} // namespace graphics::renderers::vector
