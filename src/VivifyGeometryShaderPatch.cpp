// CPU mesh patch for the opt-in geometry-shader fallback. The converter moves
// a supported triangle-in/three-vertex geometry stage into the vertex stage
// (VivifyGeometryLowering.hpp). Each matching renderer gets a mesh copy in
// which every triangle has its own three vertices, each carrying all three
// corners (UV channels 5, 6 and 7) and its own corner index (UV channel 4).
// Other topologies and unsupported geometry programs continue through the
// converter's plain-mesh fallback; this patch cannot emulate arbitrary GS code.
//
// V4 (docs/GEOMETRY_CPU_PATCH_V4.md): a shader lowered by LowerGeometryV4
// carries a layout signature. Its renderers get a mesh in which every source
// primitive (point, line or triangle, from triangle, quad, line, line-strip
// or point submeshes) becomes ElementsPerPrimitive(layout) output elements,
// each vertex carrying its selector in UV4 (w = 2) and the primitive's
// corners in UV5 onwards. Expansion is refused, and the renderer keeps its
// plain mesh, rather than going over the per-mesh or per-level budget.

#include "VivifyLoweredGeometry.hpp"

#include <mutex>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <optional>
#include <array>
#include <vector>

#include "VivifyGeometryExpansion.hpp"
#include "VivifyRuntimeInternal.hpp"
#include "VivifySeparateEye.hpp"
#include "UnityEngine/Bounds.hpp"
#include "UnityEngine/Application.hpp"
#include "UnityEngine/Color.hpp"
#include "UnityEngine/Color32.hpp"
#include "System/Collections/Generic/List_1.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Material.hpp"
#include "UnityEngine/Mesh.hpp"
#include "UnityEngine/MeshFilter.hpp"
#include "UnityEngine/MeshRenderer.hpp"
#include "UnityEngine/MeshTopology.hpp"
#include "UnityEngine/Rendering/IndexFormat.hpp"
#include "UnityEngine/Renderer.hpp"
#include "UnityEngine/Shader.hpp"
#include "UnityEngine/SkinnedMeshRenderer.hpp"
#include "UnityEngine/Vector2.hpp"
#include "UnityEngine/Vector3.hpp"
#include "UnityEngine/Vector4.hpp"

