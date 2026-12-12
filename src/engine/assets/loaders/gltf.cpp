#include <engine/assets/loaders/gltf.hpp>

#include <engine/assets/loaders/image.hpp>

#include <rlog.h>

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string_view>
#include <unordered_map>

namespace assets::loaders {

using graphics::primitives::scene::Light;
using graphics::primitives::scene::LightType;
using graphics::primitives::scene::MeshData;
using graphics::primitives::scene::PixelData;
using graphics::primitives::scene::StandardMesh;
using graphics::primitives::scene::Texture;
using graphics::primitives::scene::Vertex;

namespace {

struct CgltfDeleter {
    void operator()(cgltf_data* data) const { cgltf_free(data); }
};
using CgltfPtr = std::unique_ptr<cgltf_data, CgltfDeleter>;

usize base64DecodedSize(std::string_view encoded) {
    usize len = encoded.size();
    usize padding = (len >= 1 && encoded[len - 1] == '=') + (len >= 2 && encoded[len - 2] == '=');
    return (len / 4) * 3 - padding;
}

bool isDataUri(std::string_view uri) {
    return uri.starts_with("data:");
}

std::filesystem::path siblingPath(const std::filesystem::path& gltf_path, const char* uri) {
    std::string decoded(uri);
    decoded.resize(cgltf_decode_uri(decoded.data()));
    return gltf_path.parent_path() / decoded;
}

Result<GltfData::Image> readImage(const cgltf_image& image, const std::filesystem::path& gltf_path) {
    if (image.buffer_view != nullptr) {
        const u8* bytes = cgltf_buffer_view_data(image.buffer_view);
        if (bytes == nullptr) {
            return std::unexpected("an image's buffer view has no data");
        }
        return GltfData::Image{std::make_shared<const std::vector<u8>>(bytes, bytes + image.buffer_view->size), {}};
    }
    if (image.uri == nullptr) {
        return std::unexpected("an image has neither a buffer view nor a uri");
    }
    const std::string_view uri = image.uri;
    if (!isDataUri(uri)) {
        return GltfData::Image{nullptr, siblingPath(gltf_path, image.uri)};
    }
    constexpr std::string_view kBase64Marker = "base64,";
    const usize marker = uri.find(kBase64Marker);
    if (marker == std::string_view::npos) {
        return std::unexpected("an image's data uri is not base64");
    }
    const std::string_view encoded = uri.substr(marker + kBase64Marker.size());
    const usize size = base64DecodedSize(encoded);
    cgltf_options options{};
    void* decoded = nullptr;
    if (size == 0 || cgltf_load_buffer_base64(&options, size, encoded.data(), &decoded) != cgltf_result_success) {
        return std::unexpected("an image's base64 data does not decode");
    }
    const u8* bytes = static_cast<const u8*>(decoded);
    auto owned = std::make_shared<const std::vector<u8>>(bytes, bytes + size);
    free(decoded);
    return GltfData::Image{std::move(owned), {}};
}

GltfData::Material readMaterial(const cgltf_material& material, const cgltf_data& data, usize index) {
    GltfData::Material out;
    out.label = "material/" + std::to_string(index);
    if (!material.has_pbr_metallic_roughness) {
        return out;
    }
    const auto image = [&data](const cgltf_texture_view& view) -> std::optional<usize> {
        if (view.texture == nullptr || view.texture->image == nullptr) {
            return std::nullopt;
        }
        return cgltf_image_index(&data, view.texture->image);
    };
    const cgltf_pbr_metallic_roughness& pbr = material.pbr_metallic_roughness;
    out.base_color_factor = Eigen::Map<const Eigen::Vector4f>(pbr.base_color_factor);
    out.metallic_factor = pbr.metallic_factor;
    out.roughness_factor = pbr.roughness_factor;
    out.base_color_image = image(pbr.base_color_texture);
    out.metallic_roughness_image = image(pbr.metallic_roughness_texture);
    return out;
}

// Area-weighted vertex normals, for files that ship without.
void generateNormals(MeshData& mesh) {
    for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
        Vertex& a = mesh.vertices[mesh.indices[i]];
        Vertex& b = mesh.vertices[mesh.indices[i + 1]];
        Vertex& c = mesh.vertices[mesh.indices[i + 2]];
        const Eigen::Vector3f normal = (b.position - a.position).cross(c.position - a.position);
        a.normal += normal;
        b.normal += normal;
        c.normal += normal;
    }
    for (Vertex& vertex : mesh.vertices) {
        vertex.normal = vertex.normal.squaredNorm() > 0.0f ? vertex.normal.normalized() : Eigen::Vector3f::UnitY();
    }
}

Result<GltfData::Mesh> readPrimitive(const cgltf_primitive& primitive) {
    const cgltf_accessor* positions = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
    const cgltf_accessor* normals = cgltf_find_accessor(&primitive, cgltf_attribute_type_normal, 0);
    const cgltf_accessor* uvs = cgltf_find_accessor(&primitive, cgltf_attribute_type_texcoord, 0);
    if (primitive.has_draco_mesh_compression) {
        return std::unexpected("Draco compression is not supported");
    }
    if (positions == nullptr || positions->count == 0) {
        return std::unexpected("a primitive has no POSITION");
    }

    GltfData::Mesh mesh;
    mesh.data.vertices.resize(positions->count);
    for (usize i = 0; i < positions->count; i++) {
        Vertex& vertex = mesh.data.vertices[i];
        vertex.position.setZero();
        vertex.normal.setZero();
        vertex.uv.setZero();
        cgltf_accessor_read_float(positions, i, vertex.position.data(), 3);
        if (normals != nullptr) {
            cgltf_accessor_read_float(normals, i, vertex.normal.data(), 3);
        }
        if (uvs != nullptr) {
            cgltf_accessor_read_float(uvs, i, vertex.uv.data(), 2);
        }
        mesh.bounds.extend(vertex.position);
    }

    mesh.data.indices.resize(primitive.indices != nullptr ? primitive.indices->count : positions->count);
    for (usize i = 0; i < mesh.data.indices.size(); i++) {
        mesh.data.indices[i] = static_cast<u32>(primitive.indices != nullptr ? cgltf_accessor_read_index(primitive.indices, i) : i);
        if (mesh.data.indices[i] >= mesh.data.vertices.size()) {
            return std::unexpected("a primitive's indices run past its vertices");
        }
    }
    if (mesh.data.indices.size() < 3) {
        return std::unexpected("a primitive has no triangles");
    }
    if (normals == nullptr) {
        generateNormals(mesh.data);
    }
    return mesh;
}

std::optional<LightType> toLightType(cgltf_light_type type) {
    switch (type) {
        case cgltf_light_type_directional:
            return LightType::Directional;
        case cgltf_light_type_point:
            return LightType::Point;
        case cgltf_light_type_spot:
            return LightType::Spot;
        default:
            return std::nullopt;
    }
}

void appendLight(const cgltf_light& light, const Eigen::Matrix4f& transform, std::vector<Light>& lights) {
    // glTF lights aim down local -Z; inverse-transpose keeps a non-uniformly scaled node pointing true.
    const Eigen::Matrix3f normal_basis = transform.block<3, 3>(0, 0).inverse().transpose();
    const Eigen::Vector3f direction = (normal_basis * Eigen::Vector3f(0.0f, 0.0f, -1.0f)).normalized();

    const std::optional<LightType> type = toLightType(light.type);
    if (!type) {
        RLOG(LL_WARN, "gltf: skipping a light of unknown type");
        return;
    }
    lights.push_back(Light{
        .type = *type,
        .color = Eigen::Vector3f(light.color[0], light.color[1], light.color[2]),
        .intensity = light.intensity,
        .position = transform.block<3, 1>(0, 3),
        .direction = direction,
        .range = light.range,
        .spot_inner_cone_angle = light.spot_inner_cone_angle,
        .spot_outer_cone_angle = light.spot_outer_cone_angle,
        .casts_shadows = *type != LightType::Point, // glTF has no flag; point-light shadows aren't built
    });
}

// First mesh index in GltfData::meshes for each (cgltf mesh, primitive), so nodes can share.
using MeshIndex = std::map<std::pair<const cgltf_mesh*, usize>, usize>;

void walkNode(const cgltf_node& node, const Eigen::Matrix4f& parent_transform, usize root, const MeshIndex& mesh_index, GltfData& out) {
    float local[16];
    cgltf_node_transform_local(&node, local);
    const Eigen::Matrix4f transform = parent_transform * Eigen::Map<const Eigen::Matrix4f>(local);

    if (node.mesh != nullptr) {
        for (usize i = 0; i < node.mesh->primitives_count; i++) {
            if (const auto it = mesh_index.find({node.mesh, i}); it != mesh_index.end()) {
                out.parts.push_back({it->second, transform, root});
            }
        }
    }
    if (node.light != nullptr) {
        appendLight(*node.light, transform, out.lights);
    }
    for (usize i = 0; i < node.children_count; i++) {
        walkNode(*node.children[i], transform, root, mesh_index, out);
    }
}

// cgltf's file reader in packed mode: an external buffer is a pack entry, read by the
// context (cgltf passes the path it joined from the glTF's directory and the URI).
cgltf_result readPacked(const cgltf_memory_options*, const cgltf_file_options* file_options, const char* path, cgltf_size* size, void** data) {
    const PackedFiles& packed = *static_cast<const PackedFiles*>(file_options->user_data);
    const auto bytes = packed.read(std::filesystem::path(path).lexically_normal());
    if (!bytes) {
        RLOG(LL_ERROR, "gltf: %s", bytes.error().c_str());
        return cgltf_result_file_not_found;
    }
    void* copy = std::malloc(std::max<usize>(bytes->size(), 1));
    if (copy == nullptr) {
        return cgltf_result_out_of_memory;
    }
    std::memcpy(copy, bytes->data(), bytes->size());
    *size = bytes->size();
    *data = copy;
    return cgltf_result_success;
}

void releasePacked(const cgltf_memory_options*, const cgltf_file_options*, void* data, cgltf_size) {
    std::free(data);
}

Result<CgltfPtr> parse(DecodeContext& context, const std::vector<u8>& bytes) {
    cgltf_options options{};
    if (const PackedFiles* packed = context.packed()) {
        options.file.read = readPacked;
        options.file.release = releasePacked;
        options.file.user_data = const_cast<PackedFiles*>(packed); // read-only: cgltf's slot isn't const
    }
    cgltf_data* raw = nullptr;
    if (cgltf_parse(&options, bytes.data(), bytes.size(), &raw) != cgltf_result_success) {
        return std::unexpected("not a valid glTF file");
    }
    CgltfPtr data(raw);
    for (usize i = 0; i < data->buffers_count; i++) {
        if (const char* uri = data->buffers[i].uri; uri != nullptr && !isDataUri(uri)) {
            context.watch(siblingPath(context.file(), uri));
        }
    }
    if (cgltf_load_buffers(&options, data.get(), context.file().c_str()) != cgltf_result_success) {
        return std::unexpected("its buffers could not be loaded");
    }
    if (cgltf_validate(data.get()) != cgltf_result_success) {
        return std::unexpected("it fails glTF validation");
    }
    return data;
}

} // namespace

