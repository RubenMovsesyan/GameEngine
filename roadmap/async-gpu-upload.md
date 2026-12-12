# GPU uploads off the frame thread

*2026-12-03: steps 0-6 done on Vulkan: the decode workers write textures and meshes into GPU memory, the frame thread only wraps them, and `./check gpu` churns assets under validation. **TODO: Metal (step 7)**, to be done on the MacBook.*

Take uploads (and GPU frees) out of `AssetLibrary::update()`, so streaming a level costs the
frame thread microseconds instead of its 2 ms upload budget.

## Why

sokol_gfx is single-threaded, so today every `sg_make_*` / `sg_destroy_*` for an asset runs in
`update()` on the frame thread: `vkCreateImage`, `vkAllocateMemory`, a `memcpy` into the
staging ring, recording the copy; and on eviction a `vkDestroy*` + `vkFreeMemory` per object
when sokol recycles the frame slot (why eviction is capped at 64 assets a frame). Decoding is already on workers. While streaming,
`update()` runs at its budget (median ~2 ms, p99 ~2.4 ms in `asset_stress`, 1,000 models).

## What the hardware offers (this desktop: RTX 4080 SUPER, Vulkan 1.4)

- `VK_EXT_host_image_copy` (core in 1.4): the CPU writes pixels into an optimal-tiling image
  from any thread. No command buffer, queue, staging buffer or cross-queue sync.
- Resizable BAR: one memory type is device-local and host-visible over all 16 GB, so vertex and
  index buffers can be `memcpy`'d into from any thread. No GPU copy at all.
- Five transfer-only queue families (copy engines). The classic route; not needed for the
  first version (see "Not doing yet").
- Vulkan's create/allocate/host-copy calls are externally synchronized only on the object
  they touch, so the JobPool workers can do all of it right after decoding.
- Mips are already built on the CPU at decode time (`loaders/image.cpp`), so nothing needs
  the graphics queue's blits.

## Design

```
worker (JobPool)                                    frame thread, update()
────────────────────────────────────────────        ──────────────────────────────────────
decode file
prepare: vkCreateImage(HOST_TRANSFER) + memory
         host-copy every mip, layout -> SHADER_READ
         (buffers: BAR memory, memcpy)       ─────► wrap: sg_make_image({.vk_image ...})
                                                          + sg_make_view            (µs)
...                                                 evict: sg_destroy_* (pool slot only)
destroy native objects once the GPU is      ◄─────  hand the native objects back with
past every frame that could use them                 the frame number they were last used in
```

- A third kind of uploader in the library, next to today's: **prepare** (any thread, native
  GPU API, no `sg_*`) + **wrap** (frame thread, `sg_*`, cheap). Built-in Texture and
  StandardMesh use it; custom uploaders keep the frame-thread path unchanged.
- Prepare runs in the decode job: no new thread. Backpressure (`decoded_budget`) then counts
  prepared-but-unwrapped bytes.
- Wrap gets its own small per-frame cap (a count); `upload_ms` / `upload_bytes` keep applying
  to frame-thread uploaders.
- Frees: sokol doesn't own injected objects, so `sg_destroy_*` only releases the pool slot.
  The native image/buffer/memory go to a retire list tagged with the frame they left; a worker
  job (or the library thread on OwnThread) destroys them once that frame is
  `SG_NUM_INFLIGHT_FRAMES` (2) + 1 commits behind. The frame thread publishes its commit count.
- Per asset fallback to today's path when the extension, the format's
  `HOST_IMAGE_TRANSFER` feature, or a large-BAR memory type is missing (non-ReBAR systems have
  256 MB of it; budget against that).

## Step 0: where the time goes (measured 2026-12-03)

Temporary timers around each Vulkan step in sokol (reverted afterwards), `asset_stress` with
vsync off, two levels loaded and released, median of 3 interleaved runs. "Upload" is the
library's own measured uploader time in `update()`.