namespace Vivify::LoweredGeometry {
namespace {
std::mutex gNamesMutex;
std::set<std::string> gShaderNames;
std::string gSelectedLevel;
std::set<std::string> gLevelGeometryShaderNames;
struct SuspendedRenderer { SafePtrUnity<UnityEngine::Renderer> renderer; bool wasEnabled = true; };
std::vector<SuspendedRenderer> gSuspendedRenderers;
enum class WatchdogState { Monitoring, RetryDisable, RequestExit, AwaitExit, Latched, FailedSafe };
WatchdogState gWatchdogState = WatchdogState::Monitoring;
float gLowFpsSeconds = 0.0f;
int gLowFpsFrames = 0;
int gStallFramesInRow = 0;
int gExitFrames = 0;
bool gPauseRequested = false;
bool gGeometryDisabledForLevel = false;

struct Prepared {
  SafePtrUnity<UnityEngine::Mesh> source;
  SafePtrUnity<UnityEngine::Mesh> mesh;  // null: the source could not be prepared
};
std::unordered_map<UnityEngine::Mesh*, Prepared> gPrepared;
namespace GX = Vivify::GeometryExpansion;
// V4: shader name -> layout; nullopt for a shader whose variants disagree.
std::map<std::string, std::optional<GX::Layout>> gV4Layouts;
// V4 meshes by (source mesh, layout signature), and what they cost.
std::map<std::pair<UnityEngine::Mesh*, std::string>, Prepared> gPreparedV4;
uint64_t gV4BytesInUse = 0;
std::map<UnityEngine::Mesh*, uint64_t> gV4Bytes;
bool gPruneV4 = false;  // set on level change (any thread), done on the main thread
std::set<UnityEngine::Mesh*> gOurs;
std::set<std::string> gReported;
int gMeshesMade = 0;

void ReportOnce(std::string const& key, std::string const& text) {
  if (gReported.insert(key).second) PaperLogger.info("{}", text);
}

bool UsesLoweredShader(UnityEngine::Renderer* renderer) {
  auto materials = renderer->get_sharedMaterials();
  if (!materials) return false;
  std::lock_guard lock(gNamesMutex);
  if (gShaderNames.empty()) return false;
  for (int i = 0; i < materials.size(); i++) {
    auto* material = materials[i].unsafePtr();
    if (!IsManagedAlive(material)) continue;
    auto shader = material->get_shader();
    if (!IsManagedAlive(shader.unsafePtr())) continue;
    if (gShaderNames.contains(static_cast<std::string>(shader->get_name()))) return true;
  }
  return false;
}

bool UsesAnyGeometryShader(UnityEngine::Renderer* renderer, std::unordered_set<std::string> const& names) {
  if (!renderer || !renderer->get_enabled()) return false;
  auto gameObject = renderer->get_gameObject();
  if (!IsManagedAlive(gameObject.unsafePtr()) || !gameObject->get_activeInHierarchy()) return false;
  auto materials = renderer->get_sharedMaterials();
  bool uses = false;
  for (int i = 0; materials && i < materials.size(); ++i) {
    auto* material = materials[i].unsafePtr();
    if (!IsManagedAlive(material)) continue;
    auto* shader = material->get_shader().unsafePtr();
    if (!IsManagedAlive(shader)) continue;
    if (!names.contains(static_cast<std::string>(shader->get_name()))) continue;
    // A geometry stage proven to draw nothing in a perspective camera (AreaLit's
    // light-mesh pass, drawn only by the map's orthographic light camera) costs
    // the headset view nothing. Suspending it emptied AreaLit's light texture,
    // and Through The Screen's room stayed black for the whole map once the
    // watchdog had tripped. SeparateEye::SuspendStalledGeometryEffects already
    // keeps these (0.16.8); the low-FPS watchdog now does too.
    if (SeparateEye::DrawsNothingInPerspective(material)) continue;
    uses = true;
  }
  return uses;
}

std::unordered_set<std::string> GeometryNamesSnapshot() {
  std::unordered_set<std::string> names;
  std::lock_guard lock(gNamesMutex);
  names.insert(gLevelGeometryShaderNames.begin(), gLevelGeometryShaderNames.end());
  names.insert(gShaderNames.begin(), gShaderNames.end());
  return names;
}

int CountEnabledGeometryRenderers(std::unordered_set<std::string> const& names) {
  int enabled = 0;
  auto renderers = UnityEngine::Object::FindObjectsOfType<UnityEngine::Renderer*>();
  for (int i = 0; renderers && i < renderers.size(); ++i) {
    try {
      if (UsesAnyGeometryShader(renderers[i], names)) ++enabled;
    } catch (...) {}
  }
  return enabled;
}

bool DisableRenderer(UnityEngine::Renderer* renderer) {
  if (!UsesAnyGeometryShader(renderer, GeometryNamesSnapshot())) return false;
  bool tracked = false;
  for (auto const& old : gSuspendedRenderers)
    if (old.renderer && old.renderer.ptr() == renderer) { tracked = true; break; }
  if (!tracked) gSuspendedRenderers.push_back({renderer, renderer->get_enabled()});
  renderer->set_enabled(false);
  return !renderer->get_enabled();
}

void TerminateGameSafely(std::string const& reason) {
  gWatchdogState = WatchdogState::FailedSafe;
  // Last resort only: the next launch must not hang the same way.
  DisableGeometryShaderSettingsForWatchdog();
  PaperLogger.error("Vivify geometry watchdog: {}; geometry settings were saved disabled; closing the game as a last resort",
                    reason);
  FlushVivifyLogs();
  try {
    UnityEngine::Application::Quit();
  } catch (std::exception const& ex) {
    PaperLogger.error("Vivify geometry watchdog: Unity application quit request threw: {}", ex.what());
    FlushVivifyLogs();
  } catch (...) {
    PaperLogger.error("Vivify geometry watchdog: Unity application quit request threw");
    FlushVivifyLogs();
  }
}

void RequestGameMenuExit() {
  try {
    if (gPauseRequested) {
      auto managers = UnityEngine::Object::FindObjectsOfType<GlobalNamespace::PauseMenuManager*>();
      if (managers && managers.size() > 0 && IsManagedAlive(managers[0])) {
        managers[0]->MenuButtonPressed();
        gWatchdogState = WatchdogState::AwaitExit;
        gExitFrames = 0;
        return;
      }
      return;  // PauseController::Pause is still building the menu.
    }
    auto managers = UnityEngine::Object::FindObjectsOfType<GlobalNamespace::PauseMenuManager*>();
    if (managers && managers.size() > 0 && IsManagedAlive(managers[0])) {
      managers[0]->MenuButtonPressed();
      gWatchdogState = WatchdogState::AwaitExit;
      gExitFrames = 0;
      return;
    }
    auto controllers = UnityEngine::Object::FindObjectsOfType<GlobalNamespace::PauseController*>();
    if (controllers && controllers.size() > 0 && IsManagedAlive(controllers[0])) {
      controllers[0]->Pause();
      gPauseRequested = true;
      gWatchdogState = WatchdogState::RequestExit;
      gExitFrames = 0;
      PaperLogger.error("Vivify geometry watchdog: unable to suspend all geometry renderers; opened the game's pause menu to request a safe exit");
      FlushVivifyLogs();
      return;
    }
  } catch (std::exception const& ex) {
    PaperLogger.error("Vivify geometry watchdog: safe pause/exit request threw: {}", ex.what());
    TerminateGameSafely("safe pause-menu exit failed");
    return;
  } catch (...) {
    PaperLogger.error("Vivify geometry watchdog: safe pause/exit request threw");
    TerminateGameSafely("safe pause-menu exit failed");
    return;
  }
  TerminateGameSafely("no pause menu or pause controller was available for a safe map exit");
}

UnityEngine::Mesh* Expand(UnityEngine::Mesh* source) {
  std::string const name = static_cast<std::string>(source->get_name());
  if (!source->get_isReadable()) {
    ReportOnce("unreadable:" + name, fmt::format("Vivify lowered geometry: mesh '{}' is not readable; it draws as "
                                                 "the plain mesh", name));
    return nullptr;
  }
  int const subMeshes = source->get_subMeshCount();
  std::vector<ArrayW<int32_t>> triangles;
  size_t total = 0;
  for (int s = 0; s < subMeshes; s++) {
    if (source->GetTopology(s) != UnityEngine::MeshTopology::Triangles) {
      ReportOnce("topology:" + name, fmt::format("Vivify lowered geometry: mesh '{}' is not all triangles; it draws "
                                                 "as the plain mesh", name));
      return nullptr;
    }
    triangles.push_back(source->GetTriangles(s));
    total += triangles.back() ? triangles.back().size() : 0;
  }
  if (total == 0 || total > 3'000'000) return nullptr;
  auto vertices = source->get_vertices();
  if (!vertices || vertices.size() == 0) return nullptr;
  auto normals = source->get_normals();
  auto uv = source->get_uv();
  auto colors = source->get_colors32();
  bool const hasNormals = normals && normals.size() == vertices.size();
  bool const hasUv = uv && uv.size() == vertices.size();
  bool const hasColors = colors && colors.size() == vertices.size();

  auto const count = static_cast<il2cpp_array_size_t>(total);
  auto outVertices = ArrayW<UnityEngine::Vector3>(count);
  auto outNormals = hasNormals ? ArrayW<UnityEngine::Vector3>(count) : ArrayW<UnityEngine::Vector3>();
  auto outUv = hasUv ? ArrayW<UnityEngine::Vector2>(count) : ArrayW<UnityEngine::Vector2>();
  auto outColors = hasColors ? ArrayW<UnityEngine::Color32>(count) : ArrayW<UnityEngine::Color32>();
  ArrayW<UnityEngine::Vector4> corner[4] = {ArrayW<UnityEngine::Vector4>(count), ArrayW<UnityEngine::Vector4>(count),
                                            ArrayW<UnityEngine::Vector4>(count), ArrayW<UnityEngine::Vector4>(count)};
  std::vector<ArrayW<int32_t>> outTriangles;
  size_t at = 0;
  int const vertexCount = static_cast<int>(vertices.size());
  for (auto const& tri : triangles) {
    size_t const n = tri ? tri.size() : 0;
    auto indices = ArrayW<int32_t>(static_cast<il2cpp_array_size_t>(n));
    for (size_t t = 0; t + 2 < n; t += 3) {
      int idx[3] = {tri[t], tri[t + 1], tri[t + 2]};
      for (int& i : idx)
        if (i < 0 || i >= vertexCount) i = 0;
      UnityEngine::Vector4 points[3];
      for (int c = 0; c < 3; c++) {
        auto const& p = vertices[idx[c]];
        points[c] = UnityEngine::Vector4(p.x, p.y, p.z, 1.0f);
      }
      for (int c = 0; c < 3; c++) {
        size_t const v = at + t + c;
        outVertices[v] = vertices[idx[c]];
        if (hasNormals) outNormals[v] = normals[idx[c]];
        if (hasUv) outUv[v] = uv[idx[c]];
        if (hasColors) outColors[v] = colors[idx[c]];
        corner[0][v] = UnityEngine::Vector4(static_cast<float>(c), 0.0f, 0.0f, 1.0f);
        corner[1][v] = points[0];
        corner[2][v] = points[1];
        corner[3][v] = points[2];
        indices[t + c] = static_cast<int32_t>(v);
      }
    }
    outTriangles.push_back(indices);
    at += n;
  }

  auto* mesh = UnityEngine::Mesh::New_ctor();
  if (!IsManagedAlive(mesh)) return nullptr;
  mesh->set_name(StringW(name + " (Vivify per-triangle)"));
  if (total > 65535) mesh->set_indexFormat(UnityEngine::Rendering::IndexFormat::UInt32);
  mesh->SetVertices(outVertices);
  if (hasNormals) mesh->set_normals(outNormals);
  if (hasUv) mesh->set_uv(outUv);
  if (hasColors) mesh->set_colors32(outColors);
  for (int c = 0; c < 4; c++) mesh->SetUVs(4 + c, corner[c]);
  mesh->set_subMeshCount(subMeshes);
  for (int s = 0; s < subMeshes; s++) mesh->SetTriangles(outTriangles[static_cast<size_t>(s)], s, false);
  mesh->set_bounds(source->get_bounds());
  gMeshesMade++;
  return mesh;
}

UnityEngine::Mesh* PreparedFor(UnityEngine::Mesh* source) {
  if (gOurs.contains(source)) return source;
  if (auto it = gPrepared.find(source); it != gPrepared.end()) {
    if (it->second.source && IsManagedAlive(it->second.source.ptr())) {
      return it->second.mesh && IsManagedAlive(it->second.mesh.ptr()) ? it->second.mesh.ptr() : nullptr;
    }
    gPrepared.erase(it);  // a mesh from an unloaded bundle, its address reused
  }
  UnityEngine::Mesh* mesh = nullptr;
  try {
    mesh = Expand(source);
  } catch (...) {
    mesh = nullptr;
  }
  Prepared entry;
  entry.source = source;
  if (mesh) {
    entry.mesh = mesh;
    gOurs.insert(mesh);
  }
  gPrepared.erase(source);
  gPrepared.emplace(source, std::move(entry));
  return mesh;
}

// The V4 layout this renderer's materials need: nullopt when none of them is
// a V4 shader; a reason in `why` when they need different layouts.
std::optional<GX::Layout> V4LayoutFor(UnityEngine::Renderer* renderer, std::string& shaderName, std::string& why) {
  auto materials = renderer->get_sharedMaterials();
  if (!materials) return std::nullopt;
  std::lock_guard lock(gNamesMutex);
  if (gV4Layouts.empty()) return std::nullopt;
  std::optional<GX::Layout> found;
  for (int i = 0; i < materials.size(); i++) {
    auto* material = materials[i].unsafePtr();
    if (!IsManagedAlive(material)) continue;
    auto shader = material->get_shader();
    if (!IsManagedAlive(shader.unsafePtr())) continue;
    std::string const name = static_cast<std::string>(shader->get_name());
    auto it = gV4Layouts.find(name);
    if (it == gV4Layouts.end()) continue;
    shaderName = name;
    if (!it->second) {
      why = "its variants were lowered to different layouts";
      return std::nullopt;
    }
    if (found && !(*found == *it->second)) {
      why = "its materials need different V4 layouts";
      return std::nullopt;
    }
    found = it->second;
  }
  return found;
}

// One source stream as four floats per vertex, for the corner streams of a
// lines- or triangles-input V4 program. A stream the mesh lacks reads as the
// GPU's default attribute value.
std::vector<std::array<float, 4>> ReadCornerStream(UnityEngine::Mesh* source, GX::CornerStream stream, size_t vertexCount) {
  std::array<float, 4> const fallback =
      stream == GX::CornerStream::Color ? std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f} : std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f};
  std::vector<std::array<float, 4>> out(vertexCount, fallback);
  switch (stream) {
    case GX::CornerStream::Normal: {
      auto normals = source->get_normals();
      if (normals && normals.size() == vertexCount)
        for (size_t i = 0; i < vertexCount; ++i) out[i] = {normals[i].x, normals[i].y, normals[i].z, 1.0f};
      break;
    }
    case GX::CornerStream::Tangent: {
      auto tangents = source->get_tangents();
      if (tangents && tangents.size() == vertexCount)
        for (size_t i = 0; i < vertexCount; ++i) out[i] = {tangents[i].x, tangents[i].y, tangents[i].z, tangents[i].w};
      break;
    }
    case GX::CornerStream::Color: {
      auto colors = source->get_colors();
      if (colors && colors.size() == vertexCount)
        for (size_t i = 0; i < vertexCount; ++i) out[i] = {colors[i].r, colors[i].g, colors[i].b, colors[i].a};
      break;
    }
    default: {
      int const channel = static_cast<int>(stream) - static_cast<int>(GX::CornerStream::UV0);
      auto* list = System::Collections::Generic::List_1<UnityEngine::Vector4>::New_ctor();
      source->GetUVs(channel, list);
      auto const count = static_cast<size_t>(list->get_Count());
      if (count == vertexCount) {
        auto items = list->_items;
        for (size_t i = 0; i < vertexCount; ++i) out[i] = {items[i].x, items[i].y, items[i].z, items[i].w};
      }
      break;
    }
  }
  return out;
}

