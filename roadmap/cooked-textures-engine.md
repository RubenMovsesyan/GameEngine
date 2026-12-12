# Cooked textures in the asset library

*2026-12-11, on `feat/cooked-textures`. The plan for sections 1–3 of
[cooked-textures.md](cooked-textures.md): the engine reads the cooker's KTX2 files, finds them
from a source path, and knows when one is stale. Zstd, per-texture settings, embedded glTF
images and packing come later and are left out here.*

> **Reordered behind [project-config.md](project-config.md)** (2026-12-11). The lookup is
> driven by `assets.mode` / `assets.cooked` from `project.yaml` rather than by
> `registerDefaultLoaders` options, only runs in the `cooked` profile, and asset names become
> project-relative (`source_root` = `assets.source`). Steps 1–2 (reader, `.ktx2` decoder) are
> unchanged; step 4's config surface is replaced.

## Test assets

`python3 tools/fetch_test_assets.py` downloads a fixed set from Poly Haven (CC0) into
`test_assets/` (gitignored, about 150 MB):

- 42 textures: 9 materials at 2k JPEG, 2 at 4k JPEG, 3 at 1k PNG (PNG decodes slowest). Each
  material has a colour map (`_diff`, sRGB) and two data maps (`_nor_gl`, `_arm`, linear).
- Two glTF models with external textures, for the glTF path: `marble_bust_01` and
  `grass_medium_01` (alpha-tested leaves).

A first cook, everything as BC7 sRGB at Normal quality on all cores:

- 151 MB of sources became 285 MB cooked, in 14.3 s (190 s of CPU).
- One 4k texture takes about 11 s on one thread.

**So the engine can't cook on demand while loading.** A stale or missing cooked file falls
back to the source, and recooking stays the cooker's job.

## The decisions

1. **The game keeps asking for the source path.** `load<Texture>("res/wood.png")` stays as it
   is. Inside the image decoder, a lookup swaps in `<cooked root>/res/wood.png@srgb.ktx2` when
   that file exists and is fresh.
   - The slot stays keyed by the source path, so handles, glTF image sharing, scopes and
     eviction don't change. AssetLibrary's core isn't touched.
   - Turning cooking on or off needs no change to game code.
   - Loading a `.ktx2` path directly also works, through its own decoder. Tests and the
     benchmark use that.
2. **No copy, no reordering.** The decoder reads the whole file. `PixelData::bytes` becomes
   the file buffer and `levels` hold offsets into it, largest level first; `PixelData` allows
   any offsets. `prepareUpload` then writes from that buffer straight to the GPU. The roughly
   200 bytes of header that come along don't matter.
3. **The file format lives in the engine; the cooker uses it.** This follows the dependency
   rule. These move from the cooker into the engine:
   - the cooked file's name (`cookedPath`),
   - the metadata key names,
   - the staleness check.

   The cooker then calls the engine's versions. Writer and reader can't drift, and
   `cooker_test` proves it with a round trip.
4. **What "fresh" means at load time:**
   - The cooked file's recorded source size and mtime match the source: fresh.
   - The mtime differs but the FNV-1a hash matches: still fresh. Checking that means reading
     the source, but not decoding it.
   - The source is missing: trust the cooked file. A shipped game has no sources.

   The engine doesn't check cook settings or the cooker's `kCookVersion`: it takes any valid
   file in the right colour space. Settings-based recooking is the cooker's job (roadmap
   section 3).
5. **Unsupported formats fall back to the source.**
   - Registration runs on the frame thread. It asks `sg_query_pixelformat` once per KTX2
     format and hands the set of sampleable formats to the decoder. Workers can't call `sg_*`.
   - A cooked file in a format the GPU can't sample is skipped, and the source is used
     instead.
   - Decoding BC7 on the CPU (moving bc7decomp into the engine, MIT) waits until a real
     target needs it.
6. **Hot reload watches both files.**
   - Edit the source: the cooked file goes stale, the source loads, and a warning is logged
     once per file.
   - Recook it: the cooked file's rename changes its mtime, so the texture reloads as cooked.

## Steps

Each step builds, passes `./check gpu`, and is one commit.

### 1. The KTX2 reader (`assets/ktx2.cpp`)

- `Result<Ktx2View> parse(std::span<const u8>)` checks everything the writer guarantees, and
  rejects the rest with a message:
  - identifier;
  - a format from `kFormats`;
  - 2D only: depth 0, layers 0, faces 1;
  - `levels` between 1 and `SG_MAX_MIPMAPS`;
  - supercompression None;
  - every level's offset and length in bounds;
  - each length equals `levelByteSize`, and equals the uncompressed length;
  - DFD and KVD ranges in bounds.