| | 1,000 models, 256² textures | 200 models, 1024² textures |
|---|---|---|
| uploads (GPU images / buffers) | 6,000 (2,020 / 4,007) | 1,200 (420 / 807) |
| upload time in `update()` | 450 ms | 505 ms |
| `vkAllocateMemory` | **338 ms (75%)**: 60 µs per image, 54 µs per buffer | 186 ms (37%): 250 µs per image, 100 µs per buffer |
| `memcpy` into the staging ring | 59 ms (13%) | **284 ms (56%)** |
| rest of sokol (create, bind, record, views) | 13 ms (3%) | 15 ms (3%) |
| engine (uploader code, install) | 38 ms (9%) | 20 ms (4%) |
| GPU frees (`vkDestroy*` + `vkFreeMemory`) | 309 ms, 13,926 objects, 22 µs each | 76 ms, 2,688 objects, 28 µs each |
| fence wait at frame start | 9 ms | 9 ms |

- **Two costs dominate, and they depend on the asset.** For many small assets it is memory
  allocation: one `vkAllocateMemory` per image and per buffer. For big textures it is the
  `memcpy` into staging. Creating the Vulkan objects and recording the copies costs almost
  nothing.
- **Frees cost as much as the uploads for small assets,** and they are not counted in
  `update()`. They run at the start of a frame, when sokol recycles a frame slot, so they land
  wherever that frame's first sokol call happens. That makes release frames expensive.
- **No upload took sokol's blocking path.** Everything fit in the per-frame staging ring.
- **What this means for the plan:** a sub-allocator alone would remove most of the
  small-asset cost (allocation and frees), even on the frame thread. Moving work to the
  workers is what removes the big-texture `memcpy`. Both need the engine to create the Vulkan
  objects itself, so injection comes first and the allocator follows straight after.

## Step 3: VMA on the frame thread (measured 2026-12-03)

One binary, `GAMEENGINE_VMA=0` vs `=1` alternating, 5 runs each, `tools/perf_compare.py`:

| | 1,000 models, 256² | 200 models, 1024² |
|---|---|---|
| level load | 307 → 120 ms (−61%) | 371 → 329 ms (−11%) |
| release frames, p99 | 2.05 → 0.89 ms | 2.49 → 1.34 ms |
| present, p99 | 1.81 → 0.99 ms | 2.31 → 1.48 ms |
| `update()`, p99 | 2.47 → 2.70 ms (same) | 4.19 → 4.43 ms (same) |
| loading frames, median | 2.77 → 3.04 ms | 3.30 → 3.37 ms |
| loading frames, p99 | 4.06 → 6.02 ms | 6.72 → 6.91 ms |

- 3,006 resources in 10 blocks (528 MB reserved, 483 MB used) instead of 3,006 allocations.
  Render output pixel-identical; validation with synchronization checks clean.
- **Blocks are 64 MB, not VMA's default 256 MB.** A new block is one `vkAllocateMemory` at
  ~10 µs per MB: 256 MB blocks cost 1.6–4.7 ms in the frame that needed one and made
  `update()` p99 22–30% worse. At 64 MB it is ~0.9 ms (worst 2.4 ms).
- **Loading frames are heavier.** The same 2 ms upload budget now buys about three times the
  resources, so there is more copy work per frame, and a new block lands in a loading frame.
  Loading takes a third as many frames, so its p99 is now the level's first frame, where the
  1,000 requests are made, which was already the worst frame before. Excluding those frames,
  loading-frame p99 is ~5 ms vs ~4 ms. Step 4 moves block creation and the copies off the frame
  thread; until then, `upload_ms` trades loading speed for smoother loading frames.
- The big-texture case barely moved on load time: its cost is the staging `memcpy` (step 0),
  which only step 4 removes.

## Steps 2, 4, 5: worker uploads (measured 2026-12-03)

`GAMEENGINE_WORKER_UPLOADS=0` vs `=1` (both with VMA), same binary, 5 interleaved runs:

