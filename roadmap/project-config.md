# Project config, cooking and packaging

*2026-12-11, on `feat/cooked-textures`. Design, not built yet. It comes before the engine reads
cooked textures ([cooked-textures-engine.md](cooked-textures-engine.md)), because "where are the
cooked files" is a project setting that the engine and the tools read from one place.*

## What it's for

- **While making the game:** use the source assets as they are, with no cooking step.
- **When cooking matters:** one command cooks everything that's stale into a directory
  layout the config sets, and the game can run from those cooked files.
- **When shipping:** one command cooks, packs and lays out the game as configured.
- **One config for everything:** engine settings, cook rules and the package layout, so the
  game and the tools can't disagree. The engine owns the mechanism, and every part of the
  engine (and the game) adds its own sections over time.

## Decided (2026-12-11)

1. **YAML**, read with rapidyaml (`external/rapidyaml`, v0.16.0, MIT; c4core comes bundled
   inside it, so there are no nested submodules). It builds with clang C++23 from 17 `.cpp`
   files, plus the include paths `src/` and `ext/c4core.src/`.
2. **The schema is written in OMG IDL**, so other languages (Python first) can read it too.
3. **The packager is its own app.** The cooker stays the tool for opening one texture when
   something looks wrong, and for bulk CLI cooks.
4. **Profiles.** `source` and `cooked` decide where the running engine reads assets from,
   and `cooked` falls back to the source when a cooked file is missing. `release` is
   explained below.
5. **A game includes the engine as a clone or submodule** (`<game>/external/GameEngine`).
   All configuration lives in the game's repository, and every command is run from there.
   Nothing is configured or run inside the engine checkout. See the next section, which
   shapes everything after it.
6. **Libraries are registered once, up front** (option A): `libraries()` registers every
   library and hands out their Exports. buildcpp stays as it is.
7. **The project file's name is the game's choice.** No name is assumed anywhere. The game's
   build names it (`gameengine::project({.file = ...})`), `--project` overrides it, and the
   packaged copy keeps the same name. `project.yaml` below is only the example's name.
8. **Game templates live at the top level of this repo** (`templates/<name>/`) and build
   in place, with the engine root set to `../..` instead of `external/GameEngine`. That isn't
   exactly what a submodule gives you, but it's close enough, and it doesn't copy anything.
9. **buildcpp gets named targets** (`./build cook`, `./build package release`), designed
   below. That's a buildcpp change: its submodule is pushed before the engine.
10. **The engine's sandboxes move to `templates/sandboxes/`** and become a full project. It
    has its own sources, project file and build, and uses the engine the way a game does.
    `src/engine/` then holds only the engine.

## The engine is a submodule: the game's repo is the front end

A game repository looks like this:

```
my_game/
  build.cpp              the game's build: buildcpp, using the engine's recipe helpers
  project.yaml           every setting: engine sections, the game's own, cook rules, packages
  schema/game.idl        the game's own config sections (optional)
  assets/                sources
  src/                   game code
  external/GameEngine/   this repo, as a clone or submodule: never edited, never written to
  .build/  .cooked/  dist/    all output, inside the game's repo (gitignored)
```

### The rules

1. **The engine checkout is read-only input.**
   - Nothing writes into it: build output, generated code, cooked files and packages all go
     into the game's repo.
   - No engine code or tool assumes the working directory is the engine's root.
   - Every path resolves against the game's `project.yaml`, or is passed in explicitly.
2. **The engine ships mechanisms and defaults, never a game's values.** It owns:
   - the schemas for its own sections;
   - the config loader;
   - the IDL compiler;
   - the packager and cooker as buildable components;
   - the recipe helpers.

   The game owns `project.yaml`, its own `.idl`, its cook rules and its package layout.
3. **The game's `build.cpp` drives everything.** You don't run engine scripts; the game's
   build calls the engine's recipe helpers. Today the engine and cooker recipes already build
   from `.root = "external/GameEngine"` (every path goes through `component.source()`), so
   that's the pattern to extend.
4. **The engine repo uses the same path as a game.** Its sandboxes are a project in
   `templates/sandboxes/` (decision 10), built through the same recipes and helpers a game
   uses.
5. **`./check` builds a game from the outside.** The game template (`templates/game/`) is
   configured, built, cooked, packaged and run in place. It reaches the engine only through
   its engine-root setting (`../..` there, `external/GameEngine` in a real game) and the
   recipes. That's how a path that quietly assumes the engine's own root gets caught.

