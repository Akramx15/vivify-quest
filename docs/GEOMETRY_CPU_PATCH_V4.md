# Geometry CPU Patch V4

Status: the lowering, mesh expansion, routing and host validation are
implemented. V4 stays opt-in until the headset matrix ("Not yet implemented",
below) passes. The sections up to "Work completed" are the original contract;
where they are stricter than what V4 now does (loops), the later sections hold.

## Goals

V4 is a hybrid geometry path, not an attempt to pretend every Direct3D geometry
shader can be executed as an ordinary vertex shader.

1. Preserve the V3 CPU-lowered triangle path for shaders it already handles.
2. Extend CPU lowering only for geometry programs whose primitive and emission
   structure can be represented by a static Unity mesh.
3. Route translated programs with dynamic or unsupported emission behavior to
   the existing per-eye renderer when a compatible PC shader donor is available.
4. Retain a deterministic flat-mesh fallback when neither path is safe.
5. Keep the geometry low-FPS watchdog and add explicit mesh-expansion budgets.

## Routing order

For each shader variant, choose the first route whose preconditions are proven:

1. **Native geometry**: use the native multiview path only when the target runtime
   and shader variant support it. Do not infer support from successful GLSL
   compilation alone.
2. **CPU lowering**: use the V4 lowering path only when the analyzer can prove
   the source topology, output topology, emission layout, interface variables,
   and resource behavior are in the supported subset.
3. **Separate-eye rendering**: preserve the translated geometry stage and render
   the scene once per eye when the PC donor and shader translation are available.
   This is the preferred route for dynamic emission patterns that cannot be
   represented by a static mesh.
4. **Flat fallback**: link the vertex and fragment stages without the geometry
   stage. Preserve an eligible uniform-only early-return gate and explicitly
   initialize fragment varyings that were previously written only by the
   geometry stage.
5. **Stand-in/refusal**: if the vertex stage cannot be projected safely or the
   shader cannot be translated, retain the existing stand-in/refusal behavior.
   Never emit a partially translated shader.

## CPU-lowering subset targeted by V4

The initial generalized CPU path should remain deliberately conservative:

