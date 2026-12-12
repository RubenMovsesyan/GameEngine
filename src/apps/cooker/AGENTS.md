# cooker (src/apps/cooker/)

An application node: turns source assets into cooked ones -- textures first (PNG/JPEG/TGA/BMP
-> GPU block-compressed KTX2 with pre-built mips; roadmap item 5). Repository rules (node
layout, the dependency rule, building, `./check`) are in the root `AGENTS.md`.

The cooking itself (encoders, KTX2 writer, cookDirectory) is the lib `src/libs/cook/`
(`cook::`); this app is its window and command line.

**Status:** cooked files can be written: `--cook <dir>` (headless) decodes every source image with
the engine's decoder, encodes each mip level (bc7enc_rdo) and writes a KTX2 per image where
the project's asset names say (`assets.cooked`, `assets::AssetNames`; without a project,
`.cooked/<path>@<color>.ktx2`). The window does the same for the selected image (or all) and shows it next to its
source with its PSNR. It always re-cooks, with one setting for every file: the project's
per-texture rules and the incremental cook are the packager's (`src/apps/packager`,
libs/cook's `plan.hpp`). Not yet: Zstd, embedded glTF images. Docs: `docs/index.html` here.

## Dependencies

Declared in `build_recipe.hpp`: nodes `engine`, `libs/cook`, `libs/testing` (cooker_test);
externals `sokol`, `imgui`, `devtools`, `sokol/util` (sokol_imgui, for ImGui::Image). Including anything else (stb, cgltf, Eigen, another app) fails `./check`
(`tools/check_deps.py`), even where it would compile. A new external -- another encoder, zstd -- is added to `external/` and
declared where it's used (an encoder: `libs/cook`), not in the engine (check its license first: `roadmap/licensing.md`).

What belongs where as cooking lands:
- **Engine:** anything the game needs at run time -- the cooked file format's definitions
  and reader (`engine/assets/ktx2.hpp`), the freshness check (`assets/cooked.hpp`), the
  cooked-asset lookup. The engine loads cooked files without this app.
- **libs/cook:** everything that only produces cooked files and the packager needs too --
  encoders, the KTX2 writer, cookDirectory, the incremental cook (`plan.hpp`).
- **Here:** the GUI and the `--cook` command line.

## Layout

```
build_recipe.hpp     the cooker component: its sources, its declared nodes/externals
cooker_main.cpp      main(): --cook (headless, no window) or app::Application<cooker::Cooker>
cooker.hpp/.cpp      the State: CLI (--root, --out, --select, --frames), the jobs, panels, renderer
job.hpp              Job<T>: a background thread polled from the frame (scan, load, cook, cook all)
tests/cooker_test.cpp  headless checks of libs/cook (./check, also ASan + TSan)
gui/                 one ImGui panel per file, placed by gui/layout.hpp (no docking), + FolderPicker
preview/             PreviewRenderer, the cooker's graphics::Renderer
docs/                index.html
```

Includes name the node: `#include <apps/cooker/gui/log_panel.hpp>`, `#include <libs/cook/cook.hpp>`,
`#include <engine/...>`. Namespaces: `cooker::`, `cooker::gui::`, `cooker::preview::`; the lib's is `cook::`.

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
./run cooker_test                 # the libs/cook checks; non-zero on failure
```

## Conventions

- The whole window is ImGui through the engine's `app::DebugUI` (kept visible). If a second app
  needs a full-window GUI, generalize it in the engine rather than copying it here.
- The cooking conventions (determinism, encoder versions, adding an encoder) are in
  `src/libs/cook/AGENTS.md`.
- cooker_test's PSNR floors sit a few dB under the measured values on purpose: a broken block
  fetch still scores ~37 dB on the 256x256 image, so a loose floor would pass it.
- The window never waits: anything slow (listing, decoding, cooking) is a `Job` polled each
  frame, and only the frame thread calls `sg_*` (uploads via `Texture::tryCreate`). Call
  `context.keepAwake()` while a job runs, or the window drops to its 20 fps idle rate
  (`Cooker::kPacing`, the engine's `Config::pacing`).
- The preview uploads sRGB formats under their UNORM twin: the swapchain isn't sRGB.
- Update `docs/index.html` in the same change as the code.
