# cooker (src/apps/cooker/)

An application node: turns source assets into cooked ones -- textures first (PNG/JPEG/TGA/BMP
-> GPU block-compressed KTX2 with pre-built mips; roadmap item 5). Repository rules (node
layout, the dependency rule, building, `./check`) are in the root `AGENTS.md`.

**Status:** cooked files can be written: `--cook <dir>` (headless) decodes every source image with
the engine's decoder, encodes each mip level (bc7enc_rdo) and writes a KTX2 per image where
the project's asset names say (`assets.cooked`, `assets::AssetNames`; without a project,
`.cooked/<path>@<color>.ktx2`). The window does the same for the selected image (or all) and shows it next to its
source with its PSNR. Not yet: a staleness check (it always re-cooks), Zstd, embedded glTF
images, and the engine reading cooked files. Docs:
`docs/index.html` here.

## Dependencies

Declared in `build_recipe.hpp`: node `engine`; externals `sokol`, `imgui`, `devtools`,
`bc7enc_rdo`, `sokol/util` (sokol_imgui, for ImGui::Image). Including anything else (stb, cgltf, Eigen, another app) fails `./check`
(`tools/check_deps.py`), even where it would compile. A new external -- another encoder, zstd -- is added to `external/` and
declared here, not in the engine (check its license first: `roadmap/licensing.md`).

What belongs where as cooking lands:
- **Engine:** anything the game needs at run time -- the cooked file format's definitions
  (`engine/assets/ktx2.hpp`, already there), the KTX2 reader/loader, the cooked-asset lookup.
  The engine must load cooked files without this app.
- **Here:** everything that only produces cooked files -- encoders, the KTX2 writer, the cook
  cache, the GUI, the `--cook` batch mode.

## Layout

```
build_recipe.hpp     the cooker component: its sources, its declared nodes/externals
cooker_main.cpp      main(): --cook (headless, no window) or app::Application<cooker::Cooker>
cooker.hpp/.cpp      the State: CLI (--root, --out, --select, --frames), the jobs, panels, renderer
job.hpp              Job<T>: a background thread polled from the frame (scan, load, cook, cook all)
cook_settings.hpp    CookSettings (format, quality, encoder, colour space)
cook/                cooking, no window: linked into the app and into cooker_test
  encoder.*          the Encoder table (one entry per library) + fetchBlock()
  bc7enc_rdo_encoder.*  bc7enc (BC7) + rgbcx (BC4, BC5)
  ktx2_writer.*      Ktx2Texture -> .ktx2 bytes / file (DFD, sorted metadata, levels smallest first)
  cook.*             cookPixels, cookSource, cookFile, cookDirectory, cookedPath, listSourceImages
  decode.*           cooked level -> RGBA8 on the CPU (bc7decomp, rgbcx) and psnr()
tests/cooker_test.cpp  headless checks (./check, also ASan + TSan)
gui/                 one ImGui panel per file, placed by gui/layout.hpp (no docking), + FolderPicker
preview/             PreviewRenderer, the cooker's graphics::Renderer
docs/                index.html
```

Includes name the node: `#include <apps/cooker/gui/log_panel.hpp>`, `#include <engine/...>`.
Namespaces: `cooker::`, `cooker::cook::`, `cooker::gui::`, `cooker::preview::`.

## Running

```sh
./run cooker [--project <file>]   # browse the project's assets.source, cook as its assets.cooked says
./run cooker [--root <dir>] [--out <dir>]   # override them (no project: ., and .cooked)
./run cooker --select <file>      # once listed, select <file> (relative to the root) and cook it
./run cooker --frames 60          # quit 60 frames after the last job (./check gpu: --select + --frames, normal and ASan)
./run cooker --cook [<dir>] [--project <file>] [--out <dir>] [--format BC7|BC5|BC4|RGBA8]
             [--quality fast|normal|high] [--color srgb|linear] [--encoder bc7enc_rdo] [--threads N]
                                  # headless: every image under <dir> (default: assets.source) to
                                  # where assets.cooked says (default <out>/<path>@<color>.ktx2)
./run cooker_test                 # the cook/ checks; non-zero on failure
```

## Conventions

- The whole window is ImGui through the engine's `app::DebugUI` (kept visible). If a second app
  needs a full-window GUI, generalize it in the engine rather than copying it here.
- `cook/` never calls `sg_*` and needs no window: `--cook` runs before any Application exists,
  and cookDirectory() cooks a file per thread. An Encoder's encode() must be thread-safe and
  deterministic (same input, same bytes; cooker_test checks both). Bump an encoder's `version`
  when its output changes, and `cook::kCookVersion` when the cook's does.
- **Adding an encoder:** an EncoderId + name in `cook_settings.hpp`, a file implementing
  supports()/encode(), a row in `cook/encoder.cpp`'s table, its library's spec in the repo's
  `recipes/libraries/` (its sources are compiled there, once) and its name in `externals`,
  and its formats in cooker_test's round trips.
- cooker_test's PSNR floors sit a few dB under the measured values on purpose: a broken block
  fetch still scores ~37 dB on the 256x256 image, so a loose floor would pass it.
- The window never waits: anything slow (listing, decoding, cooking) is a `Job` polled each
  frame, and only the frame thread calls `sg_*` (uploads via `Texture::tryCreate`). Call
  `context.keepAwake()` while a job runs, or the window drops to its 20 fps idle rate
  (`Cooker::kPacing`, the engine's `Config::pacing`).
- The preview uploads sRGB formats under their UNORM twin: the swapchain isn't sRGB.
- Update `docs/index.html` in the same change as the code.
