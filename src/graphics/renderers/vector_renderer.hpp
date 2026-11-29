#pragma once

#include <graphics/primitives/pass/render_target.hpp>
#include <graphics/primitives/scene/camera2d.hpp>
#include <graphics/primitives/scene/draw_list.hpp>
#include <graphics/renderer.hpp>
#include <graphics/renderers/vector/ellipse_batch.hpp>
#include <graphics/renderers/vector/path_batch.hpp>
#include <graphics/renderers/vector/rect_batch.hpp>
#include <graphics/renderers/vector/shape_batch.hpp>

#include <sokol_gfx.h>

#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace graphics::renderers {

// An implementation of the graphics::Renderer concept for 2D vector graphics: an ordered
// primitives::scene::DrawList seen through a Camera2D, drawn into an LDR target. Each shape
// kind is drawn by its own vector::ShapeBatch, picked at compile time from Batches.
//
// Wiring only: the batches collect instances but draw nothing, so render() is the
// background clear. See docs/graphics/vector_renderer.html.
//
// sokol_gfx is single-threaded: call every method from the Application frame callback.
class VectorRenderer {
    public:
        // One batch per alternative of primitives::scene::Shape, in any order.
        using Batches = std::tuple<vector::RectBatch, vector::EllipseBatch, vector::PathBatch>;

        void beginFrame(const primitives::scene::Camera2D& camera) { m_camera = camera; }

        // The frame's shapes, copied into the batches; `list` only has to outlive the call.
        void submit(const primitives::scene::DrawList& list);

        // Records the frame at width x height and returns its view. Does not call sg_commit().
        sg_view render(int width, int height);

    private:
        // A run of consecutive DrawList items that share a batch.
        struct Run {
                std::size_t batch;
                u32 first;
                u32 count;
        };

        template <typename S, std::size_t I = 0>
        static constexpr std::size_t batchIndexFor() {
            static_assert(I < std::tuple_size_v<Batches>, "no batch in VectorRenderer::Batches draws this Shape");
            if constexpr (std::is_same_v<typename std::tuple_element_t<I, Batches>::Shape, S>) {
                return I;
            } else {
                return batchIndexFor<S, I + 1>();
            }
        }

        template <typename F>
        void forEachBatch(F&& f) {
            std::apply([&](auto&... batch) { (f(batch), ...); }, m_batches);
        }

        // Calls draw() on the batch at runtime index `index`.
        template <std::size_t... I>
        void drawRun(const Run& run, const vector::BatchFrame& frame, std::index_sequence<I...>) {
            ((run.batch == I ? std::get<I>(m_batches).draw(run.first, run.count, frame) : void()), ...);
        }

        Batches m_batches;
        std::vector<Run> m_runs;
        primitives::scene::Camera2D m_camera;
        primitives::scene::Color m_background = primitives::scene::Color(0.0f, 0.0f, 0.0f, 1.0f);

        int m_width = 0;
        int m_height = 0;
        primitives::pass::RenderTarget m_target;
};

static_assert(graphics::Renderer<VectorRenderer>);

} // namespace graphics::renderers
