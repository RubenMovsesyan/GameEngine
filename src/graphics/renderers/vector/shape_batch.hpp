#pragma once

#include <common.h>
#include <graphics/primitives/scene/draw_list.hpp>

#include <Eigen/Dense>

#include <concepts>

namespace graphics::renderers::vector {

// What every batch's draw() is given: the frame's camera and target size.
struct BatchFrame {
        Eigen::Matrix3f view_projection = Eigen::Matrix3f::Identity(); // world -> clip
        int width = 0;
        int height = 0;
};

// One shape kind's slice of VectorRenderer. A batch collects every instance of its Shape for
// the frame, uploads them once, then draws contiguous index ranges of them when the renderer
// asks -- the renderer interleaves ranges from different batches to keep painter's order.
//
// Contract the concept can't express:
//   - add() returns indices 0, 1, 2, ... in call order since the last clear().
//   - draw() is called inside an open sg pass and must not begin or end one.
//   - every method runs on the sokol thread.
template <typename B>
concept ShapeBatch = requires(B& batch, const typename B::Shape& shape, const primitives::scene::DrawItem& item, u32 first, u32 count, const BatchFrame& frame) {
    typename B::Shape;
    { batch.clear() } -> std::same_as<void>;
    { batch.add(shape, item) } -> std::same_as<u32>;
    { batch.upload() } -> std::same_as<void>;
    { batch.draw(first, count, frame) } -> std::same_as<void>;
};

} // namespace graphics::renderers::vector
