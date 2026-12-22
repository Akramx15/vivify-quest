#pragma once

// Geometry CPU Patch V4: the mesh half (docs/GEOMETRY_CPU_PATCH_V4.md).
//
// Nothing here touches Unity, so the host tests in tools/geometry-lowering
// exercise exactly the code the mod runs.
//
// A V4-lowered vertex program (VivifyGeometryLowering.hpp, LowerGeometryV4)
// runs the original vertex program once per input corner and the original
// geometry program once per drawn vertex. The mesh it draws gives every
// source primitive VerticesPerPrimitive(layout) vertices of its own:
//
//   - each output "element" is one point, one segment or one triangle of
//     the geometry stage's output strip, numbered from the first vertex it
//     uses (element e of a triangle strip uses emitted vertices e, e+1, e+2);
//   - each vertex is one corner of one element;
//   - UV channel 4 is the selector (element, corner, source primitive index,
//     kV4Mark), and UV channels 5..7 the input corners' object positions
//     (only as many as the input topology has corners; a points-input
//     program reads its one corner from the vertex's own streams).
//
// The geometry program decides at draw time how many vertices it emits and
// where its EndPrimitive boundaries fall; the vertex program records both
// and moves an element that the run did not draw outside the clip volume.
// The index buffer is therefore a fixed list -- 0, 1, 2, ... -- and needs no
// knowledge of the emission sequence. ResolveElements is the reference model
// of that per-vertex decision and StripToList the GL strip rules it must
// reproduce; the host tests compare the two over every emission sequence.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Vivify::GeometryExpansion {

enum class InputTopology : uint8_t { Points, Lines, Triangles };
enum class OutputTopology : uint8_t { Points, LineStrip, TriangleStrip };

// The topology of one source submesh, as UnityEngine::MeshTopology numbers it.
enum class SourceTopology : int32_t { Triangles = 0, Quads = 2, Lines = 3, LineStrip = 4, Points = 5 };

// The largest max_vertices the lowering accepts by default. The doc's
// initial cap; the vertex-stage cost grows with it (each drawn vertex runs
// the whole geometry program), and so does the mesh.
inline constexpr int kDefaultMaxOutputVertices = 16;

// UV channel 4 .w of a V4-prepared vertex. V3 meshes carry 1.0, unprepared
// meshes 0.0; a V4 program treats anything below 1.5 as unprepared.
inline constexpr float kV4Mark = 2.0f;

// A vertex stream other than the position that a lines- or triangles-input
// vertex program reads, so needs once per corner.
enum class CornerStream : uint8_t { Normal, Tangent, Color, UV0, UV1, UV2, UV3 };
inline constexpr int kCornerStreamCount = 7;
inline constexpr uint8_t Bit(CornerStream stream) { return static_cast<uint8_t>(1u << static_cast<int>(stream)); }

struct Layout {
  InputTopology input = InputTopology::Triangles;
  OutputTopology output = OutputTopology::TriangleStrip;
  int maxVertices = 3;
  // Bit(CornerStream) for every stream the vertex program reads besides the
  // position. Always 0 for points input (its one corner is the vertex).
  uint8_t cornerStreams = 0;
  // Emissions between elements worth a mesh element (0.17.0): 1, or
  // CornersPerElement when the lowering proved that every strip is exactly
  // one element long (emit, emit, emit, EndPrimitive), so only elements 0,
  // 3, 6, ... of a triangle strip can draw.
  int step = 1;
  // Set when whole channels cannot carry the corner streams: they travel
  // packed instead (PackedSlots), each only as wide as `components` and only
  // for the corners in `packedCorners` (bit c = corner c, c >= 1) the
  // program needs. A corner without its bit reads corner 0's value.
  bool packed = false;
  std::array<uint8_t, kCornerStreamCount> components{};
  std::array<uint8_t, kCornerStreamCount> packedCorners{};
  bool operator==(Layout const&) const = default;
};