| | 1,000 models, 256² | 200 models, 1024² |
|---|---|---|
| level load | 140 → 74 ms (−47%) | 352 → 185 ms (−47%) |
| `update()`, p99 | 2.81 → 2.34 ms (same) | 4.71 → 0.53 ms (−89%) |
| loading frames, median | 3.34 → 3.59 ms (same) | 3.26 → 0.38 ms (−88%) |
| loading frames, p99 | 6.73 → 6.47 ms | 7.17 → 3.51 ms |
| present, p99 | 1.00 → 1.87 ms (flagged worse, see below) | 1.51 → 2.70 ms (same) |

- **How it differs from the design above:** no third uploader kind in the library. The decoded
  types carry the prepared memory instead (`PixelData::prepared`, `MeshData::prepared_*`). The
  decoders call `prepareUpload()`, and the existing uploaders wrap whatever is prepared and
  upload the rest. Custom uploaders are unaffected. `byteSize()` counts only the CPU bytes still
  waiting, so `upload_bytes` and `decoded_budget` see a prepared asset as almost free. GPU frees
  still go through sokol's deferred queue on the frame thread (`sg_vk_defer_release`). With VMA
  they are cheap, so there is no worker-side retire list.
- **Big textures: done.** The frame thread no longer touches pixels, and `update()` p99 is half a
  millisecond.
- **Many small assets: the budget is now the dial.** A wrap costs ~10 µs (sokol ids plus
  library bookkeeping), and `update()` keeps wrapping until `upload_ms` (2 ms) runs out. With
  `upload_ms = 0.3`, worker uploads load the 1,000 models in 86 ms (`update()` median 0.17 ms);
  the old path takes 334 ms at that budget.
- **Default budget: 0.5 ms with worker uploads, 2 ms without** (`LibraryConfig::upload_ms` unset;
  `gpu::workerUploads()`). A sweep over 0.3 / 0.5 / 1 / 2 ms put the knee at 0.5. Measured
  against 2 ms (5 interleaved runs), 1,000 small models: load 71 → 76 ms (same), loading-frame
  median 3.10 → 1.53 ms, `update()` p99 2.29 → 1.01 ms. At 0.3 ms, load rose to ~92 ms.
  Big-texture load times don't depend on the budget but are bimodal, ~160 or ~280 ms per
  level (9/24 slow levels at 2 ms, 11/24 at 0.5 ms). That is worker-side noise that was
  already there, so judge it over many runs.
- **The present p99 regression is a workload mix, not a cost.** With the whole scene drawn at
  rest (a 200-frame hold, measured and removed), `present` is 0.77 ms median and ~1.1 ms p90 in
  both modes. Loading now takes fewer frames, so more of the sampled frames draw nearly every
  model.
- Correctness: `render_test` is pixel-identical (its models use external textures and meshes,
  so it exercises both paths). Sync validation is clean in both threading modes. `./check gpu`
  passes.

## Steps

0. **Measure.** Done; see above.
1. **Done.** **Our sokol (`external/sokol`, branch `gameengine/vk-interop`), sokol_gfx.h:**
   `sg_image_desc.vk_image` + `sg_buffer_desc.vk_buffer` injection (the Vulkan backend has
   `// FIXME: injected images`; GL/Metal/D3D11/WebGPU already inject). An injected resource
   starts in its read access state (not `_SG_VK_ACCESS_NONE`, or the first barrier transitions
   from UNDEFINED and discards the pixels) and is never put on sokol's delete queue. Additive:
   ElectronCloud is unaffected. Could also be offered to upstream `floooh/sokol`, so we'd stop
   carrying it ourselves.
2. **Done (with step 4).** **Our sokol, sokol_app.h:** enable `hostImageCopy` (Vulkan 1.4 feature, or the EXT on 1.3
   drivers) when present; report it through `sg_vk_query_device_info` along with the BAR
   memory type.