UnityEngine::Mesh* ExpandV4(UnityEngine::Mesh* source, GX::Layout const& layout, std::string const& shaderName) {
  std::string const name = static_cast<std::string>(source->get_name());
  std::string const signature = GX::Signature(layout);
  auto refuse = [&](std::string const& why) -> UnityEngine::Mesh* {
    ReportOnce("v4:" + name + "|" + signature + "|" + why,
               fmt::format("Vivify lowered geometry V4: mesh '{}' under '{}' ({}) draws as the plain mesh: {}", name,
                           shaderName, signature, why));
    return nullptr;
  };
  if (!source->get_isReadable()) return refuse("the mesh is not readable");
  auto vertices = source->get_vertices();
  if (!vertices || vertices.size() == 0) return refuse("the mesh has no vertices");
  uint32_t const vertexCount = static_cast<uint32_t>(vertices.size());
  int const subMeshes = source->get_subMeshCount();
  std::vector<GX::Primitives> primitives;
  std::vector<uint64_t> counts;
  for (int s = 0; s < subMeshes; s++) {
    auto const topology = static_cast<GX::SourceTopology>(static_cast<int32_t>(source->GetTopology(s)));
    auto indices = source->GetIndices(s);
    size_t const n = indices ? indices.size() : 0;
    auto p = GX::SourcePrimitives(topology, n ? &indices[0] : nullptr, n, vertexCount, layout.input);
    if (!p.ok) return refuse(fmt::format("submesh {} ({}, {} indices): {}", s, GX::Name(topology), n, p.reason));
    counts.push_back(p.count);
    primitives.push_back(std::move(p));
  }
  bool const points = layout.input == GX::InputTopology::Points;
  auto normals = points ? source->get_normals() : ArrayW<UnityEngine::Vector3>();
  auto tangents = points ? source->get_tangents() : ArrayW<UnityEngine::Vector4>();
  auto colors = points ? source->get_colors32() : ArrayW<UnityEngine::Color32>();
  ArrayW<UnityEngine::Vector2> uvs[4];
  if (points) {
    uvs[0] = source->get_uv();
    uvs[1] = source->get_uv2();
    uvs[2] = source->get_uv3();
    uvs[3] = source->get_uv4();
  }
  GX::Streams streams;
  streams.normals = normals && normals.size() == vertices.size();
  streams.tangents = tangents && tangents.size() == vertices.size();
  streams.colors = colors && colors.size() == vertices.size();
  for (int c = 0; c < 4; ++c)
    if (uvs[c] && uvs[c].size() == vertices.size()) streams.uvChannels = c + 1;
  GX::Budget const budget;
  auto const plan = GX::MakePlan(counts, layout, streams, budget, gV4BytesInUse);
  if (!plan.ok) return refuse(plan.reason);
  auto const cornerSlots = GX::CornerSlots(layout);
  auto const packedSlots = GX::PackedSlots(layout);
  if (!cornerSlots || !packedSlots) return refuse("the program reads more corner streams than the mesh has free channels");
  // Corner streams: each read stream's source data, and an output channel
  // per read stream (corner 0) and per carrier (corners 1..).
  std::vector<std::vector<std::array<float, 4>>> cornerSource(GX::kCornerStreamCount);
  std::vector<ArrayW<UnityEngine::Vector4>> cornerOut(GX::kCornerStreamCount);
  if (!points)
    for (int i = 0; i < GX::kCornerStreamCount; ++i) {
      auto const stream = static_cast<GX::CornerStream>(i);
      if (!(layout.cornerStreams & GX::Bit(stream))) continue;
      cornerSource[static_cast<size_t>(i)] = ReadCornerStream(source, stream, vertices.size());
    }

  auto const count = static_cast<il2cpp_array_size_t>(plan.vertices);
  auto outVertices = ArrayW<UnityEngine::Vector3>(count);
  auto outNormals = streams.normals ? ArrayW<UnityEngine::Vector3>(count) : ArrayW<UnityEngine::Vector3>();
  auto outTangents = streams.tangents ? ArrayW<UnityEngine::Vector4>(count) : ArrayW<UnityEngine::Vector4>();
  auto outColors = streams.colors ? ArrayW<UnityEngine::Color32>(count) : ArrayW<UnityEngine::Color32>();
  ArrayW<UnityEngine::Vector2> outUvs[4];
  for (int c = 0; c < streams.uvChannels; ++c)
    if (uvs[c] && uvs[c].size() == vertices.size()) outUvs[c] = ArrayW<UnityEngine::Vector2>(count);
  auto const vec4s = [&](GX::CornerStream stream) {
    auto& slot = cornerOut[static_cast<size_t>(stream)];
    if (!slot) slot = ArrayW<UnityEngine::Vector4>(count);
    return slot;
  };
  if (!points)
    for (int i = 0; i < GX::kCornerStreamCount; ++i)
      if (layout.cornerStreams & GX::Bit(static_cast<GX::CornerStream>(i))) vec4s(static_cast<GX::CornerStream>(i));
  for (auto const& slot : *cornerSlots) vec4s(slot.carrier);
  for (auto const& slot : *packedSlots)
    if (slot.positionCorner < 0) vec4s(slot.carrier);
  int const channels = 1 + GX::CornerChannels(layout.input);
  std::vector<ArrayW<UnityEngine::Vector4>> selector;
  for (int c = 0; c < channels; ++c) selector.push_back(ArrayW<UnityEngine::Vector4>(count));
  std::vector<ArrayW<int32_t>> outIndices;
  int const corners = GX::Corners(layout.input);
  size_t at = 0;
  for (auto const& p : primitives) {
    size_t const first = at;
    GX::ForEachExpandedVertex(p, layout, [&](size_t, uint32_t const* corner, GX::Selector const& s) {
      size_t const v = at++;
      uint32_t const own = corner[0];
      outVertices[v] = vertices[own];
      if (streams.normals) outNormals[v] = normals[own];
      if (streams.tangents) outTangents[v] = tangents[own];
      if (streams.colors) outColors[v] = colors[own];
      for (int c = 0; c < streams.uvChannels; ++c)
        if (outUvs[c]) outUvs[c][v] = uvs[c][own];
      auto const uv4 = GX::Encode(s);
      selector[0][v] = UnityEngine::Vector4(uv4[0], uv4[1], uv4[2], uv4[3]);
      for (int c = 1; c < channels && c <= corners; ++c) {
        auto const& q = vertices[corner[c - 1]];
        selector[static_cast<size_t>(c)][v] = UnityEngine::Vector4(q.x, q.y, q.z, 1.0f);
      }
      auto const put = [&](GX::CornerStream to, GX::CornerStream from, uint32_t vertex) {
        auto const& f = cornerSource[static_cast<size_t>(from)][vertex];
        cornerOut[static_cast<size_t>(to)][v] = UnityEngine::Vector4(f[0], f[1], f[2], f[3]);
      };
      if (!points) {
        for (int i = 0; i < GX::kCornerStreamCount; ++i) {
          auto const stream = static_cast<GX::CornerStream>(i);
          if (layout.cornerStreams & GX::Bit(stream)) put(stream, stream, corner[0]);
        }
        for (auto const& slot : *cornerSlots)
          if (slot.corner < corners) put(slot.carrier, slot.source, corner[slot.corner]);
        for (auto const& slot : *packedSlots) {
          float const value = cornerSource[static_cast<size_t>(slot.source)][corner[slot.corner]]
                                          [static_cast<size_t>(slot.component)];
          auto& carrier = slot.positionCorner >= 0 ? selector[static_cast<size_t>(slot.positionCorner) + 1][v]
                                                   : cornerOut[static_cast<size_t>(slot.carrier)][v];
          switch (slot.carrierComponent) {
            case 0: carrier.x = value; break;
            case 1: carrier.y = value; break;
            case 2: carrier.z = value; break;
            default: carrier.w = value; break;
          }
        }
      }
    });
    auto indices = ArrayW<int32_t>(static_cast<il2cpp_array_size_t>(at - first));
    for (size_t i = first; i < at; ++i) indices[i - first] = static_cast<int32_t>(i);
    outIndices.push_back(indices);
  }
  if (at != plan.vertices) return refuse("internal: the expansion did not match its plan");

  auto* mesh = UnityEngine::Mesh::New_ctor();
  if (!IsManagedAlive(mesh)) return refuse("a mesh could not be created");
  mesh->set_name(StringW(name + " (Vivify V4 " + signature + ")"));
  if (plan.index32) mesh->set_indexFormat(UnityEngine::Rendering::IndexFormat::UInt32);
  mesh->SetVertices(outVertices);
  if (streams.normals) mesh->set_normals(outNormals);
  if (streams.tangents) mesh->set_tangents(outTangents);
  if (streams.colors) mesh->set_colors32(outColors);
  if (outUvs[0]) mesh->set_uv(outUvs[0]);
  if (outUvs[1]) mesh->set_uv2(outUvs[1]);
  if (outUvs[2]) mesh->set_uv3(outUvs[2]);
  if (outUvs[3]) mesh->set_uv4(outUvs[3]);
  for (int i = 0; i < GX::kCornerStreamCount; ++i) {
    auto data = cornerOut[static_cast<size_t>(i)];
    if (!data) continue;
    switch (static_cast<GX::CornerStream>(i)) {
      case GX::CornerStream::Normal: {
        auto normals = ArrayW<UnityEngine::Vector3>(count);
        for (il2cpp_array_size_t k = 0; k < count; ++k) normals[k] = UnityEngine::Vector3(data[k].x, data[k].y, data[k].z);
        mesh->set_normals(normals);
        break;
      }
      case GX::CornerStream::Tangent:
        mesh->set_tangents(data);
        break;
      case GX::CornerStream::Color: {
        auto colors = ArrayW<UnityEngine::Color>(count);
        for (il2cpp_array_size_t k = 0; k < count; ++k)
          colors[k] = UnityEngine::Color(data[k].x, data[k].y, data[k].z, data[k].w);
        mesh->set_colors(colors);
        break;
      }
      default:
        mesh->SetUVs(i - static_cast<int>(GX::CornerStream::UV0), data);
        break;
    }
  }
  for (int c = 0; c < channels; c++) mesh->SetUVs(4 + c, selector[static_cast<size_t>(c)]);
  mesh->set_subMeshCount(subMeshes);
  auto const drawTopology =
      static_cast<UnityEngine::MeshTopology>(static_cast<int32_t>(GX::DrawTopology(layout.output)));
  for (int s = 0; s < subMeshes; s++) mesh->SetIndices(outIndices[static_cast<size_t>(s)], drawTopology, s, false);
  // A geometry stage may draw outside the source mesh (sprites, extrusion):
  // widen the culling bounds so it is not culled at the edge of view.
  auto const bounds = source->get_bounds();
  auto const& e = bounds.m_Extents;
  mesh->set_bounds(UnityEngine::Bounds(bounds.m_Center,
                                       UnityEngine::Vector3(e.x * 2.0f + 0.5f, e.y * 2.0f + 0.5f, e.z * 2.0f + 0.5f)));
  gV4BytesInUse += plan.bytes;
  gV4Bytes[mesh] = plan.bytes;
  gMeshesMade++;
  PaperLogger.info("Vivify lowered geometry V4: mesh '{}' under '{}' expanded {} -> {} vertices, {} indices, {} KiB "
                   "({} KiB this level)",
                   name, shaderName, vertexCount, plan.vertices, plan.indices, plan.bytes >> 10, gV4BytesInUse >> 10);
  return mesh;
}

