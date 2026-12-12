# libs/testing (src/libs/testing/)

Code shared by tests in more than one node or project: today, generated test assets
(`generated_assets.hpp`, namespace `testing::`). Users are the engine's sandboxes
(`templates/sandboxes/`: asset_stress, render_test) and the cooker's `cooker_test`.

- **Header only.** There is nothing to build. A user adds the include view
  (`gameengine::nodeIncludeView(component, "libs/testing")`) and declares `libs/testing` in its
  recipe's `nodes`.
- **Uses no node,** and only `devtools` (`common.h`) from `external/`.
- **Deterministic.** The same id always writes the same bytes: render_test's golden image depends
  on it. Changing a generator changes that picture, so it needs `./run render_test --update`.
- Never used by a game or by the engine itself: it's test scaffolding, not engine code.

Docs: `docs/index.html`.