- Input primitives: points, lines, and triangles, each expanded per primitive.
- Output primitives: points, line strips, and triangle strips.
- A finite, statically declared output ceiling, initially capped at 16 vertices
  per input primitive (the cap must be checked against the device's GLES limit).
- A statically knowable sequence of `EmitVertex` and `EndPrimitive` operations.
- Structured branches are allowed only when every branch has the same output
  topology and emission-slot layout. Branches may change positions and varyings.
- Constant-bounded loops may be unrolled only after proving their bound and
  resulting emission count. Dynamic or data-dependent loops are not CPU-lowered.
- All geometry inputs and outputs must have understood types and interfaces.
  Preserve interpolation qualifiers and every emitted varying.
- The initial subset does not include geometry invocations, multiple output
  streams, transform feedback, append/consume buffers, atomics, image writes,
  barriers, unknown system values, or other externally visible side effects.

The analyzer must reject a program by a named reason when any precondition is
unknown. A rejection is not a conversion failure: it advances to separate-eye
rendering or the flat fallback.

## Mesh representation

The CPU mesh builder expands each source primitive into isolated input vertices
and stores the complete primitive input in reserved UV channels, plus a stable
primitive/corner identifier. It also creates output slots for the proven
emission layout. For line-strip and triangle-strip outputs, it converts the
static strip sequence into ordinary line/triangle indices, respecting each
`EndPrimitive` boundary and triangle-strip winding alternation.

The output-slot count, index count, and byte size must be calculated with
checked 64-bit arithmetic before allocating Unity arrays. Refuse expansion when
any configured per-mesh vertex, index, or byte budget would be exceeded. Never
silently truncate geometry. Cache prepared meshes by source mesh identity and
V4 layout signature; restore original meshes when the map unloads.

Preserve source submeshes, bounds, normals, tangents, UV0-UV3, colours, and
other supported vertex streams. If a required stream cannot be copied safely,
reject preparation for that renderer and use the next rendering route.

## Separate-eye path

A translated geometry program outside the static CPU subset should not be
flattened merely because CPU lowering rejected it. If a PC donor exists, prepare
the existing per-eye shader donor and use the Separate-Eye Renderer. Dynamic
emission and data-dependent output counts belong here because the GPU geometry
stage can decide the output topology at draw time.

Do not automatically force separate-eye rendering for every map. Keep native
multiview as the fast path, and use the per-eye route only for maps/variants
whose metadata proves they need it. Retain the current low-FPS suspension path.

## Flat fallback and flat-output protection

The flat fallback is an intentional compatibility mode: it draws the source
mesh with the pass's vertex/fragment shading when the geometry effect cannot be
reproduced. It must never leave a fragment input that only the removed geometry
stage wrote as an undefined GLES varying.

The V4 groundwork in this branch changes the dropped-geometry linker to:
- declare missing fragment varyings on the vertex stage;
- wrap the original vertex `main` and write zero to those missing varyings after
  it returns;
- leave native geometry pipelines untouched;
- retain the existing `WithProjectedPosition` path for vertex programs that
  delegate projection to the geometry stage; and
- retain the existing uniform-only opening-return gate for effects intended
  only for a special camera.

The separate **Flat Screen Guard** is not the geometry fallback. It detects
post-processing blits that collapse the rendered image to a single colour.
Keep its existing 16x16 before/after probes and its opt-out setting; do not
remove or conflate it with the geometry fallback.

## Safety and performance requirements

- Keep the existing low-FPS watchdog (approximately 15 FPS sustained for one
  second) and its renderer suspension / orderly exit behavior.
- Add a V4 mesh-expansion budget and log source mesh, shader, input topology,
  output topology, emitted vertex count, expanded vertex count, and rejection
  reason once per shader/mesh pair.
- Do not disable the watchdog based on successful shader compilation.
- If the watchdog trips, disable the V4, V3, and legacy geometry toggles for
  the current session/map and restore original renderer state on map exit.
- Do not mutate shared source meshes. Prepared meshes are owned by Vivify and
  must be released with the map/bundle lifecycle.

## Required validation before enabling V4 by default

1. Host tests for every accepted/rejected geometry construct and all emission
   boundary cases.
2. Golden GLSL tests plus glslang compilation for every lowered fixture.
3. CPU mesh-builder tests for point, line, triangle, strip winding, submeshes,
   empty output, maximum output, overflow, and budget rejection.
4. Fuzz the GLSL analyzer and geometry metadata parser under ASan/UBSan.
5. Validate shader interfaces and output varyings against reference GPU output.
6. On-headset tests on Quest 2, Quest 3/3S, both eye images, and sustained frame
   time / memory measurements.
7. Keep V4 opt-in until the complete matrix passes; V3 remains the stable
   fallback during the experiment.

## Work completed in this branch

- The CPU triangle lowerer now safely unrolls canonical integer `for` loops
  starting at zero with a compile-time bound of one to three and a unit
  increment. It accepts the result only when the fully expanded source still
  contains exactly three `EmitVertex` operations. The host fixture includes a
  three-iteration loop that is lowered and linked with glslang.
- Dynamic/data-dependent loops, nested loops, `break`/`continue`, output
  counts other than three, and other input/output topologies are still refused
  by the CPU lowerer. They must use the retained GPU geometry path or flat
  fallback.

- Added deterministic zero initialization for fragment varyings that become
  unprovided when the geometry stage is dropped. This removes undefined
  flat-fallback output without changing native geometry pipelines.
- When the CPU patch is forced but a geometry program is outside the current
  CPU-lowering subset, Vivify now keeps the complete translated geometry stage
  if the DXBC-to-GLSL translator supports it. The runtime can then use the
  existing native geometry routing or automatically prepared Separate-Eye
  donor. This preserves the shader's GPU-side control flow and emission
  behavior instead of immediately flattening it.
- If the geometry stage itself cannot be translated, the deterministic flat
  fallback remains the final compatibility path.

This is **partial arbitrary-GS support**, not universal geometry shader
emulation: it is bounded by the DXBC translator's supported instruction and
resource subset, and by the Quest runtime's native/per-eye geometry support.

## V4 lowering (`LowerGeometryV4`)

V4 is a separate lowerer; the V3 triangle lowerer is unchanged and remains the
fallback. V4 accepts `points`, `lines` and `triangles` input and `points`,
`line_strip` and `triangle_strip` output, up to 16 output vertices, any number
of `EmitVertex`/`EndPrimitive` calls, and structured branches. Canonical
integer `for` loops with constant bounds are unrolled (innermost first, up to
32 iterations per loop and 256 in total).

Every other loop runs in the vertex stage as it is, data-dependent bounds,
`break` and `continue` included: `max_vertices` already bounds the mesh, and
the emission record already copes with any number of emissions. This is the
only shape a compiled loop has (`while (true) { ... break; ... }`). Each loop
gets a ceiling of 4096 iterations so none can hang the GPU. Loops with no way
out, `do`-`while` loops and loops without braces are refused.

The lowered vertex stage runs the original vertex stage once per input corner,
then runs the geometry program once per drawn vertex, keeping an emission
record (each emitted vertex's position in its strip; `EndPrimitive` starts a
new strip). Each mesh vertex carries a selector `(element, corner, primitive,
2)` in UV4 and the corner positions in UV5 onward. An element the program did
not emit is moved outside the clip volume. Point output writes
`gl_PointSize = 1.0`. `gl_PrimitiveIDIn` becomes the selector's primitive id.

### Corner streams

On line and triangle input the vertex stage may also read the normal,
tangent, colour and UV0-UV3 (`in_NORMAL0`, `in_TANGENT0`, `in_COLOR0`,
`in_TEXCOORD0..3`). Corner 0 reads each stream from its own channel, so a
mesh that was never expanded still draws. Corners 1 and 2 read copies that
the expanded mesh carries in channels the program does not read, taken in the
order UV3, UV2, UV1, UV0, tangents (colours and normals are never carriers:
Unity may store colours as 8-bit, and normals hold three floats). The
signature lists the streams, for example
`in=triangles out=triangle_strip max=3 corner=color+uv0`, and the runtime
fills the carriers from the same assignment (`CornerSlots`).

When whole channels do not fit, the streams are packed float by float
(`PackedSlots`): only the components the vertex program reads, only for the
corners at which the geometry program can see them, and nothing of a stream it
never sees. Past the ordinary carriers a packed layout uses UV5 (corner 0's
position, which `in_POSITION0` repeats) and the w of UV6 and UV7. The
signature then says how each stream is packed (components, corners):
`corner=normal+tangent+uv0 pack=normal:3:12+tangent:4:0+uv0:2:12`. That is
enough for normal, tangent and UV at every corner. A program that needs still
more, an integer stream, or any other input is refused.

### One mesh layout per shader

A renderer has one mesh for every pass and variant of its shader, so the
converter lowers all of a shader's variants, merges their layouts
(`GeometryExpansion::Merge`) and lowers them again for the merged one. When no
layout holds them all, none is lowered.

### Strips of single triangles

When every strip is provably one triangle (three emits, `EndPrimitive`), only
elements 0, 3, 6, ... can draw, and the mesh has only those (`step=3` in the
signature): 12 instead of 30 vertices per triangle for `max_vertices = 12`.
A program that emits more than one element also stops as soon as the vertices
its own element needs are out.

Refused: instancing (`invocations`), multiple streams, adjacency input, array
outputs, `gl_Layer`/`gl_ViewportIndex`, image stores, atomics, barriers,
corner streams beyond the free channels, vertex stages that read UV4-UV7
or `gl_VertexID`, points that a pass's tessellation stages make (Lifelike's
grass: no point of the mesh stands for them), and points-in stages in a bundle
with a point mesh over the mesh budget or without a readable copy.
Refused programs fall through to the kept translated stage (when the effect
option asks for it), then the flat fallback.

