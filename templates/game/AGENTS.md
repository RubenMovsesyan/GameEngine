# game (templates/game/)

A game on the engine, laid out the way a game's own repository is, and the starting point for
one. In the engine's repo it is also the **outside-in check**: `./check` builds it in place,
against the engine at `../..`, as a real game builds against `external/GameEngine`. If the
engine starts leaning on something only its own repo has, this breaks first.

```
build.cpp         the game's build (buildcpp): the engine, then the game (gameengine::Game,
                  recipes/game.hpp). Declares what the game's code uses: nodes, externals
engine.hpp        where the engine is: the #includes of its recipes and kEngineRoot. The one
                  file to change when the engine moves (../.. here; external/GameEngine in a game)
project.yaml      every setting, by section (src/engine/docs/config/project.html); baked in
schema/game.idl   the game's own sections (optional): game: here, read into game::Game
src/main.cpp      the game: the screen fades through game.colors; --frames N, --check-config
run               build, then run: ./run [--profile <name>] [--set key.path=value] [args]
.gitignore        a game repo's ignores (.build/, build, compile_commands.json)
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
- Later roadmap steps add to it (project-relative assets, cooking, packaging): keep it a
  game, not a test.
