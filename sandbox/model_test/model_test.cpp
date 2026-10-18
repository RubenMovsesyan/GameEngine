#define RLOG_IMPLEMENTATION
#include <rlog.h>

#include <app/application.hpp>
#include <app/cli_parser.hpp>
#include <app/debug_ui.hpp>
#include <graphics/primitives/scene/camera.hpp>
#include <graphics/primitives/pass/debug_draw.hpp>
#include <graphics/renderers/deferred_renderer.hpp>
#include <graphics/primitives/pass/light_manager.hpp>
#include <graphics/presenter.hpp>
#include <scene/gltf_loader.hpp>
#include <world/assets.hpp>
#include <world/render_system.hpp>
#include <world/world.hpp>

#include <imgui.h>

#include <sokol_app.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <optional>
#include <vector>

namespace {

constexpr f32 kMoveSpeed = 5.0f;        // units/sec
constexpr f32 kLookSensitivity = 0.15f; // radians per pixel of mouse delta, per second
constexpr f32 kPitchLimit = 1.5533f;    // ~89 degrees; avoids forward/world_up going parallel

constexpr u32 kGridSize = 10;
constexpr f32 kGridSpacing = 3.0f;

const Eigen::Vector3f kWorldUp{0.0f, 1.0f, 0.0f};

// Everything that has to survive between the init and frame callbacks. sokol_app owns the
// loop, so this lives in main() and the callbacks capture it by reference.
struct Sandbox {
        std::filesystem::path model_path;

        // All constructed in init(), once the GPU and the window size are up.
        std::optional<graphics::renderers::DeferredRenderer> renderer;
        std::optional<graphics::Presenter> presenter;
        std::optional<graphics::primitives::pass::LightManager> lights;
        std::optional<graphics::primitives::scene::Camera> camera;

        // Placement lives in the world; models are shared assets the entities point at.
        world::Assets assets;
        world::World world;
        std::optional<world::RenderSystem> render_system;
        std::vector<graphics::primitives::scene::Light> scene_lights; // owned here for LightManager's pointer lifetime

        std::optional<world::Entity> standalone; // culling-test copy, +10 Y; slowly rotates
        std::optional<world::Entity> moon;       // child of `standalone`: orbits with it, spins on its own

        // Entity panel: selected entity + the Euler angles (degrees) shown for it.
        std::optional<world::Entity> selected;
        Eigen::Vector3f selected_euler_deg = Eigen::Vector3f::Zero();

        f32 time = 0.0f;

        // F5 snapshots the camera's frustum corners here for debug-draw. Drawing the LIVE
        // camera's own frustum through its own view-projection is degenerate -- it's always
        // exactly the NDC unit cube, so it can't respond to rotation and flickers at the
        // near-plane clip boundary. A frozen snapshot, viewed from the still-moving live
        // camera, is a real external vantage on a real static shape.
        std::optional<std::array<Eigen::Vector3f, 8>> frozen_frustum;

        // yaw=0, pitch=0 matches the camera's initial direction (0,0,-1), so mouse-look
        // starts from exactly where the camera is already pointed.
        f32 yaw = 0.0f;
        f32 pitch = 0.0f;

