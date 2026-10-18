#include <world/render_system.hpp>

namespace world {

namespace {

using graphics::primitives::scene::InstanceBatch;
using graphics::primitives::scene::InstanceData;

} // namespace

void RenderSystem::submit(World& world, const Assets& assets, graphics::renderers::DeferredRenderer& renderer,
                          const graphics::primitives::scene::Frustum& frustum) {
    world.updateWorldMatrices();

    // Grow the table for newly added assets; reset last frame's instance lists.
    m_parts.resize(assets.count());
    for (u32 m = 0; m < assets.count(); m++) {
        const scene::Model& model = assets.model(ModelId{m});
        std::vector<PartBatches>& parts = m_parts[m];
        if (parts.size() < model.partCount()) {
            parts.resize(model.partCount());
        }
        for (PartBatches& p : parts) {
            p.visible.instances.clear();
            p.visible.bounds.setEmpty();
            p.shadow_only.instances.clear();
            p.shadow_only.bounds.setEmpty();
        }
    }

    world.forEachModel([&](Entity, ModelId id, const Eigen::Matrix4f& entity_world) {
        const scene::Model& model = assets.model(id);
        for (u32 i = 0; i < model.partCount(); i++) {
            const scene::ModelPart& part = model.parts()[i];
            const Eigen::Matrix4f world_matrix = entity_world * part.transform;
            const Eigen::AlignedBox3f bounds = scene::worldBounds(world_matrix, part.local_bounds);
            Bucket& bucket = frustum.intersects(bounds) ? m_parts[id.index][i].visible : m_parts[id.index][i].shadow_only;
            bucket.instances.push_back(InstanceData{world_matrix, graphics::primitives::scene::normalMatrix(world_matrix)});
            bucket.bounds.extend(bounds);
        }
    });

    // One streamed update per non-empty batch (sokol: once per buffer per frame), then submit.
    for (u32 m = 0; m < m_parts.size(); m++) {
        const scene::Model& model = assets.model(ModelId{m});
        for (u32 i = 0; i < model.partCount(); i++) {
            const scene::ModelPart& part = model.parts()[i];
            for (const bool camera_visible : {true, false}) {
                Bucket& bucket = camera_visible ? m_parts[m][i].visible : m_parts[m][i].shadow_only;
                if (bucket.instances.empty()) {
                    continue;
                }
                if (!bucket.batch) {
                    bucket.batch = InstanceBatch::fromStandard(part.mesh);
                }
                bucket.batch->update(bucket.instances);
                // Instance data already carries full world matrices, so the per-draw model is identity.
                renderer.submit(*bucket.batch, part.material, Eigen::Matrix4f::Identity(), bucket.bounds, camera_visible);
            }
        }
    }
}

} // namespace world
