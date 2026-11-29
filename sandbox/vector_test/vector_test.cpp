#define RLOG_IMPLEMENTATION
#include <rlog.h>

#include <app/application.hpp>
#include <graphics/presenter.hpp>
#include <graphics/renderers/vector_renderer.hpp>

// Exercises graphics::renderers::VectorRenderer: one of each shape, submitted every frame.
// The batches are wiring only, so today this shows the background colour alone.
//
//   ./run vector_test

namespace {

namespace scene = graphics::primitives::scene;

scene::DrawList testScene() {
    scene::DrawList list;
    list.background = scene::Color(0.08f, 0.09f, 0.12f, 1.0f);

    scene::DrawItem rect{.shape = scene::Rect{.size = {0.8f, 0.5f}, .corner_radius = 0.05f}};
    rect.transform.translate(Eigen::Vector2f(-0.8f, 0.0f));
    rect.paint.fill = scene::Color(0.9f, 0.3f, 0.3f, 1.0f);
    list.items.push_back(rect);

    scene::DrawItem circle{.shape = scene::Ellipse{.radii = {0.3f, 0.3f}}};
    circle.paint.fill = scene::Color(0.3f, 0.8f, 0.4f, 1.0f);
    circle.paint.stroke = scene::Stroke{.color = scene::Color(1.0f, 1.0f, 1.0f, 1.0f), .width = 0.02f};
    list.items.push_back(circle);

    scene::DrawItem path{.shape = scene::Path{.points = {{0.5f, -0.3f}, {0.8f, 0.3f}, {1.1f, -0.3f}}, .closed = true}};
    path.paint.stroke = scene::Stroke{.color = scene::Color(0.4f, 0.6f, 1.0f, 1.0f), .width = 0.03f};
    list.items.push_back(path);

    return list;
}

struct Sandbox {
        graphics::renderers::VectorRenderer renderer;
        graphics::Presenter presenter;
        scene::DrawList list = testScene();
        scene::Camera2D camera;

        explicit Sandbox(app::Context&) {}

        void frame(app::Context&) {
            renderer.beginFrame(camera);
            renderer.submit(list);
            presenter.present(renderer);
        }
};

} // namespace

int main(int argc, char** argv) {
    initLog(1024 * 1024);
    app::Application<Sandbox> app{{.width = 1280, .height = 720, .title = "vector_test"}, argc, argv};
    app.run();
    return 0;
}