3. **Done: `gpu::ResourceAllocator` (src/engine/docs/gpu/resource_allocator.html).** **Engine-owned resources with a sub-allocator, still on the frame thread.** `src/engine/gpu/`
   creates asset images and buffers itself, from a sub-allocator (VMA, as a new `external/`
   submodule, or our own), and hands them to sokol by injection. Same thread as today, so
   there is no new threading risk. The step-0 numbers suggest this alone removes most of the
   small-asset upload cost and most of the free cost. Measure it before going on.
4. **Done (`gpu::prepareImage` / `prepareBuffer`).** **`src/engine/gpu/` on the workers:** create images with `HOST_TRANSFER` usage, check
   `VkHostImageCopyDevicePerformanceQuery::optimalDeviceAccess` per format (fallback if false),
   `vkTransitionImageLayoutEXT`, `vkCopyMemoryToImageEXT` per mip, transition to
   `SHADER_READ_ONLY_OPTIMAL`; buffers from the BAR memory type. Plus the retire list. VMA's
   allocator is thread-safe.
5. **Done, more simply (see above).** **`src/engine/assets/`:** the prepare + wrap uploader kind, the wrap cap, the retire hand-off;
   switch Texture and StandardMesh over.
6. **Verify:**
   - `./check gpu` with the validation layer's synchronization validation on.
   - `render_test` pixel-identical.
   - An `asset_stress` churn mode: evict and reload while drawing, to catch premature frees.
     **Done:** `asset_stress --churn N`. Every frame it releases a random 1/16 of the models and
     reloads each 1-8 frames later; `./check gpu` runs 300 frames of it in both threading modes
     under the validation layer with sync checks and fails on any message. About 19,000
     evictions and reloads per run come out clean. A planted early free (VMA memory released
     at `sg_destroy_*` instead of through `sg_vk_defer_release`) fails it with
     `VUID-vkDestroyBuffer-buffer-00922`.
   - `./check perf`. Targets: `update_p99` while streaming under 0.3 ms, release frames no
     longer paying for frees, load time no worse, idle unchanged.
7. **TODO -- Metal, on the MacBook.** Until then the Metal build keeps every upload on the frame
   thread (`gpu::prepare*` return empty, `upload_ms` stays 2 ms) and has no ResourceAllocator.
   Plan: sokol already injects `mtl_textures` / `mtl_buffers`. `MTLDevice` is
   thread-safe, and Apple Silicon textures in shared storage take `replaceRegion` from any
   thread; frees wait on the frame count the same way.

## Risks and gotchas

- **Images:**
  - **Wrong initial access state on an injected image:** silent garbage. Covered by
    `render_test` and sync validation.
  - **`HOST_TRANSFER` usage can cost compression on some GPUs.** Hence the per-format
    `optimalDeviceAccess` check.
  - **Host copies swizzle on the CPU.** Measure worker time per MB against today. If it loses
    badly, a transfer queue is the next step.
- **Buffers:** BAR memory is write-combined. Write it sequentially and never read it back.
- **Frees:** a free that comes too early is a use-after-free on the GPU. TSan can't run with
  the NVIDIA driver, so lean on sync validation and the churn stress.
- **Sub-allocation changes how memory is freed.** A freed block goes back to the allocator
  rather than the driver. The rule stays the same: no reuse until the GPU is past every frame
  that used it. Windows drivers also cap the allocation count at 4,096, so sub-allocation is
  required there anyway.

## Open decisions

- Prepare on JobPool workers (recommended) vs. a dedicated upload thread.
- Offer the injection change to upstream `floooh/sokol` too, or keep it only on our branch?
- Sub-allocator: VMA (proven, thread-safe, one more submodule) or our own (simpler needs:
  immutable resources freed whole). Step 3 needs one either way.

## Not doing yet

- Transfer-queue uploads: only if step 0 or 5 shows host copies are too slow.
- Moving sokol's own `sg_make_*` off the frame thread (making sokol thread-safe): too big a
  change to carry on our sokol branch.
