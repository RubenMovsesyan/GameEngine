# packager (src/apps/packager/)

An application node: the headless tool a game runs on its project file. It cooks the project's
textures the way its `cook:` section says, only what's missing or out of date, and checks the
project file against every schema it was built with, and lays out the packaged game: pack files
(the engine's `assets/pack.hpp`, written with libs/cook's `pack_writer.hpp`), the game, and the
project file merged for one profile. Repository rules are in the root `AGENTS.md`.

**Status:** `cook`, `check`, `package`. Not yet: THIRD_PARTY_LICENSES.txt in the package.
Docs: `docs/index.html` here.

## Built twice over

- **In this repo** (`build.cpp`, `.build/bin/apps/packager`): it knows the engine's sections
  only (`assets`, `cook`). Enough for the sandboxes' project.
- **In a game's build** (`recipes/tools.hpp`, `gameengine::tools()`, `.build/bin/tools/packager`):
  with the objects generated from the game's own `.idl` linked in. Each schema's `Sections`
  struct registers its fields as sections when the program starts (`config::sections()`,
  engine/config/sections.hpp), so the packager reads and checks the game's sections without
  knowing them. `tools()` also names the targets `./build cook`, `./build check-config` and
  `./build package`.

## Dependencies

Declared in `build_recipe.hpp`: nodes `engine`, `libs/cook`; externals `sokol`, `devtools`. No
window, no GPU: never call `sg_*` here. What cooks is in libs/cook (`plan.hpp`); what a cooked
file records and when it's fresh is the engine's (`assets/cooked.hpp`). This node is the command
line around them.

## Layout

```
build_recipe.hpp     the packager component; Options::schemas: a game's generated objects
packager_main.cpp    main(): check, cook, package
package.hpp/.cpp     package: collect, pack, merge the project file, copy the game
docs/                index.html
```

## Tests

`./check` builds the game template in place, runs `./build check-config` there, and cooks the
template's textures twice into a temporary directory (the second run must cook nothing).
`./check` also packages it (`./build package`) and runs the packaged game's `--check-config`
from `/`; `./check gpu` runs the packaged game, and `--profile release` in place, under
validation, and cooks the template with it to run `--profile cooked`. Packs and packed-mode
decoding (a glTF's external buffer included) are tested in `cooker_test`. The plan
itself is tested in the cooker's `cooker_test` (it tests libs/cook); the section registry and
`Project::checkSectionNames` in `config_test`.
