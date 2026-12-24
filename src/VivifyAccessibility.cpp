#include "VivifyAccessibility.hpp"

#include <dlfcn.h>
#include <link.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <thread>
#include <unordered_map>
#include <vector>

#include "VivifyCompat.hpp"
#include "VivifyRuntimeInternal.hpp"
#include "VivifyRuntime.hpp"
#include "VivifySeparateEye.hpp"
#include "UnityEngine/Time.hpp"
#include "UnityEngine/Camera.hpp"
#include "UnityEngine/Collider.hpp"
#include "UnityEngine/Material.hpp"
#include "UnityEngine/MeshRenderer.hpp"
#include "UnityEngine/PrimitiveType.hpp"
#include "UnityEngine/Renderer.hpp"
#include "UnityEngine/Rendering/ShadowCastingMode.hpp"
#include "UnityEngine/Shader.hpp"
#include "GlobalNamespace/StandardLevelDetailView.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Transform.hpp"
#include "UnityEngine/Vector2.hpp"
#include "UnityEngine/Vector3.hpp"
#include "bsml/shared/BSML.hpp"
#include "bsml/shared/BSML/Components/ModalView.hpp"
#include "bsml/shared/BSML/MainThreadScheduler.hpp"
#include "bsml/shared/BSML-Lite/Creation/Buttons.hpp"
#include "bsml/shared/BSML-Lite/Creation/Layout.hpp"
#include "bsml/shared/BSML-Lite/Creation/Text.hpp"
#include "HMUI/CurvedTextMeshPro.hpp"
#include "TMPro/TextAlignmentOptions.hpp"
#include "TMPro/TextOverflowModes.hpp"
#include "UnityEngine/RectOffset.hpp"
#include "UnityEngine/RectTransform.hpp"
#include "UnityEngine/TextAnchor.hpp"
#include "UnityEngine/UI/ContentSizeFitter.hpp"
#include "UnityEngine/UI/LayoutElement.hpp"
#include "UnityEngine/UI/VerticalLayoutGroup.hpp"
#include "songcore/shared/SongCore.hpp"