        std::chrono::steady_clock::time_point last_time = std::chrono::steady_clock::now();
};

void init(app::Application& app, Sandbox& sandbox) {
    sandbox.renderer.emplace();
    sandbox.presenter.emplace();

    sandbox.render_system.emplace();

    scene::LoadedGltf loaded = scene::loadGltf(sandbox.model_path);
    sandbox.scene_lights = std::move(loaded.lights);
    RLOG(LL_DEBUG, "gltf: %zu model(s), %zu light(s)", loaded.models.size(), sandbox.scene_lights.size());
    std::vector<world::ModelId> ids;
    for (scene::Model& model : loaded.models) {
        ids.push_back(sandbox.assets.add(std::move(model)));
    }

    // One entity per (glTF root model, placement). The RenderSystem batches every entity
    // that shares a model part into one instanced draw.
    auto spawn = [&](const world::Transform& t) {
        const world::Entity root = sandbox.world.create(t);
        if (ids.size() == 1) {
            sandbox.world.setModel(root, ids[0]);
            return root;
        }
        for (const world::ModelId id : ids) { // multi-root glTF: one child per root model
            const world::Entity e = sandbox.world.create();
            sandbox.world.setModel(e, id);
            sandbox.world.setParent(e, root);
        }
        return root;
    };

    // 10x10 grid on the XZ plane.
    for (u32 x = 0; x < kGridSize; x++) {
        for (u32 z = 0; z < kGridSize; z++) {
            world::Transform t;
            t.position.x() = (static_cast<f32>(x) - (kGridSize - 1) / 2.0f) * kGridSpacing;
            t.position.z() = (static_cast<f32>(z) - (kGridSize - 1) / 2.0f) * kGridSpacing;
            spawn(t);
        }
    }

    // Lifted +10 on Y, so flying the camera up/down toggles it in and out of the frustum --
    // exercises culling. It slowly rotates; `moon` is parented to it and follows.
    world::Transform standalone_t;
    standalone_t.position.y() = 10.0f;
    sandbox.standalone = spawn(standalone_t);

    world::Transform moon_t;
    moon_t.position = Eigen::Vector3f{3.0f, 0.0f, 0.0f};
    moon_t.scale = Eigen::Vector3f::Constant(0.4f);
    sandbox.moon = spawn(moon_t);
    sandbox.world.setParent(*sandbox.moon, *sandbox.standalone);

    sandbox.lights.emplace();
    for (const graphics::primitives::scene::Light& light : sandbox.scene_lights) {
        RLOG(LL_DEBUG, "Added light: " + light.display());
        sandbox.lights->add(light);
    }
    sandbox.lights->build();

    sandbox.renderer->setSkybox(graphics::primitives::scene::Skybox{}); // calibrated default gradient sky

    const f32 aspect = static_cast<f32>(app.width()) / static_cast<f32>(app.height());
    sandbox.camera.emplace(1.0472f, aspect, 0.1f, 100.0f, Eigen::Vector3f{0.0f, 0.0f, 3.0f}, Eigen::Vector3f{0.0f, 0.0f, -1.0f}, kWorldUp);

    sandbox.last_time = std::chrono::steady_clock::now();
}

void flyCamera(app::Application& app, Sandbox& sandbox, f32 dt) {
    graphics::primitives::scene::Camera& camera = *sandbox.camera;

    const Eigen::Vector3f forward = camera.direction().normalized();
    const Eigen::Vector3f right = forward.cross(kWorldUp).normalized();

    if (app.input().isKeyDown(SAPP_KEYCODE_W)) {
        *camera.mutablePosition() += forward * kMoveSpeed * dt;
    }
    if (app.input().isKeyDown(SAPP_KEYCODE_S)) {
        *camera.mutablePosition() -= forward * kMoveSpeed * dt;
    }
    if (app.input().isKeyDown(SAPP_KEYCODE_D)) {
        *camera.mutablePosition() += right * kMoveSpeed * dt;
    }
    if (app.input().isKeyDown(SAPP_KEYCODE_A)) {
        *camera.mutablePosition() -= right * kMoveSpeed * dt;
    }
    if (app.input().isKeyDown(SAPP_KEYCODE_SPACE)) {
        *camera.mutablePosition() += kWorldUp * kMoveSpeed * dt;
    }
    if (app.input().isKeyDown(SAPP_KEYCODE_LEFT_CONTROL)) {
        *camera.mutablePosition() -= kWorldUp * kMoveSpeed * dt;
    }

    const Eigen::Vector2f mouse_delta = app.input().mouseDelta();
    if (app.isCursorCaptured() && (mouse_delta.x() != 0.0f || mouse_delta.y() != 0.0f)) {
        sandbox.yaw += mouse_delta.x() * kLookSensitivity * dt;
        sandbox.pitch = std::clamp(sandbox.pitch - mouse_delta.y() * kLookSensitivity * dt, -kPitchLimit, kPitchLimit);

        *camera.mutableDirection() = Eigen::Vector3f{
            std::cos(sandbox.pitch) * std::sin(sandbox.yaw),
            std::sin(sandbox.pitch),
            -std::cos(sandbox.pitch) * std::cos(sandbox.yaw),
        };
    }
}

// Entity inspector: pick an entity, edit its local transform directly. Children follow
// because the world recomputes their matrices from the parent each frame.
void entityPanel(Sandbox& sandbox) {
    world::World& w = sandbox.world;
    if (sandbox.selected && !w.valid(*sandbox.selected)) {
        sandbox.selected.reset();
    }

    std::vector<world::Entity> entities;
    w.forEach([&](world::Entity e) { entities.push_back(e); });

    auto label = [&](world::Entity e) {
        std::string name = "#" + std::to_string(e.index);
        if (sandbox.standalone && e == *sandbox.standalone) {
            name += " (standalone)";
        } else if (sandbox.moon && e == *sandbox.moon) {
            name += " (moon)";
        }
        return name;
    };

    const std::string preview = sandbox.selected ? label(*sandbox.selected) : "none";
    if (ImGui::BeginCombo("Entity", preview.c_str())) {
        for (const world::Entity e : entities) {
            const bool is_selected = sandbox.selected && *sandbox.selected == e;
            if (ImGui::Selectable(label(e).c_str(), is_selected)) {
                sandbox.selected = e;
                // Seed the Euler editor from the current rotation (X, Y, Z order).
                sandbox.selected_euler_deg = w.transform(e).rotation.toRotationMatrix().eulerAngles(0, 1, 2) * (180.0f / 3.14159265f);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::Text("%u entities", w.aliveCount());

    if (!sandbox.selected) {
        return;
    }
    const world::Entity e = *sandbox.selected;
    world::Transform& t = w.transform(e);
    ImGui::DragFloat3("position", t.position.data(), 0.05f);
    if (ImGui::DragFloat3("rotation (deg)", sandbox.selected_euler_deg.data(), 0.5f)) {
        const Eigen::Vector3f r = sandbox.selected_euler_deg * (3.14159265f / 180.0f);
        t.rotation = Eigen::AngleAxisf(r.x(), Eigen::Vector3f::UnitX()) * Eigen::AngleAxisf(r.y(), Eigen::Vector3f::UnitY()) *
                     Eigen::AngleAxisf(r.z(), Eigen::Vector3f::UnitZ());
    }
    ImGui::DragFloat3("scale", t.scale.data(), 0.01f, 0.01f, 100.0f);
    if (ImGui::Button("Destroy (with children)")) {
        w.destroy(e);
        sandbox.selected.reset();
    }
}

void frame(app::Application& app, Sandbox& sandbox) {
    const auto now = std::chrono::steady_clock::now();
    const f32 dt = std::chrono::duration<f32>(now - sandbox.last_time).count();
    sandbox.last_time = now;
    sandbox.time += dt;

    // The window is resizable, so keep the projection matching the framebuffer.
    if (app.height() > 0) {
        sandbox.camera->setAspectRatio(static_cast<f32>(app.width()) / static_cast<f32>(app.height()));
    }

    if (app.input().isKeyPressed(SAPP_KEYCODE_ESCAPE)) {
        app.toggleCursorCapture();
    }
    if (app.input().isKeyPressed(SAPP_KEYCODE_F1)) {
        sandbox.renderer->toggleShadowMapDebug();
    }
    if (app.input().isKeyPressed(SAPP_KEYCODE_F2)) {
        sandbox.renderer->cycleShadowMapDebugLayer();
    }
    if (app.input().isKeyPressed(SAPP_KEYCODE_F3)) {
        graphics::primitives::pass::DebugDraw& debug_draw = sandbox.renderer->debugDraw();
        debug_draw.setEnabled(!debug_draw.isEnabled());
    }
    if (app.input().isKeyPressed(SAPP_KEYCODE_F4)) {
        app::DebugUI& debug_ui = app.debugUI();
        debug_ui.setVisible(!debug_ui.isVisible());
        // Opening the panel needs a usable cursor; flyCamera already gates mouse-look on
        // isCursorCaptured(), so uncapturing here is the only change needed to stop the
        // camera fighting the panel. Closing does not auto-recapture -- Escape still does.
        if (debug_ui.isVisible()) {
            app.setCursorCaptured(false);
        }
    }
    if (app.input().isKeyPressed(SAPP_KEYCODE_F5)) {
        sandbox.frozen_frustum = sandbox.camera->frustum().corners();
    }

    flyCamera(app, sandbox, dt);

    graphics::renderers::DeferredRenderer& renderer = *sandbox.renderer;
    renderer.beginFrame(*sandbox.camera);
    renderer.setLights(*sandbox.lights);

    // Animation edits transforms only -- the renderer never sees these objects directly.
    if (sandbox.standalone && sandbox.world.valid(*sandbox.standalone)) {
        sandbox.world.transform(*sandbox.standalone).rotation = Eigen::AngleAxisf(0.5f * sandbox.time, kWorldUp);
    }
    if (sandbox.moon && sandbox.world.valid(*sandbox.moon)) {
        sandbox.world.transform(*sandbox.moon).rotation = Eigen::AngleAxisf(2.0f * sandbox.time, Eigen::Vector3f::UnitX());
    }

    sandbox.render_system->submit(sandbox.world, sandbox.assets, renderer, sandbox.camera->frustum());

    // Debug AABBs (F3) for the standalone subtree (it + the moon), from the world's matrices.
    if (const std::optional<world::Entity> root = sandbox.standalone; root && sandbox.world.valid(*root)) {
        sandbox.world.forEachModel([&](world::Entity e, world::ModelId id, const Eigen::Matrix4f& entity_world) {
            for (std::optional<world::Entity> cur = e; cur; cur = sandbox.world.parent(*cur)) {
                if (*cur == *root) {
                    for (const scene::ModelPart& part : sandbox.assets.model(id).parts()) {
                        renderer.debugDraw().aabb(scene::worldBounds(entity_world * part.transform, part.local_bounds),
                                                  Eigen::Vector4f(1.0f, 0.2f, 0.2f, 1.0f));
                    }
                    return;
                }
            }
        });
    }
    // F5 freezes a snapshot (see the Sandbox field's comment for why the live frustum is
    // never drawn directly); nothing draws until the first freeze.
    if (sandbox.frozen_frustum) {
        renderer.debugDraw().frustum(*sandbox.frozen_frustum, Eigen::Vector4f(0.2f, 1.0f, 0.2f, 1.0f));
    }

    sandbox.presenter->present(renderer, [&]() {
        app.debugUI().draw(app.width(), app.height(), dt, sapp_dpi_scale(), [&]() {
            if (ImGui::Begin("Debug")) {
                bool debug_draw = renderer.debugDraw().isEnabled();
                if (ImGui::Checkbox("Debug Draw (F3)", &debug_draw)) {
                    renderer.debugDraw().setEnabled(debug_draw);
                }

                bool shadow_debug = renderer.isShadowMapDebugEnabled();
                if (ImGui::Checkbox("Shadow Map Debug (F1)", &shadow_debug)) {
                    renderer.setShadowMapDebugEnabled(shadow_debug);
                }

                int layer = static_cast<int>(renderer.shadowMapDebugLayer());
                if (ImGui::SliderInt("Cascade Layer (F2)", &layer, 0, 3)) {
                    renderer.setShadowMapDebugLayer(static_cast<u32>(layer));
                }
            }
            ImGui::End();

            if (ImGui::Begin("World")) {
                entityPanel(sandbox);
            }
            ImGui::End();
        });
    });
}

// Every one of these owns sokol handles, so they have to go before sg_shutdown().
void cleanup(Sandbox& sandbox) {
    sandbox.render_system.reset();
    sandbox.assets = world::Assets{};
    sandbox.lights.reset();
    sandbox.presenter.reset();
    sandbox.renderer.reset();
    sandbox.camera.reset();
}

} // namespace

int main(int argc, char** argv) {
    initLog(1024 * 1024);
    RLOG(LL_INFO, "Starting Game Engine");

    app::CliParser cli{argc, argv};
    cli.defineArg<std::string>("model");
    cli.parse();

    std::optional<std::string> model_arg = cli.arg<std::string>("model");
    if (!model_arg.has_value()) {
        RLOG(LL_FATAL, "--model <path>.glb|.gltf is required");
    }
    std::filesystem::path model_ext = std::filesystem::path(*model_arg).extension();
    if (model_ext != ".glb" && model_ext != ".gltf") {
        RLOG(LL_FATAL, "--model <path>.glb|.gltf is required");
    }

    Sandbox sandbox{.model_path = *model_arg};

    app::Application app{
        app::Application::Config{},
        [&sandbox](app::Application& app) { init(app, sandbox); },
        [&sandbox](app::Application& app) { frame(app, sandbox); },
        [&sandbox](app::Application&) { cleanup(sandbox); },
    };
    app.run();

    return 0;
}
