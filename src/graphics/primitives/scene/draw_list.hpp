#pragma once

#include <common.h>

#include <Eigen/Dense>

#include <optional>
#include <variant>
#include <vector>

namespace graphics::primitives::scene {

// The input to graphics::renderers::VectorRenderer: a flat, ordered list of 2D shapes. Plain
// data, rebuilt every frame by whoever owns the scene. Items draw in list order (painter's
// algorithm) -- later items cover earlier ones.

// Linear RGBA, straight (not premultiplied) alpha.
using Color = Eigen::Vector4f;

struct Stroke {
        Color color = Color(1.0f, 1.0f, 1.0f, 1.0f);
        f32 width = 1.0f; // world units
};

// How a shape is coloured. Either half may be absent; both absent draws nothing.
struct Paint {
        std::optional<Color> fill;
        std::optional<Stroke> stroke;
};

// Axis-aligned in its local space, centred on the origin.
struct Rect {
        Eigen::Vector2f size = Eigen::Vector2f(1.0f, 1.0f);
        f32 corner_radius = 0.0f;
};

// Centred on the origin.
struct Ellipse {
        Eigen::Vector2f radii = Eigen::Vector2f(0.5f, 0.5f);
};

// A polyline or polygon through `points` (local space). Curves come later as more segment kinds.
struct Path {
        std::vector<Eigen::Vector2f> points;
        bool closed = false;
};

// Every shape VectorRenderer can draw. Adding one: add it here, write a batch for it in
// renderers/vector/, and list that batch in VectorRenderer::Batches -- see docs/graphics/vector_renderer.html.
using Shape = std::variant<Rect, Ellipse, Path>;

struct DrawItem {
        Shape shape;
        Eigen::Affine2f transform = Eigen::Affine2f::Identity(); // local -> world
        Paint paint;
        f32 opacity = 1.0f; // multiplies fill and stroke alpha
};

struct DrawList {
        Color background = Color(0.0f, 0.0f, 0.0f, 1.0f);
        std::vector<DrawItem> items;

        void clear() { items.clear(); }
};

} // namespace graphics::primitives::scene
