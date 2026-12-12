# Cooked textures

*2026-12-06, on `feat/cooked-textures`. Roadmap item 5's texture half. What has landed: the
cooker writes KTX2 files (bc7enc_rdo, BC7/BC5/BC4/RGBA8, full mips, source metadata), headless
(`./run cooker --cook <dir>`) and from its window (preview, PSNR, Cook / Cook all), with
`cooker_test` in `./check`. Everything below is what's still needed before a game loads cooked
textures. Ordered roughly by dependency.*

## 1. The engine reads cooked files

*Planned in detail, with sections 2 and 3, in [cooked-textures-engine.md](cooked-textures-engine.md).
Test textures: `python3 tools/fetch_test_assets.py` (into the gitignored `test_assets/`).*

- **KTX2 loader** in `src/engine/assets/loaders/` (next to `image.hpp`), built on
  `assets/ktx2.hpp`. It validates the header, DFD and level index (reject what the writer
  wouldn't write), then hands the levels to `PixelData` as is: no decode. Register it with
  `registerDefaultLoaders` for `.ktx2`. It will need the level order flipped, since files
  store the smallest level first and `PixelData` lists level 0 first.
- **The format has to be sampleable.** Check `sg_query_pixelformat(format).sample` at load
  time. BC7 is fine on desktop GPUs and Apple Silicon. Without it, fall back to the source
  image, or decode on the CPU (bc7decomp would move into the engine, MIT). Decide which.
- **Tests:** add a case to `asset_test` that reads a file the cooker wrote. That means a small
  checked-in `.ktx2` fixture, because the engine can't depend on the cooker. Also run the
  render_test golden with cooked textures: the PSNR should be close, not identical.
- **Upload path:** `prepareUpload` on the workers has to handle block-compressed formats
  (row pitch is in blocks). Verify host image copy with BC7 under validation.

## 2. The lookup: source path -> cooked file

- When asked for `res/wood.png` as sRGB, the engine looks for
  `<cooked root>/res/wood.png@srgb.ktx2` first and falls back to the source. Where the cooked
  root comes from: a config value or a CLI flag, `.cooked` by default.
- **glTF materials** name images by URI and know the colour space (base colour is sRGB,
  normal and metal/rough are linear). The glTF loader has to route each image through the
  lookup with the right space. The colour space is already in the file name.
- **Normal maps** want BC5 (RG, Z rebuilt in the shader); metal/rough/AO could pack into
  BC7 linear or BC4. Choosing a format per usage means the lookup or a sidecar must say what
  each texture is. Shaders need the BC5 normal path (`z = sqrt(1 - x² - y²)`).
- **Dev mode:** if the source is newer than the cooked file, either use the source (and warn),
  or cook on demand. Needs the staleness check (3).

## 3. Staleness and incremental cooks

- Every cooked file records its source size, mtime and FNV-1a hash, the cook settings, the
  encoder and version, and `kCookVersion`. Nothing reads them yet. To check staleness, read
  the KVD only: cheap, no decode.
  - Matching mtime and size: skip.
  - Different mtime but matching hash: skip, and touch.
  - Any setting, encoder version or cook version differs: re-cook.
- `--cook` and Cook all then skip up-to-date files and report "n up to date".

  *Done 2026-12-12 in the packager, not the cooker* (libs/cook `planCook`; project-config.md
  step 7): it reads only the KVD, compares settings, encoder and cook version, then the
  engine's `checkSource`. A touched-but-same source is skipped but not re-recorded, so it is
  hashed again on each plan. `--prune` and the browser's per-file state are still to do.
- Delete cooked files whose source is gone (`--prune`).
- The browser shows cooked / stale / failed per file.

## 4. Per-texture settings

*Decided and done 2026-12-12 (project-config.md step 7), differently:* no sidecars. The
project file's `cook.textures.rules` (globs over asset names, in order) give each texture its
settings; the packager's incremental cook records them in the cooked file and re-cooks on a
change. What's below is the earlier thinking.

- One global `CookSettings` today. Real assets need per-texture choices: format, quality,
  colour space, max size, mips on/off.
- Options: a sidecar per source (`wood.png.cook`, a few `key = value` lines), or one
  per-directory file with globs. A sidecar diffs well and moves with the file. Decide.
- The settings panel edits the selected texture's sidecar. The sidecar's hash goes into the
  staleness key.
- Defaults by name or usage (`*_n.png` -> BC5 linear) are tempting but brittle. Prefer the
  glTF usage (2) where there is one.

## 5. Smaller files on disk

- A cooked texture is bigger than its PNG/JPEG (0.1 MB of test sources became 0.7 MB): it is
  sized for the GPU.
- **Zstd supercompression** (KTX2 `supercompressionScheme = 2`, per level). Needs a zstd
  external: BSD, check `licensing.md`. The reader decompresses on the decode worker.
- **bc7enc_rdo's RDO mode** trades a little quality for blocks that compress much better
  under Zstd. Expose it as a quality option and measure size against PSNR.

## 6. More sources and formats

- **Images embedded in `.glb`** (buffer views) and data URIs: cook them under
  `<model>.glb#image<N>@<space>.ktx2`, or similar.
- **HDR sources** (`.hdr`/`.exr` for the skybox and IBL): BC6H. bc7enc_rdo has no BC6H; look
  at Compressonator or NVTT.
- **Cubemaps and arrays:** KTX2 supports faces and layers (`face_count = 6`). The writer only
  does 2D, one layer.
- **Mip filtering:** the chain is the engine's box filter (in linear light for sRGB). A better
  downsampler (Kaiser/Lanczos) and alpha-coverage-preserving mips for cut-out foliage would
  help. Remember to bump `kCookVersion`.
- **Max size / downscale** per platform target.

## 7. More encoders

- An encoder is one row in `cook/encoder.cpp`. Candidates, with their licenses checked first:
  - ISPC Texture Compressor (BC7/BC6H, fast; MIT; needs the ispc compiler at build time).
  - Compressonator (MIT).
  - NVTT 3 (closed binary; probably not).
  - bc7e.ispc from the same repo (Apache-2.0).
- Add a quality/speed table to the cooker docs from `cooker_test`-style measurements on real
  textures, not the synthetic one.

## 8. Packing and streaming (the rest of item 5)

- A pack step: cook anything stale, then write the cooked files into pack files with an index
  (path -> offset, size). The asset library already reads `p.pack#N` sub-assets.

  *Done 2026-12-12* (project-config.md step 8), as a mode rather than sub-assets:
  `assets.mode: packed` reads every name from the packs. Mip streaming is still to do.
- **Mip streaming:** levels are stored smallest first so the small mips are one short read
  from the front. Load the tail first, then stream the bigger levels on demand within the
  texture budget.

## 9. The cooker window, later

- A difference view (|source − cooked| amplified) and a per-channel view (R, G, B, A
  separately, so BC5/BC4 and alpha are readable).
- Show the PSNR per mip, not just level 0.
- Cooking the selection and Cook all can't run together today. Allow a single cook alongside
  Cook all, or queue them.
- Show engine `RLOG` lines in the log panel: rlog needs a sink hook.
- Remember the last folder and output folder between runs: an ini file, or ImGui's.