- `Ktx2View` holds the format, the size, and each level's `(offset, size)`, largest level
  first, plus the metadata pairs.
- Never throws and never reads out of bounds: ASan runs it on truncated and corrupted input.
- Remove the "definitions only, no reader yet" note in `ktx2.hpp`, and add a "Reading" section
  to `docs/assets/ktx2.html`.
- **Tests:**
  - `cooker_test`: write every format (RGBA8, SRGB8A8, BC4, BC5, BC7 in both colour spaces,
    at 256² and 70×45), parse it with the engine, and compare the bytes level by level.
  - `asset_test`: negative cases, built by corrupting a valid file in memory. These cover
    truncation at every section boundary, a bad identifier, an unknown vkFormat, a level
    length off by one, an offset past the end, and Zstd. Each must come back as an error,
    never a crash.

*Done 2026-12-11.* `assets::ktx2::parse` and `View` (`assets/ktx2.cpp`), as planned. The
tests: `cooker_test` reads every format back at both sizes (`testKtx2Read`); `asset_test`
cuts the BC7 fixture at every length and breaks 21 fields, one at a time.

### 2. A `.ktx2` decoder and its upload

- `decodeKtx2File(DecodeContext&)` in `loaders/image.cpp`: parse, then build `PixelData` with
  no copy (decision 2), then `prepared()`. Register it for `.ktx2` in `registerDefaultLoaders`.
- **The upload path needs checking, not new code.**
  - `imageDesc` already passes each level's range.
  - Host image copy checks every level against `sg_query_surface_pitch`, which knows block
    formats.
  - Odd mip sizes (70×45 → 35×22 → …, block-padded) are what to watch for.
- **Fixtures:** a few KB, in a tracked `templates/sandboxes/asset_test/fixtures/` (separate
  from the ignored `test_assets/`, so `./check` works on a fresh clone): a 70×45 file in BC7
  sRGB, BC5 and RGBA8, written once by the cooker. The engine can't run the cooker, so the
  fixtures are checked in. `cooker_test` rewrites them from the same pixels and fails if the
  bytes differ, so a writer change can't leave the fixtures behind unnoticed.
- **`./check gpu`:** a sandbox run loads the fixtures under the validation layer three ways:
  worker uploads, `GAMEENGINE_WORKER_UPLOADS=0`, and `GAMEENGINE_VMA=0`.

*Done 2026-12-11.*
- `decodeKtx2` / `decodeKtx2File` (`loaders/image.cpp`), registered for `.ktx2`.
- The upload path needed one change: a texture's GPU size is now `PixelData::levelBytes()`,
  the levels alone, so a cooked file's header isn't counted against the memory budget.
- Fixtures: `templates/sandboxes/asset_test/fixtures/` (BC7 sRGB, BC5, RGBA8 sRGB; 70x45, 27 KB
  in all). `cooker_test --fixtures <dir>` compares, `--update-fixtures <dir>` writes; `./check`
  passes the directory, so no node reads another's files by a path it knows.
- The GPU run is a new sandbox, `texture_test`: it loads the fixtures, uploads them and draws
  each full size and minified (every mip sampled) through ImGui, under the validation layer on
  the three upload paths, plus an ASan run. Step 5's benchmark can grow out of it.

### 3. Shared naming and staleness (`assets/cooked.hpp`)

- `cookedPath(source_root, cooked_root, source, ColorSpace)`.
- The `gameengine.source.*` key names.
- `Freshness checkSource(const Ktx2View&, const std::filesystem::path& source)`, returning
  Fresh, Stale (with the reason) or NoSource.
- The cooker drops its own copies and uses these. The cooked files don't change, and
  `cooker_test` shows that.

*Done 2026-12-11.* `assets/cooked.hpp`: the key names, `fnv1a64`/`hex64`, `sourceMetadata`
(libs/cook writes through it) and `checkSource`. Naming was already step 4 of
project-config.md (`AssetNames::cooked`), so there's no `cookedPath` here.

### 4. The lookup in the image decoder

- `registerDefaultLoaders(library, {.cooked = {...}})` takes a new
  `CookedTextures{source_root, cooked_root, enabled}`. With no options it behaves as today.
- `decodeImageFile` goes through these steps:
  1. Work out where the source sits relative to `source_root`. If it is outside the root, use
     the source.
  2. Look for the cooked file.
  3. If the cooked file is present, sampleable and fresh, decode it as KTX2.
  4. Otherwise decode the source.
  5. Watch both files either way, so hot reload sees a recook.