### The build is split from the recipes

Today the build is split three ways, none of them reusable from outside:

- `src/engine/build_recipe.hpp` compiles imgui's four `.cpp` files into the engine's own
  objects.
- The cooker recipe compiles bc7enc_rdo into its objects.
- The root `build.cpp` holds the sandbox list, the nvcc PTX steps and the sanitizer and
  debug switches.

So a game can't build a library on its own: imgui for its own tools, rapidyaml for its own
files, or the cook libraries for its own pipeline. And the engine's build logic only works
from the engine's root. The fix follows MiniAI's pattern (`platform/cpp/raylib.hpp`: one header
per library, and a `build.cpp` that only parses arguments and calls them):

```
recipes/                      buildcpp recipes, no main(): what any build (ours or a game's) includes
  toolchain.hpp               Toolchain{optimize, sanitize, cuda}: flags every component compiles with
  libraries/
    imgui.hpp  rapidyaml.hpp  bc7enc_rdo.hpp     compiled: their own component, objects + use()
    sokol.hpp  vma.hpp  eigen.hpp  cgltf.hpp  stb.hpp  devtools.hpp   header-only: use() adds the include
    libraries.hpp             registers every library once; returns their Exports by name
  project.hpp                 gameengine::project() / game() / tools() (below)
src/engine/build_recipe.hpp   the engine node only: its sources, shaders, and the libraries it uses
src/libs/cook/build_recipe.hpp, src/apps/*/build_recipe.hpp   likewise, per node
build.cpp                     ~30 lines: arguments, then calls the recipes
```

- **Each library is a component of its own.** Its Exports are its objects and a `use(group)`
  that adds its include paths and defines.
  - A node recipe takes the libraries it needs in its `Options`, and never compiles a library
    source itself.
  - So imgui is built once and linked into the engine, the cooker and a game's tools alike.
- **Registered once.** buildcpp throws on a repeated `build.component` registration and has
  no nested registration yet. So `libraries(build, toolchain)` registers them all up front
  and hands out the Exports, and every node recipe takes what it needs from there.
  - Decided (option A). If consumers multiply, buildcpp could later return the existing
    Exports for a repeat registration instead of throwing.
- **One toolchain for everything.** Every component gets the same optimize, sanitize and
  CUDA flags from `Toolchain`, so an ASan build sanitizes imgui and rapidyaml too, and the
  libraries stay ABI-consistent with the code using them.
  - `GAMEENGINE_SANITIZE` and `GAMEENGINE_DEBUG` move from `build.cpp`'s environment checks
    into `Toolchain`. `build.cpp` maps both the environment variables and new `--sanitize`
    and `--debug` arguments onto it.
- **The dependency checker follows.** `tools/check_deps.py` reads each node recipe's literal
  `externals` list today. The lists stay, and the checker also verifies that a node's
  recipe takes exactly those libraries.
- **`./check` proves it.** The outside-in game build (rule 5) includes only
  `external/GameEngine/recipes/` and the node recipes it needs. If it builds, the recipes
  don't depend on the engine's own `build.cpp`.

### What the game's build.cpp looks like

```cpp
#include "external/GameEngine/buildcpp/build.hpp"
#include "external/GameEngine/recipes/libraries/libraries.hpp"
#include "external/GameEngine/src/engine/build_recipe.hpp"
#include "external/GameEngine/recipes/project.hpp"   // config + game + tools

int main(int argc, char** argv) {
    Build build(".build", "clang++", argc, argv);
    const gameengine::Toolchain toolchain = gameengine::toolchain(build);   // --debug, --sanitize
    auto libs = gameengine::libraries(build, "external/GameEngine", toolchain);
    auto engine = build.component<gameengine::GameEngine>({.root = "external/GameEngine",
                                                           .options = {.toolchain = toolchain, .libs = &libs}});
    // The game's own use of a library: built once, shared with the engine.
    // libs.rapidyaml.use(my_group); my_binary.depends_on(libs.rapidyaml.objects...);

    // Generates C++ for the engine's schemas and the game's into .build/config/ (tools/idl),
    // and bakes project.yaml's path into the game binary.
    auto project = gameengine::project(build, engine, {
        .file = "project.yaml",
        .schemas = {"schema/game.idl"},
    });

    auto game = gameengine::game(build, engine, project, {
        .name = "my_game",
        .sources = {"src/main.cpp", "src/world.cpp"},
    });

    // The packager and cooker, built from the engine's sources into .build/bin/tools/, with
    // the game's generated config code compiled in (so they validate the game's sections too).
    gameengine::tools(build, engine, project);

    build.build();
}
```