## V4 mesh expansion (runtime)

`VivifyGeometryExpansion` turns each source submesh into one draw element per
output primitive slot: triangles, quads (two triangles), lines, line strips
and points. Output strips are converted to lists (`StripToList`) with GL
winding (even `e, e+1, e+2`; odd `e+1, e, e+2`). The expanded mesh uses
32-bit indices and widened bounds.

Budgets: 1,048,576 vertices, 3,145,728 indices and 64 MiB per expanded mesh,
and 256 MiB of expanded meshes per level. Sizes use checked 64-bit
arithmetic. A mesh over budget is not expanded and the renderer keeps its plain
mesh. The lowered program draws that mesh plain when its vertex stage projects;
when only the geometry stage projected, or the input is points or lines, it
draws nothing (the unprojected mesh came out as shards across the view). Expanded meshes are
destroyed when their source mesh dies or the level changes.

## Routing diagnostics

Every linked program ends with a comment such as
`// vivify:geometry-route route=cpu-v4 patch=v4 variant=- reason=...`.
Routes: `native`, `cpu-v3`, `cpu-v4`, `kept`, `single-view`,
`perspective-empty`, `flat`, `flat-gated`, `refused`. The converter reports
each decision with its variant (`s<subshader>.p<pass>.k<keywords>`), the
bundle scan reads the tags back, and the log prints one line per shader with
the runtime result (for example, `kept` becomes Separate-Eye when that option
is on). The host tool prints them:

    VIVIFY_GEOMETRY_PATCH=4 VIVIFY_DROP_ALL_GEOMETRY=1 bundleconvert in out
    bundleconvert --scan out

## V3/V4 comparison

`tools/geometry-compare/compare.py` converts every bundle in a folder (or a
list of files) under V3 and V4, reads back the routes and lowered layouts,
and writes a per-shader verdict (better, same, changed, worse) as Markdown or
JSON. It exits 1 when V4 does worse than V3 on any shader.

    python3 tools/geometry-compare/compare.py maps/            # builds its own converter
    VIVIFY_CONV=path/to/bundleconvert python3 tools/geometry-compare/compare.py maps/