- The colour space comes from the label, as it does today. glTF images load through
  `context.load<Texture>` with the right label, so their external images get the lookup for
  free.
- Log the path taken at LL_DEBUG. Log one warning per stale file. Keep a hit/stale/missing
  tally for the benchmark to report.
- **A/B switch:**
  - `GAMEENGINE_COOKED=0` turns the lookup off without rebuilding.
  - `model_test` and `asset_stress` take `--cooked <dir>`.

*Done 2026-12-11*, with the project file in place of the options and switches:
- `assets.mode: source | cooked` (`AssetMode`, in `LibraryConfig`, fixed at construction)
  replaces `CookedTextures{enabled}`; `registerDefaultLoaders(library)` builds a
  `CookedLookup` from `library.names()` when the mode is cooked. The root and layout come from
  `assets.source` / `assets.cooked`.
- No `GAMEENGINE_COOKED` or `--cooked <dir>`: `--set assets.mode=cooked` and
  `--set assets.cooked.dir=<dir>` do both on any program that reads the project.
- Tallies: `loaders::cookedStats()` (cooked, missing, stale, unusable).
- Tests: asset_test's `cooked lookup` (each case, headless); `./check gpu` cooks the game
  template and runs it with `--profile cooked` under validation, and checks the debug line.

### 5. Measure: `templates/sandboxes/texture_load`

- Loads every texture under a directory (default `test_assets/textures`) into one Scope,
  first with the lookup off and then with it on. Each run gets its own library and repeats
  the load, so the files are in the page cache both times.
- **Reports** from both runs:
  - wall time until everything is Ready,
  - decode-worker CPU time,
  - bytes read,
  - resident GPU bytes,
  - time in `update()`.

  `--json` writes them for `./check perf`.
- Colour space comes from the name: `_diff` is sRGB, anything else is linear. That's good
  enough for a benchmark, and the per-texture settings (roadmap section 4) replace it later.
  Until then, cook the set both ways (`--color srgb`, then `--color linear`), and the lookup
  picks the file that matches.
- **What to expect, so a surprise stands out:**
  - The decode time per texture should drop from tens to hundreds of ms (JPEG/PNG decode plus
    the box-filter mips) to the time a file read takes.
  - GPU memory should fall about 4×, from 4 bytes a pixel to 1 for BC7, with BC4 at 0.5.
  - The memory budget counts `Texture::byteSize`, so 4× as many textures fit in it.
- **`render_test`:** run once with cooked textures. Expect a PSNR close to the golden, not
  bit-exact. It's a report, not a new golden.

*Done 2026-12-11.* Measured on the desktop, 42 textures (1k-4k JPEG/PNG), cooked BC7 at
fast quality, page cache warm:

| mode   | wall   | CPU     | in update() | read   | GPU     |
|--------|--------|---------|-------------|--------|---------|
| source | 333 ms | 2479 ms | 50 ms       | 151 MB | 1141 MB |
| cooked |  85 ms |  631 ms |  6 ms       | 285 MB |  285 MB |

3.9x faster, 4x less GPU memory, as expected; cooked reads more (BC7 is bigger on disk than
JPEG; Zstd is the answer to that). Not done: wiring texture_load into `./check perf` (it needs
`test_assets/`, which a fresh clone lacks), and the render_test run with cooked textures (its
models are generated into a temporary directory the cooker never sees; texture_test and the
game template cover the cooked GPU path instead).

### 6. Docs and roadmap

- `docs/assets/asset_library.html`: a "Cooked textures" section covering the lookup,
  freshness, the A/B switch and hot reload.
- `docs/assets/ktx2.html`: the reader.
- The cooker docs: naming now comes from the engine.
- `cooked-textures.md`: tick off sections 1–3 as they land, and put the benchmark's numbers
  in.

## Left for later (from cooked-textures.md)

- **Normal maps and BC5.** `scene::Material` has no normal texture yet: only base colour and
  metallic-roughness. BC5 and the shader's Z rebuild come with normal mapping.
- **Images embedded in a `.glb`** (`publishJob`) skip the lookup until they get cooked names
  (section 6).
- **A cooked-only mode for shipping** (fail instead of falling back) comes with packing
  (section 8).
- **Reading only the header and KVD** for a cheap staleness probe. Step 4 reads the whole
  file and drops it when stale. That only wastes work in development, after an edit.

## Open questions

- **Where `source_root` comes from in a game.** A config value next to the cooked root, or
  the directory of the first asset loaded? I recommend config: it's explicit and matches the
  cooker's `--cook <dir>`.
- **One cooked root, or several?** One is enough until packs exist.
