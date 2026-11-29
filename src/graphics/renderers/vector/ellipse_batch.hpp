#pragma once

#include <graphics/renderers/vector/shape_batch.hpp>

#include <vector>

namespace graphics::renderers::vector {

// Ellipses and circles. Wiring only: collects instances, draws nothing yet.
class EllipseBatch {
    public:
        using Shape = primitives::scene::Ellipse;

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

static_assert(ShapeBatch<EllipseBatch>);

} // namespace graphics::renderers::vector