## Migration

- Config: `geometryCpuPatchVersion` (3 or 4) and
  `geometryCpuPatchVersionSource` (`default`, `user`, `watchdog`).
- Build default: V3. Building with `-DVIVIFY_GEOMETRY_V4_DEFAULT` makes V4
  the default for users who have not chosen. A user choice is kept either way.
- The "Geometry Patch V4 (exp.)" toggle sits under the CPU patch toggle.
- The crash watchdog moves a V4 user back to V3 (source `watchdog`) before it
  turns geometry settings off.
- V4 conversions use their own cache entries (split mode +64), and the
  conversion version is 43.

### Removing V3

Remove V3 only when all of these hold: V4 is the shipped default for at least
one release; the comparison tool shows no `worse` shader across the map
collection; the validation list above passes, including the headset matrix;
and no watchdog fallbacks from V4 are reported.

## Real-map results (0.17.0)

`compare.py` on Yoi Okashi to Warui Okashi (43a4b) and Lifelike (43a25),
Windows 2021 bundles, CPU patch mode:

| Shader | V3 | V4 before 0.17.0 | V4 now |
|---|---|---|---|
| Roystan/Grass (Yoi) | flat 8 | kept 8 (refused: instancing `#ifndef`, `gl_Layer`) | **cpu-v4 8** |
| Bytesized/Grass (Lifelike) | flat 20 | kept 20 (refused: `gl_Layer`) | kept 20 (refused: loop bound is a uniform) |

All 8 Roystan/Grass V4 programs compile and link with glslang. Two
constructs every Unity stereo-instanced program has were refusing V4 on real
maps, and are now accepted:

- Unity's `#ifndef UNITY_RUNTIME_INSTANCING_ARRAY_SIZE` / `#define` / `#endif`
  block in the geometry header. It is kept, and emitted once (ahead of the
  declarations it sizes) when the vertex stage does not already declare it.
- `gl_Layer = <eye>;` statements, dropped only when the program is multiview
  (its vertex stage uses `gl_ViewID_OVR`): multiview picks the layer by view,
  and the eye the geometry program reads comes from
  `gl_InstanceID * 2 + gl_ViewID_OVR` in the vertex stage. Any other use of
  `gl_Layer` is still refused.

Lifelike's grass draws a uniform-dependent number of blade segments, which no
static mesh can hold; it stays on the kept route, and the map turns
on the Separate-Eye Renderer with Triangle Tessellation by itself (Auto
Tessellation Maps, 0.16.11). Host tests cover both new constructs
(`tools/geometry-lowering/lower_test.py`).

### Since then

(Lifelike's grass was in fact refused for the shape of its loop, which draws a
constant three segments. V4 now takes loops, but the pass is tessellated, so
it stays on the kept route for that reason.)

| Map | Shader | V3 | V4 before | V4 now |
|---|---|---|---|---|
| 42-flux (43999) | Vilar/GeometryDissolve | flat 16 | kept 16 (corner streams) | **cpu-v4 16** |
| 42-flux (43999) | Vilar/GeometryDissolveOutline | flat 12 | kept 12 (corner streams) | **cpu-v4 12** |
| 743_Aether (4968d) | Wireframe 3D-Noise | cpu-v3 16, flat 2 | cpu-v4 18 | cpu-v4 18 |
| 743_Aether (4968d) | Swifter/TriangleExplosion | cpu-v3 8, flat 8 | cpu-v4 16 | cpu-v4 16 |
| Through The Screen (43a5d) | ParticleScreen/Visualizer | flat 12 | kept 12 (primitive number) | kept 12 (409,920 points, over the mesh budget) |

The translator used to read a geometry stage's input primitive number from
`gl_PrimitiveID`, which is an output there and undefined to read; it is
`gl_PrimitiveIDIn` now. That affected the Visualizer and AreaLit's light mesh
on every route that keeps the stage.

## Equivalence test

`tools/geometry-lowering/gl_compare.cpp` runs a vertex and geometry pair and
the V4 program made from it on a GLES 3.2 driver, over random meshes, uniforms
and textures and for each eye, and compares every primitive's position and
varyings. `lower_test.py` runs it on every V4 fixture; CI does so with Mesa's
software driver (`VIVIFY_REQUIRE_GL=1`). It was also run by hand on the lowered
programs of the maps above, which match.

## Not yet implemented

- A route for point meshes over the mesh budget: V4 leaves them to the kept
  stage.
- Headset validation (Quest 2, Quest 3/3S, both eyes, frame time, memory).