The commands, all run from the game's root:

| Command | What it does |
|---|---|
| `./build` | builds the game, and the tools (packager, cooker) |
| `./run` | runs the game in the `source` profile |
| `./run --profile cooked` | runs it from `.cooked/` |
| `./build cook` | builds the packager, then `packager cook` with the game's project: only stale files get cooked |
| `./build package release` | builds the game in release, then `packager package --profile release --game <binary>`, writing `dist/release/` |
| `./build check-config` | `packager check`: loads every section of every schema, with the game's own included, and lists what cook and package would do |

`cook`, `package` and `check-config` are named build targets. buildcpp gets those next
(decision 9).

### Named targets in buildcpp

buildcpp today builds every registered task. Its only arguments are `-j` and the `--flags`
from `defineArg`, and every positional argument is ignored. The addition:

```cpp
// In a recipe or build.cpp, at configure time:
Target& cook = build.target("cook", "cook every stale asset into the cooked tree");
cook.depends_on(packager_binary);                       // tasks to build first
cook.run(Command({packager, "cook", "--project", file})); // then run, in order, if they succeeded

Target& package = build.target("package", "cook, pack and lay out dist/<profile>/");
package.after(cook);                                    // another target first
// `./build package release`: the words after the target's name, readable at configure time,
// so a recipe can configure differently (build the game with the release profile, say).
const std::vector<std::string>& words = build.targetArgs();
```

- **Selecting a target.** `./build <target> [words…] [--flags] [-j N]`. The first positional
  argument names the target.
  - With none, the default target runs: every registered task, exactly as today. Existing
    build scripts don't change.
  - `build.selectedTarget()` and `targetArgs()` are known as soon as `Build` is constructed,
    so recipes can read them while registering.
- **Building only what's needed.** A named target builds only the tasks its `depends_on`
  tasks need, then its `run` commands in order, and stops at the first failure with its exit
  code. `after` chains targets.
- **Listing targets.** `./build help` (or `--list`) prints the targets and their
  descriptions. An unknown target is an error that lists them.
- **Self-rebuild** already passes `argv` through, so a target survives a rebuild of the build
  script.
- **`compile_commands.json`** still covers every registered object, not just the ones a
  target built. Otherwise `./build cook` would shrink what the editor sees.
- **Tested** in buildcpp's own fixture, the way the component recipes are:
  1. the default target builds everything;
  2. a named target builds only its subgraph and runs its commands;
  3. a failing command stops the target with its exit code;
  4. target words reach configure time;
  5. an unknown target is an error.

### The sandboxes as a project: `templates/sandboxes/`

```
templates/sandboxes/
  recipe.hpp        the sandbox binaries, CUDA kernels, and their tests: a recipe taking the
                    engine's Exports, like any node (out of the root build.cpp)
  build.cpp         standalone: --engine (default ../..), then the recipe
  sandbox.yaml      the project file: assets.source = ../../test_assets (+ the cooked profile)
  common/  model_test/  asset_test/  asset_stress/  render_test/  ...   (from src/engine/sandbox/)
```

- **Built once, from the root, through its recipe.** The root `build.cpp` registers the
  engine and then `templates/sandboxes/recipe.hpp`, sharing the engine's objects. `./build`,
  `./run <sandbox>` and `./check` work as today, with no second engine build.
  - Its own `build.cpp` builds it standalone, the way a game would. `./check` doesn't run it
    there: the game template already covers the standalone build.
- **What moves.**
  - The sources, `render_test`'s goldens, and the gitignored `test_assets/` folders.
  - The binaries land in `.build/bin/sandboxes/<name>`. `./run` and `./check` follow.
  - The hard-coded `.build/cuda/*.ptx` paths become a define from the recipe, because the
    build directory is no longer the engine's.
- **Includes.** The sandboxes stop being part of the engine node: they reach the engine only
  through `<engine/...>`, as a game does. `<engine/sandbox/common/...>` becomes the project's
  own `<sandboxes/common/...>`. `check_deps.py` treats `templates/*` as consumers: engine
  includes only, never an app or a lib's internals.
- **Docs.** Pages that name `src/engine/sandbox/` are updated: the engine's AGENTS.md and
  index, and the `./check` comments.

### Game template

