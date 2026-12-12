# GameEngine (repository)

One repository, several **nodes**: the game engine and applications built on it. A node is a
directory under `src/` with its own `build_recipe.hpp`, `AGENTS.md` and `docs/`. Read the
node's own `AGENTS.md` before working in it — this file covers only what spans nodes.

## Layout

```
build.cpp      the build script, C++23: a toolchain, the libraries, then the node recipes into binaries
recipes/       build recipes shared by every build (ours, or a game's with the engine at
               external/GameEngine): toolchain.hpp (flags), idl.hpp (config schemas into C++
               for any component), game.hpp (a game's binary), tools.hpp (a game's packager
               and its ./build targets), libraries.hpp (every library under
               external/, registered once; compiled ones -- imgui, rapidyaml, bc7enc_rdo -- are
               components of their own, specs in libraries/)
buildcpp/      git submodule, the build system (build.hpp)
external/      third-party dependencies, one submodule per directory (see external/AGENTS.md)
docs/          the hub: index.html (links every node's docs) + style.css, shared by every page
roadmap/       scratch backlog of planned work, pre project-management-system
test_assets/   not in git: real textures and models to load and cook (tools/fetch_test_assets.py)
tools/         helper scripts (idl/: the config schema compiler, IDL -> C++, see
               src/engine/docs/config/schema.html; check_deps.py: the dependency rule, run by ./check;
               perf_compare.py, used by ./check perf; fetch_test_assets.py)
check          the test command: ./check, ./check gpu, ./check perf
run            build, then launch an app or an engine sandbox
templates/     projects that use the engine the way a game does, each with a standalone
               build.cpp: sandboxes/ (the engine's test and demo executables, recipe.hpp) and
               game/ (a game as its own repo lays it out: copy it to start one; ./check builds
               it in place, the outside-in check)
src/
  engine/      node "engine": the game engine (src/engine/AGENTS.md). Depends on no node.
  apps/<name>/ application nodes, each built on the engine:
    cooker/    turns source assets into cooked ones (src/apps/cooker/AGENTS.md).
    packager/  headless: cooks a project as its cook: section says, checks its file, packages the
               game (src/apps/packager/AGENTS.md)
  libs/<name>/ code shared by several apps that isn't engine code:
    cook/      cooking with no window: encoders, KTX2 writer, cookDirectory (src/libs/cook/AGENTS.md)
    testing/   test scaffolding: generated assets (header only)
```

## The dependency rule

```
apps/*  ──►  libs/*  ──►  engine  ──►  external/*
```

- **Dependencies point one way.** The engine never includes, links or reads files from an app
  or lib node. An app may use the engine (and libs), never another app. A lib never uses an app.
- **Each node declares what it uses**, once, in its `build_recipe.hpp`: the nodes it depends on
  and the `external/` directories it includes. Using something new means declaring it there
  first; widening the engine's externals is an engine change and needs a reason. The recipe
  gets each external's include path (and, for a compiled library, its objects) from
  `recipes/libraries.hpp` by that same name; a new external gets a spec there, and a compiled
  one a file in `recipes/libraries/`. A node recipe never compiles a library's sources itself.
- **Includes name their node:** `#include <engine/gpu/handle.hpp>`,
  `#include <apps/cooker/gui/log_panel.hpp>` — never a relative `../` path into another node.
- **When an app needs something the engine should have** (a file format's reader, a GPU
  helper), add it to the engine, generic and documented, and use it from the app. Never the
  other way round, and never a copy.
- **Enforced twice.** The build gives each node an include view
  (`.build/<component>/views/<node>/<node> -> src/<node>`) instead of `src/`, plus the views of
  the nodes it uses, so an undeclared node include doesn't compile. `tools/check_deps.py`, the
  first step of `./check`, checks every include (relative ones too) against the recipe's
  `nodes` / `externals` lists and the rules above; it also catches an app including an external
  it didn't declare, which the build can't (a node using the engine gets the engine's external
  include paths). Keep those two lists literal: the checker parses them.
- **Adding an app:** `src/apps/<name>/` with a `build_recipe.hpp` (copy the cooker's), an
  `AGENTS.md`, a `docs/index.html`; register the component in `build.cpp`, link the docs from
  the hub, and add a smoke run to `./check gpu`.
- **A node that uses the engine** takes the engine's Exports and the `gameengine::Libraries`
  in its Options, calls the engine's `Exports::use(group)` on its own build group (the engine's
  view, externals, defines, links) and `libraries->use(group, externals)` for its own, adds its
  own view with `gameengine::nodeIncludeView(component, "apps/<name>")`, and links
  `Exports::objects` plus `libraries->link(binary, {GameEngine::externals, externals})` (each
  library once: both may name imgui).
- Namespaces are per module (`gpu::`, `assets::`, `cooker::`), not per node.

## Building

```sh
clang++ -std=c++23 build.cpp -o build   # once, to bootstrap
./build                                 # every time after
./run                                   # build, then launch the engine's model sandbox
./run <name> [args]                     # an app (src/apps/<name>) or an engine sandbox (templates/sandboxes/<name>)
                                        # any of them: --project <file> --profile <name> --set key.path=value
                                        # (the project file, src/engine/docs/config/project.html)
./build --debug                         # -O0, Vulkan validation layer on; the default is -O2 -g with asserts
./build --sanitize address              # ASan + UBSan, into .build-asan/ (the normal build is untouched)
./build --sanitize thread               # ThreadSanitizer, into .build-tsan/ (asset_test only: NVIDIA's driver crashes under TSan)
./build help                            # the named targets (buildcpp's TARGETS.md); none yet
                                        # GAMEENGINE_DEBUG=1 / GAMEENGINE_SANITIZE=1|thread do the same as the flags
```

Binaries land in `.build/bin/sandboxes/<sandbox>` and `.build/bin/apps/<app>`. `./build` rebuilds
itself when `build.cpp` or `buildcpp/build.hpp` changes, and writes `compile_commands.json`.
An object rebuilds when its source, an included header, or its compile command (flags,
defines, include paths) changes; buildcpp keeps each object's command in `<object>.o.cmd`.
A build step's output must not share a name with a top-level source directory: object files
mirror source paths into `.build/`.

## Checking a change

```sh
./check               # dependency check, IDL tests, build + ASan + TSan builds, asset_test, config_test and cooker_test in all three,
                      #   the game template built in place (no window, seconds once built)
./check gpu           # + render_test and asset_stress (both threading modes), normal and ASan, and
                      #   asset_stress --churn under Vulkan validation (fails on any message) (~90 s)
./check perf --save   # before a change: keep this build as the perf reference (.perf/)
./check perf          # after: reference and current alternate run by run; better/same/worse
```

Run `./check` (or `./check gpu` for anything that renders or uploads) before committing.
Use `./check perf` for anything that could change speed, and quote its table. Don't compare
timings taken minutes apart: the same build has measured 2x apart on this desktop. See
src/engine/docs/index.html#check.

## Docs

Every node has a `docs/` folder of dark-mode HTML pages that link the shared `docs/style.css`
(by relative path) and link back to the hub, `docs/index.html`. A new node gets a line in the
hub's nav. Update a node's docs in the same change as its code — a page that describes an older
design is worse than none.
