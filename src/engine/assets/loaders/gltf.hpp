#pragma once

#include <engine/assets/asset_library.hpp>
#include <engine/graphics/primitives/scene/light.hpp>
#include <engine/graphics/primitives/scene/mesh.hpp>
#include <engine/scene/model.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace assets::loaders {

// A parsed glTF file before anything touches the GPU. Meshes, materials and images appear
// once each, however many nodes use them; the rest of the file refers to them by index.
struct GltfData {
    struct Image {
        std::shared_ptr<const std::vector<u8>> encoded; // embedded (PNG/JPEG bytes), or
        std::filesystem::path file;                     // external
    };
    struct Material {
        std::string label;
        std::optional<usize> base_color_image;
        std::optional<usize> metallic_roughness_image;
        Eigen::Vector4f base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
        f32 metallic_factor = 1.0f;
        f32 roughness_factor = 1.0f;
    };
    struct Mesh {
        std::string label;
        graphics::primitives::scene::MeshData data;
        Eigen::AlignedBox3f bounds;
        usize material = 0;
    };
    struct Part {
        usize mesh = 0;
        Eigen::Matrix4f transform = Eigen::Matrix4f::Identity();
        usize root = 0; // scene root node it hangs under
    };

    std::vector<Image> images;
    std::vector<Material> materials;
    std::vector<Mesh> meshes;
    std::vector<Part> parts;
    std::vector<graphics::primitives::scene::Light> lights;
    usize root_count = 0;
};

// Labels in a .gltf/.glb: Model "" (everything) and "node/<root>"; StandardMesh
// "mesh/<mesh>/<primitive>"; scene::Material "material/<i>" or "material/default"; Texture
// "image/<i>/srgb" or "image/<i>/linear" (embedded images); vector<Light> "lights".
Result<GltfData> decodeGltf(DecodeContext& context);
Result<scene::Model> uploadGltf(UploadContext& context, GltfData&& gltf);

Result<graphics::primitives::scene::StandardMesh> uploadMesh(UploadContext& context, graphics::primitives::scene::MeshData&& mesh);

} // namespace assets::loaders
