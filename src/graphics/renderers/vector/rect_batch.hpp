#pragma once

#include <graphics/renderers/vector/shape_batch.hpp>

#include <vector>

namespace graphics::renderers::vector {

// Rounded rectangles. Wiring only: collects instances, draws nothing yet.
class RectBatch {
    public:
        using Shape = primitives::scene::Rect;

        void clear() { m_instances.clear(); }
        u32 add(const Shape& shape, const primitives::scene::DrawItem& item);
        void upload();
        void draw(u32 first, u32 count, const BatchFrame& frame);

    private:
        struct Instance {
                Eigen::Affine2f transform;
                Shape shape;
                primitives::scene::Paint paint;
                f32 opacity;
        };

        std::vector<Instance> m_instances;
};

static_assert(ShapeBatch<RectBatch>);

} // namespace graphics::renderers::vector