namespace Vivify::Accessibility {

// ---- Photosensitivity warning ----------------------------------------------

namespace {
// A map gets the warning with this many Blit events in a difficulty, or this
// many starting within two seconds of each other (a strobe).
constexpr int kBlitsForWarning = 24;
constexpr int kBurstForWarning = 6;
constexpr char const* kPlayButtonId = "Vivify Accessibility";

void CollectBlitBeats(rapidjson::Value const& events, bool v2, std::vector<float>& beats) {
  if (!events.IsArray()) return;
  for (auto const& event : events.GetArray()) {
    if (!event.IsObject()) continue;
    auto type = event.FindMember(v2 ? "_type" : "t");
    auto time = event.FindMember(v2 ? "_time" : "b");
    if (type == event.MemberEnd() || !type->value.IsString()) continue;
    if (std::string_view(type->value.GetString()) != "Blit") continue;
    beats.push_back(time != event.MemberEnd() && time->value.IsNumber() ? time->value.GetFloat() : 0.0f);
  }
}
}  // namespace

FlashStats ScanChartText(std::string const& text, float beatsPerMinute) {
  FlashStats stats;
  // Cheap reject before parsing a large chart.
  if (text.find("Blit") == std::string::npos) return stats;
  rapidjson::Document doc;
  doc.Parse(text.c_str(), text.size());
  if (doc.HasParseError() || !doc.IsObject()) return stats;
  std::vector<float> beats;
  if (auto custom = doc.FindMember("customData"); custom != doc.MemberEnd() && custom->value.IsObject())
    if (auto events = custom->value.FindMember("customEvents"); events != custom->value.MemberEnd())
      CollectBlitBeats(events->value, false, beats);
  if (auto custom = doc.FindMember("_customData"); custom != doc.MemberEnd() && custom->value.IsObject())
    if (auto events = custom->value.FindMember("_customEvents"); events != custom->value.MemberEnd())
      CollectBlitBeats(events->value, true, beats);
  stats.blits = static_cast<int>(beats.size());
  if (beats.empty()) return stats;
  std::sort(beats.begin(), beats.end());
  float const bpm = beatsPerMinute > 1.0f && std::isfinite(beatsPerMinute) ? beatsPerMinute : 120.0f;
  float const window = 2.0f * bpm / 60.0f;  // two seconds, in beats
  size_t start = 0;
  for (size_t end = 0; end < beats.size(); end++) {
    while (beats[end] - beats[start] > window) start++;
    stats.peakInTwoSeconds = std::max(stats.peakInTwoSeconds, static_cast<int>(end - start + 1));
  }
  return stats;
}

bool NeedsWarning(FlashStats const& stats) {
  return stats.blits >= kBlitsForWarning || stats.peakInTwoSeconds >= kBurstForWarning;
}

namespace {
std::atomic<uint64_t> gScanGeneration{0};
std::string gHeldFor;  // level path the play button is held for
SafePtrUnity<BSML::ModalView> gModal;

std::string ReadSmallFile(std::filesystem::path const& path, size_t limit) {
  std::error_code ec;
  auto const size = std::filesystem::file_size(path, ec);
  if (ec || size > limit) return {};
  std::ifstream file(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

float ReadBeatsPerMinute(std::filesystem::path const& folder) {
  for (auto const* name : {"Info.dat", "info.dat"}) {
    std::string const text = ReadSmallFile(folder / name, 1024 * 1024);
    if (text.empty()) continue;
    rapidjson::Document doc;
    doc.Parse(text.c_str(), text.size());
    if (doc.HasParseError() || !doc.IsObject()) continue;
    if (auto bpm = doc.FindMember("_beatsPerMinute"); bpm != doc.MemberEnd() && bpm->value.IsNumber())
      return bpm->value.GetFloat();
    if (auto audio = doc.FindMember("audio"); audio != doc.MemberEnd() && audio->value.IsObject())
      if (auto bpm = audio->value.FindMember("bpm"); bpm != audio->value.MemberEnd() && bpm->value.IsNumber())
        return bpm->value.GetFloat();
  }
  return 120.0f;
}

// The busiest difficulty of the map: every chart in the folder is read.
FlashStats ScanLevel(std::string const& levelPath) {
  FlashStats worst;
  std::filesystem::path const folder(levelPath);
  float const bpm = ReadBeatsPerMinute(folder);
  std::error_code ec;
  for (auto const& entry : std::filesystem::directory_iterator(folder, ec)) {
    auto const name = entry.path().filename().string();
    if (!entry.is_regular_file() || !name.ends_with(".dat")) continue;
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
    if (lower == "info.dat" || lower == "bpminfo.dat" || lower.find("lightshow") != std::string::npos) continue;
    auto const stats = ScanChartText(ReadSmallFile(entry.path(), 64 * 1024 * 1024), bpm);
    worst.blits = std::max(worst.blits, stats.blits);
    worst.peakInTwoSeconds = std::max(worst.peakInTwoSeconds, stats.peakInTwoSeconds);
  }
  return worst;
}

void Release() {
  if (gHeldFor.empty()) return;
  SongCore::API::PlayButton::EnablePlayButton(kPlayButtonId);
  gHeldFor.clear();
}

void Answer(std::string const& levelPath, int choice) {
  if (gModal) gModal->Hide();
  if (choice == 0) {
    PaperLogger.info("Vivify epilepsy warning: chose not to play '{}'", levelPath);
    SongCore::API::PlayButton::DisablePlayButton(
        kPlayButtonId, "You chose not to play this map (photosensitivity warning). Select it again to choose again.");
    return;
  }
  SetMapEpilepsyChoice(levelPath, choice);
  PaperLogger.info("Vivify epilepsy warning: '{}' -> {}", levelPath,
                   choice == 2 ? "blits off for this map" : "proceed");
  Release();
  if (choice == 2) ReselectSelectedMap();
}

void Ask(std::string const& levelPath, FlashStats const& stats) {
  auto* levelView = UnityEngine::Object::FindObjectOfType<GlobalNamespace::StandardLevelDetailView*>(true);
  if (!IsManagedAlive(levelView)) return;
  if (gModal) gModal->Hide();
  auto* modal = BSML::Lite::CreateModal(levelView->get_transform(), UnityEngine::Vector2(90.0f, 66.0f), nullptr, false);
  if (!modal) return;
  gModal = modal;
  auto* layout = BSML::Lite::CreateVerticalLayoutGroup(modal->get_transform());
  // The column fills the window and wraps its text inside it (0.17.0): BSML's
  // column sizes itself to its widest line, and with wrapping off the body
  // was one long line running off the page.
  if (layout) {
    if (auto* fitter = layout->GetComponent<UnityEngine::UI::ContentSizeFitter*>(); fitter != nullptr) {
      fitter->set_horizontalFit(UnityEngine::UI::ContentSizeFitter::FitMode::Unconstrained);
      fitter->set_verticalFit(UnityEngine::UI::ContentSizeFitter::FitMode::Unconstrained);
    }
    auto* rect = reinterpret_cast<UnityEngine::RectTransform*>(layout->get_transform().unsafePtr());
    rect->set_anchorMin(UnityEngine::Vector2(0.0f, 0.0f));
    rect->set_anchorMax(UnityEngine::Vector2(1.0f, 1.0f));
    rect->set_sizeDelta(UnityEngine::Vector2(0.0f, 0.0f));
    rect->set_anchoredPosition(UnityEngine::Vector2(0.0f, 0.0f));
    layout->set_padding(UnityEngine::RectOffset::New_ctor(4, 4, 3, 3));
    layout->set_spacing(1.0f);
    layout->set_childAlignment(UnityEngine::TextAnchor::UpperCenter);
    layout->set_childControlWidth(true);
    layout->set_childControlHeight(true);
    layout->set_childForceExpandWidth(true);
    layout->set_childForceExpandHeight(false);
  }
  UnityEngine::Transform* column = layout ? layout->get_transform().unsafePtr() : modal->get_transform().unsafePtr();
  auto wrap = [](HMUI::CurvedTextMeshPro* text, float height) {
    if (text == nullptr) return;
    text->set_enableWordWrapping(true);
    text->set_overflowMode(TMPro::TextOverflowModes::Overflow);
    text->set_alignment(TMPro::TextAlignmentOptions::Center);
    auto* element = text->get_gameObject()->GetComponent<UnityEngine::UI::LayoutElement*>();
    if (element == nullptr) element = text->get_gameObject()->AddComponent<UnityEngine::UI::LayoutElement*>();
    element->set_preferredWidth(82.0f);
    element->set_minHeight(height);
    element->set_preferredHeight(height);
  };
  wrap(BSML::Lite::CreateText(column, u"<b>Photosensitivity warning</b>"), 6.0f);
  wrap(BSML::Lite::CreateText(
           column, StringW("<size=75%>This map has " + std::to_string(stats.blits) + " screen effects, up to " +
                           std::to_string(stats.peakInTwoSeconds) +
                           " within two seconds. Flashing and full-screen effects can trigger seizures in people "
                           "with photosensitive epilepsy.</size>")),
       16.0f);
  BSML::Lite::CreateUIButton(column, u"Don't Play", [levelPath]() { Answer(levelPath, 0); });
  BSML::Lite::CreateUIButton(column, u"Turn Off Blits For This Map", [levelPath]() { Answer(levelPath, 2); });
  BSML::Lite::CreateUIButton(column, u"Proceed", [levelPath]() { Answer(levelPath, 1); });
  modal->Show();
}
}  // namespace

void OnLevelSelected(std::string const& levelPath) {
  // Another map's hold does not follow the player to this one.
  if (gHeldFor != levelPath) Release();
  if (gModal) gModal->Hide();
  if (levelPath.empty() || !GetShowEpilepsyWarning()) return;
  if (int const choice = GetMapEpilepsyChoice(levelPath); choice != 0) return;
  uint64_t const generation = ++gScanGeneration;
  std::thread([levelPath, generation]() {
    FlashStats stats;
    try {
      stats = ScanLevel(levelPath);
    } catch (...) {
      return;
    }
    if (!NeedsWarning(stats)) return;
    BSML::MainThreadScheduler::Schedule([levelPath, generation, stats]() {
      if (generation != gScanGeneration.load() || Runtime::Instance().SelectedLevelPath() != levelPath) return;
      PaperLogger.info("Vivify epilepsy warning: '{}' has {} Blit events, up to {} within 2 s; asking", levelPath,
                       stats.blits, stats.peakInTwoSeconds);
      gHeldFor = levelPath;
      SongCore::API::PlayButton::DisablePlayButton(kPlayButtonId, "Photosensitivity warning: choose in the window");
      Ask(levelPath, stats);
    });
  }).detach();
}

// ---- Vertigo: the game's runway ----------------------------------------------

namespace {
struct Kept {
  UnityEngine::Transform* transform = nullptr;
  UnityEngine::Vector3 scale{1.0f, 1.0f, 1.0f};
};
std::vector<Kept> gRunway;
bool gRunwaySearched = false;
float gNextRunwayCheck = 0.0f;
int gRunwayRestored = 0;

bool IsRunwayName(std::string_view name) {
  return name == "PlayersPlace" || name == "TrackMirror" || name == "TrackConstruction" || name == "Construction" ||
         name == "PlayersPlaceShadow";
}

// Vivify's own runway (0.17.1). Turning the game's runway objects back on did
// nothing to see on most maps: maps flatten their children, or draw their own
// world over them (Lifelike's terrain). A plain platform under the player and
// a track ahead, with light edges, is built on the player's play area (so it
// stays under the player when a map moves them), on the Default layer, which
// every main camera draws.
SafePtrUnity<UnityEngine::GameObject> gOwnRunway;
SafePtrUnity<UnityEngine::Material> gRunwayMaterial;
SafePtrUnity<UnityEngine::Material> gRunwayEdgeMaterial;

UnityEngine::Material* RunwayMaterial(UnityEngine::Color color) {
  // The game's plain lit shader first; failing that, a copy of one of the
  // game's environment materials, whose shader is certain to run here (not a
  // mirror one, which draws only through the game's mirror renderer).
  UnityEngine::Material* source = nullptr;
  if (auto shader = UnityEngine::Shader::Find("Custom/SimpleLit"); IsManagedAlive(shader.unsafePtr())) {
    auto* material = UnityEngine::Material::New_ctor(shader.unsafePtr());
    if (IsManagedAlive(material)) {
      for (auto const* name : {"_Color", "_BaseColor", "_MainColor", "_TintColor"})
        if (material->HasProperty(name)) material->SetColor(name, color);
      return material;
    }
  }
  for (auto const& kept : gRunway) {
    if (source || !IsManagedAlive(kept.transform)) continue;
    auto renderers = kept.transform->GetComponentsInChildren<UnityEngine::Renderer*>(true);
    for (int i = 0; renderers && i < renderers.size() && !source; i++)
      if (IsManagedAlive(renderers[i]) && IsManagedAlive(renderers[i]->get_sharedMaterial().unsafePtr()) &&
          ToStdString(renderers[i]->get_sharedMaterial()->get_shader()->get_name()).find("Mirror") == std::string::npos)
        source = renderers[i]->get_sharedMaterial().unsafePtr();
  }
  if (!source) return nullptr;
  auto* material = UnityEngine::Material::New_ctor(source);
  if (!IsManagedAlive(material)) return nullptr;
  for (auto const* name : {"_Color", "_BaseColor", "_MainColor", "_TintColor"})
    if (material->HasProperty(name)) material->SetColor(name, color);
  return material;
}

void AddBlock(UnityEngine::Transform* parent, UnityEngine::Material* material, UnityEngine::Vector3 position,
              UnityEngine::Vector3 scale) {
  auto block = UnityEngine::GameObject::CreatePrimitive(UnityEngine::PrimitiveType::Cube);
  if (!IsManagedAlive(block.unsafePtr())) return;
  if (auto collider = block->GetComponent<UnityEngine::Collider*>(); IsManagedAlive(collider))
    UnityEngine::Object::Destroy(collider);
  block->set_layer(0);
  auto* transform = block->get_transform().unsafePtr();
  transform->SetParent(parent, false);
  transform->set_localPosition(position);
  transform->set_localScale(scale);
  if (auto renderer = block->GetComponent<UnityEngine::MeshRenderer*>(); IsManagedAlive(renderer)) {
    renderer->set_sharedMaterial(material);
    renderer->set_shadowCastingMode(UnityEngine::Rendering::ShadowCastingMode::Off);
  }
}

void BuildOwnRunway() {
  if (gOwnRunway) return;
  auto* camera = UnityEngine::Camera::get_main().unsafePtr();
  if (!IsManagedAlive(camera)) return;
  auto parent = camera->get_transform()->get_parent();
  if (!IsManagedAlive(parent.unsafePtr())) return;
  if (!gRunwayMaterial) gRunwayMaterial = RunwayMaterial(UnityEngine::Color(0.06f, 0.06f, 0.08f, 1.0f));
  if (!gRunwayEdgeMaterial) gRunwayEdgeMaterial = RunwayMaterial(UnityEngine::Color(0.55f, 0.6f, 0.7f, 1.0f));
  if (!gRunwayMaterial || !gRunwayEdgeMaterial) {
    PaperLogger.warn("Vivify vertigo: no material to draw the runway with");
    return;
  }
  auto* root = UnityEngine::GameObject::New_ctor("VivifyVertigoRunway");
  root->set_layer(0);
  auto* transform = root->get_transform().unsafePtr();
  transform->SetParent(parent.unsafePtr(), false);
  transform->set_localPosition(UnityEngine::Vector3(0.0f, -0.02f, 0.0f));
  transform->set_localRotation(UnityEngine::Quaternion::get_identity());
  auto* floor = gRunwayMaterial.ptr();
  auto* edge = gRunwayEdgeMaterial.ptr();
  // The platform the player stands on, 2 x 1.5 m, with a light rim.
  AddBlock(transform, floor, {0.0f, 0.0f, 0.0f}, {2.0f, 0.04f, 1.5f});
  AddBlock(transform, edge, {0.0f, 0.005f, 0.75f}, {2.0f, 0.04f, 0.03f});
  AddBlock(transform, edge, {0.0f, 0.005f, -0.75f}, {2.0f, 0.04f, 0.03f});
  AddBlock(transform, edge, {1.0f, 0.005f, 0.0f}, {0.03f, 0.04f, 1.5f});
  AddBlock(transform, edge, {-1.0f, 0.005f, 0.0f}, {0.03f, 0.04f, 1.5f});
  // The track ahead, four lanes wide, out to 40 m, with its two edges.
  AddBlock(transform, floor, {0.0f, -0.01f, 21.0f}, {2.4f, 0.04f, 40.0f});
  AddBlock(transform, edge, {1.2f, 0.0f, 21.0f}, {0.03f, 0.04f, 40.0f});
  AddBlock(transform, edge, {-1.2f, 0.0f, 21.0f}, {0.03f, 0.04f, 40.0f});
  gOwnRunway = root;
  // The Separate-Eye Renderer draws only renderers it knows.
  SeparateEye::RememberRenderers(root);
  PaperLogger.info("Vivify vertigo: drew a runway under the player ({} material)",
                   ToStdString(floor->get_shader()->get_name()));
}

void KeepRunway() {
  float const now = UnityEngine::Time::get_unscaledTime();
  if (now < gNextRunwayCheck) return;
  gNextRunwayCheck = now + 1.0f;
  if (!gRunwaySearched) {
    gRunwaySearched = true;
    auto transforms = UnityEngine::Object::FindObjectsOfType<UnityEngine::Transform*>(true);
    for (int i = 0; transforms && i < transforms.size(); i++) {
      auto* transform = transforms[i];
      if (!IsManagedAlive(transform)) continue;
      if (!IsRunwayName(ToStdString(transform->get_gameObject()->get_name()))) continue;
      auto const scale = transform->get_localScale();
      bool const flat = std::abs(scale.x) < 1e-3f || std::abs(scale.y) < 1e-3f || std::abs(scale.z) < 1e-3f;
      gRunway.push_back({transform, flat ? UnityEngine::Vector3(1.0f, 1.0f, 1.0f) : scale});
    }
    PaperLogger.info("Vivify vertigo: keeping {} runway object(s) of the game's environment visible",
                     gRunway.size());
  }
  for (auto const& kept : gRunway) {
    if (!IsManagedAlive(kept.transform)) continue;
    auto gameObject = kept.transform->get_gameObject();
    bool changed = false;
    if (!gameObject->get_activeSelf()) {
      gameObject->SetActive(true);
      changed = true;
    }
    auto const scale = kept.transform->get_localScale();
    if (std::abs(scale.x) < 1e-3f || std::abs(scale.y) < 1e-3f || std::abs(scale.z) < 1e-3f) {
      kept.transform->set_localScale(kept.scale);
      changed = true;
    }
    if (changed && gRunwayRestored++ < 10)
      PaperLogger.info("Vivify vertigo: '{}' was hidden by the map; shown again", ToStdString(gameObject->get_name()));
  }
  BuildOwnRunway();
  if (gOwnRunway && !gOwnRunway->get_activeSelf()) gOwnRunway->SetActive(true);
}

// ---- Vertigo: refresh rate (OVRPlugin, both game versions) -------------------

using GetFrequency = int32_t (*)(float*);
using SetFrequency = int32_t (*)(float);
using GetFrequencies = int32_t (*)(float*, int32_t*);
bool gRefreshApplied = false;
float gRefreshBefore = 0.0f;

void* FindOvrPlugin() {
  if (void* handle = dlopen("libOVRPlugin.so", RTLD_NOW | RTLD_NOLOAD)) return handle;
  std::string path;
  dl_iterate_phdr(
      [](dl_phdr_info* info, size_t, void* data) {
        if (info->dlpi_name == nullptr || !std::string_view(info->dlpi_name).ends_with("/libOVRPlugin.so")) return 0;
        *static_cast<std::string*>(data) = info->dlpi_name;
        return 1;
      },
      &path);
  return path.empty() ? nullptr : dlopen(path.c_str(), RTLD_NOW | RTLD_NOLOAD);
}

void ApplyRefreshRate() {
  if (gRefreshApplied) return;
  gRefreshApplied = true;  // tried once a level, whatever comes of it
  void* ovrp = FindOvrPlugin();
  auto get = ovrp ? reinterpret_cast<GetFrequency>(dlsym(ovrp, "ovrp_GetSystemDisplayFrequency2")) : nullptr;
  auto set = ovrp ? reinterpret_cast<SetFrequency>(dlsym(ovrp, "ovrp_SetSystemDisplayFrequency")) : nullptr;
  auto list = ovrp ? reinterpret_cast<GetFrequencies>(dlsym(ovrp, "ovrp_GetSystemDisplayAvailableFrequencies")) : nullptr;
  if (!get || !set || !list) {
    PaperLogger.warn("Vivify vertigo: the refresh rate cannot be changed here (OVRPlugin {})", ovrp ? "too old" : "not found");
    return;
  }
  int32_t count = 0;
  if (list(nullptr, &count) < 0 || count <= 0 || count > 32) return;
  std::vector<float> rates(static_cast<size_t>(count));
  if (list(rates.data(), &count) < 0) return;
  float best = 0.0f;
  for (int32_t i = 0; i < count && i < static_cast<int32_t>(rates.size()); i++)
    if (rates[i] >= 95.5f && rates[i] <= 120.5f) best = std::max(best, rates[i]);
  get(&gRefreshBefore);
  if (best <= 0.0f) {
    PaperLogger.info("Vivify vertigo: this headset offers no refresh rate between 96 and 120 Hz (now {:.0f} Hz)",
                     gRefreshBefore);
    return;
  }
  if (std::abs(best - gRefreshBefore) < 0.5f) return;
  int32_t const result = set(best);
  PaperLogger.info("Vivify vertigo: refresh rate {:.0f} Hz -> {:.0f} Hz for this map{}", gRefreshBefore, best,
                   result < 0 ? " (refused)" : "");
}

void RestoreRefreshRate() {
  bool const was = gRefreshApplied;
  gRefreshApplied = false;
  if (!was || gRefreshBefore <= 0.0f) return;
  if (void* ovrp = FindOvrPlugin())
    if (auto set = reinterpret_cast<SetFrequency>(dlsym(ovrp, "ovrp_SetSystemDisplayFrequency"))) {
      set(gRefreshBefore);
      PaperLogger.info("Vivify vertigo: refresh rate back to {:.0f} Hz", gRefreshBefore);
    }
  gRefreshBefore = 0.0f;
}
}  // namespace

void LevelFrame() {
  if (GetHighRefreshRate()) ApplyRefreshRate();
  if (GetForceNativeRunway()) KeepRunway();
}

void LevelEnded() {
  RestoreRefreshRate();
  if (gOwnRunway) UnityEngine::Object::Destroy(gOwnRunway.ptr());
  gOwnRunway = nullptr;
  gRunway.clear();
  gRunwaySearched = false;
  gNextRunwayCheck = 0.0f;
  gRunwayRestored = 0;
}

}  // namespace Vivify::Accessibility
