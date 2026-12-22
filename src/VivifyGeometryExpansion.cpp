#include "VivifyGeometryExpansion.hpp"

#include <algorithm>
#include <charconv>
#include <iterator>
#include <cmath>
#include <limits>

namespace Vivify::GeometryExpansion {
namespace {

// Portable (MSVC has no __builtin_*_overflow): false when the result does
// not fit, and then out is left unchanged.
bool CheckedMul(uint64_t a, uint64_t b, uint64_t& out) {
  if (a != 0 && b > std::numeric_limits<uint64_t>::max() / a) return false;
  out = a * b;
  return true;
}
bool CheckedAdd(uint64_t a, uint64_t b, uint64_t& out) {
  if (b > std::numeric_limits<uint64_t>::max() - a) return false;
  out = a + b;
  return true;
}

std::string Number(uint64_t value) { return std::to_string(value); }

// The value after "key=" in text, up to the next space.
std::optional<std::string_view> Field(std::string_view text, std::string_view key) {
  size_t at = 0;
  while ((at = text.find(key, at)) != std::string_view::npos) {
    bool const starts = at == 0 || text[at - 1] == ' ' || text[at - 1] == '\t';
    if (starts && at + key.size() < text.size() && text[at + key.size()] == '=') {
      size_t const begin = at + key.size() + 1;
      size_t end = begin;
      while (end < text.size() && text[end] != ' ' && text[end] != '\t' && text[end] != '\n' && text[end] != '\r')
        end++;
      return text.substr(begin, end - begin);
    }
    at += key.size();
  }
  return std::nullopt;
}

}  // namespace

int Corners(InputTopology input) {
  switch (input) {
    case InputTopology::Points: return 1;
    case InputTopology::Lines: return 2;
    case InputTopology::Triangles: return 3;
  }
  return 3;
}

int CornersPerElement(OutputTopology output) {
  switch (output) {
    case OutputTopology::Points: return 1;
    case OutputTopology::LineStrip: return 2;
    case OutputTopology::TriangleStrip: return 3;
  }
  return 3;
}

int ElementsPerPrimitive(Layout const& layout) {
  int const elements = layout.maxVertices - (CornersPerElement(layout.output) - 1);
  return elements > 0 ? elements : 0;
}

int DrawnElements(Layout const& layout) {
  int const step = layout.step > 0 ? layout.step : 1;
  return (ElementsPerPrimitive(layout) + step - 1) / step;
}

int VerticesPerPrimitive(Layout const& layout) {
  return DrawnElements(layout) * CornersPerElement(layout.output);
}

SourceTopology DrawTopology(OutputTopology output) {
  switch (output) {
    case OutputTopology::Points: return SourceTopology::Points;
    case OutputTopology::LineStrip: return SourceTopology::Lines;
    case OutputTopology::TriangleStrip: return SourceTopology::Triangles;
  }
  return SourceTopology::Triangles;
}

int CornerChannels(InputTopology input) { return input == InputTopology::Points ? 0 : Corners(input); }

std::string_view Name(InputTopology input) {
  switch (input) {
    case InputTopology::Points: return "points";
    case InputTopology::Lines: return "lines";
    case InputTopology::Triangles: return "triangles";
  }
  return "?";
}

std::string_view Name(OutputTopology output) {
  switch (output) {
    case OutputTopology::Points: return "points";
    case OutputTopology::LineStrip: return "line_strip";
    case OutputTopology::TriangleStrip: return "triangle_strip";
  }
  return "?";
}

std::string_view Name(SourceTopology topology) {
  switch (topology) {
    case SourceTopology::Triangles: return "triangles";
    case SourceTopology::Quads: return "quads";
    case SourceTopology::Lines: return "lines";
    case SourceTopology::LineStrip: return "line strip";
    case SourceTopology::Points: return "points";
  }
  return "unknown topology";
}

std::string_view Name(CornerStream stream) {
  switch (stream) {
    case CornerStream::Normal: return "normal";
    case CornerStream::Tangent: return "tangent";
    case CornerStream::Color: return "color";
    case CornerStream::UV0: return "uv0";
    case CornerStream::UV1: return "uv1";
    case CornerStream::UV2: return "uv2";
    case CornerStream::UV3: return "uv3";
  }
  return "?";
}

std::string_view GlslName(CornerStream stream) {
  switch (stream) {
    case CornerStream::Normal: return "in_NORMAL0";
    case CornerStream::Tangent: return "in_TANGENT0";
    case CornerStream::Color: return "in_COLOR0";
    case CornerStream::UV0: return "in_TEXCOORD0";
    case CornerStream::UV1: return "in_TEXCOORD1";
    case CornerStream::UV2: return "in_TEXCOORD2";
    case CornerStream::UV3: return "in_TEXCOORD3";
  }
  return "?";
}

std::optional<CornerStream> CornerStreamOfGlsl(std::string_view name) {
  for (int i = 0; i < kCornerStreamCount; ++i)
    if (GlslName(static_cast<CornerStream>(i)) == name) return static_cast<CornerStream>(i);
  return std::nullopt;
}

namespace {
constexpr CornerStream kCarriers[] = {CornerStream::UV3, CornerStream::UV2, CornerStream::UV1, CornerStream::UV0,
                                      CornerStream::Tangent};
}  // namespace

std::optional<std::vector<CornerSlot>> CornerSlots(Layout const& layout) {
  std::vector<CornerSlot> slots;
  if (layout.input == InputTopology::Points || layout.cornerStreams == 0 || layout.packed) return slots;
  auto const& carriers = kCarriers;
  size_t next = 0;
  int const corners = Corners(layout.input);
  for (int i = 0; i < kCornerStreamCount; ++i) {
    auto const source = static_cast<CornerStream>(i);
    if (!(layout.cornerStreams & Bit(source))) continue;
    for (int c = 1; c < corners; ++c) {
      while (next < std::size(carriers) && (layout.cornerStreams & Bit(carriers[next]))) ++next;
      if (next == std::size(carriers)) return std::nullopt;
      slots.push_back(CornerSlot{source, c, carriers[next++]});
    }
  }
  return slots;
}

std::optional<std::vector<PackedSlot>> PackedSlots(Layout const& layout) {
  std::vector<PackedSlot> slots;
  if (layout.input == InputTopology::Points || layout.cornerStreams == 0 || !layout.packed) return slots;
  size_t next = 0;  // a carrier's component: 4 * carrier + component
  int spare = 0;    // past those: 0-3 corner 0's position channel, then one w per further corner
  for (int i = 0; i < kCornerStreamCount; ++i) {
    auto const source = static_cast<CornerStream>(i);
    if (!(layout.cornerStreams & Bit(source))) continue;
    for (int c = 1; c < Corners(layout.input); ++c) {
      if (!(layout.packedCorners[static_cast<size_t>(i)] & (1u << c))) continue;
      for (int k = 0; k < layout.components[static_cast<size_t>(i)]; ++k) {
        while (next / 4 < std::size(kCarriers) && (layout.cornerStreams & Bit(kCarriers[next / 4]))) next += 4 - next % 4;
        if (next / 4 < std::size(kCarriers)) {
          slots.push_back(PackedSlot{source, k, c, kCarriers[next / 4], static_cast<int>(next % 4), -1});
          ++next;
        } else if (spare < 4) {
          slots.push_back(PackedSlot{source, k, c, CornerStream::UV3, spare++, 0});
        } else if (spare - 3 < Corners(layout.input)) {
          slots.push_back(PackedSlot{source, k, c, CornerStream::UV3, 3, spare - 3});
          ++spare;
        } else {
          return std::nullopt;
        }
      }
    }
  }
  return slots;
}

std::optional<InputTopology> ParseInputTopology(std::string_view name) {
  if (name == "points") return InputTopology::Points;
  if (name == "lines") return InputTopology::Lines;
  if (name == "triangles") return InputTopology::Triangles;
  return std::nullopt;  // lines_adjacency, triangles_adjacency: not lowered
}

std::optional<OutputTopology> ParseOutputTopology(std::string_view name) {
  if (name == "points") return OutputTopology::Points;
  if (name == "line_strip") return OutputTopology::LineStrip;
  if (name == "triangle_strip") return OutputTopology::TriangleStrip;
  return std::nullopt;
}

std::string Signature(Layout const& layout) {
  std::string text = "in=" + std::string(Name(layout.input)) + " out=" + std::string(Name(layout.output)) +
                     " max=" + std::to_string(layout.maxVertices);
  if (layout.step > 1) text += " step=" + std::to_string(layout.step);
  if (layout.cornerStreams) {
    text += " corner=";
    bool first = true;
    for (int i = 0; i < kCornerStreamCount; ++i) {
      if (!(layout.cornerStreams & Bit(static_cast<CornerStream>(i)))) continue;
      if (!first) text += "+";
      text += Name(static_cast<CornerStream>(i));
      first = false;
    }
    if (layout.packed) {
      text += " pack=";
      first = true;
      for (size_t i = 0; i < kCornerStreamCount; ++i) {
        if (!(layout.cornerStreams & Bit(static_cast<CornerStream>(i)))) continue;
        text += std::string(first ? "" : "+") + std::string(Name(static_cast<CornerStream>(i))) + ":" +
                std::to_string(layout.components[i]) + ":";
        for (int c = 1; c < Corners(layout.input); ++c)
          if (layout.packedCorners[i] & (1u << c)) text += std::to_string(c);
        if (!layout.packedCorners[i]) text += "0";
        first = false;
      }
    }
  }
  return text;
}

std::optional<Layout> Merge(Layout const& a, Layout const& b) {
  if (a.input != b.input || a.output != b.output) return std::nullopt;
  if (a == b) return a;
  Layout merged;
  merged.input = a.input;
  merged.output = a.output;
  merged.maxVertices = std::max(a.maxVertices, b.maxVertices);
  // A layout of one element has nothing to step over: it fits any step.
  auto const stepOf = [](Layout const& layout, Layout const& other) {
    return ElementsPerPrimitive(layout) <= 1 ? other.step : layout.step;
  };
  merged.step = stepOf(a, b) == stepOf(b, a) ? stepOf(a, b) : 1;
  merged.cornerStreams = static_cast<uint8_t>(a.cornerStreams | b.cornerStreams);
  if (CornerSlots(merged)) return merged;  // whole channels fit
  merged.packed = true;
  uint8_t const every = static_cast<uint8_t>(((1u << Corners(a.input)) - 1) & ~1u);
  for (size_t i = 0; i < kCornerStreamCount; ++i)
    for (Layout const* layout : {&a, &b}) {
      if (!(layout->cornerStreams & Bit(static_cast<CornerStream>(i)))) continue;
      merged.components[i] = std::max(merged.components[i], layout->packed ? layout->components[i] : uint8_t{4});
      merged.packedCorners[i] =
          static_cast<uint8_t>(merged.packedCorners[i] | (layout->packed ? layout->packedCorners[i] : every));
    }
  if (!PackedSlots(merged)) return std::nullopt;
  return merged;
}

std::optional<Layout> ParseSignature(std::string_view text) {
  auto in = Field(text, "in");
  auto out = Field(text, "out");
  auto max = Field(text, "max");
  if (!in || !out || !max) return std::nullopt;
  auto input = ParseInputTopology(*in);
  auto output = ParseOutputTopology(*out);
  int vertices = 0;
  auto const parsed = std::from_chars(max->data(), max->data() + max->size(), vertices);
  if (!input || !output || parsed.ec != std::errc() || parsed.ptr != max->data() + max->size() || vertices < 1 ||
      vertices > 64)
    return std::nullopt;
  Layout layout;
  layout.input = *input;
  layout.output = *output;
  layout.maxVertices = vertices;
  if (ElementsPerPrimitive(layout) == 0) return std::nullopt;
  if (auto step = Field(text, "step")) {
    // The only step the lowering writes.
    if (CornersPerElement(*output) < 2 || *step != std::to_string(CornersPerElement(*output))) return std::nullopt;
    layout.step = CornersPerElement(*output);
  }
  if (auto corner = Field(text, "corner")) {
    if (layout.input == InputTopology::Points || corner->empty()) return std::nullopt;
    std::string_view rest = *corner;
    while (!rest.empty()) {
      auto const plus = rest.find('+');
      auto const part = rest.substr(0, plus);
      bool known = false;
      for (int i = 0; i < kCornerStreamCount; ++i) {
        auto const stream = static_cast<CornerStream>(i);
        if (Name(stream) != part) continue;
        if (layout.cornerStreams & Bit(stream)) return std::nullopt;  // listed twice
        layout.cornerStreams |= Bit(stream);
        known = true;
      }
      if (!known) return std::nullopt;
      if (plus == std::string_view::npos) break;
      rest = rest.substr(plus + 1);
      if (rest.empty()) return std::nullopt;
    }
    if (auto pack = Field(text, "pack")) {
      // "name:components:corners" for exactly the corner streams, in order.
      layout.packed = true;
      std::string_view entries = *pack;
      for (size_t i = 0; i < kCornerStreamCount; ++i) {
        auto const stream = static_cast<CornerStream>(i);
        if (!(layout.cornerStreams & Bit(stream))) continue;
        std::string_view entry = entries.substr(0, entries.find('+'));
        entries.remove_prefix(std::min(entries.size(), entry.size() + 1));
        std::string_view const name = Name(stream);
        if (entry.size() < name.size() + 4 || entry.substr(0, name.size()) != name || entry[name.size()] != ':' ||
            entry[name.size() + 2] != ':')
          return std::nullopt;
        char const width = entry[name.size() + 1];
        if (width < '1' || width > '4') return std::nullopt;
        layout.components[i] = static_cast<uint8_t>(width - '0');
        auto const list = entry.substr(name.size() + 3);
        if (list == "0") continue;
        for (char c : list) {
          int const corner = c - '0';
          if (corner < 1 || corner >= Corners(layout.input) || (layout.packedCorners[i] & (1u << corner))) return std::nullopt;
          layout.packedCorners[i] = static_cast<uint8_t>(layout.packedCorners[i] | (1u << corner));
        }
      }
      if (!entries.empty() || pack->back() == '+' || !PackedSlots(layout)) return std::nullopt;
    } else if (!CornerSlots(layout)) {
      return std::nullopt;
    }
  } else if (Field(text, "pack")) {
    return std::nullopt;
  }
  return layout;
}

Primitives SourcePrimitives(SourceTopology topology, int32_t const* indices, size_t count, uint32_t vertexCount,
                            InputTopology input) {
  Primitives out;
  auto refuse = [&](std::string why) {
    out.ok = false;
    out.reason = std::move(why);
    out.corners.clear();
    out.count = 0;
    return out;
  };
  bool const fits = (input == InputTopology::Triangles &&
                     (topology == SourceTopology::Triangles || topology == SourceTopology::Quads)) ||
                    (input == InputTopology::Lines &&
                     (topology == SourceTopology::Lines || topology == SourceTopology::LineStrip)) ||
                    (input == InputTopology::Points && topology == SourceTopology::Points);
  if (!fits)
    return refuse("the submesh is drawn as " + std::string(Name(topology)) + ", but the geometry stage takes " +
                  std::string(Name(input)));
  if (count > 0 && indices == nullptr) return refuse("the submesh has no index data");
  for (size_t i = 0; i < count; ++i)
    if (indices[i] < 0 || static_cast<uint32_t>(indices[i]) >= vertexCount)
      return refuse("index " + std::to_string(indices[i]) + " is outside the mesh's " + std::to_string(vertexCount) +
                    " vertices");
  auto push = [&](std::initializer_list<int32_t> corners) {
    for (int32_t v : corners) out.corners.push_back(static_cast<uint32_t>(v));
    out.count++;
  };
  switch (topology) {
    case SourceTopology::Triangles:
      if (count % 3 != 0) return refuse("a triangle index list that is not a multiple of 3");
      out.corners.reserve(count);
      for (size_t i = 0; i < count; i += 3) push({indices[i], indices[i + 1], indices[i + 2]});
      break;
    case SourceTopology::Quads:
      if (count % 4 != 0) return refuse("a quad index list that is not a multiple of 4");
      out.corners.reserve(count / 4 * 6);
      for (size_t i = 0; i < count; i += 4) {
        push({indices[i], indices[i + 1], indices[i + 2]});
        push({indices[i], indices[i + 2], indices[i + 3]});
      }
      break;
    case SourceTopology::Lines:
      if (count % 2 != 0) return refuse("a line index list that is not a multiple of 2");
      out.corners.reserve(count);
      for (size_t i = 0; i < count; i += 2) push({indices[i], indices[i + 1]});
      break;
    case SourceTopology::LineStrip:
      if (count >= 2) out.corners.reserve((count - 1) * 2);
      for (size_t i = 0; i + 1 < count; ++i) push({indices[i], indices[i + 1]});
      break;
    case SourceTopology::Points:
      out.corners.reserve(count);
      for (size_t i = 0; i < count; ++i) push({indices[i]});
      break;
  }
  out.ok = true;
  return out;
}

uint64_t BytesPerVertex(Layout const& layout, Streams const& streams) {
  uint64_t bytes = 12;                                                  // position
  bytes += 16;                                                          // UV4 selector
  bytes += 16ull * static_cast<uint64_t>(CornerChannels(layout.input));  // UV5..7 corners
  if (streams.normals) bytes += 12;
  if (streams.tangents) bytes += 16;
  if (streams.colors) bytes += 4;
  int const uv = streams.uvChannels < 0 ? 0 : (streams.uvChannels > 4 ? 4 : streams.uvChannels);
  bytes += 8ull * static_cast<uint64_t>(uv);
  if (layout.input != InputTopology::Points && layout.cornerStreams) {
    for (int i = 0; i < kCornerStreamCount; ++i)
      if (layout.cornerStreams & Bit(static_cast<CornerStream>(i))) bytes += 16;  // corner 0, own channel
    if (auto slots = CornerSlots(layout)) bytes += 16ull * slots->size();
    if (auto slots = PackedSlots(layout)) {
      uint8_t carriers = 0;
      for (auto const& slot : *slots) {
        if (slot.positionCorner >= 0) continue;  // in a channel counted already
        if (!(carriers & Bit(slot.carrier))) bytes += 16;
        carriers |= Bit(slot.carrier);
      }
    }
  }
  return bytes;
}

Plan MakePlan(std::vector<uint64_t> const& primitivesPerSubmesh, Layout const& layout, Streams const& streams,
              Budget const& budget, uint64_t levelBytesInUse) {
  Plan plan;
  auto refuse = [&](std::string why) {
    plan.ok = false;
    plan.reason = std::move(why);
    return plan;
  };
  uint64_t const perPrimitive = static_cast<uint64_t>(VerticesPerPrimitive(layout));
  if (perPrimitive == 0)
    return refuse("max_vertices " + std::to_string(layout.maxVertices) + " cannot draw a single " +
                  std::string(Name(layout.output)) + " element");
  for (uint64_t submesh : primitivesPerSubmesh) {
    // The selector stores the primitive number as a float.
    if (submesh >= (1ull << 24)) return refuse("a submesh with 2^24 or more primitives");
    if (!CheckedAdd(plan.primitives, submesh, plan.primitives)) return refuse("the primitive count overflows");
  }
  if (plan.primitives == 0) return refuse("the mesh has no primitives the geometry stage takes");
  if (!CheckedMul(plan.primitives, perPrimitive, plan.vertices)) return refuse("the vertex count overflows");
  plan.indices = plan.vertices;  // one index per expanded vertex
  plan.index32 = plan.vertices > 65535;
  uint64_t vertexBytes = 0, indexBytes = 0;
  if (!CheckedMul(plan.vertices, BytesPerVertex(layout, streams), vertexBytes) ||
      !CheckedMul(plan.indices, plan.index32 ? 4u : 2u, indexBytes) ||
      !CheckedAdd(vertexBytes, indexBytes, plan.bytes))
    return refuse("the byte size overflows");
  if (plan.vertices > budget.maxVerticesPerMesh)
    return refuse(Number(plan.vertices) + " expanded vertices, over the per-mesh budget of " +
                  Number(budget.maxVerticesPerMesh));
  if (plan.indices > budget.maxIndicesPerMesh)
    return refuse(Number(plan.indices) + " expanded indices, over the per-mesh budget of " +
                  Number(budget.maxIndicesPerMesh));
  if (plan.bytes > budget.maxBytesPerMesh)
    return refuse(Number(plan.bytes) + " bytes, over the per-mesh budget of " + Number(budget.maxBytesPerMesh));
  uint64_t level = 0;
  if (!CheckedAdd(levelBytesInUse, plan.bytes, level) || level > budget.maxBytesPerLevel)
    return refuse(Number(plan.bytes) + " bytes would take this level's V4 meshes to " + Number(level) +
                  ", over the per-level budget of " + Number(budget.maxBytesPerLevel));
  plan.ok = true;
  return plan;
}

std::array<float, 4> Encode(Selector const& selector) {
  return {static_cast<float>(selector.element), static_cast<float>(selector.corner),
          static_cast<float>(selector.primitive), kV4Mark};
}

std::optional<Selector> Decode(std::array<float, 4> const& uv4) {
  if (!(uv4[3] > 1.5f)) return std::nullopt;
  for (int i = 0; i < 3; ++i)
    if (!std::isfinite(uv4[i]) || uv4[i] < 0.0f) return std::nullopt;
  return Selector{static_cast<int>(uv4[0] + 0.5f), static_cast<int>(uv4[1] + 0.5f),
                  static_cast<uint32_t>(uv4[2] + 0.5f)};
}

EmissionRecord RecordOf(std::string_view operations, int maxVertices) {
  EmissionRecord record;
  int strip = 0;
  for (char op : operations) {
    if (op == 'E') {
      if (static_cast<int>(record.stripPosition.size()) < maxVertices) record.stripPosition.push_back(strip);
      strip++;
    } else if (op == 'P') {
      strip = 0;
    }
  }
  return record;
}

std::vector<DrawnPrimitive> StripToList(OutputTopology output, std::string_view operations, int maxVertices) {
  std::vector<DrawnPrimitive> drawn;
  std::vector<int> strip;
  int emitted = 0;
  auto flush = [&]() {
    int const n = static_cast<int>(strip.size());
    switch (output) {
      case OutputTopology::Points:
        for (int i = 0; i < n; ++i) drawn.push_back({{strip[i], 0, 0}, 1});
        break;
      case OutputTopology::LineStrip:
        for (int i = 0; i + 1 < n; ++i) drawn.push_back({{strip[i], strip[i + 1], 0}, 2});
        break;
      case OutputTopology::TriangleStrip:
        for (int i = 0; i + 2 < n; ++i) {
          if (i % 2 == 0) drawn.push_back({{strip[i], strip[i + 1], strip[i + 2]}, 3});
          else drawn.push_back({{strip[i + 1], strip[i], strip[i + 2]}, 3});
        }
        break;
    }
    strip.clear();
  };
  for (char op : operations) {
    if (op == 'E') {
      // Vertices past max_vertices are undefined in GL; the lowering drops them.
      if (emitted < maxVertices) strip.push_back(emitted);
      emitted++;
    } else if (op == 'P') {
      flush();
    }
  }
  flush();
  return drawn;
}

int ResolveCorner(Layout const& layout, EmissionRecord const& record, int element, int corner) {
  auto const& pos = record.stripPosition;
  int const n = static_cast<int>(pos.size());
  int const e = element;
  if (e < 0 || corner < 0 || corner >= CornersPerElement(layout.output)) return -1;
  switch (layout.output) {
    case OutputTopology::Points:
      return e < n ? e : -1;
    case OutputTopology::LineStrip:
      if (e + 1 >= n || pos[e + 1] != pos[e] + 1) return -1;
      return e + corner;
    case OutputTopology::TriangleStrip: {
      if (e + 2 >= n || pos[e + 2] != pos[e] + 2) return -1;
      bool const odd = (pos[e] & 1) != 0;
      if (corner == 2) return e + 2;
      if (corner == 0) return odd ? e + 1 : e;
      return odd ? e : e + 1;
    }
  }
  return -1;
}

std::vector<DrawnPrimitive> ResolveElements(Layout const& layout, EmissionRecord const& record) {
  std::vector<DrawnPrimitive> drawn;
  int const corners = CornersPerElement(layout.output);
  for (int e = 0; e < ElementsPerPrimitive(layout); ++e) {
    DrawnPrimitive primitive;
    primitive.corners = corners;
    bool ok = true;
    for (int c = 0; c < corners && ok; ++c) {
      primitive.slots[static_cast<size_t>(c)] = ResolveCorner(layout, record, e, c);
      ok = primitive.slots[static_cast<size_t>(c)] >= 0;
    }
    if (ok) drawn.push_back(primitive);
  }
  return drawn;
}

}  // namespace Vivify::GeometryExpansion