UnityEngine::Mesh* PreparedForV4(UnityEngine::Mesh* source, GX::Layout const& layout, std::string const& shaderName) {
  auto const key = std::make_pair(source, GX::Signature(layout));
  if (auto it = gPreparedV4.find(key); it != gPreparedV4.end()) {
    if (it->second.source && IsManagedAlive(it->second.source.ptr()))
      return it->second.mesh && IsManagedAlive(it->second.mesh.ptr()) ? it->second.mesh.ptr() : nullptr;
    gPreparedV4.erase(it);
  }
  UnityEngine::Mesh* mesh = nullptr;
  try {
    mesh = ExpandV4(source, layout, shaderName);
  } catch (...) {
    mesh = nullptr;
  }
  Prepared entry;
  entry.source = source;
  if (mesh) {
    entry.mesh = mesh;
    gOurs.insert(mesh);
  }
  gPreparedV4.emplace(key, std::move(entry));
  return mesh;
}

// On a level change: free the V4 meshes of maps that are gone (their source
// mesh unloaded with the bundle) and give their bytes back to the budget.
void PruneV4() {
  for (auto it = gPreparedV4.begin(); it != gPreparedV4.end();) {
    bool const alive = it->second.source && IsManagedAlive(it->second.source.ptr());
    if (alive) {
      ++it;
      continue;
    }
    if (it->second.mesh && IsManagedAlive(it->second.mesh.ptr())) {
      auto* mesh = it->second.mesh.ptr();
      if (auto bytes = gV4Bytes.find(mesh); bytes != gV4Bytes.end()) {
        gV4BytesInUse -= std::min(gV4BytesInUse, bytes->second);
        gV4Bytes.erase(bytes);
      }
      gOurs.erase(mesh);
      try {
        UnityEngine::Object::Destroy(mesh);
      } catch (...) {}
    }
    it = gPreparedV4.erase(it);
  }
}
}  // namespace

