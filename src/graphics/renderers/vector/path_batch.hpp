#pragma once

#include <graphics/renderers/vector/shape_batch.hpp>

#include <vector>

namespace graphics::renderers::vector {

// Polylines and polygons. Unlike rects and ellipses a path isn't one instanced quad: it is
// tessellated into triangles on the CPU, so an "instance" here is a range of vertices.
// Wiring only: collects paths, tessellates and draws nothing yet.
class PathBatch {
    public:
        using Shape = primitives::scene::Path;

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

static_assert(ShapeBatch<PathBatch>);

} // namespace graphics::renderers::vector
