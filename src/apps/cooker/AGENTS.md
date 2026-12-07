# cooker (src/apps/cooker/)

An application node: turns source assets into cooked ones -- textures first (PNG/JPEG/TGA/BMP
-> GPU block-compressed KTX2 with pre-built mips; roadmap item 5). Repository rules (node
layout, the dependency rule, building, `./check`) are in the root `AGENTS.md`.

**Status: skeleton.** The window, the four panels and the preview renderer are wired; nothing
cooks yet. Docs: `docs/index.html` here.

## Dependencies

Declared in `build_recipe.hpp`: node `engine`; externals `sokol`, `imgui`, `devtools`. Including
anything else (stb, cgltf, Eigen, another app) fails `./check` (`tools/check_deps.py`), even
where it would compile. A new external -- the BC7 encoder, a KTX2 writer, zstd -- is added to
`external/` and declared here, not in the engine.

What belongs where as cooking lands:
- **Engine:** anything the game needs at run time -- the KTX2 *reader*/loader, the cooked file
  format's definitions, the cooked-asset lookup. The engine must load cooked files without this
  app.
- **Here:** everything that only produces cooked files -- encoders, the cook cache, the GUI, a
  later `--headless` batch mode.

## Layout

```
build_recipe.hpp     the cooker component: its sources, its declared nodes/externals
cooker_main.cpp      main(): app::Application<cooker::Cooker>
cooker.hpp/.cpp      the State: CLI (--root, --frames), the AssetLibrary, panels, renderer
cook_settings.hpp    CookSettings (format, quality): what the settings panel edits
gui/                 one ImGui panel per file, placed by gui/layout.hpp (no docking)
preview/             PreviewRenderer, the cooker's graphics::Renderer
docs/                index.html
```

Includes name the node: `#include <apps/cooker/gui/log_panel.hpp>`, `#include <engine/...>`.
Namespaces: `cooker::`, `cooker::gui::`, `cooker::preview::`.

## Running

```sh
./run cooker [--root <dir>]       # browse the source images under <dir> (default: .)
./run cooker --frames 60          # quit after 60 frames (./check gpu runs this, normal and ASan)
```

## Conventions

- The whole window is ImGui through the engine's `app::DebugUI` (kept visible). If a second app
  needs a full-window GUI, generalize it in the engine rather than copying it here.
- Every `sg_*` call stays on the frame thread, as in the engine; cooking work will run on
  `app::Worker`s or the asset library's job pool.
- Update `docs/index.html` in the same change as the code.
