# libs/cook (src/libs/cook/)

Turning source assets into cooked ones, with no window and no GPU: the encoders, the KTX2
writer, cookSource/cookFile/cookDirectory, cookedPath, listSourceImages. Namespace `cook::`.
Users: the cooker app (`src/apps/cooker/`, its window and `--cook`) and, next, the packager.
It exists because an app never uses another app. Repository rules are in the root `AGENTS.md`.

## Dependencies

Declared in `build_recipe.hpp`: node `engine` (the image decoder, `assets::ktx2`,
`assets::AssetNames`); externals `sokol` (sg_pixel_format), `devtools`, `bc7enc_rdo`.

## Layout

```
build_recipe.hpp      cook_lib::Cook: compiles the sources once; Exports {group, objects, use}
settings.hpp          cook::CookSettings (format, quality, encoder, colour space) and their names
cook.*                cookPixels, cookSource, cookFile, cookDirectory, cookedPath, listSourceImages
encoder.*             the Encoder table (one entry per library) + fetchBlock()
bc7enc_rdo_encoder.*  bc7enc (BC7) + rgbcx (BC4, BC5)
ktx2_writer.*         Ktx2Texture -> .ktx2 bytes / file (DFD, sorted metadata, levels smallest first)
decode.*              cooked level -> RGBA8 on the CPU (bc7decomp, rgbcx) and psnr()
docs/index.html
```

## Using it

Declare `libs/cook` in the node's `nodes`; take `const cook_lib::Cook::Exports*` in its Options;
`cook->use(group)`; link `cook->objects` and name `cook_lib::Cook::externals` in the
`libraries->link(binary, {...})` lists. See the cooker's recipe.

## Conventions

- Never calls `sg_*` and needs no window: the cooker's `--cook` runs before any Application exists,
  and cookDirectory() cooks a file per thread. An Encoder's encode() must be thread-safe and
  deterministic (same input, same bytes; cooker_test checks both). Bump an encoder's `version`
  when its output changes, and `cook::kCookVersion` when the cook's does.
- **Adding an encoder:** a cook::EncoderId + name in `settings.hpp`, a file implementing
  supports()/encode(), a row in `encoder.cpp`'s table, its library's spec in the repo's
  `recipes/libraries/` (its sources are compiled there, once) and its name in this lib's `externals`,
  and its formats in cooker_test's round trips.
- Tests: the cooker's `cooker_test` checks this lib (`./check`, normal, ASan, TSan).