`templates/game/`, at the top level of this repo, holds `build.cpp`, a project file,
`schema/game.idl`, a `main.cpp`, `.gitignore`, a `run` script and an `AGENTS.md`.

- **The engine root is a build argument.** The template's `build.cpp` takes it as
  `--engine <dir>`, defaulting to `external/GameEngine`.
  - In place, `./check` builds it with `--engine ../..`, into the template's own (ignored)
    `.build/`, `.cooked/` and `dist/`. Those are the only writes inside the engine checkout,
    and they all stay under `templates/`.
  - Copied into a new repo with the submodule added, it works with no change.
- **One difference from a real game.** In place, the template's `#include`s reach the engine
  as `../../`. The build's `--engine` handles the recipes; the `#include` paths at the top of
  `build.cpp` need a fixed spelling. So the template includes through a one-line
  `engine_path.hpp` that a new game rewrites (`tools/new_game.py <dir>` can do that, and add
  the submodule, later).
- **More templates are just more directories,** for example a 2D one or a tool.

## The project file

```yaml
# project.yaml, at the game's root. Paths are relative to this file.
assets:
  source: assets           # load("textures/wood.png") means assets/textures/wood.png
  cooked:                  # the packager and cooker write here; the engine reads here
    dir: .cooked
    name: "{path}@{variant}.ktx2"   # or "{dir}/{stem}.{variant}.ktx2" with dir: assets
  mode: source             # source | cooked | packed
  hot_reload: true
  memory_budget_mb: 512

cook:
  textures:
    defaults: { format: bc7, quality: normal }   # `default` is a C++ keyword: the IDL refuses it
    rules:
      - { match: "**/*_nor*", format: bc5 }

package:
  output: dist/{profile}
  packs:
    - { name: base, include: ["**"] }

game:                      # the game's own section: its schema is schema/game.idl
  start_level: levels/intro.level

profiles:                  # each one is an overlay on everything above
  cooked:
    assets: { mode: cooked }
  release:
    assets: { mode: packed, hot_reload: false }
    cook: { textures: { defaults: { quality: high } } }
    graphics: { validation: false }
```

**Overrides**, from most to least specific:

1. `--set assets.mode=cooked` (one key);
2. `--profile cooked`, or `GAMEENGINE_PROFILE`;
3. the file as written.

The packager writes the chosen profile, already merged into one file, into the package, so
a shipped game reads a single file with no profiles in it.

**How the game finds its project.** There's no searching up the directory tree: from inside
`external/GameEngine/` that could find the engine's own sandbox project. The order is:

1. `--project <path>`;
2. a file with the baked-in name, next to the executable (a packaged game);
3. the full path the game's build baked in (`gameengine::project`), so `./run` works from
   anywhere.

### Profiles, and what `release` is

A profile isn't only an engine mode. It's a named overlay on the whole file, so it can change
anything: engine settings, cook rules, what gets packed.

| Profile | Assets come from | Fallback | Hot reload | Who uses it |
|---|---|---|---|---|
| `source` (default) | source files | — | yes | everyday development |
| `cooked` | `.cooked/`, when the cooked file is fresh | the source, with one warning per file | yes, sources and cooked files | testing cooked assets while developing |
| `release` | pack files only | none: a missing asset is an error | no | the packaged game, in `dist/release/` |

- **`release` is how the shipped game runs,** and it's the profile the packager builds:
  1. It cooks with `release`'s cook rules (higher quality, say).
  2. It packs as `package.packs` says.
  3. It writes a game whose merged config has `assets.mode: packed`.
- That game has no sources and no `.cooked/`, only packs. A fallback would hide a packaging
  bug, so it fails instead.
- You can also run `./run --profile release` after packaging, to test the packs without
  copying anything anywhere.
- More profiles are just more overlays: `demo` packs fewer levels, `profiling` keeps
  validation off but the debug UI on, and so on.

## The schema in IDL

**Every section is defined in the engine** (decided 2026-12-11, replacing "one `.idl` per
owner"):

- the runtime sections (`assets`, `window`, `graphics`, …) and the tools' (`cook`,
  `package`), all in `src/engine/config/schema/`. The packager and cooker read the
  definitions from the engine, the way they use the rest of it. A game configures everything
  by writing YAML that matches them.
- a game *may* add sections of its own with its own `.idl` (`gameengine::idl()`), but never
  has to.

The dependency rule applies to IDL `#include`s too.

