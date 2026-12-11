# engine (src/engine/)

The game engine node: independent modules, each its own namespace and directory. The
executables that exercise them live outside the node, in `templates/sandboxes/` (their own
AGENTS.md): a project that uses the engine the way a game does. Repository-wide rules (the node layout,
the dependency rule, building, `./check`) are in the root `AGENTS.md`; this file is about the
engine itself.

**The engine depends on no other node.** Nothing here includes, links or reads a file from
`src/apps/` or `src/libs/`. Something an application and the engine both need (a file format's
definitions, say) belongs in the engine, and the application uses it from there.

Paths below are relative to `src/engine/` unless they start with `external/`, `roadmap/`,
`tools/` or name a root script (`./build`, `./run`, `./check`).
Includes name the node: `#include <engine/gpu/handle.hpp>`. The externals engine code may include
are the `externals` list in `build_recipe.hpp` (the build's include paths come from it, and
`tools/check_deps.py` holds every include to it); `nodes` stays empty.

## Layout

```
build_recipe.hpp  the engine's buildcpp component recipe (sources, flags, shaders);
            build.cpp at the root and other repos build the engine through it
gpu/        the sokol_gfx context, resource handles, the native-handle seam, CUDA interop,
            BufferReadback (GPU -> CPU copies of storage buffers, Vulkan) and ResourceAllocator
            (VMA: sub-allocated memory for immutable buffers/images, written by the decode
            workers via gpu::prepare*, Vulkan)
graphics/   the graphics engine -- the Renderer concept, Presenter and Recorder at the root, then:
  primitives/scene/  pipeline-agnostic scene types (Mesh, Material, Texture, Camera, Frustum, Skybox, Light, PointInstance)
  primitives/pass/   GPU-pass building blocks (RenderTarget, FullscreenPass, Tonemap/Fxaa, DebugDraw, shadow cascades, LightManager)
  renderers/         whole rendering strategies (DeferredRenderer, PointRenderer, ClearRenderer)
scene/      Model + Material assets (handles + local transforms), submitModel/resolve to draw them
assets/     AssetLibrary (handles, scopes, budgets, hot reload), JobPool + built-in loaders in loaders/ (glTF, image)
            ktx2.hpp: the cooked-texture file format (KTX2 layout + formats), written by the cooker app
app/        Application<State> (owns the State + frame loop) over Context (window, input, workers)
config/     the project file: Project (sections, profiles, --set; app::Context::project()),
            schema/engine.idl (the engine's sections: every engine setting is defined there,
            compiled by the engine's build into <idl/engine.hpp>), and the runtime generated
            code uses: Document (positions, syntax errors), Reader, read/write/load/dump, schema
            tables. Depends on no other module; uses rapidyaml
utils/      small shared helpers (Display concept, VideoEncoder: frames -> ffmpeg, FrameHooks:
            per-frame work run before the State's frame())
docs/       one HTML page per class/concept, plus index.html (the engine overview)
```

`gpu/` is a thin ownership layer over sokol, not a framework — no base class to
subclass, no singleton, no `shared_ptr` graph beyond the resource handles themselves.
`graphics/` drives it and calls into it; `gpu/` never calls back.

- **No virtual functions in `gpu/` or `graphics/`.** A whole rendering strategy is a
  *plugin*: any type satisfying the `graphics::Renderer` concept (one requirement —
  `sg_view render(int, int)`, recording every pass for the frame and returning the final
  image) is a renderer. `graphics::renderers::DeferredRenderer` (meshes),
  `graphics::renderers::PointRenderer` (emissive points, wiring only so far) and
  `graphics::renderers::ClearRenderer` (one clear pass, for bring-up; the template for a
  new renderer) are the built-in ones. `graphics::Presenter` (at the `graphics/` root, alongside the concept)
  takes a renderer's output and blits it to the swapchain, and is the only thing that
  touches the swapchain or calls `sg_commit()`. Shared building blocks live under
  `graphics::primitives::` — `scene::` for pipeline-agnostic scene types, `pass::` for
  GPU-pass mechanics (`RenderTarget`, `FullscreenPass`, `TonemapPass`/`FxaaPass`, …) — and
  a renderer composes them. A renderer also carries its own `submit(...)` and setup calls,
  shaped for its input; the concept can't express that, so it stays a convention. To add a
  strategy (a compute raymarcher, …) add a type under `renderers/` with a `render()` and
  hand it to a `Presenter` — no base class, no change to anything existing.
