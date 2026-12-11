# sandboxes (templates/sandboxes/)

The engine's test and demo executables, as a **project that uses the engine the way a game
does**: it reaches the engine only through `<engine/...>` and the engine recipe's Exports, plus
the `libs/testing` node. Not part of the engine node (src/engine/ holds only the engine).
Repository-wide rules are in the root `AGENTS.md`; the engine's own in `src/engine/AGENTS.md`.

```
sandbox.yaml      the project file every sandbox reads (app::Context::project()); its path is
                  baked in by the recipe (-DGAMEENGINE_PROJECT)
recipe.hpp        the sandboxes component: which sandboxes, their CUDA kernels; declares the
                  nodes (engine, libs/testing) and externals it may use (tools/check_deps.py)
build.cpp         builds this project on its own, from this directory (--engine <root>, ../..
                  by default), into ./.build/ -- what a game's build looks like
<name>/<name>.cpp one sandbox per directory, entry file named after it (buildcpp keys objects
                  by file stem): model_test, point_test, asset_test, asset_stress, config_test,
                  recorder_test, render_test (not on Metal), cuda_points_test, galaxy_sim (CUDA)
<name>/test_assets/   gitignored; keep the .gitkeep
render_test/golden/   the tracked golden image
docs/index.html   what each sandbox is for
```

- **Built from the repo root** (`./build`, `./run <name>`, `./check`): the root `build.cpp`
  registers this recipe after the engine and shares its objects. Binaries land in
  `.build/bin/sandboxes/<name>`.
- **Adding a sandbox:** a directory `<name>/` with `<name>.cpp`, and its name in the
  recipe's list. Anything it includes beyond the engine and `libs/testing` goes in `externals`
  (check_deps fails otherwise).
- **Config schemas:** a sandbox's `.idl` is listed in the recipe's `schemas`; its C++ is
  generated (recipes/idl.hpp) and linked into that sandbox only. config_test's schema is the
  IDL compiler's test of every feature.
- **CUDA sandboxes** list their `.cu` in the recipe. nvcc writes `<name>.ptx` next to the binary,
  and the sandbox loads it from beside its own executable (`/proc/self/exe`), so the same code
  works from the root build and the standalone one.
- **Run from the repo root.** Paths such as `.build/render_test/` and a `--model` path are
  relative to the working directory. render_test finds its golden image from `__FILE__`.
- Sandbox code may never be included by the engine, an app or a lib (check_deps:
  "nothing declares a template"). Shared test helpers go in `src/libs/testing/`.