void NoteShaders(std::vector<std::string> const& names) {
  if (names.empty()) return;
  std::lock_guard lock(gNamesMutex);
  for (auto const& name : names) gShaderNames.insert(name);
}

void NoteV4Shaders(std::map<std::string, std::string> const& layouts) {
  if (layouts.empty()) return;
  std::lock_guard lock(gNamesMutex);
  for (auto const& [name, signature] : layouts) {
    auto layout = GX::ParseSignature(signature);
    auto [it, added] = gV4Layouts.emplace(name, layout);
    if (!added && (!it->second || !layout || !(*it->second == *layout))) it->second = std::nullopt;
  }
}

void SelectLevel(std::string const& levelPath) {
  RestoreSuspendedGeometryRenderers();
  ResetLowFpsWatchdog();
  std::lock_guard lock(gNamesMutex);
  gPruneV4 = true;
  gSelectedLevel = levelPath;
  gLevelGeometryShaderNames.clear();
  gGeometryDisabledForLevel = false;
}

void NoteGeometryShaders(std::string const& levelPath, std::vector<std::string> const& names) {
  if (levelPath.empty() || names.empty()) return;
  std::lock_guard lock(gNamesMutex);
  if (levelPath != gSelectedLevel) return;
  for (auto const& name : names) if (!name.empty()) gLevelGeometryShaderNames.insert(name);
}

