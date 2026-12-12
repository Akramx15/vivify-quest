// Host tests for Geometry CPU Patch V4's mesh expansion and routing
// diagnostics (src/VivifyGeometryExpansion.cpp, src/VivifyGeometryRouting.cpp).
// Build and run: python3 tools/geometry-expansion/run_tests.py
#include <bit>
#include <cstdio>
#include <string>
#include <vector>

#include "VivifyGeometryExpansion.hpp"
#include "VivifyGeometryRouting.hpp"

namespace GX = Vivify::GeometryExpansion;
namespace GR = Vivify::GeometryRouting;

static int failures = 0;
static int checks = 0;
#define CHECK(cond, ...)                                  \
  do {                                                    \
    ++checks;                                             \
    if (!(cond)) {                                        \
      ++failures;                                         \
      std::printf("FAIL %s:%d %s: ", __FILE__, __LINE__, #cond); \
      std::printf(__VA_ARGS__);                           \
      std::printf("\n");                                  \
    }                                                     \
  } while (0)

// Every emission sequence of up to `length` operations: the mesh vertices
// V4 resolves draw exactly what the GL geometry stage would.
static void StripsMatchGl() {
  for (auto output : {GX::OutputTopology::Points, GX::OutputTopology::LineStrip, GX::OutputTopology::TriangleStrip}) {
    for (int max = 1; max <= 6; ++max) {
      GX::Layout const layout{GX::InputTopology::Triangles, output, max};
      if (GX::ElementsPerPrimitive(layout) == 0) continue;
      for (int length = 0; length <= 9; ++length) {
        for (int bits = 0; bits < (1 << length); ++bits) {
          std::string ops;
          for (int i = 0; i < length; ++i) ops += (bits >> i) & 1 ? 'P' : 'E';
          auto const gl = GX::StripToList(output, ops, max);
          auto const v4 = GX::ResolveElements(layout, GX::RecordOf(ops, max));
          CHECK(gl == v4, "%s max=%d ops=%s gl=%zu v4=%zu", std::string(GX::Name(output)).c_str(), max, ops.c_str(),
                gl.size(), v4.size());
        }
      }
    }
  }
}

static void Primitives() {
  int32_t const tri[] = {0, 1, 2, 2, 1, 3};
  auto p = GX::SourcePrimitives(GX::SourceTopology::Triangles, tri, 6, 4, GX::InputTopology::Triangles);
  CHECK(p.ok && p.count == 2 && p.corners.size() == 6, "%s", p.reason.c_str());
  p = GX::SourcePrimitives(GX::SourceTopology::Triangles, tri, 5, 4, GX::InputTopology::Triangles);
  CHECK(!p.ok, "a partial triangle list is refused");
  p = GX::SourcePrimitives(GX::SourceTopology::Triangles, tri, 6, 3, GX::InputTopology::Triangles);
  CHECK(!p.ok, "an index past the vertex count is refused");
  int32_t const quad[] = {0, 1, 2, 3};
  p = GX::SourcePrimitives(GX::SourceTopology::Quads, quad, 4, 4, GX::InputTopology::Triangles);
  CHECK(p.ok && p.count == 2 && p.corners == (std::vector<uint32_t>{0, 1, 2, 0, 2, 3}), "quads split %zu", p.count);
  int32_t const strip[] = {0, 1, 2, 3};
  p = GX::SourcePrimitives(GX::SourceTopology::LineStrip, strip, 4, 4, GX::InputTopology::Lines);
  CHECK(p.ok && p.count == 3 && p.corners == (std::vector<uint32_t>{0, 1, 1, 2, 2, 3}), "line strip %zu", p.count);
  p = GX::SourcePrimitives(GX::SourceTopology::Lines, strip, 4, 4, GX::InputTopology::Lines);
  CHECK(p.ok && p.count == 2, "lines %zu", p.count);
  p = GX::SourcePrimitives(GX::SourceTopology::Points, strip, 4, 4, GX::InputTopology::Points);
  CHECK(p.ok && p.count == 4, "points %zu", p.count);
  p = GX::SourcePrimitives(GX::SourceTopology::Triangles, tri, 6, 4, GX::InputTopology::Points);
  CHECK(!p.ok, "a triangle mesh under a points-in stage is refused");
  p = GX::SourcePrimitives(GX::SourceTopology::Lines, strip, 4, 4, GX::InputTopology::Triangles);
  CHECK(!p.ok, "a line mesh under a triangles-in stage is refused");
}

static void Expansion() {
  int32_t const tri[] = {0, 1, 2, 2, 1, 3};
  auto const p = GX::SourcePrimitives(GX::SourceTopology::Triangles, tri, 6, 4, GX::InputTopology::Triangles);
  for (int max = 3; max <= 8; ++max) {
    GX::Layout const layout{GX::InputTopology::Triangles, GX::OutputTopology::TriangleStrip, max};
    size_t n = 0;
    bool decoded = true;
    GX::ForEachExpandedVertex(p, layout, [&](size_t, uint32_t const* corners, GX::Selector const& s) {
      auto const back = GX::Decode(GX::Encode(s));
      decoded = decoded && back && back->element == s.element && back->corner == s.corner &&
                back->primitive == s.primitive && corners[0] < 4;
      ++n;
    });
    CHECK(n == p.count * static_cast<size_t>(GX::VerticesPerPrimitive(layout)), "max=%d n=%zu", max, n);
    CHECK(decoded, "selectors round-trip");
  }
  CHECK(!GX::Decode({0, 0, 0, 0}), "an unprepared vertex has no selector");
}

static void Budgets() {
  GX::Layout const layout{GX::InputTopology::Triangles, GX::OutputTopology::TriangleStrip, 6};
  GX::Streams const streams{};
  GX::Budget const budget{};
  auto plan = GX::MakePlan({1000}, layout, streams, budget, 0);
  CHECK(plan.ok && plan.vertices == 1000ull * 12 && plan.indices == plan.vertices && !plan.index32, "%s",
        plan.reason.c_str());
  plan = GX::MakePlan({10000}, layout, streams, budget, 0);
  CHECK(plan.ok && plan.index32, "120,000 vertices need 32-bit indices");
  plan = GX::MakePlan({200000}, layout, streams, budget, 0);
  CHECK(!plan.ok, "2.4M vertices are over the per-mesh budget");
  plan = GX::MakePlan({1000}, layout, streams, budget, budget.maxBytesPerLevel);
  CHECK(!plan.ok, "a full level budget refuses");
  plan = GX::MakePlan({~0ull / 4, ~0ull / 4}, layout, streams, budget, 0);
  CHECK(!plan.ok, "overflow refuses: %s", plan.reason.c_str());
  plan = GX::MakePlan({}, layout, streams, budget, 0);
  CHECK(!plan.ok, "an empty mesh is not expanded");
}

static void Signatures() {
  for (auto in : {GX::InputTopology::Points, GX::InputTopology::Lines, GX::InputTopology::Triangles})
    for (auto out : {GX::OutputTopology::Points, GX::OutputTopology::LineStrip, GX::OutputTopology::TriangleStrip})
      for (int max : {1, 3, 16}) {
        GX::Layout const layout{in, out, max};
        auto const back = GX::ParseSignature(GX::Signature(layout));
        if (GX::ElementsPerPrimitive(layout) == 0)
          CHECK(!back, "%s cannot draw one element", GX::Signature(layout).c_str());
        else
          CHECK(back && *back == layout, "%s", GX::Signature(layout).c_str());
      }
  CHECK(!GX::ParseSignature("in=quads out=triangle_strip max=3"), "unknown topology");
  CHECK(!GX::ParseSignature("in=triangles out=triangle_strip max=0"), "max 0");
  CHECK(!GX::ParseSignature("in=triangles out=triangle_strip max=999"), "max too large");
}

static void CornerStreams() {
  using CS = GX::CornerStream;
  // Every stream set on lines and triangles: the slots are unique carriers no
  // program reads, cover each (stream, corner 1..), and survive the signature.
  for (auto in : {GX::InputTopology::Lines, GX::InputTopology::Triangles})
    for (unsigned mask = 1; mask < (1u << GX::kCornerStreamCount); ++mask) {
      GX::Layout layout{in, GX::OutputTopology::TriangleStrip, 3, static_cast<uint8_t>(mask)};
      auto const slots = GX::CornerSlots(layout);
      int const streams = std::popcount(mask);
      int const needed = streams * (GX::Corners(in) - 1);
      int freeCarriers = 0;
      for (CS c : {CS::UV3, CS::UV2, CS::UV1, CS::UV0, CS::Tangent})
        if (!(mask & GX::Bit(c))) freeCarriers++;
      CHECK(slots.has_value() == (needed <= freeCarriers), "%s: slots %d needed %d free", GX::Signature(layout).c_str(),
            needed, freeCarriers);
      auto const back = GX::ParseSignature(GX::Signature(layout));
      CHECK(back.has_value() == slots.has_value(), "%s round-trip", GX::Signature(layout).c_str());
      if (!slots) continue;
      CHECK(back && *back == layout, "%s", GX::Signature(layout).c_str());
      CHECK(static_cast<int>(slots->size()) == needed, "%s: %zu slots", GX::Signature(layout).c_str(), slots->size());
      unsigned used = 0;
      for (auto const& slot : *slots) {
        CHECK(!(mask & GX::Bit(slot.carrier)), "%s carries in a read stream", GX::Signature(layout).c_str());
        CHECK(slot.carrier != CS::Color && slot.carrier != CS::Normal, "colour/normal used as a carrier");
        CHECK(!(used & GX::Bit(slot.carrier)), "%s reuses a carrier", GX::Signature(layout).c_str());
        CHECK(slot.corner >= 1 && slot.corner < GX::Corners(in), "corner %d", slot.corner);
        used |= GX::Bit(slot.carrier);
      }
      // Each read stream and carrier adds 16 bytes per vertex.
      GX::Layout plain = layout;
      plain.cornerStreams = 0;
      CHECK(GX::BytesPerVertex(layout, {}) == GX::BytesPerVertex(plain, {}) + 16ull * (streams + slots->size()),
            "%s bytes", GX::Signature(layout).c_str());
    }
  GX::Layout const colourUv{GX::InputTopology::Triangles, GX::OutputTopology::TriangleStrip, 3,
                            static_cast<uint8_t>(GX::Bit(CS::Color) | GX::Bit(CS::UV0))};
  CHECK(GX::Signature(colourUv) == "in=triangles out=triangle_strip max=3 corner=color+uv0", "%s",
        GX::Signature(colourUv).c_str());
  auto const slots = GX::CornerSlots(colourUv);
  CHECK(slots && *slots == (std::vector<GX::CornerSlot>{{CS::Color, 1, CS::UV3}, {CS::Color, 2, CS::UV2},
                                                         {CS::UV0, 1, CS::UV1}, {CS::UV0, 2, CS::Tangent}}),
        "colour+uv0 slots");
  CHECK(!GX::ParseSignature("in=points out=points max=1 corner=uv0"), "points take no corner streams");
  CHECK(!GX::ParseSignature("in=triangles out=points max=3 corner=uv9"), "unknown corner stream");
  CHECK(!GX::ParseSignature("in=triangles out=points max=3 corner=uv0+uv0"), "a stream listed twice");
  CHECK(!GX::ParseSignature("in=triangles out=points max=3 corner=uv0+"), "a trailing +");
  CHECK(GX::CornerStreamOfGlsl("in_TEXCOORD2") == CS::UV2 && !GX::CornerStreamOfGlsl("in_TEXCOORD4"), "glsl names");
}

static void Routing() {
  GR::Decision d{GR::Route::CpuV4, 4, "s0.p1.k2 7", "in=triangles out=triangle_strip max=6"};
  std::string program = "void main() {}\n" + GR::Tag(d) + "\n";
  GR::Decision e{GR::Route::Flat, 3, "s0.p0.k", "the geometry stage has a while loop"};
  program += GR::Tag(e) + "\n";
  auto const tags = GR::ParseTags(program);
  CHECK(tags.size() == 2, "%zu tags", tags.size());
  if (tags.size() == 2) {
    CHECK(tags[0].route == GR::Route::CpuV4 && tags[0].patchVersion == 4 && tags[0].variant == "s0.p1.k2_7" &&
              tags[0].reason == d.reason,
          "%s", tags[0].reason.c_str());
    CHECK(tags[1].route == GR::Route::Flat && tags[1].reason == e.reason, "%s", tags[1].reason.c_str());
  }
  CHECK(GR::Resolve(GR::Route::CpuV4, false, false) == GR::RuntimeRoute::Cpu, "cpu");
  CHECK(GR::Resolve(GR::Route::Kept, true, false) == GR::RuntimeRoute::SeparateEye, "separate eye");
  CHECK(GR::Resolve(GR::Route::Kept, false, false) == GR::RuntimeRoute::NativeLeftEyeOnly, "left eye");
  CHECK(GR::Resolve(GR::Route::Native, false, true) == GR::RuntimeRoute::Native, "native");
  CHECK(GR::Resolve(GR::Route::FlatGated, false, false) == GR::RuntimeRoute::Flat, "flat");
  GR::Table table;
  table["Custom/Wire"] = {d, e};
  auto const text = GR::Describe(table, false, false);
  CHECK(text.find("Custom/Wire") != std::string::npos && text.find("cpu-v4") != std::string::npos &&
            text.find("flat") != std::string::npos,
        "%s", text.c_str());

  auto v = GR::ResolvePatchVersion(std::nullopt, std::nullopt, 3);
  CHECK(v.version == 3 && v.source == "default" && v.rewrite, "fresh install keeps V3");
  v = GR::ResolvePatchVersion(3, std::string("default"), 4);
  CHECK(v.version == 4 && v.source == "default", "a build default moves default users");
  v = GR::ResolvePatchVersion(3, std::string("user"), 4);
  CHECK(v.version == 3 && v.source == "user" && !v.rewrite, "a user's choice stays");
  v = GR::ResolvePatchVersion(3, std::string("watchdog"), 4);
  CHECK(v.version == 3 && v.source == "watchdog", "a watchdog fallback stays on V3");
  v = GR::ResolvePatchVersion(7, std::string("user"), 3);
  CHECK(v.version == 3 && v.rewrite, "an unknown version falls back");
}

int main() {
  StripsMatchGl();
  Primitives();
  Expansion();
  Budgets();
  Signatures();
  CornerStreams();
  Routing();
  std::printf("%d/%d checks passed\n", checks - failures, checks);
  return failures ? 1 : 0;
}
