# game (templates/game/)

A game on the engine, laid out the way a game's own repository is, and the starting point for
one. In the engine's repo it is also the **outside-in check**: `./check` builds it in place,
against the engine at `../..`, as a real game builds against `external/GameEngine`. If the
engine starts leaning on something only its own repo has, this breaks first.

```
build.cpp         the game's build (buildcpp): the engine, the game (gameengine::Game,
                  recipes/game.hpp), its tools (gameengine::tools(), recipes/tools.hpp: the
                  packager, ./build cook, ./build check-config, ./build package). Declares what
                  the game's code uses: nodes, externals
engine.hpp        where the engine is: the #includes of its recipes and kEngineRoot. The one
                  file to change when the engine moves (../.. here; external/GameEngine in a game)
project.yaml      every setting, by section (src/engine/docs/config/project.html); baked in.
                  cook: says how ./build cook cooks each texture; package: what ./build package
                  lays out in dist/<profile>/ (ignored); the release profile reads its packs
assets/           the source assets (assets.source): load("textures/checker.png") reads
                  assets/textures/checker.png. Cooked files go to .cooked/ (ignored)
schema/game.idl   the game's own sections (optional): game: here, read into game::Game; its
                  Sections struct lists them, so the packager checks them too
src/main.cpp      the game: the screen fades through game.colors and loads game.logo by name
                  (exit 1 if it fails); --frames N, --check-config
run               build, then run: ./run [--profile <name>] [--set key.path=value] [args]
.gitignore        a game repo's ignores (.build/, build, compile_commands.json, .cooked/, dist/)
```

- **Starting a game from it:** copy the directory into a new repo, add the engine as a
  submodule at `external/GameEngine`, and in `engine.hpp` replace `../../` with
  `external/GameEngine/` and `kEngineRoot` with `"external/GameEngine"`. Nothing else
  changes.
- **Every setting goes in `project.yaml`.** The engine's sections are defined in the engine's
  `src/engine/config/schema/engine.idl`; a section of the game's own goes in `schema/game.idl`.
  `--check-config` reads every section the game knows and prints what's wrong: give it a line
  for each section the game reads.
- **What the game's code includes** is declared in `build.cpp` (`nodes`, `externals`), and
  `tools/check_deps.py` checks it here as it does a node's recipe. Its own paths are relative
  to its own root.
- In this repo it builds into its own `.build/` (ignored), so the first `./check` compiles the
  engine a second time there.
- **Assets are loaded by name**, relative to `assets.source`, never by a path built from the
  working directory: `project.yaml`'s `assets:` section says where names point and where
  cooked files go (src/engine/docs/assets/asset_names.html).
- **Cooking:** `./build cook` (the packager) cooks what's missing or out of date, as
  `cook:` says; `--profile cooked` sets `assets.mode: cooked`. `./check` cooks twice into a
  temporary directory (the second must cook nothing); `./check gpu` runs the game cooked under
  validation.
- **Packaging:** `./build package` (profile release) cooks with release's rules into
  `.cooked/release`, then writes `dist/release/`: `packs/base.pack`, `game`, and `project.yaml`
  merged for release with `assets.mode: packed`. `dist/release/game` runs from anywhere, from
  the packs alone; `./run --profile release` reads the same packs in place. `./check` packages it;
  `./check gpu` runs both under validation.
- Keep it a game, not a test.
