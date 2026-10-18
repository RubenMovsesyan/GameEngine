#include <graphics/primitives/scene/mesh.hpp>

#include <algorithm>

namespace graphics::primitives::scene {

namespace {

gpu::BufferHandle makeVertexBuffer(std::span<const Vertex> vertices, const char* label) {
    sg_buffer_desc desc = {};
    desc.size = vertices.size_bytes();
    desc.usage.vertex_buffer = true;
    desc.data = sg_range{vertices.data(), vertices.size_bytes()};
    desc.label = label;
    return gpu::makeBuffer(desc);
}

gpu::BufferHandle makeIndexBuffer(std::span<const u32> indices, const char* label) {
    sg_buffer_desc desc = {};
    desc.size = indices.size_bytes();
    desc.usage.index_buffer = true;
    desc.data = sg_range{indices.data(), indices.size_bytes()};
    desc.label = label;
    return gpu::makeBuffer(desc);
}

} // namespace

StandardMesh StandardMesh::create(std::span<const Vertex> vertices, std::span<const u32> indices) {
    StandardMesh mesh;
    mesh.m_vertices = makeVertexBuffer(vertices, "mesh vertex buffer");
    mesh.m_indices = makeIndexBuffer(indices, "mesh index buffer");
    mesh.m_index_count = static_cast<u32>(indices.size());
    return mesh;
}

InstanceBatch InstanceBatch::fromStandard(const StandardMesh& other) {
    InstanceBatch batch;
    batch.m_vertices = other.m_vertices;
    batch.m_indices = other.m_indices;
    batch.m_index_count = other.indexCount();
    return batch;
}

void InstanceBatch::update(std::span<const InstanceData> instances) {
    m_count = static_cast<u32>(instances.size());
    if (m_count == 0) {
        return;
    }
    if (m_count > m_capacity) {
        m_capacity = std::max(m_count, m_capacity * 2u);
        sg_buffer_desc desc = {};
        desc.size = static_cast<usize>(m_capacity) * sizeof(InstanceData);
        desc.usage.vertex_buffer = true;
        desc.usage.immutable = false;
        desc.usage.write_transient = true; // rebuilt + consumed every frame
        desc.label = "instance batch buffer";
        m_instance_buffer = gpu::makeBuffer(desc); // releases the old buffer
    }
    sg_write_buffer_desc write = {};
    write.src.data = sg_range{instances.data(), instances.size_bytes()};
    write.dst.buffer = *m_instance_buffer;
    sg_write_buffer_transient(&write);
}

} // namespace graphics::primitives::scene
