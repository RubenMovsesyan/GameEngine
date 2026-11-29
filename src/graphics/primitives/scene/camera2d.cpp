#include <graphics/primitives/scene/camera2d.hpp>

#include <cmath>

namespace graphics::primitives::scene {

Eigen::Matrix3f Camera2D::viewProjection(int width, int height) const {
    const f32 aspect = height > 0 ? static_cast<f32>(width) / static_cast<f32>(height) : 1.0f;
    const f32 half_h = view_height * 0.5f;
    const f32 half_w = half_h * aspect;

    Eigen::Affine2f view = Eigen::Affine2f::Identity();
    view.rotate(-rotation).translate(-center);

    Eigen::Matrix3f projection = Eigen::Matrix3f::Identity();
    projection(0, 0) = 1.0f / half_w;
    projection(1, 1) = 1.0f / half_h;

    return projection * view.matrix();
}

} // namespace graphics::primitives::scene