```idl
// src/engine/config/schema/engine.idl
module engine {
  /// Where assets are read from at run time.
  enum AssetMode { source, cooked, packed };

  /// assets: in project.yaml
  struct Assets {
    /// What load("x/y.png") is relative to.
    @default("assets") string source;
    /// The cooked tree: written by the packager and cooker, read in cooked mode.
    @default(".cooked") string cooked;
    @default(source) AssetMode mode;
    @default(TRUE) boolean hot_reload;
    @default(512) @range(min=0, max=65536) @unit("MiB") unsigned long memory_budget_mb;
  };
};
```

- **Only standard IDL 4 syntax**, plus the standard annotations: `@default`, `@range`,
  `@min`/`@max`, `@unit`, `@optional`. That way any IDL tool can read our files.
- **Doc comments** use `///`. To other tools they're plain comments, and ours keeps them as
  each field's description.
- **The subset we accept:**
  - `module`, `struct`, `enum`;
  - `sequence<T>`, `string`, `boolean`;
  - the integer types, `float`, `double`;
  - `@optional` members, and nested structs.

  No unions, interfaces or `any`: a config doesn't need them.
- **Mapping sections to structs:** the game declares its own sections in code with
  `project.section<game::Game>("game")`. The tools learn every section the same way, because
  the game's generated code is compiled into them (rule 3).

### The IDL compiler: ours, in Python (`tools/idl/`)

Existing compilers don't fit:

- **eProsima Fast-DDS-Gen** is Java.
- **Cyclone DDS `idlc`** is C (EPL-2.0 or EDL), and we'd write a generator plugin against
  its libidl.
- **OpenDDS** is far too much.

All three generate DDS serialization code, not "a struct plus YAML load and save". A
parser for this subset is a few hundred lines of Python, and the parser itself is how Python
reads the schema. So that's the plan:

- **`tools/idl/parse.py`** turns an `.idl` file into a plain Python model (modules, structs,
  fields, types, annotations, docs). Stdlib only. Any Python tool imports it from
  `external/GameEngine/tools/idl/`.
- **`tools/idl/gen_cpp.py`** writes one header and one `.cpp` per `.idl` into the *game's*
  `.build/config/`. `gameengine::project()` runs it, the way the engine recipe runs sokol-shdc
  on the shaders. For each struct:
  - the struct itself, with its defaults as member initializers;
  - enums, with name ↔ value tables;
  - `load(ryml::ConstNodeRef, T&, config::Errors&)`, which reads what's there, keeps the
    default for what isn't, and reports a wrong type, an unknown key, an out-of-range value
    or a bad enum name with its file and line;
  - `save` (the packager writes the merged config with it);
  - a field table (name, type, default, range, unit, doc) for the generated docs and,
    later, an in-game settings UI.
- **`tools/idl/gen_docs.py`**, later, writes an HTML reference of every key: the engine's
  into its `docs/`, and a game's into its own repo.
- **A game's build now needs `python3`.** Writing the generator in C++ (built and run by
  buildcpp) would avoid that, but then Python tools would need a second parser. Stay with
  Python unless that becomes a problem.
- **The generator is tested** by `./check`: Python unit tests on the parser, plus a C++ test
  that loads good YAML, bad YAML and missing keys through generated code.

## Engine side: `src/engine/config/`

- **`config::Project`** loads the file as described above. It then merges the profile and
  applies `--set` and the `GAMEENGINE_*` overrides.
- **`project.section<engine::Assets>("assets")`** returns the generated struct, filled in.
  Sections are owned:
  - an unknown key inside a section is an error;
  - an unknown top-level section isn't, because it belongs to another consumer (the
    packager's `cook:` means nothing to the game).

  The tools, which have every schema compiled in, flag unknown top-level sections too.
- **`app::Application` loads it before the State is constructed** and hands it over through
  `app::Context::project()`. A program with no project file at all (an engine test, a tool)
  gets the defaults.
- **`AssetLibrary` can be built from `engine::Assets`.** It turns into `LibraryConfig`, the
  asset roots and the mode.
- **The current `GAMEENGINE_*` environment variables stay as overrides.** They're handy for
  A/B runs. Later they become config keys, with the variables kept as shorthands.

### Asset names become project-relative

Today `load()` takes a file path and makes it absolute (`AssetLibrary::canonical`).

- With a project, a name like `textures/wood.png#linear` is relative to `assets.source`.
- That's what lets one name resolve to a source file, `.cooked/textures/wood.png@linear.ktx2`,
  or a pack entry, depending on the mode.
- Absolute paths still work, outside any root, so tools and tests keep working.

