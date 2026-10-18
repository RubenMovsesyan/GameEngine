#pragma once

#include <gpu/handle.hpp>

#include <Eigen/Dense>

#include <concepts>
#include <span>
#include <vector>

namespace graphics::primitives::scene {

struct Vertex {
    Eigen::Vector3f position;
    Eigen::Vector3f normal;
    Eigen::Vector2f uv;
};

// Inverse-transpose of mat3(model), padded to mat4; correct under non-uniform scale.
inline Eigen::Matrix4f normalMatrix(const Eigen::Matrix4f& model) {
    Eigen::Matrix4f n = Eigen::Matrix4f::Identity();
    n.block<3, 3>(0, 0) = model.block<3, 3>(0, 0).inverse().transpose();
    return n;
}

// Per-instance vertex data: world transform + its precomputed normal matrix.
struct InstanceData {
    Eigen::Matrix4f transform;
    Eigen::Matrix4f normal_matrix; // normalMatrix(transform)
};

// Anything drawable: a vertex buffer, an index buffer, and how many instances to draw.
template <typename T>
concept Mesh = requires(const T& value) {
    { value.vertexBuffer() } -> std::same_as<sg_buffer>;
    { value.indexBuffer() } -> std::same_as<sg_buffer>;
    { value.indexCount() } -> std::same_as<u32>;
    { value.instanceCount() } -> std::same_as<u32>;
};

class InstanceBatch;

// A single non-instanced mesh: a vertex buffer and an index buffer, both GPU-resident.
class StandardMesh {
    public:
        static StandardMesh create(std::span<const Vertex> vertices, std::span<const u32> indices);

        sg_buffer vertexBuffer() const { return m_vertices ? *m_vertices : sg_buffer{}; }
        sg_buffer indexBuffer() const { return m_indices ? *m_indices : sg_buffer{}; }
        u32 indexCount() const { return m_index_count; }
        u32 instanceCount() const { return 1; }

    private:
        friend class InstanceBatch;

        StandardMesh() = default;

        gpu::BufferHandle m_vertices;
        gpu::BufferHandle m_indices;
        u32 m_index_count = 0;
};

static_assert(Mesh<StandardMesh>);

// A StandardMesh's geometry drawn N times, with per-instance data streamed in each frame.
// Holds no transforms of its own: the caller (e.g. world::RenderSystem) rebuilds the
// instance list from wherever the transforms live and hands it to update().
class InstanceBatch {
    public:
        // Shares the source's vertex/index buffers -- no re-upload. Starts with zero instances.
        static InstanceBatch fromStandard(const StandardMesh&);

        sg_buffer vertexBuffer() const { return m_vertices ? *m_vertices : sg_buffer{}; }
        sg_buffer indexBuffer() const { return m_indices ? *m_indices : sg_buffer{}; }
        u32 indexCount() const { return m_index_count; }
        u32 instanceCount() const { return m_count; }
        sg_buffer instanceBuffer() const { return m_instance_buffer ? *m_instance_buffer : sg_buffer{}; }

        // Writes `instances` into the instance buffer (sokol write-transient: the data lives
        // for this frame only), growing it (x2) when too small. Call every frame the batch is
        // drawn, before it is bound -- binding an unwritten transient buffer is a sokol error.
        void update(std::span<const InstanceData> instances);

    private:
        InstanceBatch() = default;

        gpu::BufferHandle m_vertices;
        gpu::BufferHandle m_indices;
        u32 m_index_count = 0;

        gpu::BufferHandle m_instance_buffer;
        u32 m_capacity = 0;
        u32 m_count = 0;
};

static_assert(Mesh<InstanceBatch>);

} // namespace graphics::primitives::scene
