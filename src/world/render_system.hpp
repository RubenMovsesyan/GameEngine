#pragma once

#include <graphics/primitives/scene/frustum.hpp>
#include <graphics/primitives/scene/mesh.hpp>
#include <graphics/renderers/deferred_renderer.hpp>
#include <world/assets.hpp>
#include <world/world.hpp>

#include <optional>
#include <vector>

namespace world {

// World -> batched instanced DeferredRenderer draws. Must outlive renderer.render() each frame.
class RenderSystem {
    public:
        // Once per frame, between renderer.beginFrame() and renderer.render().
        void submit(World& world, const Assets& assets, graphics::renderers::DeferredRenderer& renderer,
                    const graphics::primitives::scene::Frustum& frustum);

    private:
        struct Bucket {
            std::optional<graphics::primitives::scene::InstanceBatch> batch;
            std::vector<graphics::primitives::scene::InstanceData> instances;
            Eigen::AlignedBox3f bounds;
        };
        struct PartBatches {
            Bucket visible;
            Bucket shadow_only;
        };

        // [model index][part index]; Assets are append-only, so indices are stable.
        std::vector<std::vector<PartBatches>> m_parts;
};

} // namespace world