int Corners(InputTopology input);              // 1, 2, 3
int CornersPerElement(OutputTopology output);  // 1, 2, 3
int ElementsPerPrimitive(Layout const& layout);
int DrawnElements(Layout const& layout);  // of those, the ones the mesh has (every layout.step-th)
int VerticesPerPrimitive(Layout const& layout);
// The Unity mesh topology an expanded submesh is drawn with.
SourceTopology DrawTopology(OutputTopology output);
// UV channels 5.. that carry corner positions (0 for points: the vertex's
// own streams are its corner).
int CornerChannels(InputTopology input);

std::string_view Name(InputTopology input);
std::string_view Name(OutputTopology output);
std::optional<InputTopology> ParseInputTopology(std::string_view glslName);
std::optional<OutputTopology> ParseOutputTopology(std::string_view glslName);
std::string_view Name(SourceTopology topology);
std::string_view Name(CornerStream stream);                       // "normal", "tangent", "color", "uv0".."uv3"
std::string_view GlslName(CornerStream stream);                   // "in_NORMAL0", "in_TANGENT0", "in_COLOR0", "in_TEXCOORD0"..
std::optional<CornerStream> CornerStreamOfGlsl(std::string_view glslName);

// Where corner c's copy of a stream travels. Corner 0 keeps the stream's own
// channel (so a mesh that was never expanded still draws); corners 1.. use
// UV channels 3..0 and then the tangents, in that order, skipping every
// channel the program itself reads. Colours and normals are never used as
// carriers (Unity may store colours as 8-bit, and normals hold three floats).
struct CornerSlot {
  CornerStream source = CornerStream::UV0;
  int corner = 1;
  CornerStream carrier = CornerStream::UV3;
  bool operator==(CornerSlot const&) const = default;
};
// nullopt when the program reads more streams than the free channels carry.
// Empty for a packed layout.
std::optional<std::vector<CornerSlot>> CornerSlots(Layout const& layout);

// One float of a packed layout: component `component` of corner `corner`'s
// `source` stream travels in component `carrierComponent` of `carrier` (the
// channels CornerSlots uses, in the same order), or, when positionCorner is
// not -1, of the UV channel that holds that corner's position. Those have room
// to spare: corner 0's repeats the vertex's own position, so a packed program
// reads that one from in_POSITION0 and all of UV5 is free, and the others'
// w is always 1.
struct PackedSlot {
  CornerStream source = CornerStream::UV0;
  int component = 0;
  int corner = 1;
  CornerStream carrier = CornerStream::UV3;
  int carrierComponent = 0;
  int positionCorner = -1;
  bool operator==(PackedSlot const&) const = default;
};
// Empty for a layout that is not packed; nullopt when the floats do not fit.
std::optional<std::vector<PackedSlot>> PackedSlots(Layout const& layout);

// "in=triangles out=triangle_strip max=3", plus " step=3" when only every
// third element can draw, " corner=uv0+normal" when the vertex program reads
// streams besides the position, and " pack=normal:3:12+uv0:2:1" (components,
// then the corners carried, 0 for none) for a packed layout: the text the lowered program's
// marker line carries, and the cache key of a prepared mesh.
std::string Signature(Layout const& layout);
// One layout a mesh can be expanded to for programs of either layout: the
// variants of a shader share one mesh (0.17.0). nullopt when they take or
// draw different topologies. A stream only one of them reads whole counts as
// four components at every corner unless the layout says less.
std::optional<Layout> Merge(Layout const& a, Layout const& b);
// Reads a Signature (anywhere in the text, after "in="). nullopt when it is
// missing, malformed, or outside 1..64 vertices.
std::optional<Layout> ParseSignature(std::string_view text);

// One submesh's index list turned into the geometry stage's input
// primitives: Corners(input) source-vertex indices per primitive.
struct Primitives {
  bool ok = false;
  std::string reason;
  std::vector<uint32_t> corners;
  size_t count = 0;  // primitives
};
// Triangles and Quads (two triangles each, in Unity's order) feed a
// triangles-input program; Lines and LineStrip (one segment per adjacent
// pair) a lines-input program; Points a points-input program. Any other
// pairing is refused by name, as is an index outside the vertex buffer, or
// an index list that is not a whole number of primitives.
Primitives SourcePrimitives(SourceTopology topology, int32_t const* indices, size_t count, uint32_t vertexCount,
                            InputTopology input);