bool HasGeometryShaders() {
  std::lock_guard lock(gNamesMutex);
  return !gLevelGeometryShaderNames.empty();
}

SuspendResult SuspendGeometryRenderers() {
  SuspendResult result;
  // SeparateEye swaps the live renderer materials to per-eye donor shaders.
  // Their names no longer match the source bundle inventory below, so use its
  // source-material-aware suspension path before checking live renderers.
  try {
    for (auto const& shader : SeparateEye::SuspendStalledGeometryEffects())
      PaperLogger.warn("Vivify geometry watchdog: suspended separate-eye geometry shader '{}'", shader);
  } catch (std::exception const& ex) {
    PaperLogger.warn("Vivify geometry watchdog: separate-eye geometry suspension failed: {}", ex.what());
  } catch (...) {
    PaperLogger.warn("Vivify geometry watchdog: separate-eye geometry suspension failed");
  }
  auto const names = GeometryNamesSnapshot();
  if (names.empty()) return result;
  auto renderers = UnityEngine::Object::FindObjectsOfType<UnityEngine::Renderer*>();
  for (int i = 0; renderers && i < renderers.size(); ++i) {
    auto* renderer = renderers[i];
    try {
      if (!UsesAnyGeometryShader(renderer, names)) continue;
      ++result.matched;
      bool tracked = false;
      for (auto const& old : gSuspendedRenderers)
        if (old.renderer && old.renderer.ptr() == renderer) { tracked = true; break; }
      if (!tracked) gSuspendedRenderers.push_back({renderer, renderer->get_enabled()});
      renderer->set_enabled(false);
      if (!renderer->get_enabled()) ++result.disabled;
    } catch (...) {}
  }
  result.remaining = CountEnabledGeometryRenderers(names);
  return result;
}

