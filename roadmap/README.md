# Roadmap

Scratch backlog for planned work. Jot notes here; move them into a real project
management system later. Keep entries short — enough to remember the intent and
the gotchas, not a full spec.

| # | Item | Depends on | File |
|---|------|-----------|------|
| 1 | Galaxy simulator | 1a | [galaxy-simulation.md](galaxy-simulation.md) |
| 1a | Emissive point renderer plugin — *wiring landed; bloom + streaming buffer + exposure still to do* | renderer plugin seam (done) | [galaxy-simulation.md](galaxy-simulation.md) |
| 2 | Darwin / Metal backend — *rendering landed; readback + compute interop next* | — | [metal-backend.md](metal-backend.md) |
| 3 | Compute ray tracer (CUDA + Metal) | 2 (Metal half), renderer plugin seam | [compute-ray-tracer.md](compute-ray-tracer.md) |
| 4 | CUDA ↔ Vulkan image interop — *planned, deferred: the copy it saves is ~0.02 ms* | buffer interop (done) | [cuda-image-interop.md](cuda-image-interop.md) |
| 5 | Asset cooking + streaming: BC7/KTX2 textures, mip streaming, pack files, sub-allocated GPU memory (done in item 6: VMA) — *handles, scopes, budgets, hot reload, non-blocking uploads landed; the cooker writes KTX2 (bc7enc_rdo), headless and from its window* | — | 5a |
| 5a | Cooked textures, the rest: the engine's KTX2 loader, source → cooked lookup (glTF colour spaces, BC5 normals), staleness checks, per-texture settings, Zstd + RDO, `.glb` images / BC6H / cubemaps, more encoders, packing + mip streaming, cooker window extras | 5 (writer landed) | [cooked-textures.md](cooked-textures.md); engine side: [cooked-textures-engine.md](cooked-textures-engine.md) |
| 5b | Project config + packaging, driven from the game repo (engine as a submodule): one `project.yaml` (rapidyaml) with an OMG IDL schema (our Python IDL compiler -> C++), profiles (source / cooked / release), project-relative asset names, `libs/cook`, `apps/packager` (cook, pack, dist/), recipe helpers + a game template checked from outside | before 5a's engine loader | [project-config.md](project-config.md) |
| 6 | GPU uploads off the frame thread: host image copy + resizable-BAR buffers on the workers, injected into sokol, sub-allocated — *landed on Vulkan: VMA + worker uploads (host image copy, resizable BAR) + churn stress under validation. **TODO: Metal** (on the MacBook)* | sokol Vulkan injection (on our `external/sokol` branch) | [async-gpu-upload.md](async-gpu-upload.md) |
| 7 | Asset library follow-ups: assert on a manual `update()` with auto update on, count prepared GPU memory against a budget, bimodal big-texture load times; verify the branch on macOS | — | [asset-library-followups.md](asset-library-followups.md) |
| 8 | Licensing: our repos (GameEngine, buildcpp, devtools) are public with no LICENSE; add one + a `THIRD_PARTY_LICENSES.txt`; make the sokol fork public and submodule URLs HTTPS so others can build. Dependencies audited: all permissive | — | [licensing.md](licensing.md) |

Cross-cutting: the `graphics::Renderer` concept + `graphics::Presenter` (landed
in `renderer-plugin-seam`) mean 1a and 3 are new renderer types in their own
files, not forks of `DeferredRenderer`.
