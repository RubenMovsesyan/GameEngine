# Licensing

*2026-12-06, an audit of every LICENSE under `external/` plus our own repos. Not legal
advice. Revisit before making the repo usable by others or shipping a game.*

## To do

1. **Our repos have no license.** GameEngine, buildcpp and devtools are public on GitHub with
   no LICENSE file, which means "all rights reserved": others may view them (and fork on GitHub,
   per its terms) but not use, modify or redistribute them. Pick one and add it to all three.
   MIT or zlib fit the dependencies best and allow selling games; Apache-2.0 also works and
   adds a patent grant.
2. **Add `THIRD_PARTY_LICENSES.txt`** at the root, generated from the LICENSE files below, and
   ship a copy next to every game binary (or show it on a credits/licenses screen). MIT notices
   must travel with the binary; zlib (sokol) and MPL (Eigen) don't strictly require it there,
   but including them costs nothing.
3. **Others can't clone/build the repo** (not a license issue, same audience):
   - our sokol fork (`RubenMovsesyan/sokol`) is **private**, so the submodule clone fails for
     everyone else. zlib allows publishing it as long as its LICENSE stays;
   - buildcpp, devtools and sokol submodules use `git@github.com:` SSH URLs, which need a
     GitHub key. Public repos should use HTTPS URLs in `.gitmodules`.

## The dependencies (checked against their LICENSE files)

| Dependency | License | Status / obligations |
|---|---|---|
| sokol (our fork) | zlib | LICENSE unchanged; our changes are fenced with `GameEngine fork` (sokol_gfx.h, sokol_app.h), which satisfies "altered versions must be plainly marked". Keep both true. |
| Dear ImGui | MIT | Bundled ProggyClean / ProggyForever fonts are MIT; its imstb_truetype.h is stb (public domain or MIT). |
| cgltf | MIT | Keep the notice. |
| stb (stb_image, stb_image_write) | MIT or public domain, our choice | Nothing required. |
| VulkanMemoryAllocator | MIT | Keep the notice. |
| Eigen | MPL-2.0 (some files BSD / Apache-2.0 / MINPACK) | Unmodified; we use only `Dense` / `Geometry`. MPL is per file: if we ever modify an Eigen file and distribute it, that file stays MPL and its source must be available. Our code using Eigen is unaffected. The one GNU-license mention in its headers (IncompleteLUT.h) was relicensed to MPL-2.0, and we don't include it. |
| bc7enc_rdo (cooker only) | MIT or public domain, our choice (bc7enc, rgbcx, bc7decomp); its bc7e.ispc is Apache-2.0 and its LodePNG zlib -- neither compiled | Cooker tool only, never in a game. Keep the notice if the cooker ships. |
| rapidyaml v0.16.0 (with its bundled c4core) | MIT (both) | Not wired into the build yet: for the engine's project config (`roadmap/project-config.md`). It ships in games, so keep both notices. Its bundled fast_float (MIT, as used) and debugbreak (BSD-2, keep its notice) come along. |
| sokol-tools-bin (sokol-shdc) | MIT (binaries bundle glslang, SPIRV-Cross, ...) | Build time only; never ships in a game. |
| buildcpp, devtools | **none** | Ours; see To do 1. |

Not vendored: the Vulkan headers and loader, X11 and libcuda come from the system or the
driver and are dynamically linked from the player's machine. Nothing to ship, nothing to mark.
Don't bundle libcuda.

## Rules going forward

- **Open-source engine, paid games is fine** (Godot is MIT and people sell games made with
  it). Game code and assets can stay closed. If the engine were GPL we could still use it
  ourselves (we own it), but others couldn't make closed-source games with it.
- **Check a new dependency's license before adding it** -- the cooker's BC7 encoder, KTX2
  writer and zstd are next. GPL libraries linked into a game force its code open; LGPL is
  workable only with dynamic linking. Add every new one to `THIRD_PARTY_LICENSES.txt`.
- **Forking a dependency:** keep its LICENSE, mark the changes. Apache-2.0 and MPL-2.0
  additionally want each modified file marked; a modified MPL file stays MPL.
- **FFmpeg:** `utils::VideoEncoder` runs it as a separate program, which is fine. Shipping an
  ffmpeg binary with a game would bring its LGPL/GPL terms. Recording is a dev tool, so don't.
- **Assets** (textures, models, fonts, audio) often have stricter licenses than code, including
  CC licenses that forbid commercial use. Check each one that goes into a paid game. Today the
  only tracked asset is `templates/sandboxes/render_test/golden/deferred_grid.png`, rendered by
  the engine itself.
