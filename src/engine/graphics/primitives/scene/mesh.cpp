#include <engine/graphics/primitives/scene/mesh.hpp>

#include <rlog.h>

namespace graphics::primitives::scene {

namespace {

sg_buffer_desc vertexBufferDesc(std::span<const Vertex> vertices, const char* label) {
    sg_buffer_desc desc = {};
    desc.size = vertices.size_bytes();
    desc.usage.vertex_buffer = true;
    desc.data = sg_range{vertices.data(), vertices.size_bytes()};
    desc.label = label;
    return desc;
}

sg_buffer_desc indexBufferDesc(std::span<const u32> indices, const char* label) {
    sg_buffer_desc desc = {};
    desc.size = indices.size_bytes();
    desc.usage.index_buffer = true;
    desc.data = sg_range{indices.data(), indices.size_bytes()};
    desc.label = label;
    return desc;
}

} // namespace

void prepareUpload(MeshData& mesh) {
    if (mesh.prepared_vertices || mesh.vertices.empty() || mesh.indices.empty()) {
        return;
    }
    gpu::PreparedBuffer vertices = gpu::prepareBuffer(vertexBufferDesc(mesh.vertices, "mesh vertex buffer"));
    gpu::PreparedBuffer indices = vertices ? gpu::prepareBuffer(indexBufferDesc(mesh.indices, "mesh index buffer")) : gpu::PreparedBuffer{};
    if (!vertices || !indices) {
        return; // both or neither; an unused one frees itself
    }
    mesh.prepared_vertices = std::move(vertices);
    mesh.prepared_indices = std::move(indices);
    mesh.prepared_index_count = static_cast<u32>(mesh.indices.size());
    mesh.prepared_bytes = mesh.byteSize();
    mesh.vertices = {};
    mesh.indices = {};
}

std::optional<StandardMesh> StandardMesh::tryCreate(MeshData&& data) {
    if (!data.prepared_vertices) {
        return tryCreate(data.vertices, data.indices);
    }
    StandardMesh mesh;
    mesh.m_vertices = gpu::tryMakeBuffer(std::move(data.prepared_vertices));
    mesh.m_indices = gpu::tryMakeBuffer(std::move(data.prepared_indices));
    mesh.m_index_count = data.prepared_index_count;
    mesh.m_byte_size = data.prepared_bytes;
    if (mesh.m_vertices == nullptr || mesh.m_indices == nullptr) {
        return std::nullopt;
    }
    return mesh;
}

StandardMesh StandardMesh::create(std::span<const Vertex> vertices, std::span<const u32> indices) {
    std::optional<StandardMesh> mesh = tryCreate(vertices, indices);
    if (!mesh) {
        RLOG(LL_FATAL, "mesh: could not create a mesh of %zu vertices, %zu indices", vertices.size(), indices.size());
    }
    return std::move(*mesh);
}

std::optional<StandardMesh> StandardMesh::tryCreate(std::span<const Vertex> vertices, std::span<const u32> indices) {
    if (vertices.empty() || indices.empty()) {
        return std::nullopt;
    }
    StandardMesh mesh;
    mesh.m_vertices = gpu::tryMakeBuffer(vertexBufferDesc(vertices, "mesh vertex buffer"));
    mesh.m_indices = gpu::tryMakeBuffer(indexBufferDesc(indices, "mesh index buffer"));
    mesh.m_index_count = static_cast<u32>(indices.size());
    mesh.m_byte_size = vertices.size_bytes() + indices.size_bytes();
    if (mesh.m_vertices == nullptr || mesh.m_indices == nullptr) {
        return std::nullopt;
    }
    return mesh;
}

StandardMesh StandardMesh::fromInstanced(const InstancedMesh& other) {
    StandardMesh mesh;
    mesh.m_vertices = other.m_vertices;
    mesh.m_indices = other.m_indices;
    mesh.m_index_count = other.indexCount();
    return mesh;
}

void InstancedMesh::setGeometry(const StandardMesh& mesh) {
    m_vertices = mesh.m_vertices;
    m_indices = mesh.m_indices;
    m_index_count = mesh.m_index_count;
}

InstancedMesh InstancedMesh::create(std::span<const Vertex> vertices, std::span<const u32> indices) {
    InstancedMesh mesh;
    mesh.m_vertices = gpu::makeBuffer(vertexBufferDesc(vertices, "instanced mesh vertex buffer"));
    mesh.m_indices = gpu::makeBuffer(indexBufferDesc(indices, "instanced mesh index buffer"));
    mesh.m_index_count = static_cast<u32>(indices.size());
    return mesh;
}

InstancedMesh InstancedMesh::fromStandard(const StandardMesh& other) {
    InstancedMesh mesh;
    mesh.m_vertices = other.m_vertices;
    mesh.m_indices = other.m_indices;
    mesh.m_index_count = other.indexCount();
    return mesh;
}

u32 InstancedMesh::addInstance(const Eigen::Matrix4f& transform) {
    // normal_matrix is (re)derived in uploadIfDirty -- leave it identity for now.
    m_instances.push_back({transform, Eigen::Matrix4f::Identity()});
    m_dirty = true;
    return static_cast<u32>(m_instances.size() - 1);
}

void InstancedMesh::removeInstance(u32 index) {
    m_instances.erase(m_instances.begin() + index);
    m_dirty = true;
}

Eigen::Matrix4f* InstancedMesh::mutableInstance(u32 index) {
    m_dirty = true;
    return &m_instances[index].transform;
}

void InstancedMesh::uploadIfDirty() {
    if (!m_dirty) {
        return;
    }

    if (m_instances.empty()) {
        m_instance_buffer = nullptr;
        m_dirty = false;
        return;
    }

    // Refresh every normal matrix -- a mutableInstance() caller may have rewritten any transform.
    for (InstanceData& instance : m_instances) {
        instance.normal_matrix = normalMatrix(instance.transform);
    }

    const usize byte_size = m_instances.size() * sizeof(InstanceData);

    sg_buffer_desc desc = {};
    desc.size = byte_size;
    desc.usage.vertex_buffer = true;
    desc.data = sg_range{m_instances.data(), byte_size};
    desc.label = "instanced mesh instance buffer";

    // Assigning through the handle destroys the previous buffer, if any.
    m_instance_buffer = gpu::makeBuffer(desc);
    m_dirty = false;
}

} // namespace graphics::primitives::scene
