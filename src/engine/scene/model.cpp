#include <engine/scene/model.hpp>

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

} // namespace scene
