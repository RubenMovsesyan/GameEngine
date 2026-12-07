#pragma once

#include <engine/gpu/handle.hpp>

#include <Eigen/Dense>

#include <concepts>
#include <optional>
#include <span>
#include <vector>

namespace graphics::primitives::scene {

struct Vertex {
    Eigen::Vector3f position;
    Eigen::Vector3f normal;
    Eigen::Vector2f uv;
};

// CPU-side geometry, ready to upload. Built on any thread.
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<u32> indices;
    // Set by prepareUpload(): the GPU buffers already hold the geometry, and the vectors are freed.
    gpu::PreparedBuffer prepared_vertices;
    gpu::PreparedBuffer prepared_indices;
    u32 prepared_index_count = 0;
    usize prepared_bytes = 0;

    // CPU memory still waiting to upload.
    usize byteSize() const { return vertices.size() * sizeof(Vertex) + indices.size() * sizeof(u32); }
};

// Any thread (a decode worker): creates the GPU buffers and writes the geometry into them now,
// so StandardMesh::tryCreate() on the frame thread only wraps them. Leaves `mesh` as it was
// when the device can't (see gpu::prepareBuffer).
void prepareUpload(MeshData& mesh);

// Inverse-transpose of mat3(model), padded to mat4; correct under non-uniform scale.
inline Eigen::Matrix4f normalMatrix(const Eigen::Matrix4f& model) {
    Eigen::Matrix4f n = Eigen::Matrix4f::Identity();
    n.block<3, 3>(0, 0) = model.block<3, 3>(0, 0).inverse().transpose();
    return n;
}

// Per-instance vertex data: world transform + its precomputed normal matrix.
struct InstanceData {
    Eigen::Matrix4f transform;
    Eigen::Matrix4f normal_matrix; // derived from transform in InstancedMesh::uploadIfDirty
};

// Anything drawable: a vertex buffer, an index buffer, and how many instances to draw.
template <typename T>
concept Mesh = requires(const T& value) {
    { value.vertexBuffer() } -> std::same_as<sg_buffer>;
    { value.indexBuffer() } -> std::same_as<sg_buffer>;
    { value.indexCount() } -> std::same_as<u32>;
    { value.instanceCount() } -> std::same_as<u32>;
};

class InstancedMesh;

// A single non-instanced mesh: a vertex buffer and an index buffer, both GPU-resident.
class StandardMesh {
    public:
        // Failure is fatal in create(), nullopt in tryCreate().
        static StandardMesh create(std::span<const Vertex> vertices, std::span<const u32> indices);
        static std::optional<StandardMesh> tryCreate(std::span<const Vertex> vertices, std::span<const u32> indices);
        static std::optional<StandardMesh> tryCreate(MeshData&& mesh); // wraps it if prepared
        // Shares the source's vertex/index buffers -- lossy, drops its per-instance transforms.
        static StandardMesh fromInstanced(const InstancedMesh&);

        sg_buffer vertexBuffer() const { return m_vertices ? *m_vertices : sg_buffer{}; }
        sg_buffer indexBuffer() const { return m_indices ? *m_indices : sg_buffer{}; }
        u32 indexCount() const { return m_index_count; }
        u32 instanceCount() const { return 1; }
        usize byteSize() const { return m_byte_size; } // GPU memory

    private:
        friend class InstancedMesh;

        StandardMesh() = default;

        gpu::BufferHandle m_vertices;
        gpu::BufferHandle m_indices;
        u32 m_index_count = 0;
        usize m_byte_size = 0;
};

static_assert(Mesh<StandardMesh>);

// A mesh drawn many times with per-instance transforms, uploaded to instanceBuffer().
class InstancedMesh {
    public:
        static InstancedMesh create(std::span<const Vertex> vertices, std::span<const u32> indices);
        // Shares the source's vertex/index buffers, starts with zero instances.
        static InstancedMesh fromStandard(const StandardMesh&);
        // Draws `mesh`'s geometry from now on, keeping the instances. Cheap: call it every
        // frame with AssetLibrary::get() so a reloaded or evicted mesh is followed.
        void setGeometry(const StandardMesh& mesh);

        sg_buffer vertexBuffer() const { return m_vertices ? *m_vertices : sg_buffer{}; }
        sg_buffer indexBuffer() const { return m_indices ? *m_indices : sg_buffer{}; }
        u32 indexCount() const { return m_index_count; }
        u32 instanceCount() const { return static_cast<u32>(m_instances.size()); }

        u32 addInstance(const Eigen::Matrix4f& transform);
        void removeInstance(u32 index);
        // Marks dirty unconditionally -- can't know if the caller actually wrote through the pointer.
        Eigen::Matrix4f* mutableInstance(u32 index);

        sg_buffer instanceBuffer() const { return m_instance_buffer ? *m_instance_buffer : sg_buffer{}; }
        void uploadIfDirty();

    private:
        friend class StandardMesh;

        InstancedMesh() = default;

        gpu::BufferHandle m_vertices;
        gpu::BufferHandle m_indices;
        u32 m_index_count = 0;

        std::vector<InstanceData> m_instances;
        gpu::BufferHandle m_instance_buffer;
        bool m_dirty = true;
};

static_assert(Mesh<InstancedMesh>);

} // namespace graphics::primitives::scene