- **`gpu/sokol.cpp` is the only translation unit that defines `SOKOL_IMPL`.** It also
  picks the backend (`SOKOL_METAL` when `build_recipe.hpp` defines `GAMEENGINE_METAL` on macOS,
  `SOKOL_VULKAN` otherwise; on macOS it is compiled through `sokol_metal.mm` as
  Objective-C++) and sets `SOKOL_NO_ENTRY` so we keep our own `main`.
  Note the include order inside it: `sokol_app.h` must come first, because it is the header
  that defines `VK_USE_PLATFORM_XLIB_KHR` before pulling in `<vulkan/vulkan.h>`.

**sokol_gfx is single-threaded and sokol_app owns the frame loop.** Every `sg_*` call must
happen on the thread that runs the State's constructor, `frame()` and destructor — that is
the *only* thread that renders. `app::Worker` runs everything else off that thread: pure-CPU work, and GPU
compute that goes through its own API (e.g. a CUDA simulation thread). **A worker must never
call `sg_*`.** It may drive CUDA and share a buffer with the renderer through the
`gpu::SharedInstanceBuffer` handshake, but the sokol rendering path stays in `frame()`.
`Application` starts workers after the State's constructor and stops + joins them (via
`workerShouldStop()`) before destroying the State, so a worker's GPU teardown finishes while
the context is still up. Work that needs both (asset loading) decodes on `assets::AssetLibrary`'s
workers and uploads from `AssetLibrary::update()`, once per frame before drawing -- by itself when
the library is built with `context.frameHooks()`, by hand when built without (tools, tests). On
Vulkan the workers also write textures and meshes straight into GPU memory (`gpu::prepareImage` /
`prepareBuffer`: host image copy, resizable BAR; native Vulkan + VMA, never `sg_*`), and
`update()` only wraps them in sokol ids (`gpu::tryMake*(Prepared&&)`). Asset
*requests* (`load`, scopes, `get`) are safe from any thread; `LibraryConfig::threading` picks
whether the library's bookkeeping runs inside `update()` (`FrameThread`, the default: no extra
thread, for light games) or on a library thread of its own (`OwnThread`, for heavy streaming).
Uploads and frees stay in `update()` either way.

**Game code refers to assets by `assets::AssetHandle<T>`, never by pointer or `shared_ptr`.**
A handle does not own: an `assets::Scope` (a level, a world cell) keeps assets resident. Loading
never blocks and a bad file is never fatal — `get()` returns a fallback. `get()` returns an
`AssetRef<T>` (a read lock on that one asset) and `getMut()` an `AssetMut<T>` (its write lock);
keep either for a short scope, never across an `update()`. New asset types register a decoder (any thread, no `sg_*`) and an
uploader (frame thread); see `docs/assets/asset_library.html`.

**An app is a State type handed to `app::Application<S>`.** `S` must satisfy `app::AppState`:
an `explicit S(app::Context&)` (init: GPU up, register workers, parse
`context.argc()/argv()` with `CliParser`) and `void frame(app::Context&)`; its destructor is
cleanup. Application owns the State for exactly as long as the GPU is up, so members that
hold GPU handles are plain members — no `std::optional` + `emplace` dance. The State,
workers and helpers take `app::Context&` (the non-template base: window, input, DebugUI,
workers, quit, frame hooks), never `Application<S>&`. Engine work that must run every frame
before `frame()` registers with `context.frameHooks()` (`utils::FrameHooks`; `app::Context`
runs it first each frame) and holds the returned Handle itself, so destroying the system
unregisters it. Build the library as `assets(context.frameHooks())` and never call `update()`
yourself; a loading screen raises `upload_ms` or calls `Scope::wait()` instead of pausing it
(`setAutoUpdate(false)` is the manual escape hatch). The sandboxes still keep their GPU members in
`std::optional` from before; new code shouldn't.

**Every module gets a `docs/` page** (`src/engine/docs/<module>/<page>.html`) — an HTML page
(dark mode) explaining how that module works, with real code examples pulled from the module
itself. Link the repository's shared stylesheet, `../../../../docs/style.css` from a module
page, rather than restyling, and keep the "All docs" link to the hub in the nav. Start from
`docs/index.html` (the engine overview), which links every page. Update a module's page in the same change as the code — a
docs page that describes an older design is worse than none.

## Building and checking

See the root `AGENTS.md` for `./build`, `./run`, `./check`. Engine specifics:

Linux (Vulkan) needs `vulkan-headers`, `vulkan-validation-layers`, and X11 development
headers (`libx11`, `libxi`, `libxcursor`). macOS (Metal) needs only the Xcode command-line
tools; `build_recipe.hpp` switches on `__APPLE__`: Metal/MetalKit/QuartzCore/Cocoa frameworks, the
`osx_arm64` sokol-shdc, `metal_macos` shaders, no CUDA. **The Metal build leaves out the
Vulkan-only code** -- `external_buffer`, `cross_semaphore`, `cuda_interop`,
`shared_instance_buffer`, `buffer_readback`, and so `graphics::Recorder`,
`templates/sandboxes/recorder_test` and `render_test` -- until their Metal versions land (`roadmap/metal-backend.md`).

