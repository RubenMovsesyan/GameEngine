# 2D vector renderer

`graphics::renderers::VectorRenderer` -- 2D shapes from a `primitives::scene::DrawList`.
First consumer: the Animations project (timeline -> DrawList each frame).

Landed: `DrawList` / `Camera2D` scene types, the `vector::ShapeBatch` concept, stub
`RectBatch` / `EllipseBatch` / `PathBatch`, run-based painter's-order replay,
`sandbox/vector_test`.

Next, roughly in order:

1. **Rect + ellipse batches** -- one instanced quad each, SDF coverage + analytic AA in the
   fragment shader, fill and stroke in one pass. Programs go in `engine.glsl`
   (`vector_rect`, `vector_ellipse`); add `vector/*_batch.cpp` to `includes_shader_header`.
   Consider merging both into one SDF batch to cut runs.
2. **Path batch** -- CPU tessellation: strokes as triangle strips with joins/caps, fills by
   ear-clipping or a stencil-then-cover pass. Then cubic/quadratic segments (flatten on CPU).
3. **Blending** -- premultiply on output, straight-alpha `Color` in the API. Opacity per item.
4. **MSAA or not** -- SDF shapes don't need it; tessellated paths do (or AA fringe geometry).
5. **Text** -- MSDF atlas (stb_truetype is in `external/stb`, but MSDF needs a generator).
6. **Gradients, clipping/masks, groups with opacity** (needs offscreen layers).

Gotcha to remember: `Camera2D::viewProjection` returns +y-up clip space; check sokol's
Vulkan viewport convention when the first shader lands.