// What the expanded mesh may cost. Every limit is checked with 64-bit
// arithmetic before anything is allocated, and a mesh over any of them is
// refused, never truncated.
struct Budget {
  uint64_t maxVerticesPerMesh = 1u << 20;          // 1,048,576
  uint64_t maxIndicesPerMesh = 3u << 20;           // 3,145,728
  uint64_t maxBytesPerMesh = 64ull << 20;          // 64 MiB
  uint64_t maxBytesPerLevel = 256ull << 20;        // 256 MiB for all V4 meshes of a level
};

// The vertex streams copied from the source mesh.
struct Streams {
  bool normals = false;
  bool tangents = false;
  bool colors = false;
  int uvChannels = 0;  // UV0.. as Vector2, at most 4
};

// Counts the copied streams, the selector and corner channels, and every
// corner stream and carrier channel (16 bytes each).
uint64_t BytesPerVertex(Layout const& layout, Streams const& streams);

struct Plan {
  bool ok = false;
  std::string reason;
  uint64_t primitives = 0;
  uint64_t vertices = 0;
  uint64_t indices = 0;
  uint64_t bytes = 0;     // vertex streams + index buffer
  bool index32 = false;   // more than 65535 vertices
};
Plan MakePlan(std::vector<uint64_t> const& primitivesPerSubmesh, Layout const& layout, Streams const& streams,
              Budget const& budget, uint64_t levelBytesInUse);

// The selector a vertex carries in UV channel 4.
struct Selector {
  int element = 0;
  int corner = 0;
  uint32_t primitive = 0;  // gl_PrimitiveIDIn: the primitive's number in its submesh
};
std::array<float, 4> Encode(Selector const& selector);
std::optional<Selector> Decode(std::array<float, 4> const& uv4);

// Calls visit(primitive, cornerVertices, selector) for every expanded vertex
// in index order; cornerVertices points at Corners(layout.input) source
// vertex indices.
template <class Visit>
void ForEachExpandedVertex(Primitives const& primitives, Layout const& layout, Visit&& visit) {
  int const corners = Corners(layout.input);
  int const elements = ElementsPerPrimitive(layout);
  int const perElement = CornersPerElement(layout.output);
  int const step = layout.step > 0 ? layout.step : 1;
  for (size_t p = 0; p < primitives.count; ++p) {
    uint32_t const* cornerVertices = primitives.corners.data() + p * static_cast<size_t>(corners);
    for (int e = 0; e < elements; e += step)
      for (int c = 0; c < perElement; ++c)
        visit(p, cornerVertices, Selector{e, c, static_cast<uint32_t>(p)});
  }
}

// One geometry-stage run, as the vertex program records it: for each
// emitted vertex (up to maxVertices) its position within its strip. An
// EndPrimitive restarts the count.
struct EmissionRecord {
  std::vector<int> stripPosition;
};
// Builds the record from an operation list: 'E' EmitVertex, 'P' EndPrimitive.
EmissionRecord RecordOf(std::string_view operations, int maxVertices);

// A primitive the geometry stage drew, as emitted-vertex numbers (only the
// first CornersPerElement entries are used). Triangles in GL order: strip
// triangle i is (i, i+1, i+2) for even i and (i+1, i, i+2) for odd i.
struct DrawnPrimitive {
  std::array<int, 3> slots{};
  int corners = 0;
  bool operator==(DrawnPrimitive const&) const = default;
};
// GL's own reading of an emission sequence ('E'/'P' operations).
std::vector<DrawnPrimitive> StripToList(OutputTopology output, std::string_view operations, int maxVertices);

// The lowered program's reading: for one element and corner, the emitted
// vertex it draws, or -1 when the element is not drawn (moved outside the
// clip volume). Mirrors the GLSL vivify_resolve the lowering writes.
int ResolveCorner(Layout const& layout, EmissionRecord const& record, int element, int corner);
// Every element ResolveCorner draws, in element order.
std::vector<DrawnPrimitive> ResolveElements(Layout const& layout, EmissionRecord const& record);

}  // namespace Vivify::GeometryExpansion
