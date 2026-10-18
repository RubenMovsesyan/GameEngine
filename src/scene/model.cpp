#include <scene/model.hpp>

namespace scene {

Eigen::AlignedBox3f worldBounds(const Eigen::Matrix4f& world_matrix, const Eigen::AlignedBox3f& local) {
    Eigen::AlignedBox3f out;
    for (int i = 0; i < 8; i++) {
        const Eigen::Vector3f corner = local.corner(static_cast<Eigen::AlignedBox3f::CornerType>(i));
        const Eigen::Vector4f world = world_matrix * corner.homogeneous();
        out.extend(world.head<3>() / world.w());
    }
    return out;
}

void Model::addPart(graphics::primitives::scene::StandardMesh mesh, Eigen::Matrix4f transform,
                    graphics::primitives::scene::Material material, Eigen::AlignedBox3f local_bounds) {
    m_parts.push_back(ModelPart{std::move(mesh), std::move(transform), std::move(material), std::move(local_bounds)});
}

} // namespace scene