## Tools side

### Shared cook code: `src/libs/cook/` (new lib node)

The dependency rule says an app never uses another app. So the code both the cooker and the
packager need moves into a lib node, out of `src/apps/cooker/cook/`:

- the encoders;
- the KTX2 writer;
- `cookSource` and `cookDirectory`;
- the staleness check.

The cooker keeps its window and CLI, and the packager calls the lib directly. Running the
cooker as a subprocess would also work, but then progress and errors come back as text to
parse.

### The packager: `src/apps/packager/`

- **Headless, with no window.** The game's build builds it with the game's generated config
  code compiled in. It's always run with an explicit project:

  ```
  packager cook    --project <file> [--profile P]                  # stale files only, into assets.cooked
  packager package --project <file> --profile P --game <binary>    # cook, pack, lay out package.output
  packager check   --project <file> [--profile P]                  # validate every section; list the plan
  ```
- **It doesn't compile anything.** The game's build passes in the binary it built.
  `package` copies it next to the packs.
- **It also writes** the merged `project.yaml` and `THIRD_PARTY_LICENSES.txt` (licensing.md,
  to-do item 2). The game's own third-party notices are listed under `package:`.
- **The cooker gets the same `--project`.** Bulk cooks and the window then use the project's
  roots and cook rules, not their own defaults.

## Order of work

0. **Split the build from the recipes.** This changes no behaviour: every binary and flag is
   the same, and `./check gpu` passes as it is.

   *Landed 2026-12-11:*
   - `recipes/toolchain.hpp`, `recipes/library.hpp`, `recipes/libraries.hpp` and
     `recipes/libraries/{imgui,rapidyaml,bc7enc_rdo}.hpp`.
   - Node recipes look their `externals` up by name, so `check_deps.py` needed no change.
   - The engine's Exports gained `link(binary)`.

   *As planned:*
   - `recipes/toolchain.hpp`, plus `recipes/libraries/` for each external;
   - imgui out of the engine recipe, and bc7enc_rdo out of the cooker's;
   - rapidyaml added here, built by nothing yet;
   - a thin `build.cpp`;
   - `check_deps.py` taught the libraries.

   The engine's AGENTS.md "Consumers in other repositories" section gets a migration note,
   since HeatingSim pins the old recipe signature.
0b. **Named targets in buildcpp.** Built and tested in buildcpp, pushed, then the pin
   bumped. Nothing uses them yet.

   *Done 2026-12-11:*
   - In buildcpp: `Build::target()`, `selectedTarget()` and `targetArgs()`, bool switches in
     `defineArg`, and `./build help`. Documented in TARGETS.md and tested by
     `sh tests/targets.sh` (7 cases).
   - In the engine: `--debug` and `--sanitize address|thread|none`
     (`Toolchain::fromArguments` / `defineArgs`).
0c. **The sandboxes move to `templates/sandboxes/`.** No behaviour changes: the same
   binaries, and `./check gpu` passes as it is.

   *Done 2026-12-11:*
   - `templates/sandboxes/` holds `recipe.hpp`, a standalone `build.cpp`, an AGENTS.md and
     docs. The binaries land in `.build/bin/sandboxes/`.
   - Each CUDA sandbox's PTX sits next to its binary and is loaded from there.
   - `generated_assets.hpp` moved to a new lib node, `src/libs/testing/`. cooker_test uses it
     too, and an app may not include a template.
   - `check_deps.py` treats `templates/*` as nodes that nothing may depend on (13 self-test
     cases).
   - The standalone build was built and run once (asset_test passed). `./check` doesn't
     build it standalone: the game template (step 3) covers that.
1. **IDL toolchain.**
   - `tools/idl` (parse and gen_cpp), with its tests in `./check`;
   - a `gameengine::project()` recipe helper that runs it into the caller's `.build/`.

   *Done 2026-12-11* (src/engine/docs/config/schema.html):
   - `tools/idl/parse.py`, `gen_cpp.py`, and `test_idl.py` (in `./check`).
   - The helper is `gameengine::idl()` in `recipes/idl.hpp`. It runs at configure time and
     rewrites only files that changed. `gameengine::project()` stays the name for step 3's
     whole-project helper.
   - The generated code needs a runtime, so this step already did two items planned for step 2:
     - `src/engine/config/` (`Document`, `Reader`, `read`/`write`/`load`/`dump`, the tables);
     - rapidyaml in the engine's externals.
   - `config_test` (sandbox, normal/ASan/TSan in `./check`) reads a schema with every feature.
   - *Left for step 2:* `check_deps.py` doesn't check `.idl` `#include`s against the dependency
     rule yet. There is only one schema so far.
