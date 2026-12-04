# Asset library follow-ups

*2026-12-03, at the merge of `feat/asset-system`. Small gaps left after the asset library,
VMA, worker uploads and frame hooks landed. None of them blocks anything. Cooked textures,
mip streaming and pack files are roadmap item 5, not here.*

## Gaps

- **Assert against a manual `update()` while auto update is on.** A library built with
  `context.frameHooks()` already runs `update()` each frame. Calling it by hand as well spends
  the upload budget twice in that frame. Today this is only documented. Fix: have the hook
  record the frame it ran in, and assert in `update()` when it is called again in the same
  frame while `autoUpdate()` is on. `Scope::wait()` / `waitAll()` must stay allowed (they
  pump on purpose).
- **`decoded_budget` doesn't count prepared GPU memory.** `byteSize()` counts only CPU bytes
  still waiting, so a texture or mesh the workers already wrote into GPU memory counts as
  almost free until it is wrapped. The upload budget keeps the wrap backlog short in practice,
  but nothing bounds the GPU memory of prepared, unwrapped assets. Fix: count
  `prepared_bytes` against a separate budget (or `decoded_budget`) until wrapped, and pause the
  workers on it like decoded bytes.
- **Big-texture load times are bimodal.** `asset_stress --models 200 --texture 1024`: each
  level loads in ~160 ms or ~280 ms, about 40% of levels slow, whatever `upload_ms` is (9/24
  at 2 ms, 11/24 at 0.5 ms). It is worker-side (the frame thread is ~0.4 ms a frame there).
  Suspects: JobPool scheduling, CPU frequency, VMA block creation on the workers, host image
  copy contention. Until then, judge big-texture timings over many runs (`./check perf --runs 10`).

## Verify on macOS (deferred)

- **Nothing on `feat/asset-system` has been compiled for Metal.** By reading, every
  Vulkan-only piece is guarded (`GAMEENGINE_METAL` around `gpu::ResourceAllocator` in
  `context.*`, `handle.cpp`, `asset_stress`; VMA and `resource_allocator.cpp` only in the
  recipe's Vulkan branch; `gpu::prepare*` / `workerUploads()` return "not available" on
  Metal; our sokol changes are inside its Vulkan paths). Run `./check gpu` on the MacBook and
  fix whatever it finds, before or as the first step of the Metal worker uploads
  ([async-gpu-upload.md](async-gpu-upload.md), step 7).