void RestoreSuspendedGeometryRenderers() {
  for (auto const& old : gSuspendedRenderers) {
    try {
      if (old.renderer && IsManagedAlive(old.renderer.ptr())) old.renderer->set_enabled(old.wasEnabled);
    } catch (...) {}
  }
  gSuspendedRenderers.clear();
}

void ReapplySuspensionIfGuarded() {
  if (gGeometryDisabledForLevel) SuspendGeometryRenderers();
}

void ResetLowFpsWatchdog() {
  gWatchdogState = WatchdogState::Monitoring;
  gLowFpsSeconds = 0.0f;
  gLowFpsFrames = 0;
  gStallFramesInRow = 0;
  gExitFrames = 0;
  gPauseRequested = false;
  gGeometryDisabledForLevel = false;
}

void UpdateLowFpsWatchdog(float deltaSeconds, bool paused, bool playing, float songTime) {
  if (gWatchdogState == WatchdogState::AwaitExit && !playing) {
    PaperLogger.error("Vivify geometry watchdog: safe gameplay exit completed");
    gWatchdogState = WatchdogState::Latched;
    return;
  }
  if (!playing) return;
  if (gWatchdogState == WatchdogState::Latched || gWatchdogState == WatchdogState::FailedSafe) return;
  if (gWatchdogState == WatchdogState::RequestExit || gWatchdogState == WatchdogState::AwaitExit) {
    ++gExitFrames;
    if (gWatchdogState == WatchdogState::AwaitExit && gExitFrames >= 120) {
      TerminateGameSafely("pause-menu exit did not complete within 120 frames");
      return;
    }
    if (gWatchdogState == WatchdogState::RequestExit && gExitFrames >= 120) {
      TerminateGameSafely("pause menu did not become available within 120 frames");
      return;
    }
    if (gWatchdogState == WatchdogState::RequestExit && paused) RequestGameMenuExit();
    return;
  }
  if (gWatchdogState == WatchdogState::RetryDisable) {
    auto const second = SuspendGeometryRenderers();
    PaperLogger.warn("Vivify geometry watchdog disable check 2/2: matched={} disabled={} stillEnabled={}",
                     second.matched, second.disabled, second.remaining);
    if (second.remaining == 0) {
      PaperLogger.warn("Vivify geometry watchdog: geometry renderers are off for the rest of this map");
      gWatchdogState = WatchdogState::Latched;
    } else {
      gGeometryDisabledForLevel = true;
      gWatchdogState = WatchdogState::RequestExit;
      PaperLogger.error("COULD NOT TURN OFF GEOMETRY SHADERS WITHIN THE 2 CHECKS, KICKING USER FROM GAME");
      FlushVivifyLogs();
      RequestGameMenuExit();
    }
    return;
  }
  auto clear = [] { gLowFpsSeconds = 0.0f; gLowFpsFrames = 0; gStallFramesInRow = 0; };
  if (!HasGeometryShaders()) { clear(); return; }
  if (paused || !(deltaSeconds > 0.0f) || !std::isfinite(deltaSeconds)) {
    clear();
    return;
  }
  // The first seconds of a song are when the driver compiles the map's
  // programs, and one compile can hold a single frame for a second or more.
  // Before 0.17.1 one such frame alone filled the one-second window: the
  // watchdog then turned off every geometry effect for the rest of the map
  // (Aether's second half, Through The Screen's lighting) on a hitch that was
  // already over. Only a sustained low rate counts now: several slow frames
  // in a row, or several stalled ones in a row (Aether's ending at 0.8-3.3 s
  // a frame, 0.15.47), after the song's first ten seconds.
  constexpr float kWarmupSongSeconds = 10.0f;
  constexpr float kLowFpsFrameSeconds = 1.0f / 15.0f;
  constexpr float kStallFrameSeconds = 0.5f;
  constexpr float kLowFpsDurationSeconds = 1.5f;
  constexpr int kLowFpsMinFrames = 8;
  constexpr int kStallFramesToTrip = 3;
  if (songTime < kWarmupSongSeconds) { clear(); return; }
  if (deltaSeconds >= kStallFrameSeconds) {
    // A lone stall (a compile, a texture upload) is not a frame rate.
    ++gStallFramesInRow;
  } else if (deltaSeconds >= kLowFpsFrameSeconds) {
    gStallFramesInRow = 0;
    gLowFpsSeconds += deltaSeconds;
    ++gLowFpsFrames;
  } else {
    clear();
  }
  bool const slow = gLowFpsSeconds >= kLowFpsDurationSeconds && gLowFpsFrames >= kLowFpsMinFrames;
  bool const stalled = gStallFramesInRow >= kStallFramesToTrip;
  if (gWatchdogState == WatchdogState::Monitoring && (slow || stalled)) {
    if (stalled)
      PaperLogger.warn("Vivify geometry watchdog: {} frames in a row took over {:.1f}s each (songTime {:.1f}); "
                       "suspending geometry renderers for the rest of this map",
                       gStallFramesInRow, kStallFrameSeconds, songTime);
    else
      PaperLogger.warn("Vivify geometry watchdog: map stayed below about 15 FPS for {:.2f}s ({} frames, songTime "
                       "{:.1f}); suspending geometry renderers for the rest of this map",
                       gLowFpsSeconds, gLowFpsFrames, songTime);
    // Settings are left as they are: suspending the renderers is per map. The
    // saved settings change only when V4 falls back to V3 (V4 is experimental)
    // or, as the last resort below, before the game is closed. Before 0.17.1
    // every trip saved the geometry settings off, so one hitch turned the
    // effects off for every later map too.
    if (GetGeometryPatchVersion() >= 4) DisableGeometryShaderSettingsForWatchdog();
    gGeometryDisabledForLevel = true;
    auto const first = SuspendGeometryRenderers();
    PaperLogger.warn("Vivify geometry watchdog disable check 1/2: matched={} disabled={} stillEnabled={}",
                     first.matched, first.disabled, first.remaining);
    if (first.remaining == 0) {
      PaperLogger.warn("Vivify geometry watchdog: geometry renderers are off for the rest of this map");
      gWatchdogState = WatchdogState::Latched;
    } else {
      gWatchdogState = WatchdogState::RetryDisable;
    }
  }
}