2. **Engine `config/`.**
   - ~~rapidyaml in the engine's externals~~ (done in step 1);
   - `engine.idl` with `assets`;
   - `Project`: profiles, `--project` / `--profile` / `--set`, the baked-in path, errors
     that give file and line;
   - `Context::project()`;
   - `templates/sandboxes/sandbox.yaml`, with `assets.source` set to the repo's
     `test_assets`.

   *Done 2026-12-11* (src/engine/docs/config/project.html):
   - `engine.idl` has `assets:` with the AssetLibrary's settings. `assets::libraryConfig()`
     turns the section into a `LibraryConfig`, and config_test checks that their defaults agree.
   - `source`, `cooked` and `mode` wait for steps 4 and 6, when something reads them. A key
     that does nothing would mislead.
   - `config::Project` reads a section in layers into one struct: the file, then the profile,
     then each `--set`. Nested sections merge, lists replace. Each error names its layer: a
     file line, or the `--set` argument.
   - `app::Context` reads the project before the State is built, and takes the project's flags
     out of `argv()` so a program's `CliParser` never sees them.
   - `Application` fills in the baked path (`-DGAMEENGINE_PROJECT`, compiled into the
     program's own code).
   - `sandbox.yaml`, baked in by the sandboxes recipe. model_test's asset library comes from
     it (hot reload was hard-coded before).
   - config_test covers Project: 130 checks, normal/ASan/TSan.
3. **The outside-in check.**
   - `templates/game/` and `gameengine::game()`;
   - a `./check` step that builds the template in place (`--engine ../..`) and runs it.

   Every later step adds to that run.

   *Done 2026-12-11* (templates/game/docs/index.html):
   - `templates/game/`: `build.cpp`, `engine.hpp`, `project.yaml`, `schema/game.idl`,
     `src/main.cpp`, `run`, `.gitignore`, AGENTS.md and docs.
   - `engine.hpp` is the only place the engine's location is spelled: the recipes' `#include`s
     and `kEngineRoot`. That's what the plan called `engine_path.hpp`. `--engine` still
     overrides the root.
   - `gameengine::Game` (`recipes/game.hpp`) is a component, where the plan had a
     `game()` function. It covers the plan's `project()` too: it bakes the project path in and
     generates the game's schemas. The tools' half of `project()` waits for the packager
     (step 7).
   - The game's `--check-config` reads every section it knows, with no window. `./check` runs
     it after building the template in place; `./check gpu` also runs 60 frames.
   - `check_deps.py`: a template with no `recipe.hpp` declares its lists in `build.cpp`, and
     its own paths (`src/main.cpp`) are relative to its root.
4. **Project-relative asset names** in AssetLibrary. The sandboxes move over.

   *Done 2026-12-11* (src/engine/docs/assets/asset_names.html):
   - `assets::AssetNames` (`assets/asset_names.hpp`): name -> source file, file -> name, and
     name + variant -> cooked file. One definition for the engine and the tools.
   - The whole layout is configurable, as the user asked: `assets.source`, and `assets.cooked`
     became a section, `{dir, name}`, where the plan had a scalar. `name` is a pattern over
     `{path} {dir} {file} {stem} {ext} {variant}`, so a mirrored tree
     (`{path}@{variant}.ktx2`, the default and the cooker's old naming), next to the source
     (`dir: assets`, `{dir}/{stem}.{variant}.ktx2`) and flat layouts are all settings.
     A bad pattern is a project error (`Project::report`), and the default is used.
   - `LibraryConfig::names`, fixed at construction; `AssetLibrary::resolve(name)`.
     `assets::libraryConfig(project)` builds the whole config. Absolute paths load as before.
   - The cooker names its output through it (`cookedPath(names, ...)`,
     `cookDirectory(names, ...)`): `--project`, with `--cook <dir>`/`--root`/`--out` as
     overrides. A pattern that gives two sources one name fails the later one.
   - `sandbox.yaml`: `source: ../../test_assets`, so `--model models/...` is a name.
     The game template got `assets/textures/checker.png`, loaded by name as `game.logo`;
     `./check gpu` fails if it doesn't load, `--check-config` if the file is missing.
   - `assets.mode` waits for step 6, which is where it first means something.
5. **`libs/cook`** split out of the cooker, with no change in behaviour: `cooker_test`
   passes as it is.

   *Done 2026-12-11* (src/libs/cook/docs/index.html):
   - `src/apps/cooker/cook/*` and `cook_settings.hpp` moved to `src/libs/cook/` (`settings.hpp`),
     namespace `cooker::cook` and the settings' `cooker::` became `cook::`.
   - `cook_lib::Cook` is a component: it compiles the sources once and exports `objects` and
     `use(group)`; the cooker declares `libs/cook` and links them. bc7enc_rdo moved from the
     cooker's externals to the lib's.
   - cooker_test stays with the cooker, unchanged but for includes and namespaces: the same
     844 checks. The staleness check the plan lists here doesn't exist yet; it comes with the
     packager (step 7), into this lib.
6. **Cooked mode in the engine.** [cooked-textures-engine.md](cooked-textures-engine.md) steps
   1–5: the KTX2 reader, the `.ktx2` decoder, freshness, the lookup (now driven by
   `assets.mode` and `assets.cooked`), and the benchmark.

   *Done 2026-12-11*: cooked-textures-engine.md steps 1-5 (see the notes there). `assets.mode`
   (source | cooked) is in engine.idl; the game template has a `cooked` profile, and
   `./check gpu` cooks the template and runs it that way.
7. **`apps/packager`**, with `cook` and `check`, and `gameengine::tools()`.
   - Incremental cooking with the cook rules from the config (this replaces
     cooked-textures.md section 4's sidecar idea).
   - The consumer check now cooks, and runs the template with `--profile cooked`.

   *Done 2026-12-12* (src/apps/packager/docs/index.html, libs/cook's docs#plan):
   - `cook:` in engine.idl (`engine::Cook`: `textures.defaults`, `textures.rules` -- a glob
     over the asset name and the keys it changes, later rules over earlier -- and `threads`;
     `color: both` cooks one file per colour space).
   - libs/cook `plan.hpp`: `planCook` decides per cooked file whether it's current (its
     recorded settings, encoder and cook version, and the engine's `checkSource`), reading
     only headers and metadata (`ktx2::readMetadata`); `cookPlan` cooks the rest.
   - `apps/packager`: `cook` and `check` (every section of every profile, unknown top-level
     keys, duplicate section names). How a tool knows a game's sections: each schema's
     `Sections` struct registers its fields at start-up (`config::sections()`), so linking the
     game's generated objects is enough.
   - `gameengine::tools()` (recipes/tools.hpp) builds the game's packager and names
     `./build cook` and `./build check-config`; the template uses it. `./check` runs
     check-config there and cooks twice (the second must cook nothing); `./check gpu` cooks
     with it and runs `--profile cooked`.
   - Not done: the cooker's window doesn't use the rules yet (it cooks with the panel's one
     setting); cooked files nothing produces any more aren't removed; `./build cook` passes
     words only, so no `--set` through it.
8. **Packs.**
   - the pack format and its reader in the engine;
   - the writer and `package` in the packager;
   - `packed` mode (cooked-textures.md section 8).

   The consumer check then packages the template and runs `dist/release/`.

   *Done 2026-12-12* (src/engine/docs/assets/pack.html, the packager's docs#package):
   - The pack format and `assets::pack::{Pack, PackSet}` in the engine: an index at the end,
     entries 16-aligned, read with pread from any thread; `cook::writePack` streams files in.
   - `assets.mode: packed` and `assets.packs`: every read goes through `DecodeContext`'s
     `PackedFiles` -- files by asset name, source images by their cooked file's name, a glTF's
     external buffers through a cgltf file reader. No fallback, no hot reload.
   - `package:` in engine.idl (`output`, `packs` with include/exclude globs) and
     `packager package`: cook with the profile's rules, pack, write the merged project file
     (every registered section's `write`, assets set to packed), copy `--game`.
     `./build package [profile]` (default release).
   - The template: a `release` profile (packed, its own cooked dir, high quality) and
     `dist/` ignored. `./check` packages it and runs the packaged `--check-config` from `/`;
     `./check gpu` runs `dist/release/game` and `--profile release` under validation. The
     sandbox project's packs load model_test's glTF models with nothing else on disk.
   - Not done: THIRD_PARTY_LICENSES.txt in the package (licensing.md item 2: the file doesn't
     exist yet); building the game in a release configuration before packaging; Zstd and mip
     streaming (cooked-textures.md section 8).

## Open questions

- None blocking step 0. Raise new ones here.