Result<GltfData> decodeGltf(DecodeContext& context) {
    const Result<std::vector<u8>> bytes = context.readFile(context.file()); // a .glb's data points into it
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    Result<CgltfPtr> parsed = parse(context, *bytes);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    const cgltf_data& data = **parsed;
    const cgltf_scene* scene = data.scene != nullptr ? data.scene : data.scenes;
    if (scene == nullptr) {
        return std::unexpected("it has no scene");
    }

    GltfData out;
    for (usize i = 0; i < data.images_count; i++) {
        Result<GltfData::Image> image = readImage(data.images[i], context.file());
        if (!image) {
            return std::unexpected(image.error());
        }
        out.images.push_back(std::move(*image));
    }
    for (usize i = 0; i < data.materials_count; i++) {
        out.materials.push_back(readMaterial(data.materials[i], data, i));
    }
    out.materials.push_back({.label = "material/default"});
    const usize default_material = out.materials.size() - 1;

    MeshIndex mesh_index;
    for (usize m = 0; m < data.meshes_count; m++) {
        for (usize p = 0; p < data.meshes[m].primitives_count; p++) {
            const cgltf_primitive& primitive = data.meshes[m].primitives[p];
            if (primitive.type != cgltf_primitive_type_triangles) {
                RLOG(LL_WARN, "gltf: %s: skipping a primitive that is not a triangle list", context.file().c_str());
                continue;
            }
            Result<GltfData::Mesh> mesh = readPrimitive(primitive);
            if (!mesh) {
                return std::unexpected(mesh.error());
            }
            mesh->label = "mesh/" + std::to_string(m) + "/" + std::to_string(p);
            mesh->material = primitive.material != nullptr ? cgltf_material_index(&data, primitive.material) : default_material;
            prepareUpload(mesh->data); // write it into GPU memory here, off the frame thread, when the device allows
            mesh_index[{&data.meshes[m], p}] = out.meshes.size();
            out.meshes.push_back(std::move(*mesh));
        }
    }

    out.root_count = scene->nodes_count;
    for (usize i = 0; i < scene->nodes_count; i++) {
        walkNode(*scene->nodes[i], Eigen::Matrix4f::Identity(), i, mesh_index, out);
    }
    return out;
}

