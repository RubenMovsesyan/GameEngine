#include <engine/assets/loaders/defaults.hpp>

#include <engine/assets/loaders/gltf.hpp>
#include <engine/assets/loaders/image.hpp>

#include <array>
#include <memory>
#include <vector>

namespace assets::loaders {

using graphics::primitives::scene::Light;
using graphics::primitives::scene::MeshData;
using graphics::primitives::scene::PixelData;
using graphics::primitives::scene::StandardMesh;
using graphics::primitives::scene::Texture;
using graphics::primitives::scene::Vertex;

namespace {

MeshData unitCube() {
    MeshData cube;
    for (int axis = 0; axis < 3; axis++) {
        for (const f32 side : {-1.0f, 1.0f}) {
            Eigen::Vector3f normal = Eigen::Vector3f::Zero();
            normal[axis] = side;
            Eigen::Vector3f u = Eigen::Vector3f::Zero();
            u[(axis + 1) % 3] = side;
            const Eigen::Vector3f v = normal.cross(u);
            const u32 base = static_cast<u32>(cube.vertices.size());
            for (const auto& [s, t] : std::array<std::pair<f32, f32>, 4>{{{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}}}) {
                cube.vertices.push_back({0.5f * (normal + s * u + t * v), normal, {s * 0.5f + 0.5f, t * 0.5f + 0.5f}});
            }
            for (const u32 index : {0u, 1u, 2u, 0u, 2u, 3u}) {
                cube.indices.push_back(base + index);
            }
        }
    }
    return cube;
}

} // namespace

void registerDefaultLoaders(AssetLibrary& library) {
    // AssetMode::Cooked: an image's cooked file, where there is a good one, in its place.
    std::shared_ptr<const CookedLookup> cooked;
    if (library.mode() == AssetMode::Cooked) {
        cooked = std::make_shared<const CookedLookup>(CookedLookup::query(library.names()));
    }
    library.setDecoder<Texture, PixelData>({".png", ".jpg", ".jpeg", ".tga", ".bmp"}, [cooked](DecodeContext& context) { return decodeImageFile(context, cooked.get()); });
    library.setDecoder<Texture, PixelData>({".ktx2"}, decodeKtx2File); // a cooked texture, loaded by its own path
    library.setUploader<Texture, PixelData>(uploadTexture);
    library.setUploader<StandardMesh, MeshData>(uploadMesh);

    library.setDecoder<scene::Model, GltfData>({".gltf", ".glb"}, decodeGltf);
    library.setUploader<scene::Model, GltfData>(uploadGltf);
    library.setContainer<scene::Model, scene::Model>({".gltf", ".glb"});
    library.setContainer<StandardMesh, scene::Model>({".gltf", ".glb"});
    library.setContainer<scene::Material, scene::Model>({".gltf", ".glb"});
    library.setContainer<Texture, scene::Model>({".gltf", ".glb"});
    library.setContainer<std::vector<Light>, scene::Model>({".gltf", ".glb"});

    // Loading: neutral grey, and meshes not drawn at all. Failed: impossible to miss.
    library.setFallbacks<Texture>(Texture::solid({128, 128, 128, 255}), Texture::checkerboard());
    library.setFallbacks<scene::Material>(scene::Material{.metallic_factor = 0.0f}, scene::Material{.metallic_factor = 0.0f});

    const MeshData cube = unitCube();
    const StandardMesh cube_mesh = StandardMesh::create(cube.vertices, cube.indices);
    library.setFallbacks<StandardMesh>(std::nullopt, cube_mesh);

    const scene::Material error_material{.base_color_texture = library.add(Texture::checkerboard()), .metallic_factor = 0.0f};
    scene::Model error_model;
    error_model.parts.push_back({
        .mesh = library.add(cube_mesh),
        .material = library.add(error_material),
        .local_bounds = Eigen::AlignedBox3f(Eigen::Vector3f::Constant(-0.5f), Eigen::Vector3f::Constant(0.5f)),
    });
    library.setFallbacks<scene::Model>(std::nullopt, std::move(error_model));
}

} // namespace assets::loaders
