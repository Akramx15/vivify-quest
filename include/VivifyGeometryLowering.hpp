#pragma once

// Geometry-stage lowering (0.15.55).
//
// The Quest draws a map in one multiview pass, where a geometry stage cannot
// run, so the converter drops it and the rest of the shader draws the plain
// mesh. For the commonest kind -- a stage that takes one triangle and emits
// exactly its three corners, as every "solid wireframe" shader does -- the
// stage's work can be done in the vertex stage instead, if each vertex knows
// all three corners of its triangle. The lowered vertex program:
//   - runs the original vertex program once for each corner of the triangle,
//     the corners read from UV channels 5, 6 and 7, and which corner this
//     vertex is from UV channel 4 (x; w = 1 marks a prepared mesh);
//   - then runs the original geometry program over those three results and
//     keeps what it emitted for this vertex's corner.
// The mod gives a renderer drawn with such a shader a copy of its mesh with
// every triangle's corners unshared and those channels filled (Runtime::
// PrepareLoweredGeometry). On a mesh without them (w = 0) it draws as
// before: the plain mesh, with the geometry stage's outputs zero.

#include <optional>
#include <string>

namespace Vivify::GeometryLowering {

// The marker comment a lowered vertex program carries; the bundle scan finds
// lowered shaders by it.
inline constexpr char const* kMarker = "// vivify:lowered-triangle-geometry";

struct Result {
  bool ok = false;
  std::string source;  // the lowered vertex program, a whole GLSL source
  std::string reason;  // why not, when !ok
};

// vertex and geometry are the translated GLSL sources of one variant (each
// with its own #version line). Lowers only a geometry program that takes
// triangles, emits exactly three vertices, has no loops, and a vertex program
// whose only input is in_POSITION0 and that writes gl_Position.
//
// This is the V3 lowerer. It stays exactly as it was while V3 is the
// compatibility fallback (docs/GEOMETRY_CPU_PATCH_V4.md, "Removing V3").
Result LowerTriangleGeometry(std::string const& vertex, std::string const& geometry);

// Geometry CPU Patch V4: generalized CPU lowering.
//
// Takes points, lines or triangles in; points, line strips or triangle
// strips out; any number of EmitVertex and EndPrimitive calls, in branches
// too, up to a static max_vertices of at most options.maxOutputVertices.
// Small canonical constant-bounded for-loops (nested too) are unrolled; any
// other loop runs in the vertex stage as it is, under an iteration ceiling
// (0.17.0). The marker line carries the layout signature
// (GeometryExpansion::Signature) the runtime prepares meshes for:
//
//   // vivify:lowered-geometry-v4 in=triangles out=triangle_strip max=4
//
// How the program draws: see VivifyGeometryExpansion.hpp. On a mesh that is
// not V4-prepared (UV4.w < 1.5) it draws the plain mesh with the geometry
// stage's outputs zero, as a V3 program does.
//
// Refused, each by a named reason, so the variant goes on to the kept-stage
// route or the flat fallback: adjacency inputs, instanced stages
// (invocations), streams, gl_Layer / gl_ViewportIndex / gl_PrimitiveID
// writes, gl_PointSize, image/atomic/barrier side effects, gl_in beyond
// gl_Position, loops with no way out, a stage that never emits, points that a
// tessellated pass makes, and -- for lines and triangles in -- a vertex
// program whose other streams do not fit the free channels. A points-in
// program may read any vertex input but in_TEXCOORD4..7, and none may use
// gl_VertexID (the expanded mesh renumbers vertices).
inline constexpr char const* kMarkerV4 = "// vivify:lowered-geometry-v4";

struct V4Options {
  int maxOutputVertices = 16;  // GeometryExpansion::kDefaultMaxOutputVertices
  int maxLoopTrip = 32;        // iterations of one unrolled loop
  int maxUnrolledIterations = 256;
  bool tessellated = false;  // the pass has hull/domain stages
  // A layout signature the mesh is expanded to whatever this variant alone
  // needs (GeometryExpansion::Merge of the shader's variants); "" for none.
  std::string meshLayout;
};

struct V4Result {
  bool ok = false;
  std::string source;
  std::string reason;
  std::string signature;  // GeometryExpansion::Signature of the layout, when ok
  int emitCalls = 0;      // EmitVertex calls in the program after unrolling
  int loops = 0;          // loops left in the program
};

V4Result LowerGeometryV4(std::string const& vertex, std::string const& geometry, V4Options const& options = {});

// A geometry stage that draws nothing in most cameras (0.16.4). AreaLit's
// light-mesh pass starts with
//   r0.x = (unity_OrthoParams.w != 1.0) ? -1 : 0;  if (r0.x != 0) { return; }
// so it only ever writes the light data texture from the map's orthographic
// light camera. Where the stage is dropped (CPU Geometry Shader Patch, or a stage
// that does not translate), the plain mesh used to be drawn in every camera:
// the light meshes -- a sky sphere around the player, the light box inside
// the TV -- appeared in the headset view. The check is kept in the vertex
// stage instead: when it holds, every vertex goes to the same point and the
// triangle is not drawn.
struct Gate {
  std::string condition;     // a GLSL bool expression over uniforms only
  std::string declarations;  // the uniform declarations it needs, one per line
};

// The geometry program's opening early return, when its condition reads only
// plain uniforms and literals.
std::optional<Gate> OpeningUniformReturn(std::string const& geometry);

// Wraps the vertex program's main so that, after it runs, gl_Position is
// zero when the gate's condition holds. Adds the uniform declarations the
// vertex program lacks. False when the source does not have the expected
// shape (it is then left as it was).
bool WithGate(std::string& vertex, Gate const& gate);

}  // namespace Vivify::GeometryLowering