Result<scene::Model> uploadGltf(UploadContext& context, GltfData&& gltf) {
    // Two materials using one image in one colour space share a texture.
    std::map<std::pair<usize, ColorSpace>, AssetHandle<Texture>> textures;
    const auto texture = [&](std::optional<usize> image, ColorSpace space) -> AssetHandle<Texture> {
        if (!image) {
            return {};
        }
        if (const auto it = textures.find({*image, space}); it != textures.end()) {
            return it->second;
        }
        const GltfData::Image& source = gltf.images[*image];
        const std::string suffix = space == ColorSpace::Srgb ? "srgb" : "linear";
        const AssetHandle<Texture> handle =
            source.encoded == nullptr
                ? context.load<Texture>(AssetPath{source.file, space == ColorSpace::Srgb ? std::string{} : suffix})
                : context.publishJob<Texture, PixelData>("image/" + std::to_string(*image) + "/" + suffix, [bytes = source.encoded, space] {
                      return decodeImage(*bytes, space).transform(prepared);
                  });
        textures.emplace(std::pair{*image, space}, handle);
        return handle;
    };

    std::vector<AssetHandle<scene::Material>> materials;
    for (const GltfData::Material& material : gltf.materials) {
        materials.push_back(context.publishValue<scene::Material>(
            material.label,
            scene::Material{
                .base_color_texture = texture(material.base_color_image, ColorSpace::Srgb),
                .metallic_roughness_texture = texture(material.metallic_roughness_image, ColorSpace::Linear),
                .base_color_factor = material.base_color_factor,
                .metallic_factor = material.metallic_factor,
                .roughness_factor = material.roughness_factor,
            }
        ));
    }

    std::vector<AssetHandle<StandardMesh>> meshes;
    for (GltfData::Mesh& mesh : gltf.meshes) {
        meshes.push_back(context.publish<StandardMesh>(mesh.label, std::move(mesh.data)));
    }

    scene::Model whole;
    std::vector<scene::Model> roots(gltf.root_count);
    for (const GltfData::Part& part : gltf.parts) {
        const GltfData::Mesh& mesh = gltf.meshes[part.mesh];
        const scene::ModelPart model_part{meshes[part.mesh], materials[mesh.material], part.transform, mesh.bounds};
        whole.parts.push_back(model_part);
        roots[part.root].parts.push_back(model_part);
    }
    for (usize i = 0; i < roots.size(); i++) {
        if (!roots[i].parts.empty()) {
            context.publishValue<scene::Model>("node/" + std::to_string(i), std::move(roots[i]));
        }
    }
    context.publishValue<std::vector<Light>>("lights", std::move(gltf.lights));
    return whole;
}

Result<StandardMesh> uploadMesh(UploadContext&, MeshData&& mesh) {
    std::optional<StandardMesh> uploaded = StandardMesh::tryCreate(std::move(mesh));
    if (!uploaded) {
        return std::unexpected("the GPU buffers could not be created");
    }
    return std::move(*uploaded);
}

} // namespace assets::loaders
