# GPU uploads off the frame thread

*Draft, 2026-12-03. Not started.*

Take uploads (and GPU frees) out of `AssetLibrary::update()`, so streaming a level costs the
frame thread microseconds instead of its 2 ms upload budget.

## Why

sokol_gfx is single-threaded, so today every `sg_make_*` / `sg_destroy_*` for an asset runs in
`update()` on the frame thread: `vkCreateImage`, `vkAllocateMemory`, a `memcpy` into the
staging ring, recording the copy; and on eviction ~50 µs per `vkFreeMemory` at commit (why
eviction is capped at 64 assets a frame). Decoding is already on workers. While streaming,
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

## Steps

0. **Measure first.** Split today's `update()` upload time into create + allocate, staging
   `memcpy`, recording, and sokol bookkeeping (perf on `asset_stress`, both benchmarks), and
   eviction's free cost. If allocation dominates, sub-allocation (roadmap item 5) is the
   bigger lever and pairs naturally with this: once the engine creates the objects, it owns
   the allocator.
1. **Our sokol (`external/sokol`, branch `gameengine/vk-interop`), sokol_gfx.h:** `sg_image_desc.vk_image` + `sg_buffer_desc.vk_buffer` injection (the
   Vulkan backend has `// FIXME: injected images`; GL/Metal/D3D11/WebGPU already inject). An
   injected resource starts in its read access state (not `_SG_VK_ACCESS_NONE`, or the first
   barrier transitions from UNDEFINED and discards the pixels) and is never put on sokol's
   delete queue. Additive: ElectronCloud is unaffected. Could also be offered to upstream
   `floooh/sokol`, so we'd stop carrying it ourselves.
2. **Our sokol, sokol_app.h:** enable `hostImageCopy` (Vulkan 1.4 feature, or the EXT on 1.3
   drivers) when present; report it through `sg_vk_query_device_info` along with the BAR
   memory type.
3. **`src/gpu/`:** a Vulkan `NativeUpload` (name TBD): create image with
   `HOST_TRANSFER` usage, check `VkHostImageCopyDevicePerformanceQuery::optimalDeviceAccess`
   per format (fallback if false), `vkTransitionImageLayoutEXT`, `vkCopyMemoryToImageEXT` per
   mip, transition to `SHADER_READ_ONLY_OPTIMAL`; buffers from the BAR type. Plus the
   retire list. Dedicated allocations to start.
4. **`src/assets/`:** the prepare + wrap uploader kind, the wrap cap, the retire hand-off;
   switch Texture and StandardMesh over.
5. **Verify:**
   - `./check gpu` with the validation layer's synchronization validation on.
   - `render_test` pixel-identical.
   - An `asset_stress` churn mode: evict and reload while drawing, to catch premature frees.
   - `./check perf`. Targets: `update_p99` while streaming under 0.3 ms, load time no worse,
     idle unchanged.
6. **Metal (later):** sokol already injects `mtl_textures` / `mtl_buffers`. `MTLDevice` is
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
- **Still one allocation per resource** until sub-allocation lands. Linux NVIDIA has no
  practical allocation-count limit, but Windows drivers cap it at 4,096.

## Open decisions

- Prepare on JobPool workers (recommended) vs. a dedicated upload thread.
- Offer the injection change to upstream `floooh/sokol` too, or keep it only on our branch?
- Bring in sub-allocation (VMA or our own) in this work, or after.

## Not doing yet

- Transfer-queue uploads: only if step 0 or 5 shows host copies are too slow.
- Moving sokol's own `sg_make_*` off the frame thread (making sokol thread-safe): too big a
  change to carry on our sokol branch.
