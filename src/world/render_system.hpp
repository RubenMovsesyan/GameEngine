#pragma once

#include <graphics/primitives/scene/frustum.hpp>
#include <graphics/primitives/scene/mesh.hpp>
#include <graphics/renderers/deferred_renderer.hpp>
#include <world/assets.hpp>
#include <world/world.hpp>

#include <optional>
#include <vector>

namespace world {

// Turns a World into DeferredRenderer draws. Every entity that shares a model part is drawn
// as one instanced call: each frame the system rebuilds that part's instance list from the
// entities' world matrices and streams it into a persistent InstanceBatch.
//
// Per part there are two batches: entities whose world bounds pass the camera frustum
// (G-buffer + shadows) and the rest (shadow-only), so frustum culling survives batching.
//
// Owns sokol buffers that the renderer's queued draws reference until render() -- keep it
// alive alongside the renderer, destroy before sg_shutdown(). Frame-callback thread only.
class RenderSystem {
    public:
        // Updates world matrices, then submits every model-bearing entity. Call between
        // renderer.beginFrame() and renderer.render(), once per frame.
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