void Prepare(UnityEngine::GameObject* root) {
  if (!IsManagedAlive(root)) return;
  if (gGeometryDisabledForLevel) {
    auto renderers = root->GetComponentsInChildren<UnityEngine::Renderer*>(true);
    for (int i = 0; renderers && i < renderers.size(); ++i) {
      try { DisableRenderer(renderers[i]); } catch (...) {}
    }
    return;
  }
  bool prune = false;
  {
    std::lock_guard lock(gNamesMutex);
    prune = gPruneV4;
    gPruneV4 = false;
  }
  if (prune) PruneV4();
  {
    std::lock_guard lock(gNamesMutex);
    if (gShaderNames.empty() && gV4Layouts.empty()) return;
  }
  int prepared = 0;
  auto renderers = root->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  for (int i = 0; renderers && i < renderers.size(); i++) {
    auto* renderer = renderers[i];
    if (!IsManagedAlive(renderer)) continue;
    std::string v4Shader, v4Why;
    auto const v4Layout = V4LayoutFor(renderer, v4Shader, v4Why);
    if (!v4Why.empty()) {
      ReportOnce("v4conflict:" + v4Shader, fmt::format("Vivify lowered geometry V4: '{}' draws as the plain mesh: {}",
                                                       v4Shader, v4Why));
      continue;
    }
    if (!v4Layout && !UsesLoweredShader(renderer)) continue;
    if (auto* skinned = il2cpp_utils::try_cast<UnityEngine::SkinnedMeshRenderer>(renderer).value_or(nullptr)) {
      ReportOnce("skinned:" + static_cast<std::string>(skinned->get_name()),
                 fmt::format("Vivify lowered geometry: '{}' is a skinned mesh; it draws as the plain mesh",
                             static_cast<std::string>(skinned->get_name())));
      continue;
    }
    auto filter = renderer->get_gameObject()->GetComponent<UnityEngine::MeshFilter*>();
    if (!IsManagedAlive(filter)) continue;
    auto source = filter->get_sharedMesh();
    if (!IsManagedAlive(source.unsafePtr()) || gOurs.contains(source.unsafePtr())) continue;
    if (auto* mesh = v4Layout ? PreparedForV4(source.unsafePtr(), *v4Layout, v4Shader) : PreparedFor(source.unsafePtr())) {
      filter->set_sharedMesh(mesh);
      prepared++;
    }
  }
  if (prepared > 0) {
    ReportOnce("prepared:" + static_cast<std::string>(root->get_name()),
               fmt::format("Vivify lowered geometry: '{}' -- {} renderer(s) given prepared meshes for their "
                           "lowered geometry shaders ({} mesh(es) built so far)",
                           static_cast<std::string>(root->get_name()), prepared, gMeshesMade));
  }
}

}  // namespace Vivify::LoweredGeometry