Adding a source file means adding a line to `engine_sources` in `build_recipe.hpp` — there is no
globbing. Third-party sources never go there: a compiled library is a spec in the repo's
`recipes/libraries/` and its own component (imgui is one). Sandboxes are added in `templates/sandboxes/recipe.hpp`.

Runtime switches (environment, any build): `GAMEENGINE_VK_VALIDATION=0/1` (the Vulkan
validation layer; off by default because it made frames and uploads several times slower),
`GAMEENGINE_VSYNC=0/1` (off for timing anything, or frames measure the display's refresh),
`GAMEENGINE_VMA=0/1` (on by default; off gives every buffer/image sokol's own allocation again,
for A/B timing or a misbehaving driver), `GAMEENGINE_WORKER_UPLOADS=0/1` (on by default; off
keeps VMA but uploads everything on the frame thread again, and the default `upload_ms` goes
back from 0.5 to 2 ms). **TODO: Metal** has no worker uploads yet (`roadmap/async-gpu-upload.md` step 7).

A change that alters the picture on purpose needs `./run render_test --update` and the new
golden image (`templates/sandboxes/render_test/golden/`) committed with it.

## Consumers in other repositories

Other repos build the engine as a buildcpp component: include buildcpp's `build.hpp` and
`cuda.hpp`, then `external/GameEngine/src/engine/build_recipe.hpp` (it pulls in
`recipes/libraries.hpp` and `recipes/toolchain.hpp` itself), and:

```cpp
gameengine::Toolchain toolchain = gameengine::Toolchain::fromEnvironment(); // or set the fields
toolchain.cuda = buildcpp::cuda::find();                                      // optional
Build build(toolchain.buildDir(), "clang++", argc, argv);
const gameengine::Libraries libs = gameengine::libraries(build, "external/GameEngine", toolchain);
auto engine = build.component<gameengine::GameEngine>({.root = "external/GameEngine",
                                                       .options = {.toolchain = toolchain, .libraries = &libs}});
engine.use(my_group);    // <engine/...>, the engine's externals, defines, links
engine.link(my_binary);  // the engine's objects + the libraries it compiles (imgui)
```

The recipe puts the engine's include view on the path, so engine headers are
`#include <engine/gpu/...>`. Code of the consumer's own can use any library with
`libs.forExternal("rapidyaml/src").use(group)` and link it with
`libs.link(binary, {GameEngine::externals, my_externals})`. **Migration from before the
recipes split** (2026-12): `Options{.cuda, .optimize, .sanitize}` became
`Options{.toolchain, .libraries}`, and linking `engine.objects` alone no longer brings imgui:
call `engine.link(binary)`. **Migration
from before the node layout** (HeatingSim's pin, for one): the recipe moved from the repo root
to `src/engine/build_recipe.hpp`, and every engine include gained the `engine/` prefix
(`<gpu/handle.hpp>` -> `<engine/gpu/handle.hpp>`).

## Shaders

All shader programs live in one file, `graphics/shaders/engine.glsl`, written in
sokol-shdc's annotated GLSL. `build_recipe.hpp` runs the platform's `external/sokol-tools-bin/bin/<os>/sokol-shdc`
over it to generate `.build/gameengine/shaders/engine.glsl.h`, which carries the SPIR-V (Linux) or
Metal source (macOS) for every program plus generated uniform-block structs and bind-slot constants. Only five TUs
include it: `renderers/deferred_renderer.cpp`, `renderers/point_renderer.cpp`,
`primitives/pass/post.cpp`, `presenter.cpp`, and `recorder.cpp` (the `capture` compute
program). Adding one means adding it to `includes_shader_header` in `build_recipe.hpp`.

Bind slots are three separate spaces, each declared explicitly in the GLSL:

- `layout(binding=N) uniform { ... }`, N in 0..7 → `sg_apply_uniforms(N, ...)`
- textures and storage buffers, N in 0..31 → `sg_bindings.views[N]`
- `layout(binding=N) uniform sampler`, N in 0..11 → `sg_bindings.samplers[N]`

Resources sharing a name across programs must share a binding. Use the generated
`UB_*`, `VIEW_*`, `SMP_*` and `ATTR_*` constants rather than writing slot numbers by hand.

## Choices

- C++23, clang. The build script is C++23 because `build.hpp` is a C++ header.
- sokol_gfx for rendering, sokol_app for windowing and input. Vulkan backend on Linux,
  Metal on macOS; the shaders and renderers are unchanged between the two (sokol's Vulkan
  backend flips the viewport, so both share Metal's clip-space and texture-origin
  conventions). D3D11, GL and WebGPU aren't built.
- Eigen for math. Column-major, matching GLSL.
- Deferred shading (`graphics::renderers::DeferredRenderer`, one implementation of the
  `graphics::Renderer` concept): G-buffer → lighting → sky → tonemap → FXAA, with a
  directional cascaded shadow-map pass ahead of the G-buffer. Its output is an LDR
  target that `graphics::Presenter` blits to the swapchain.
- Emissive points (`graphics::renderers::PointRenderer`, the second implementation):
  instanced view-space billboards, additively blended into HDR, then tonemapped. No
  lighting. Wiring only so far — the galaxy simulator's first dependency; see
  `roadmap/galaxy-simulation.md`.

## Gotchas

- `SG_RANGE(x)` expands to a temporary in C++, so it cannot be passed by address. Name the
  range first, or use one of the local `applyUniforms` helpers (in
  `renderers/deferred_renderer.cpp`, `renderers/point_renderer.cpp`, and
  `primitives/pass/post.cpp`).
- **`external/sokol` is a fork** — `RubenMovsesyan/sokol` (private), branch
  `gameengine/vk-interop` over `floooh/sokol` master. Upstream's Vulkan backend has no
  native-handle accessor; the fork adds `sg_vk_query_buffer_info` /
  `sg_vk_query_device_info`, a `sg_buffer_desc.vk_external_memory` opt-in (exportable
  dedicated memory), `VK_BUFFER_USAGE_TRANSFER_SRC_BIT` on storage buffers (so
  `gpu::BufferReadback` can copy them to the CPU), the two external-memory/-semaphore
  FD device extensions in `sokol_app.h`, an opt-in Vulkan validation layer
  (`sapp_desc.vulkan_validation`; upstream always loads it when asserts are on), and new
  immutable buffers/images uploading through the per-frame streaming staging buffer instead
  of a submit + `vkQueueWaitIdle` per chunk and mip level (`_sg_vk_stream_init_*`), and
  Vulkan injection: `sg_image_desc.vk_image` / `sg_buffer_desc.vk_buffer` (with data, sokol
  uploads it; without, it must already be filled and readable), `sg_vk_image_create_info` /
  `sg_vk_buffer_create_info` (the create info sokol would use) and `sg_vk_defer_release` (run
  a release on sokol's deferred-destruction queue), and opt-in `VK_EXT_host_image_copy` in
  `sokol_app.h` (`sapp_desc.vulkan_host_image_copy`, reported in
  `sapp_get_environment().vulkan.host_image_copy`) -- what `gpu::ResourceAllocator` builds on. Every change is fenced with a `GameEngine fork` comment. Inside the
  submodule, `origin` is the fork and `upstream` is `floooh/sokol`. **Pivot away the moment
  upstream sokol grows first-class external-memory support** — repoint `.gitmodules` at
  `floooh/sokol`, bump the pin, adapt `gpu/`.
- **Recording is `graphics::Recorder`** (docs/graphics/recorder.html): a Presenter that also
  writes every frame to a video. Render image -> `capture_cs` compute pass (RGBA8 into a
  storage buffer) -> internal Presenter shows + commits -> `gpu::BufferReadback` copies it to
  the CPU on sokol's queue after the commit (3 frames in flight) -> `utils::VideoEncoder`
  pipes it to ffmpeg. No CUDA. ffmpeg is checked at construction (`RLOG(LL_FATAL)` if
  missing). Drive the simulation by `frameTime()` while recording so the video is real time
  regardless of render speed. `templates/sandboxes/recorder_test` records a known colour sequence.
- **CUDA is optional** (`build.cpp` probes `CUDA_PATH` / `/opt/cuda`). When present it
  defines `GAMEENGINE_CUDA`, links `libcuda` (Driver API only — no `nvcc`, no `libcudart`
  in the engine), and the sandboxes recipe builds `cuda_points_test` and `galaxy_sim` (their kernels are
  `nvcc --ptx`'d next to the binary and JIT-loaded at runtime). `gpu/cuda_interop.*` is fully `#ifdef GAMEENGINE_CUDA`.
- `gpu::nativeHandle(sg_buffer)` is now filled on Vulkan too (via the fork). See
  `gpu/external_buffer.*`, `cross_semaphore.*`, `cuda_interop.*`,
  `shared_instance_buffer.*` for the zero-copy CUDA interop + cross-API timeline-semaphore
  sync, and `roadmap/compute-ray-tracer.md`. `gpu::SharedInstanceBuffer` has three sync
  modes — `Semaphore` / `DoubleBuffer` (render-priority) and `SimPriority` (a private sim
  buffer + published ring; the sim never waits on the renderer). The CUDA thread is an
  `app::Worker`.
