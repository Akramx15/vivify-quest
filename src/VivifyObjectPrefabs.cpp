#include "VivifyTextureCameraBudget.hpp"
#include "VivifyRuntimeInternal.hpp"
#include "VivifyLoweredGeometry.hpp"
#include "VivifyRecovery.hpp"
#include "GlobalNamespace/Mirror.hpp"
#include "GlobalNamespace/BoolSO.hpp"
#include "GlobalNamespace/MainEffectContainerSO.hpp"
#include "GlobalNamespace/PyramidBloomMainEffectSO.hpp"
#include <ctime>
#include "UnityEngine/SystemInfo.hpp"
#ifdef VIVIFY_GAME_1_45_3
#include "GlobalNamespace/OVRManager.hpp"
#include "Meta/XR/MetaXRFoveationFeature.hpp"
#include "UnityEngine/Experimental/Rendering/GraphicsFormat.hpp"
#include "UnityEngine/Experimental/Rendering/GraphicsFormatUsage.hpp"
#include "UnityEngine/HideFlags.hpp"
#include "UnityEngine/RenderSettings.hpp"
#include "UnityEngine/RenderTextureDescriptor.hpp"
#include "UnityEngine/Rendering/DefaultReflectionMode.hpp"
#include "UnityEngine/Rendering/TextureDimension.hpp"
#include "UnityEngine/Shader.hpp"
#include "UnityEngine/Vector4.hpp"
#else
#include "Unity/XR/Oculus/Utils.hpp"
#endif
#include "custom-types/shared/delegate.hpp"
#include "System/Delegate.hpp"
#include "UnityEngine/CameraType.hpp"
#include "UnityEngine/Rendering/ReflectionProbeRefreshMode.hpp"
#include "UnityEngine/ParticleSystemRenderer.hpp"
#include "UnityEngine/SkinnedMeshRenderer.hpp"
#include "VivifyComponents.hpp"
#include "GlobalNamespace/ColorNoteVisuals.hpp"
#include "UnityEngine/AudioSource.hpp"
#include "UnityEngine/Bounds.hpp"
#include "UnityEngine/Canvas.hpp"
#include <cmath>
#include <exception>
#include "UnityEngine/AnimatorCullingMode.hpp"
#include "UnityEngine/ParticleSystemStopBehavior.hpp"
#include "UnityEngine/MaterialPropertyBlock.hpp"
#include "VivifySeparateEye.hpp"
#include "UnityEngine/Camera.hpp"
#include "UnityEngine/RenderTexture.hpp"
#include "UnityEngine/StereoTargetEyeMask.hpp"
#include "UnityEngine/ReflectionProbe.hpp"
#include "UnityEngine/MonoBehaviour.hpp"
#include "UnityEngine/Rendering/ReflectionProbeMode.hpp"
#include "UnityEngine/Rendering/ReflectionProbeTimeSlicingMode.hpp"

namespace Vivify {
namespace {
// Offscreen Culling (0.14.23): an animator whose hierarchy draws something
// stops writing transforms while none of those renderers is visible, and picks
// up at the right time once one is (its speed and time are still driven by
// the song). An animator with no renderer under it -- one moving a light or a
// camera -- keeps animating, since nothing would ever make it visible again.
int CullOffscreenAnimators(UnityEngine::GameObject* root) {
  if (!GetOffscreenCulling() || !IsManagedAlive(root)) return 0;
  int culled = 0;
  auto animators = root->GetComponentsInChildren<UnityEngine::Animator*>(true);
  for (int i = 0; animators && i < animators.size(); i++) {
    auto* animator = animators[i];
    if (!IsManagedAlive(animator)) continue;
    if (animator->get_cullingMode() != UnityEngine::AnimatorCullingMode::AlwaysAnimate) continue;
    auto renderers = animator->GetComponentsInChildren<UnityEngine::Renderer*>(true);
    if (!renderers || renderers.size() == 0) continue;
    animator->set_cullingMode(UnityEngine::AnimatorCullingMode::CullUpdateTransforms);
    culled++;
  }
  return culled;
}

// End Times (43a24) Darkness sky dome ships a pure-black unlit
// Swifter/SimpleMaterialPointLight material whose specular/attenuation math hits
// log2(0.0) on every sky pixel -> Adreno NaN -> solid white background.
struct SavedMainCamFarClip {
  SafePtrUnity<UnityEngine::Camera> camera;
  float originalFar = 0.0f;
  bool saved = false;
};

SavedMainCamFarClip gSavedMainCamFar{};
bool gDarknessSwapLogged = false;

bool NearlyZero(float value) {
  return std::abs(value) <= 1e-4f;
}

bool IsBlackOpaque(UnityEngine::Color const& c) {
  return NearlyZero(c.r) && NearlyZero(c.g) && NearlyZero(c.b) && std::abs(c.a - 1.0f) <= 1e-4f;
}

template <typename ResolveShaderFn>
void GuardNaNBlackDarknessMaterials(UnityEngine::GameObject* root, ResolveShaderFn&& resolveShader) {
  if (!IsManagedAlive(root)) return;
  static int const colorId = UnityEngine::Shader::PropertyToID(u"_Color");
  static int const lightColorId = UnityEngine::Shader::PropertyToID(u"_LightColor");
  static int const ambientLightId = UnityEngine::Shader::PropertyToID(u"_AmbientLight");
  static int const specularId = UnityEngine::Shader::PropertyToID(u"_Specular");
  static int const overallBrightnessId = UnityEngine::Shader::PropertyToID(u"_OverallBrightness");
  static int const lightRangeId = UnityEngine::Shader::PropertyToID(u"_LightRange");

  auto renderers = root->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  if (!renderers) return;
  UnityEngine::Shader* replacement = nullptr;
  std::string replacementName;
  for (int i = 0; i < renderers.size(); i++) {
    auto* renderer = renderers[i];
    if (!IsManagedAlive(renderer)) continue;
    auto materials = renderer->get_sharedMaterials();
    if (!materials) continue;
    for (int j = 0; j < materials.size(); j++) {
      auto* material = materials[j].unsafePtr();
      if (!IsManagedAlive(material)) continue;
      auto* shader = material->get_shader().unsafePtr();
      if (!IsManagedAlive(shader)) continue;
      if (ToStdString(shader->get_name()) != "Swifter/SimpleMaterialPointLight") continue;
      if (!material->HasProperty(colorId) || !material->HasProperty(lightColorId) ||
          !material->HasProperty(ambientLightId) || !material->HasProperty(specularId) ||
          !material->HasProperty(overallBrightnessId) || !material->HasProperty(lightRangeId)) {
        continue;
      }
      if (!IsBlackOpaque(material->GetColor(colorId)) || !IsBlackOpaque(material->GetColor(lightColorId))) continue;
      if (!NearlyZero(material->GetFloat(ambientLightId)) || !NearlyZero(material->GetFloat(specularId))) continue;
      if (std::abs(material->GetFloat(overallBrightnessId) - 1.0f) > 1e-4f) continue;
      if (material->GetFloat(lightRangeId) > 1.01f) continue;

      if (!IsManagedAlive(replacement)) {
        for (char const* candidate : {"Unlit/Color", "Sprites/Default", "Hidden/Internal-Colored"}) {
          auto* found = resolveShader(std::string(candidate));
          if (IsManagedAlive(found) && found->get_isSupported()) {
            replacement = found;
            replacementName = candidate;
            break;
          }
        }
        if (!IsManagedAlive(replacement)) {
          if (!gDarknessSwapLogged) {
            gDarknessSwapLogged = true;
            PaperLogger.warn("Vivify: detected NaN-prone pure-black Darkness shader, but no unlit fallback shader was usable");
          }
          return;
        }
      }
      material->set_shader(replacement);
      material->SetColor(colorId, UnityEngine::Color{0.0f, 0.0f, 0.0f, 1.0f});
      if (!gDarknessSwapLogged) {
        gDarknessSwapLogged = true;
        PaperLogger.info("Vivify: replaced NaN-prone pure-black Darkness shader with '{}'", replacementName);
      }
    }
  }
}

void EnsureMainCameraFarClipForBounds(UnityEngine::GameObject* root) {
  if (!IsManagedAlive(root)) return;
  auto* mainCam = VivifyMainCamera();
  if (!IsManagedAlive(mainCam)) return;
  auto* camTransform = mainCam->get_transform().unsafePtr();
  if (!IsManagedAlive(camTransform)) return;
  auto const camPos = camTransform->get_position();
  float const currentFar = mainCam->get_farClipPlane();
  constexpr float kMinBumpedFar = 5100.0f;
  constexpr float kMaxBumpedFar = 20000.0f;
  if (!std::isfinite(currentFar) || currentFar >= kMaxBumpedFar) return;

  auto renderers = root->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  if (!renderers) return;
  float maxNeeded = 0.0f;
  for (int i = 0; i < renderers.size(); i++) {
    auto* renderer = renderers[i];
    if (!IsManagedAlive(renderer) || !renderer->get_enabled()) continue;
    auto const bounds = renderer->get_bounds();
    auto const center = bounds.get_center();
    auto const extents = bounds.get_extents();
    if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) ||
        !std::isfinite(extents.x) || !std::isfinite(extents.y) || !std::isfinite(extents.z)) {
      continue;
    }
    float const dx = center.x - camPos.x;
    float const dy = center.y - camPos.y;
    float const dz = center.z - camPos.z;
    float const radius = std::max({extents.x, extents.y, extents.z});
    float const needed = std::sqrt(dx * dx + dy * dy + dz * dz) + radius;
    if (std::isfinite(needed) && needed > maxNeeded) maxNeeded = needed;
  }
  if (maxNeeded <= currentFar) return;
  float const targetFar = std::min(kMaxBumpedFar, std::max(kMinBumpedFar, maxNeeded + 100.0f));
  if (targetFar <= currentFar) return;
  if (!gSavedMainCamFar.saved) {
    gSavedMainCamFar.camera = mainCam;
    gSavedMainCamFar.originalFar = currentFar;
    gSavedMainCamFar.saved = true;
  }
  mainCam->set_farClipPlane(targetFar);
  PaperLogger.info("Vivify: bumped main camera farClipPlane {:.1f} -> {:.1f} for prefab '{}' bounds ({:.1f})",
                   currentFar, targetFar, ToStdString(root->get_name()), maxNeeded);
}

// Cameras a map's prefab brings to render into a texture (0.15.1): Through
// The Screen's in-world screens, mirrors, shadow and light-mesh cameras. In
// the editor and on PC they are set to "Both" eyes, and there a camera with a
// target texture renders that texture. On the Quest's XR rendering a camera
// with a stereo target eye is an eye camera: it drew into the headset view
// instead, at its texture's size, and the map became "a tiny square" in the
// corner while its screens stayed empty. Such a camera now targets no eye, so
// it renders into its texture once per frame, as it does on PC.
int MakeTextureCamerasSingleView(UnityEngine::GameObject* root) {
  if (!IsManagedAlive(root)) return 0;
  Vivify::SeparateEye::RememberRenderers(root);
  int changed = 0;
  auto cameras = root->GetComponentsInChildren<UnityEngine::Camera*>(true);
  for (int i = 0; i < cameras.size(); i++) {
    auto* camera = cameras[i];
    if (!IsManagedAlive(camera)) continue;
    auto* target = camera->get_targetTexture().unsafePtr();
    if (!IsManagedAlive(target)) continue;
    // Single-view twins of the map's shaders while it renders (0.15.3).
    auto cameraGameObject = camera->get_gameObject();
    if (IsManagedAlive(cameraGameObject.unsafePtr()) &&
        cameraGameObject->GetComponent<Vivify::SingleViewCameraShaders*>() == nullptr) {
      cameraGameObject->AddComponent<Vivify::SingleViewCameraShaders*>();
    }
    changed++;
    Vivify::TextureCameraBudget::Register(camera);
    if (camera->get_stereoTargetEye() == UnityEngine::StereoTargetEyeMask::None) continue;
    camera->set_stereoTargetEye(UnityEngine::StereoTargetEyeMask::None);
    auto cameraObject = camera->get_gameObject();
    PaperLogger.info("Vivify prefab camera '{}' renders into texture '{}' ({}x{}): set to no eye, so it draws "
                     "there instead of into the headset view",
                     IsManagedAlive(cameraObject.unsafePtr()) ? ToStdString(cameraObject->get_name()) : "?",
                     ToStdString(target->get_name()), target->get_width(), target->get_height());
  }
  return changed;
}

// Particle systems of a converted map draw without GPU instancing (0.15.8).
// A mesh particle system with "Enable GPU Instancing" on is drawn through the
// shader's PROCEDURAL_INSTANCING_ON variants, which read each particle from a
// buffer. The converter leaves those variants out (they are never selected
// for anything else on a Quest), so Unity fell back to a variant with no
// particle data in it while still drawing the system instanced: 743 Aether's
// clouds and ground fog, 230 systems, came out wrong and in one eye. With the
// option off Unity builds the particles' mesh itself and the plain variant
// draws it, as it draws billboards.
int DisableParticleInstancing(UnityEngine::GameObject* root) {
  if (!IsManagedAlive(root)) return 0;
  int changed = 0;
  auto renderers = root->GetComponentsInChildren<UnityEngine::ParticleSystemRenderer*>(true);
  for (int i = 0; renderers && i < renderers.size(); i++) {
    auto* renderer = renderers[i];
    if (!IsManagedAlive(renderer) || !renderer->get_enableGPUInstancing()) continue;
    renderer->set_enableGPUInstancing(false);
    changed++;
  }
  return changed;
}

// Layers the PC headset camera draws and the Quest's does not (0.15.5). The
// Quest game camera's culling mask (0x3819fd37 in play) leaves out layer 17
// and the layers PC mods use for headset-only objects (CameraUtils' HmdOnly 7,
// AlwaysVisible 21, HmdOnlyAndReflected 24, AlwaysVisibleAndReflected 26).
// Maps put their headset HUD there: Fall Away's text follows the head on
// layer 17 while a far-off copy is filmed for the desktop overlay, whose
// stereo variant passes the screen through untouched, on PC as well. On the
// Quest that HUD was never drawn. The layers a map's prefab actually uses are
// added to the main camera for the level (RefreshCameraComponents).
// 0.15.8: layer 17 is no longer among them. Fall Away's text there is filmed
// by the map's own camera for a screen overlay and is not meant to be seen
// directly: shown directly it sat in the wrong place and hid the bodies of
// notes behind it. The overlay itself is now drawn in the headset instead
// (NeedsPerEyeBlit).
// 0.15.11: layer 17 is back, as asked: the HUD text is shown directly again,
// as 0.15.5 did, besides the filmed overlay.
constexpr uint32_t kPcHeadsetLayers = (1u << 7) | (1u << 17) | (1u << 21) | (1u << 24) | (1u << 26);

uint32_t HeadsetLayersUsed(UnityEngine::GameObject* root) {
  if (!IsManagedAlive(root)) return 0;
  uint32_t used = 0;
  auto renderers = root->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  for (int i = 0; renderers && i < renderers.size(); i++) {
    auto* renderer = renderers[i];
    if (!IsManagedAlive(renderer)) continue;
    auto gameObject = renderer->get_gameObject();
    if (!IsManagedAlive(gameObject.unsafePtr())) continue;
    int const layer = gameObject->get_layer();
    if (layer >= 0 && layer < 32) used |= 1u << layer;
  }
  return used & kPcHeadsetLayers;
}

// Realtime reflection probes in a map's prefab, reduced unless "Full
// Reflection Probes" is on (0.15.3): at most 128 px, no HDR, and one cube face
// a frame instead of all six. Get Your Wish's water probe is 512 px HDR and
// re-renders every frame; reduced, it costs about a seventieth as much.
bool HasRealtimeReflectionProbe(UnityEngine::GameObject* root) {
  if (!IsManagedAlive(root)) return false;
  auto probes = root->GetComponentsInChildren<UnityEngine::ReflectionProbe*>(true);
  for (int i = 0; i < probes.size(); i++) {
    if (IsManagedAlive(probes[i]) && probes[i]->get_mode().value__ == 1) return true;  // Realtime
  }
  return false;
}

int ReduceReflectionProbes(UnityEngine::GameObject* root) {
  if (GetFullReflectionProbes() || !IsManagedAlive(root)) return 0;
  int changed = 0;
  auto probes = root->GetComponentsInChildren<UnityEngine::ReflectionProbe*>(true);
  for (int i = 0; i < probes.size(); i++) {
    auto* probe = probes[i];
    if (!IsManagedAlive(probe)) continue;
    // By value: the enum's static constants are not exported for linking.
    constexpr int32_t kRealtime = 1;         // ReflectionProbeMode.Realtime
    constexpr int32_t kIndividualFaces = 1;  // ReflectionProbeTimeSlicingMode.IndividualFaces
    if (probe->get_mode().value__ != kRealtime) continue;
    int const before = probe->get_resolution();
    if (before > 128) probe->set_resolution(128);
    probe->set_hdr(false);
    probe->set_timeSlicingMode(UnityEngine::Rendering::ReflectionProbeTimeSlicingMode(kIndividualFaces));
    // Refreshed by the mod about once a second (Runtime::RefreshSlowProbes)
    // rather than continuously: one face a frame was still an extra pass
    // over the scene every frame for each probe (0.15.8).
    constexpr int32_t kViaScripting = 2;  // ReflectionProbeRefreshMode.ViaScripting
    probe->set_refreshMode(UnityEngine::Rendering::ReflectionProbeRefreshMode(kViaScripting));
    changed++;
    auto probeObject = probe->get_gameObject();
    PaperLogger.info("Vivify reflection probe '{}' reduced: {} px -> {} px, no HDR, refreshed once a second",
                     IsManagedAlive(probeObject.unsafePtr()) ? ToStdString(probeObject->get_name()) : "?", before,
                     std::min(before, 128));
  }
  return changed;
}
}
}

namespace Vivify {

void RestoreMainCameraFarClip() {
  if (gSavedMainCamFar.saved && gSavedMainCamFar.camera) {
    auto* cam = gSavedMainCamFar.camera.ptr();
    if (IsManagedAlive(cam)) {
      cam->set_farClipPlane(gSavedMainCamFar.originalFar);
    }
  }
  gSavedMainCamFar = {};
  gDarknessSwapLogged = false;
}

std::vector<AssignedPrefabInfo*> Runtime::FindAssignedPrefabs(std::string_view objectType,
                                                              GlobalNamespace::NoteData* noteData,
                                                              AssignedPrefabKind kind) {
  std::vector<AssignedPrefabInfo*> result;
  for (auto& info : _assignedPrefabs) {
    if (info.objectType != objectType || info.kind != kind) continue;
    if (AssignmentMatchesTracks(info, noteData)) {
      result.emplace_back(&info);
    }
  }
  return result;
}

std::vector<AssignedPrefabInfo*> Runtime::FindAssignedSaberPrefabs(int type) {
  std::vector<AssignedPrefabInfo*> result;
  for (auto& info : _assignedPrefabs) {
    if (info.objectType == "saber" && info.kind == AssignedPrefabKind::Object &&
        info.saberType.has_value() && info.saberType.value() == type) {
      result.emplace_back(&info);
    }
  }
  return result;
}

std::vector<AssignedPrefabInfo*> Runtime::FindAssignedSaberTrailPrefabs(int type) {
  std::vector<AssignedPrefabInfo*> result;
  for (auto& info : _assignedPrefabs) {
    if (info.objectType == "saber" && info.kind == AssignedPrefabKind::Trail &&
        info.saberType.has_value() && info.saberType.value() == type) {
      result.emplace_back(&info);
    }
  }
  return result;
}

std::vector<AssignedPrefabInfo*> Runtime::FindAssignedDebrisPrefabs(GlobalNamespace::NoteData* noteData) {
  if (noteData == nullptr) return {};
  auto gameplayType = noteData->get_gameplayType();
  if (gameplayType == GlobalNamespace::NoteData_GameplayType::Normal) {
    return FindAssignedPrefabs("colorNotes", noteData, AssignedPrefabKind::Debris);
  }
  if (gameplayType == GlobalNamespace::NoteData_GameplayType::BurstSliderHead) {
    return FindAssignedPrefabs("burstSliders", noteData, AssignedPrefabKind::Debris);
  }
  if (gameplayType == GlobalNamespace::NoteData_GameplayType::BurstSliderElement) {
    return FindAssignedPrefabs("burstSliderElements", noteData, AssignedPrefabKind::Debris);
  }
  return {};
}

bool Runtime::AssignmentMatchesTracks(AssignedPrefabInfo const& info, GlobalNamespace::NoteData* noteData) {
  if (info.tracks.empty()) return true;
  if (noteData == nullptr) return false;
  auto* customNoteData = il2cpp_utils::try_cast<CustomJSONData::CustomNoteData>(noteData).value_or(nullptr);
  if (customNoteData == nullptr || customNoteData->customData == nullptr) return false;
  auto& ad = TracksAD::getAD(customNoteData->customData);

  auto matches = [&](auto const& noteTracks) {
    for (auto const& noteTrack : noteTracks) {
      for (auto const& assigned : info.tracks) {
        if (assigned == noteTrack) return true;
      }
    }
    return false;
  };
  if (matches(ad.tracks)) return true;

  if (ad.tracks.empty() && customNoteData->customData->value.has_value()) {
    bool const v2 = _currentBeatmapData != nullptr && _currentBeatmapData->v2orEarlier;
    auto parsedTracks = ReadTracks(customNoteData->customData->value.value().get(), v2);
    if (matches(parsedTracks)) return true;
  }
  return false;
}

void Runtime::AddAssignedPrefab(std::string_view objectType, AssignedPrefabKind kind, std::string asset,
                                std::vector<TrackW> tracks, bool additive, std::optional<int> saberType) {
  if (asset.empty()) return;

  AssignedPrefabInfo info;
  info.asset = std::move(asset);
  info.tracks = std::move(tracks);
  info.objectType = std::string(objectType);
  info.saberType = saberType;
  info.kind = kind;
  info.additive = additive;
  VIVIFY_DEBUG("Vivify AssignObjectPrefab: objectType='{}' kind={} asset='{}' tracks={} additive={} saberType={}",
               std::string(objectType), static_cast<int>(kind), info.asset, info.tracks.size(), additive,
               saberType.has_value() ? std::to_string(*saberType) : std::string("-"));
  _assignedPrefabs.push_back(std::move(info));
}

void Runtime::AddAssignedTrail(std::string asset, bool additive, int saberType,
                               std::optional<UnityEngine::Vector3> topPos,
                               std::optional<UnityEngine::Vector3> bottomPos,
                               std::optional<float> duration, std::optional<int> samplingFrequency,
                               std::optional<int> granularity) {
  if (asset.empty()) return;
  AssignedPrefabInfo info;
  info.asset = std::move(asset);
  info.objectType = "saber";
  info.saberType = saberType;
  info.kind = AssignedPrefabKind::Trail;
  info.additive = additive;
  info.trailTopPos = topPos;
  info.trailBottomPos = bottomPos;
  info.trailDuration = duration;
  info.trailSamplingFrequency = samplingFrequency;
  info.trailGranularity = granularity;
  VIVIFY_DEBUG("Vivify AssignObjectPrefab(trail): asset='{}' saberType={} additive={}", info.asset, saberType, additive);
  _assignedPrefabs.push_back(std::move(info));
}

bool Runtime::TracksOverlap(std::vector<TrackW> const& left, std::vector<TrackW> const& right) const {
  if (left.empty() || right.empty()) return false;
  for (auto const& leftTrack : left) {
    for (auto const& rightTrack : right) {
      if (leftTrack == rightTrack) return true;
    }
  }
  return false;
}

void Runtime::ClearAssignedPrefabs(std::string_view objectType, std::optional<AssignedPrefabKind> kind,
                                   std::optional<int> saberType, std::vector<TrackW> const* tracks) {
  _assignedPrefabs.erase(std::remove_if(_assignedPrefabs.begin(), _assignedPrefabs.end(),
      [this, objectType, kind, saberType, tracks](AssignedPrefabInfo const& info) {
        if (info.objectType != objectType) return false;
        if (kind.has_value() && info.kind != kind.value()) return false;
        if (saberType.has_value() && (!info.saberType.has_value() || info.saberType.value() != saberType.value())) return false;
        if (tracks != nullptr && !tracks->empty() && !info.tracks.empty() && !TracksOverlap(info.tracks, *tracks)) {
          return false;
        }
        return true;
      }),
      _assignedPrefabs.end());
}

// Answers "would spawning this prefab put anything on screen (or in the mix)?"
// exactly once per asset.
//
// The materials are repaired first, because the answer depends on the repair:
// a shader with no GLES program may still end up drawable once a stand-in has
// been substituted for it. RepairGameObjectMaterials already ran over every
// loaded prefab at level load and remembers what it has seen, so calling it
// here is a no-op in the normal case and a correctness guard if this asset
// arrived some other way.
//
// The prefab asset is inspected rather than a spawned copy: an instance shares
// its materials with the asset it came from, so the verdict is the same, and
// checking the asset means never having to spawn anything to find out.
PrefabRenderability Runtime::EvaluatePrefabRenderability(std::string_view asset) {
  auto key = NormalizeAssetKey(asset);
  if (auto it = _prefabRenderability.find(key); it != _prefabRenderability.end()) {
    return it->second;
  }

  auto* prefab = GetAssetAs<UnityEngine::GameObject>(asset);
  // An asset that is not a prefab at all is somebody else's problem; say
  // "renderable" so nothing here changes how it is handled.
  if (!IsManagedAlive(prefab)) return PrefabRenderability::Renderable;

  RepairGameObjectMaterials(prefab, asset);

  bool renderable = false;
  auto renderers = prefab->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  for (int i = 0; i < renderers.size() && !renderable; i++) {
    auto* renderer = renderers[i];
    if (!IsManagedAlive(renderer)) continue;
    auto materials = renderer->get_sharedMaterials();
    if (!materials) continue;
    for (int j = 0; j < materials.size(); j++) {
      auto* material = materials[j].unsafePtr();
      if (!IsManagedAlive(material)) continue;
      auto* shader = material->get_shader().unsafePtr();
      if (IsManagedAlive(shader) && shader->get_isSupported()) {
        renderable = true;
        break;
      }
    }
  }

  PrefabRenderability verdict = PrefabRenderability::Renderable;
  if (!renderable) {
    // Renderers are not the only way a prefab is noticed. A light still lights
    // the scene and an audio source is still audible with nothing drawn, so
    // those have to be spawned even though they are invisible. Everything else
    // needs a renderer to reach the player.
    auto lights = prefab->GetComponentsInChildren<UnityEngine::Light*>(true);
    auto audio = prefab->GetComponentsInChildren<UnityEngine::AudioSource*>(true);
    auto canvases = prefab->GetComponentsInChildren<UnityEngine::Canvas*>(true);
    bool const hasSideEffects = (lights && lights.size() > 0) || (audio && audio.size() > 0) ||
                                (canvases && canvases.size() > 0);
    verdict = hasSideEffects ? PrefabRenderability::SideEffectsOnly : PrefabRenderability::Inert;

    PaperLogger.warn("Vivify prefab '{}': no renderer has a shader this GPU can run -- {}", asset,
                     verdict == PrefabRenderability::Inert
                         ? "it will be skipped and the original visual kept"
                         : "it draws nothing but still emits light/sound, so it is still spawned");
  }

  _prefabRenderability.emplace(std::move(key), verdict);
  return verdict;
}

std::vector<AssignedPrefabInfo*> Runtime::GetValidPrefabInfos(std::vector<AssignedPrefabInfo*> const& infos) {
  std::vector<AssignedPrefabInfo*> result;
  result.reserve(infos.size());
  for (auto* info : infos) {
    if (info == nullptr) continue;
    bool valid = false;
    if (info->kind == AssignedPrefabKind::Trail) {
      auto* material = GetAssetAs<UnityEngine::Material>(info->asset);
      valid = IsManagedAlive(material);
    } else {
      auto* prefab = GetAssetAs<UnityEngine::GameObject>(info->asset);
      // A prefab that can neither be seen nor heard is dropped here rather than
      // spawned and left invisible. The player-visible outcome is unchanged --
      // the original note or saber stays on screen either way -- but the copy
      // that nothing would have drawn is never created.
      valid = IsManagedAlive(prefab) &&
              EvaluatePrefabRenderability(info->asset) != PrefabRenderability::Inert;
    }
    if (valid) {
      result.emplace_back(info);
    }
  }
  return result;
}

bool Runtime::ShouldHideOriginal(std::vector<AssignedPrefabInfo*> const& infos) const {
  return std::any_of(infos.begin(), infos.end(), [](AssignedPrefabInfo const* info) {
    return info != nullptr && !info->additive;
  });
}

void Runtime::HandleAssignObjectPrefab(CustomJSONData::CustomEventData*, rapidjson::Value const& json) {
  bool const v2 = _currentBeatmapData != nullptr && _currentBeatmapData->v2orEarlier;
  bool const additive = [&json]() {
    auto loadMode = ReadStringView(json, "loadMode");
    return loadMode.has_value() && NormalizeAssetKey(*loadMode) == "additive";
  }();

  auto applyAsset = [this, additive](rapidjson::Value const& objVal,
                                     std::string_view objType,
                                     AssignedPrefabKind kind,
                                     std::string_view key,
                                     std::vector<TrackW> tracks,
                                     std::optional<int> saberType = std::nullopt) {
    auto asset = ReadAssetValue(objVal, key);
    if (asset.state == AssetValueState::Missing) return;
    if (asset.state == AssetValueState::Null) {
      ClearAssignedPrefabs(objType, kind, saberType, &tracks);
      return;
    }
    if (!additive) {
      ClearAssignedPrefabs(objType, kind, saberType, &tracks);
    }
    AddAssignedPrefab(objType, kind, std::move(asset.value), std::move(tracks), additive, saberType);
  };
  auto applyTrail = [this, additive](rapidjson::Value const& objVal, int saberType) {
    auto asset = ReadAssetValue(objVal, "trailAsset");
    if (asset.state == AssetValueState::Missing) return;
    if (asset.state == AssetValueState::Null) {
      ClearAssignedPrefabs("saber", AssignedPrefabKind::Trail, saberType);
      return;
    }
    if (!additive) {
      ClearAssignedPrefabs("saber", AssignedPrefabKind::Trail, saberType);
    }
    AddAssignedTrail(std::move(asset.value),
                     additive,
                     saberType,
                     ReadVector3(objVal, "trailTopPos"),
                     ReadVector3(objVal, "trailBottomPos"),
                     ReadFloat(objVal, "trailDuration"),
                     ReadInt(objVal, "trailSamplingFrequency"),
                     ReadInt(objVal, "trailGranularity"));
  };

  bool notesChanged = false;
  auto processTrackedObject = [&](std::string_view objType) {
    auto* objVal = ReadValuePtr(json, objType);
    if (objVal == nullptr || !objVal->IsObject()) return;
    notesChanged = true;
    auto tracks = ReadTracks(*objVal, v2);
    applyAsset(*objVal, objType, AssignedPrefabKind::Object, "asset", tracks);
    applyAsset(*objVal, objType, AssignedPrefabKind::Debris, "debrisAsset", tracks);
  };

  if (auto* colorNotes = ReadValuePtr(json, "colorNotes"); colorNotes != nullptr && colorNotes->IsObject()) {
    notesChanged = true;
    auto tracks = ReadTracks(*colorNotes, v2);
    applyAsset(*colorNotes, "colorNotes", AssignedPrefabKind::Object, "asset", tracks);
    applyAsset(*colorNotes, "colorNotes", AssignedPrefabKind::AnyDirectionObject, "anyDirectionAsset", tracks);
    applyAsset(*colorNotes, "colorNotes", AssignedPrefabKind::Debris, "debrisAsset", tracks);
  }
  processTrackedObject("bombNotes");
  processTrackedObject("burstSliders");
  processTrackedObject("burstSliderElements");

  bool saberChanged = false;
  if (auto* saber = ReadValuePtr(json, "saber"); saber != nullptr && saber->IsObject()) {
    auto type = ReadStringView(*saber, "type");
    std::vector<int> saberTypes;
    std::string normalizedType = type.has_value() ? NormalizeAssetKey(*type) : "both";
    if (normalizedType == "both") {
      saberTypes = {0, 1};
    } else if (normalizedType == "left" || normalizedType == "sabera") {
      saberTypes = {0};
    } else if (normalizedType == "right" || normalizedType == "saberb") {
      saberTypes = {1};
    }

    for (int saberType : saberTypes) {
      applyAsset(*saber, "saber", AssignedPrefabKind::Object, "asset", {}, saberType);
      applyTrail(*saber, saberType);
      saberChanged = true;
    }
  }
  if (saberChanged) {
    ApplySaberVisualsToActive();
  }

  if (notesChanged) {
    RefreshActiveNoteVisuals();
  }
}

std::string Runtime::ComputePrefabFingerprint(std::vector<AssignedPrefabInfo*> const& infos) const {
  std::string fingerprint;
  for (auto const* info : infos) {
    if (info == nullptr) continue;
    fingerprint += info->asset;
    fingerprint += '\x1f';
    fingerprint += info->additive ? '1' : '0';
    fingerprint += static_cast<char>('0' + static_cast<int>(info->kind));
    fingerprint += '\x1e';
  }
  return fingerprint;
}

std::string Runtime::ComputeSaberFingerprint(std::vector<AssignedPrefabInfo*> const& modelInfos,
                                             std::vector<AssignedPrefabInfo*> const& trailInfos) const {
  std::string fingerprint = ComputePrefabFingerprint(modelInfos);
  fingerprint += '\x1d';
  auto formatVector = [](std::optional<UnityEngine::Vector3> const& value) {
    return value.has_value() ? fmt::format("{:.4f},{:.4f},{:.4f}", value->x, value->y, value->z)
                             : std::string("-");
  };
  for (auto const* info : trailInfos) {
    if (info == nullptr) continue;
    fingerprint += info->asset;
    fingerprint += '\x1f';
    fingerprint += info->additive ? '1' : '0';
    fingerprint += formatVector(info->trailTopPos);
    fingerprint += '|';
    fingerprint += formatVector(info->trailBottomPos);
    fingerprint += '|';
    fingerprint += info->trailDuration.has_value() ? fmt::format("{:.4f}", *info->trailDuration) : std::string("-");
    fingerprint += '|';
    fingerprint += info->trailSamplingFrequency.has_value() ? std::to_string(*info->trailSamplingFrequency)
                                                            : std::string("-");
    fingerprint += '|';
    fingerprint += info->trailGranularity.has_value() ? std::to_string(*info->trailGranularity) : std::string("-");
    fingerprint += '\x1e';
  }
  return fingerprint;
}

bool Runtime::ReplacementIntact(VisualReplacement const& replacement) const {
  for (auto* spawned : replacement.spawnedObjects) {
    if (!IsAlive(spawned)) return false;
  }
  for (auto* followedTrail : replacement.followedTrails) {
    if (!IsAlive(followedTrail) || !IsAlive(followedTrail->____trailRenderer.unsafePtr())) return false;
  }
  return true;
}

// A replacement prefab is only worth hiding the original for if it can actually
// be drawn. If a bundle's shaders cannot run on this GPU and no stand-in could
// be found, hiding the original would leave nothing on screen at all -- an
// invisible note is far worse than one wearing the default look.
// Whether a replacement will actually show something where the original was.
//
// Any renderer with a runnable shader used to be enough, and a particle system
// counts as a renderer. A note prefab whose mesh shader cannot run but whose
// sparkle particles can therefore passed, the real note was hidden, and what was
// left was a few particles where a note should be -- notes that "go away" for
// the stretch of a song that assigns that prefab and "come back" when the map
// switches to another. So when a prefab has meshes, one of the meshes has to be
// drawable; only a prefab with no mesh at all (a pure particle or line effect)
// is judged on its other renderers.
bool Runtime::ReplacementCanRender(VisualReplacement const& replacement) const {
  auto drawable = [this](UnityEngine::Renderer* renderer) {
    auto materials = renderer->get_sharedMaterials();
    if (!materials) return false;
    for (int i = 0; i < materials.size(); i++) {
      auto* material = materials[i].unsafePtr();
      if (!IsAlive(material)) continue;
      auto* shader = material->get_shader().unsafePtr();
      if (IsAlive(shader) && shader->get_isSupported()) return true;
    }
    return false;
  };
  bool hasMesh = false;
  bool anyDrawable = false;
  for (auto* renderer : replacement.replacementRenderers) {
    if (!IsAlive(renderer)) continue;
    bool const isMesh = il2cpp_utils::try_cast<UnityEngine::MeshRenderer>(renderer).has_value() ||
                        il2cpp_utils::try_cast<UnityEngine::SkinnedMeshRenderer>(renderer).has_value();
    bool const canDraw = drawable(renderer);
    if (isMesh) {
      hasMesh = true;
      if (canDraw) return true;
    }
    anyDrawable = anyDrawable || canDraw;
  }
  return !hasMesh && anyDrawable;
}

void Runtime::ReassertNoteReplacement(GlobalNamespace::NoteController* noteController,
                                      VisualReplacement& replacement) {

  if (!replacement.hideOriginal || !IsAlive(noteController)) return;
  std::unordered_set<UnityEngine::Renderer*> ours(replacement.replacementRenderers.begin(),
                                                  replacement.replacementRenderers.end());
  std::unordered_set<UnityEngine::Renderer*> recorded(replacement.disabledRenderers.begin(),
                                                      replacement.disabledRenderers.end());
  auto renderers = noteController->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  for (int i = 0; i < renderers.size(); i++) {
    auto* renderer = renderers[i];
    if (!IsAlive(renderer) || !renderer->get_enabled() || ours.contains(renderer)) continue;
    renderer->set_enabled(false);
    if (!recorded.contains(renderer)) {
      replacement.disabledRenderers.emplace_back(renderer);
    }
  }
}

void Runtime::ApplyNotePrefabFor(GlobalNamespace::NoteController* noteController, bool isFreshInit) {
  if (!IsAlive(noteController) || _currentBeatmapData == nullptr || _isResetting) return;
  auto* noteData = noteController->get_noteData();
  if (noteData == nullptr) {
    RestoreNoteVisuals(noteController);
    return;
  }
  auto gameplayType = noteData->get_gameplayType();
  std::string_view objectType;
  AssignedPrefabKind kind = AssignedPrefabKind::Object;
  if (gameplayType == GlobalNamespace::NoteData_GameplayType::Normal) {
    objectType = "colorNotes";
    kind = noteData->get_cutDirection().value__ == GlobalNamespace::NoteCutDirection::Any.value__
               ? AssignedPrefabKind::AnyDirectionObject
               : AssignedPrefabKind::Object;
  } else if (gameplayType == GlobalNamespace::NoteData_GameplayType::Bomb) {
    objectType = "bombNotes";
  } else if (gameplayType == GlobalNamespace::NoteData_GameplayType::BurstSliderHead) {
    objectType = "burstSliders";
  } else if (gameplayType == GlobalNamespace::NoteData_GameplayType::BurstSliderElement) {
    objectType = "burstSliderElements";
  } else {
    RestoreNoteVisuals(noteController);
    return;
  }
  auto infos = FindAssignedPrefabs(objectType, noteData, kind);
  if (infos.empty()) {

    RestoreNoteVisuals(noteController);
    return;
  }
  // The fingerprint-cache fast path below (added in 0.4.1 to stop notes
  // flickering black on every refresh) is only safe when noteController is
  // known to still represent the SAME note it did last time we saw it --
  // i.e. called from RefreshActiveNoteVisuals for a note that's still alive
  // and tracked. Beat Saber pools/reuses NoteController instances across the
  // whole song, so the Init hooks (isFreshInit=true) can fire on a recycled
  // controller that now represents a completely different note. If the new
  // note's required prefab happens to have the same fingerprint as whatever
  // the previous occupant had cached (common -- many maps assign one prefab
  // to all colorNotes), trusting the cache here reasserts stale replacement
  // state from a note that no longer exists instead of rebuilding fresh,
  // which is what was leaving notes invisible after the pool cycled past its
  // initial batch (i.e. "after the intro").
  if (!isFreshInit) {
    auto existing = _noteReplacements.find(noteController);
    if (existing != _noteReplacements.end() &&
        existing->second.appliedFingerprint == ComputePrefabFingerprint(infos) &&
        ReplacementIntact(existing->second)) {
      ReassertNoteReplacement(noteController, existing->second);
      return;
    }
  }
  ReplaceNoteVisuals(noteController, infos);
}

void Runtime::RefreshActiveNoteVisuals() {
  if (_currentBeatmapData == nullptr || _isResetting || _noteReplacements.empty()) return;

  std::vector<GlobalNamespace::NoteController*> active;
  active.reserve(_noteReplacements.size());
  for (auto const& entry : _noteReplacements) {
    if (IsAlive(entry.first)) active.push_back(entry.first);
  }
  for (auto* noteController : active) {
    ApplyNotePrefabFor(noteController, /*isFreshInit=*/false);
  }
}

void Runtime::CleanCustomObject(UnityEngine::GameObject* go) {
  if (!IsAlive(go)) return;

  auto rigidbodies = go->GetComponentsInChildren<UnityEngine::Rigidbody*>(true);
  for (int i = 0; i < rigidbodies.size(); i++) {
    rigidbodies[i]->set_isKinematic(true);
    rigidbodies[i]->set_useGravity(false);
  }
  auto colliders = go->GetComponentsInChildren<UnityEngine::Collider*>(true);
  for (int i = 0; i < colliders.size(); i++) {
    colliders[i]->set_enabled(false);
  }
}

void Runtime::PreloadInstantiatePrefabs() {
  if (_currentBeatmapData == nullptr) {
    return;
  }
  bool const v2 = _currentBeatmapData->v2orEarlier;

  std::unordered_set<std::string> loadedIds;
  for (auto* customEventData : _currentBeatmapData->customEventDatas) {
    if (customEventData == nullptr) continue;
    if (customEventData->type == kDestroyObjectEvent) {
      if (auto* json = GetEventJson(customEventData); json != nullptr) {
        for (auto const& id : ReadStringListOrSingle(*json, "id")) {
          loadedIds.erase(id);
        }
      }
      continue;
    }
    if (customEventData->type != kInstantiatePrefabEvent) {
      continue;
    }
    auto* json = GetEventJson(customEventData);
    if (json == nullptr) {
      continue;
    }
    auto asset = ReadStringView(*json, "asset");
    if (!asset.has_value()) {
      continue;
    }
    InstantiatePrefabData data;
    data.asset = std::string(*asset);
    if (auto id = ReadStringView(*json, "id"); id.has_value()) {
      if (!loadedIds.emplace(std::string(*id)).second) {
        PaperLogger.warn("Vivify InstantiatePrefab: id '{}' already loaded at time {} — event dropped (PC parity)",
                         std::string(*id), customEventData->time);
        continue;
      }
      data.id = std::string(*id);
    }
    data.transformData = Tracks::TransformData(*json, v2);
    data.tracks = ReadTracks(*json, v2);
    bool prefabFound = false;
    if (auto* prefab = GetAssetAs<UnityEngine::GameObject>(data.asset); IsAlive(prefab)) {
      prefabFound = true;
      auto* instance = UnityEngine::Object::Instantiate(prefab);
      if (IsAlive(instance)) {
        LoweredGeometry::Prepare(instance);
        instance->SetActive(false);
        data.instance = instance;
        _levelPins.Pin(instance);
      }
    }
    if (!prefabFound) {
      PaperLogger.warn("Vivify PreloadInstantiatePrefabs: asset '{}' (id '{}') not found in bundle — "
                       "this InstantiatePrefab will do nothing",
                       data.asset, data.id.value_or("<none>"));
    } else {
      VIVIFY_DEBUG("Vivify preload prefab: asset='{}' id='{}' instance={}",
                   data.asset, data.id.value_or("<none>"), data.instance != nullptr);
    }
    _instantiatePrefabs.emplace(customEventData, std::move(data));
  }
  VIVIFY_DEBUG("Vivify PreloadInstantiatePrefabs: {} prefab event(s) preloaded", _instantiatePrefabs.size());
}

std::string Runtime::GetPrefabStorageId(CustomJSONData::CustomEventData* customEventData,
                                        InstantiatePrefabData const& data) const {
  if (data.id.has_value()) {
    return *data.id;
  }
  return "vivify_prefab_" + std::to_string(reinterpret_cast<std::uintptr_t>(customEventData));
}

void Runtime::InstantiatePrefab(CustomJSONData::CustomEventData* customEventData, rapidjson::Value const&) {
  auto it = _instantiatePrefabs.find(customEventData);
  if (it == _instantiatePrefabs.end()) {
    PaperLogger.warn("Vivify InstantiatePrefab: event not found in preload table (was the bundle loaded?)");
    return;
  }
  auto& data = it->second;
  std::string storageId = GetPrefabStorageId(customEventData, data);
  VIVIFY_DEBUG("Vivify InstantiatePrefab: asset='{}' id='{}' alreadyLive={}",
               data.asset, storageId, _livePrefabs.contains(storageId));
  if (_livePrefabs.contains(storageId)) {

    DestroyPrefabById(storageId);
  }
  if (!IsAlive(data.instance)) {
    auto* prefab = GetAssetAs<UnityEngine::GameObject>(data.asset);
    if (!IsAlive(prefab)) {
      PaperLogger.warn("Vivify InstantiatePrefab: asset '{}' (id '{}') missing at spawn time — nothing spawned",
                       data.asset, storageId);
      return;
    }
    data.instance = UnityEngine::Object::Instantiate(prefab);
    _levelPins.Pin(data.instance);
    if (!IsAlive(data.instance)) {
      data.instance = nullptr;
      PaperLogger.warn("Vivify InstantiatePrefab: Instantiate of '{}' returned null", data.asset);
      return;
    }
    LoweredGeometry::Prepare(data.instance);
    data.instance->SetActive(false);
  }
  auto* instance = data.instance;
  instance->SetActive(true);
  auto transform = instance->get_transform();
  bool const v2 = _currentBeatmapData != nullptr && _currentBeatmapData->v2orEarlier;
  data.transformData.Apply(transform, false, v2);
  if (!data.tracks.empty()) {
    for (auto const& track : data.tracks) {
      track.RegisterGameObject(instance);
    }
    auto tracksSpan = std::span<TrackW const>(data.tracks.data(), data.tracks.size());
    Tracks::GameObjectTrackController::HandleTrackData(
        instance,
        tracksSpan,
        GlobalNamespace::StaticBeatmapObjectSpawnMovementData::kNoteLinesDistance,
        v2,
        false);
  }
  auto animatorArray = instance->GetComponentsInChildren<UnityEngine::Animator*>(true);
  std::vector<UnityEngine::Animator*> animators;
  if (animatorArray) {
    animators.reserve(animatorArray.size());
    for (auto animator : animatorArray) {
      if (IsAlive(animator)) {
        animators.emplace_back(animator);
      }
    }
  }

  auto particleArray = instance->GetComponentsInChildren<UnityEngine::ParticleSystem*>(true);
  std::vector<UnityEngine::ParticleSystem*> particleSystems;
  if (particleArray) {
    particleSystems.reserve(particleArray.size());
    for (auto particleSystem : particleArray) {
      if (IsAlive(particleSystem)) {
        particleSystems.emplace_back(particleSystem);
      }
    }
  }

  auto videoArray = instance->GetComponentsInChildren<UnityEngine::Video::VideoPlayer*>(true);
  std::vector<UnityEngine::Video::VideoPlayer*> videoPlayers;
  if (videoArray) {
    for (auto videoPlayer : videoArray) {
      if (IsAlive(videoPlayer)) videoPlayers.emplace_back(videoPlayer);
    }
  }

  NoteTextureCameras(MakeTextureCamerasSingleView(instance));
  RegisterSingleViewMaterials(instance);
  GuardNaNBlackDarknessMaterials(instance, [this](std::string const& name) { return FindUsableShader(name); });
  EnsureMainCameraFarClipForBounds(instance);
  ReduceReflectionProbes(instance);
  NoteReflectionProbes(instance);
  // Recorded for crash recovery (0.15.28): a crash with nothing else to
  // blame then turns realtime probes off for this map next time.
  if (GetMapReflectionProbes() && !_recoveryMode && !_skipReflectionProbes && HasRealtimeReflectionProbe(instance))
    Recovery::ReflectionProbesStarted(
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
  NoteHeadsetLayers(instance, data.asset);
  // No physics for a map's scenery (0.15.10). Prefabs carry the colliders
  // Unity puts on every primitive (743 Aether has 43 mesh colliders), nothing
  // in a map uses them, and animated ones are moved through the physics scene
  // every frame. They are also the likeliest source of the controllers
  // buzzing at random in Vivify maps: the sabers' own physics checks run
  // against whatever colliders are in reach.
  CleanCustomObject(instance);
  if (LoadedBundleIsConverted()) {
    int const particles = DisableParticleInstancing(instance);
    if (particles > 0) {
      VIVIFY_DEBUG("Vivify InstantiatePrefab: GPU instancing off on {} particle system(s) of '{}'", particles,
                   data.asset);
    }
  }
  int const culledAnimators = CullOffscreenAnimators(instance);
  NoteSpawnedText(instance, data.asset);
  VIVIFY_DEBUG("Vivify InstantiatePrefab spawned: id='{}' asset='{}' tracks={} animators={} offscreenCulled={}",
               storageId, data.asset, data.tracks.size(), animators.size(), culledAnimators);
  _levelPins.Pin(instance);
  for (auto* animator : animators) _levelPins.Pin(animator);
  for (auto* system : particleSystems) _levelPins.Pin(system);
  for (auto* player : videoPlayers) _levelPins.Pin(player);
  _livePrefabs[storageId] = LivePrefab{
      .gameObject = instance,
      .tracks = data.tracks,
      .animators = std::move(animators),
      .particleSystems = std::move(particleSystems),
      .videoPlayers = std::move(videoPlayers),
  };
}

bool Runtime::DestroyPrefabById(std::string const& id) {
  auto it = _livePrefabs.find(id);
  if (it == _livePrefabs.end()) {
    return false;
  }
  VIVIFY_DEBUG("Vivify DestroyObject: destroying live prefab id='{}'", id);
  auto prefab = std::move(it->second);
  _livePrefabs.erase(it);
  if (prefab.gameObject != nullptr) {
    // Clear cached instance pointers so teardown cannot destroy it a second time.
    for (auto& [eventData, instantiate] : _instantiatePrefabs) {
      if (instantiate.instance == prefab.gameObject) instantiate.instance = nullptr;
    }
    UnregisterSyncedObject(prefab.gameObject);
    for (auto const& track : prefab.tracks) {
      track.UnregisterGameObject(prefab.gameObject);
    }
    UnityEngine::Object::Destroy(prefab.gameObject);
  }
  return true;
}

void Runtime::DestroyObjects(rapidjson::Value const& json) {
  for (auto const& id : ReadStringListOrSingle(json, "id")) {

    if (DestroySecondaryCameraById(id)) continue;
    if (DestroyDeclaredTextureById(id)) continue;
    if (DestroyPrefabById(id)) continue;
    if (GetVivifyDebugLogging()) {
      PaperLogger.warn("Vivify DestroyObject: could not find '{}'", id);
    }
  }
}

void Runtime::PushActiveDebrisPrefabs(std::vector<AssignedPrefabInfo*> infos) {
  _lastCutDebrisPrefabs = infos;
  _activeDebrisPrefabStack.emplace_back(std::move(infos));
}

void Runtime::PopActiveDebrisPrefabs() {
  if (!_activeDebrisPrefabStack.empty()) {
    _activeDebrisPrefabStack.pop_back();
  }

}

// Note Draw Distance: turn back on what it turned off.
void ShowDistanceHiddenNote(VisualReplacement& replacement) {
  for (auto* renderer : replacement.distanceDisabled)
    if (IsManagedAlive(renderer)) renderer->set_enabled(true);
  replacement.distanceDisabled.clear();
  replacement.distanceHidden = false;
}

void Runtime::RestoreNoteVisuals(GlobalNamespace::NoteController* noteController) {
  auto it = _noteReplacements.find(noteController);
  if (it == _noteReplacements.end()) return;
  ShowDistanceHiddenNote(it->second);  // never leave a pooled renderer off
  RestoreReplacementData(it->second);
  _noteReplacements.erase(it);
}

void Runtime::RestoreDebrisVisuals(GlobalNamespace::NoteDebris* debris) {
  auto it = _debrisReplacements.find(debris);
  if (it == _debrisReplacements.end()) return;
  RestoreReplacementData(it->second);
  _debrisReplacements.erase(it);
}

void Runtime::RestoreSaberVisuals(GlobalNamespace::SaberModelController* smc) {
  auto it = _saberReplacements.find(smc);
  if (it == _saberReplacements.end()) return;
  RestoreReplacementData(it->second);
  _saberReplacements.erase(it);
}

void Runtime::DisableOriginalRenderers(UnityEngine::GameObject* gameObject, VisualReplacement& replacement) {
  if (!IsAlive(gameObject)) return;
  auto renderers = gameObject->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  for (int i = 0; i < renderers.size(); i++) {
    auto* renderer = renderers[i];
    if (IsAlive(renderer) && renderer->get_enabled()) {
      renderer->set_enabled(false);
      replacement.disabledRenderers.emplace_back(renderer);
    }
  }
}

void Runtime::DisableOriginalRenderers(ArrayW<UnityEngine::Renderer*> const& renderers,
                                       VisualReplacement& replacement) {
  if (!renderers) return;
  for (int i = 0; i < renderers.size(); i++) {
    auto* renderer = renderers[i];
    if (IsAlive(renderer) && renderer->get_enabled()) {
      renderer->set_enabled(false);
      replacement.disabledRenderers.emplace_back(renderer);
    }
  }
}

UnityEngine::Transform* Runtime::GetReplacementParent(GlobalNamespace::NoteController* noteController) {
  if (!IsAlive(noteController)) return nullptr;

  auto* noteTransform = noteController->____noteTransform.unsafePtr();
  if (IsAlive(noteTransform)) return noteTransform;

  return noteController->get_transform().unsafePtr();
}

GlobalNamespace::MaterialPropertyBlockController* Runtime::GetReplacementMaterialPropertyBlockController(
    GlobalNamespace::NoteController* noteController, UnityEngine::Transform* replacementParent) {
  if (!IsAlive(noteController)) return nullptr;
  if (IsAlive(replacementParent)) {
    auto parentObject = replacementParent->get_gameObject();
    if (IsAlive(parentObject.unsafePtr())) {
      auto* childMpb = parentObject->GetComponent<GlobalNamespace::MaterialPropertyBlockController*>();
      if (IsAlive(childMpb)) return childMpb;
    }
  }
  auto* controllerMpb = noteController->GetComponent<GlobalNamespace::MaterialPropertyBlockController*>();
  if (IsAlive(controllerMpb)) return controllerMpb;
  return noteController->GetComponentInChildren<GlobalNamespace::MaterialPropertyBlockController*>(true);
}

void Runtime::RestoreReplacementData(VisualReplacement& replacement) {
  if (replacement.hasOriginalMaterialBlockRenderers && IsAlive(replacement.materialPropertyBlockController)) {
    if (replacement.originalMaterialBlockRenderers) {
      std::vector<UnityEngine::Renderer*> aliveRenderers;
      aliveRenderers.reserve(replacement.originalMaterialBlockRenderers.size());
      for (int i = 0; i < replacement.originalMaterialBlockRenderers.size(); i++) {
        auto* renderer = replacement.originalMaterialBlockRenderers[i].unsafePtr();
        if (IsAlive(renderer)) {
          aliveRenderers.emplace_back(renderer);
        }
      }
      auto restoredRenderers = ArrayW<UnityW<UnityEngine::Renderer>>(aliveRenderers.size());
      for (size_t i = 0; i < aliveRenderers.size(); i++) {
        restoredRenderers[i] = aliveRenderers[i];
      }
      replacement.materialPropertyBlockController->____renderers = restoredRenderers;
    } else {
      replacement.materialPropertyBlockController->____renderers =
          ArrayW<UnityW<UnityEngine::Renderer>>(static_cast<il2cpp_array_size_t>(0));
    }
    // Ported from the rbatteries1-design/Lars27110 base: ApplyChanges() runs
    // native IL2CPP code that has been observed to throw on-device. Left
    // uncaught, an exception here can unwind through whatever native call
    // frame triggered it, which can disrupt unrelated systems processed in
    // the same frame (arcs, saber-clash/burn-mark effects) rather than just
    // this note's visuals.
    try {
      replacement.materialPropertyBlockController->ApplyChanges();
    } catch (std::exception const& ex) {
      PaperLogger.warn("Vivify MPB ApplyChanges skipped: context=RestoreReplacementData error={}", ex.what());
    } catch (...) {
      PaperLogger.warn("Vivify MPB ApplyChanges skipped: context=RestoreReplacementData error=unknown");
    }
  }
  for (auto* followedTrail : replacement.followedTrails) {
    if (IsAlive(followedTrail)) {
      followedTrail->Cleanup();
    }
  }
  for (auto* renderer : replacement.disabledRenderers) {
    if (IsAlive(renderer)) {
      renderer->set_enabled(true);
    }
  }
  for (auto* spawned : replacement.spawnedObjects) {
    if (IsAlive(spawned)) {
      auto pooled = _pooledReplacements.find(spawned);
      if (pooled == _pooledReplacements.end() || !pooled->second.animators.empty() ||
          !pooled->second.particleSystems.empty()) {
        UnregisterSyncedObject(spawned);
      }
      if (!ReleaseReplacement(spawned)) UnityEngine::Object::Destroy(spawned);
    }
  }
  replacement.disabledRenderers.clear();
  replacement.spawnedObjects.clear();
  replacement.replacementRenderers.clear();
  replacement.followedTrails.clear();
  replacement.materialPropertyBlockController = nullptr;
  replacement.originalMaterialBlockRenderers = nullptr;
  replacement.hasOriginalMaterialBlockRenderers = false;
  replacement.hasLastSaberColor = false;
  replacement.appliedFingerprint.clear();
  replacement.hideOriginal = false;
  replacement.hideTrails = false;
}

void Runtime::CacheReplacementRenderers(UnityEngine::GameObject* spawned, VisualReplacement& replacement) {
  if (!IsAlive(spawned)) return;
  auto renderers = spawned->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  replacement.replacementRenderers.reserve(replacement.replacementRenderers.size() + renderers.size());
  for (int i = 0; i < renderers.size(); i++) {
    auto* renderer = renderers[i];
    if (IsAlive(renderer)) {

      replacement.replacementRenderers.emplace_back(renderer);
    }
  }
}

void Runtime::InstantiateReplacementPrefab(AssignedPrefabInfo const& info,
                                           UnityEngine::Transform* parent,
                                           VisualReplacement& replacement, bool inheritParentLayer) {
  if (!IsAlive(parent)) return;
  auto* spawned = AcquireReplacement(info, parent, inheritParentLayer);
  if (!IsAlive(spawned)) return;
  replacement.spawnedObjects.emplace_back(spawned);
  if (auto pooled = _pooledReplacements.find(spawned); pooled != _pooledReplacements.end()) {
    auto const& record = pooled->second;
    if (!record.animators.empty() || !record.particleSystems.empty()) {
      UnregisterSyncedObject(spawned);
      SyncedObject synced;
      synced.root = spawned;
      synced.startTime = CurrentSongTime();
      for (auto* animator : record.animators) {
        if (IsAlive(animator)) {
          synced.animators.emplace_back(animator);
          _levelPins.Pin(animator);
        }
      }
      for (auto* particleSystem : record.particleSystems) {
        if (IsAlive(particleSystem)) {
          synced.particleSystems.emplace_back(particleSystem);
          _levelPins.Pin(particleSystem);
        }
      }
      if (!synced.animators.empty() || !synced.particleSystems.empty()) {
        _levelPins.Pin(synced.root);
        _syncedObjects.emplace_back(std::move(synced));
      }
    }
    for (auto* renderer : record.renderers) {
      if (IsAlive(renderer)) replacement.replacementRenderers.emplace_back(renderer);
    }
  } else {
    RegisterSyncedObject(spawned, CurrentSongTime());
    CacheReplacementRenderers(spawned, replacement);
  }
}

UnityEngine::GameObject* Runtime::AcquireReplacement(AssignedPrefabInfo const& info, UnityEngine::Transform* parent,
                                                     bool inheritParentLayer) {
  bool const pooling = GetPoolNoteReplacements() && !_unpoolableAssets.contains(info.asset);
  std::string const key = info.asset + (inheritParentLayer ? "|note layer" : "|own layer");
  UnityEngine::GameObject* spawned = nullptr;
  PooledReplacement* pooled = nullptr;
  if (pooling) {
    auto& stack = _replacementPool[key];
    while (!stack.empty() && spawned == nullptr) {
      auto* candidate = stack.back();
      stack.pop_back();
      auto it = _pooledReplacements.find(candidate);
      if (it != _pooledReplacements.end() && IsAlive(candidate)) {
        spawned = candidate;
        pooled = &it->second;
      } else if (it != _pooledReplacements.end()) {
        _pooledReplacements.erase(it);
      }
    }
  }

  if (pooled != nullptr) {
    pooled->inPool = false;
    _replacementsReused++;
    auto* transform = spawned->get_transform().unsafePtr();
    transform->SetParent(parent, false);
    transform->set_localPosition(pooled->localPosition);
    transform->set_localRotation(pooled->localRotation);
    transform->set_localScale(pooled->localScale);
    for (size_t i = 0; i < pooled->renderers.size(); i++) {
      if (IsAlive(pooled->renderers[i])) pooled->renderers[i]->set_enabled(pooled->rendererEnabled[i]);
    }
    spawned->SetActive(true);
  } else {
    auto* prefab = GetAssetAs<UnityEngine::GameObject>(info.asset);
    if (!IsManagedAlive(prefab)) return nullptr;
    spawned = UnityEngine::Object::Instantiate(prefab);
    if (!IsAlive(spawned)) return nullptr;
    _replacementsCreated++;
    CleanCustomObject(spawned);
    RepairGameObjectMaterials(spawned, info.asset);
    spawned->get_transform()->SetParent(parent, false);
  }

  if (inheritParentLayer) {
    if (auto* parentObject = parent->get_gameObject().unsafePtr(); IsAlive(parentObject)) {
      SetLayerRecursively(spawned, parentObject->get_layer());
    }
  }

  if (pooled != nullptr) {
    for (auto* animator : pooled->animators) {
      if (!IsAlive(animator) || !animator->get_enabled()) continue;
      if (!IsAlive(animator->get_runtimeAnimatorController().unsafePtr())) continue;
      // SetActive(true) already resets animators whose keepAnimatorStateOnDisable is false.
      // Rebind only when state persists across disable or the animator isn't initialized yet.
      if (!animator->get_isInitialized() || animator->get_keepAnimatorStateOnDisable()) {
        animator->Rebind();
      }
      animator->Update(0.01f);
    }
    return spawned;
  }

  auto animators = spawned->GetComponentsInChildren<UnityEngine::Animator*>(true);
  for (int i = 0; animators && i < animators.size(); i++) {
    auto* animator = animators[i];
    if (!IsAlive(animator)) continue;
    animator->Rebind();
    animator->Update(0.01f);
  }

  NoteTextureCameras(MakeTextureCamerasSingleView(spawned));
  RegisterSingleViewMaterials(spawned);
  GuardNaNBlackDarknessMaterials(spawned, [this](std::string const& name) { return FindUsableShader(name); });
  if (LoadedBundleIsConverted()) DisableParticleInstancing(spawned);
  ReduceReflectionProbes(spawned);
  NoteReflectionProbes(spawned);
  CullOffscreenAnimators(spawned);

  if (pooling) {
    PooledReplacement record;
    record.key = key;
    auto* transform = spawned->get_transform().unsafePtr();
    record.localPosition = transform->get_localPosition();
    record.localRotation = transform->get_localRotation();
    record.localScale = transform->get_localScale();
    auto renderers = spawned->GetComponentsInChildren<UnityEngine::Renderer*>(true);
    bool trail = false;
    for (int i = 0; i < renderers.size(); i++) {
      auto* renderer = renderers[i];
      if (!IsAlive(renderer)) continue;
      auto* klass = reinterpret_cast<Il2CppObject*>(renderer)->klass;
      if (klass != nullptr && klass->name != nullptr && std::string_view(klass->name) == "TrailRenderer") trail = true;
      record.renderers.push_back(renderer);
      record.rendererEnabled.push_back(renderer->get_enabled());
    }
    auto videoPlayers = spawned->GetComponentsInChildren<UnityEngine::Video::VideoPlayer*>(true);
    bool const hasVideoPlayer = videoPlayers && videoPlayers.size() > 0;
    if (trail || hasVideoPlayer) {
      _unpoolableAssets.insert(info.asset);
      PaperLogger.info("Vivify replacement pool: '{}' has a {}, so its copies are made fresh each time",
                       info.asset, trail ? "trail renderer" : "video player");
      return spawned;
    }
    for (int i = 0; animators && i < animators.size(); i++) {
      if (IsAlive(animators[i])) record.animators.push_back(animators[i]);
    }
    auto particles = spawned->GetComponentsInChildren<UnityEngine::ParticleSystem*>(true);
    for (int i = 0; i < particles.size(); i++) {
      if (IsAlive(particles[i])) record.particleSystems.push_back(particles[i]);
    }
    _pooledReplacements[spawned] = std::move(record);
  }
  return spawned;
}

bool Runtime::ReleaseReplacement(UnityEngine::GameObject* spawned) {
  auto it = _pooledReplacements.find(spawned);
  if (it == _pooledReplacements.end()) return false;
  constexpr size_t kMaxPooledPerAsset = 48;
  auto& stack = _replacementPool[it->second.key];
  if (!GetPoolNoteReplacements() || it->second.inPool || stack.size() >= kMaxPooledPerAsset) {
    _pooledReplacements.erase(it);
    return false;
  }
  UnityEngine::GameObject* poolRoot = _replacementPoolRoot ? _replacementPoolRoot.ptr() : nullptr;
  if (!IsManagedAlive(poolRoot)) {
    poolRoot = UnityEngine::GameObject::New_ctor(u"VivifyReplacementPool");
    poolRoot->SetActive(false);
    _replacementPoolRoot = poolRoot;
  }
  auto& record = it->second;
  for (auto* renderer : record.renderers) {
    if (IsAlive(renderer)) renderer->SetPropertyBlock(nullptr);
  }
  for (auto* particleSystem : record.particleSystems) {
    if (IsAlive(particleSystem)) {
      particleSystem->Stop(true, UnityEngine::ParticleSystemStopBehavior::StopEmittingAndClear);
    }
  }
  spawned->SetActive(false);
  spawned->get_transform()->SetParent(poolRoot->get_transform(), false);
  record.inPool = true;
  stack.push_back(spawned);
  return true;
}

void Runtime::ClearReplacementPool() {
  if (_replacementsCreated > 0 || _replacementsReused > 0) {
    PaperLogger.info("Vivify replacement pool: {} copies made, {} reused", _replacementsCreated, _replacementsReused);
  }
  for (auto& [spawned, record] : _pooledReplacements) {
    if (record.inPool && IsAlive(spawned)) UnityEngine::Object::Destroy(spawned);
  }
  _pooledReplacements.clear();
  _replacementPool.clear();
  _unpoolableAssets.clear();
  if (_replacementPoolRoot) {
    auto* poolRoot = _replacementPoolRoot.ptr();
    if (IsManagedAlive(poolRoot)) {
      UnityEngine::Object::Destroy(poolRoot);
    }
  }
  _replacementPoolRoot = nullptr;
  _replacementsCreated = 0;
  _replacementsReused = 0;
}

UnityEngine::Color Runtime::GetSaberColor(GlobalNamespace::SaberModelController* smc, GlobalNamespace::Saber* saber) {
  if (IsAlive(smc) && smc->____colorManager != nullptr) {
    return smc->____colorManager->ColorForSaberType(saber->get_saberType());
  }
  return saber != nullptr && saber->get_saberType().value__ == GlobalNamespace::SaberType::SaberA.value__
      ? UnityEngine::Color(1.0f, 0.0f, 0.0f, 1.0f)
      : UnityEngine::Color(0.0f, 0.55f, 1.0f, 1.0f);
}

UnityEngine::Color Runtime::GetNoteColor(GlobalNamespace::NoteController* noteController) {
  if (IsAlive(noteController)) {
    auto* noteData = noteController->get_noteData();
    if (noteData != nullptr) {
      auto* visuals = noteController->GetComponentInChildren<GlobalNamespace::ColorNoteVisuals*>();
      if (IsAlive(visuals) && visuals->____colorManager != nullptr) {
        return visuals->____colorManager->ColorForType(noteData->get_colorType());
      }
      return noteData->get_colorType().value__ == GlobalNamespace::ColorType::ColorA.value__
          ? UnityEngine::Color(1.0f, 0.0f, 0.0f, 1.0f)
          : UnityEngine::Color(0.0f, 0.55f, 1.0f, 1.0f);
    }
  }
  return UnityEngine::Color(1.0f, 1.0f, 1.0f, 1.0f);
}

bool Runtime::UsesStandInShading(std::vector<UnityEngine::Renderer*> const& renderers) const {
  for (auto* renderer : renderers) {
    if (!IsAlive(renderer)) continue;
    auto materials = renderer->get_sharedMaterials();
    if (!materials) continue;
    for (int i = 0; i < materials.size(); i++) {
      if (_fallbackShadedMaterials.contains(materials[i].unsafePtr())) return true;
    }
  }
  return false;
}

void Runtime::ApplyColorToRenderers(std::vector<UnityEngine::Renderer*> const& renderers, UnityEngine::Color color) {
  if (renderers.empty()) return;

  auto* block = UnityEngine::MaterialPropertyBlock::New_ctor();
  if (block == nullptr) return;
  if (UsesStandInShading(renderers)) {
    SetTintColors(block, color);
  } else {
    block->SetColor(ColorPropertyId(), color);
  }
  for (auto* renderer : renderers) {
    if (IsAlive(renderer)) {
      renderer->SetPropertyBlock(block);
    }
  }
}

void Runtime::ApplySaberReplacementColor(GlobalNamespace::SaberModelController* smc,
                                         GlobalNamespace::Saber* saber,
                                         VisualReplacement& replacement,
                                         bool force) {
  if (!IsAlive(smc) || !IsAlive(saber) || replacement.spawnedObjects.empty()) return;
  auto color = GetSaberColor(smc, saber);
  if (!force && replacement.hasLastSaberColor && NearlySameColor(color, replacement.lastSaberColor)) {
    return;
  }
  ApplyColorToRenderers(replacement.replacementRenderers, color);
  replacement.lastSaberColor = color;
  replacement.hasLastSaberColor = true;
}

void Runtime::UpdateSaberReplacementColors() {
  if (_saberReplacements.empty() || _currentBeatmapData == nullptr || _isResetting) return;
  PurgeInvalidActiveSabers();
  // Twice a second: a saber mod can build or re-enable its model after the
  // map's saber went on, and it would then draw through the map's (0.15.4).
  float const now = UnityEngine::Time::get_unscaledTime();
  bool const sweep = now < _lastSaberHideSweep || now - _lastSaberHideSweep >= 0.5f;
  if (sweep) _lastSaberHideSweep = now;
  for (auto const& target : _activeSabers) {
    auto it = _saberReplacements.find(target.controller);
    if (it != _saberReplacements.end()) {
      ApplySaberReplacementColor(target.controller, target.saber, it->second);
      // What is already known to be hidden stays hidden every frame (0.15.16).
      // A saber mod or the game's trail switches its renderer back on, and
      // until the next sweep below both sabers drew in the same place:
      // Aether's sabers flickered. The sweep still finds new renderers.
      if (it->second.hideOriginal || it->second.hideTrails) {
        for (auto* renderer : it->second.disabledRenderers) {
          if (IsAlive(renderer) && renderer->get_enabled()) renderer->set_enabled(false);
        }
      }
      if (sweep && it->second.hideTrails) HideOtherSaberTrails(target.controller, target.saber, it->second);
      if (sweep && it->second.hideOriginal) {
        // Only while the map's own model can be seen: with nothing of it on
        // screen, hiding everything else left no saber at all (0.15.5).
        if (EnsureMapSaberVisible(target.controller, target.saber, it->second)) {
          HideOtherSaberRenderers(target.controller, target.saber, it->second);
        }
      }
    }
  }
}

// Makes sure the map's saber model is actually on screen, and says whether it
// is (0.15.6). 0.15.4 hid every other renderer under the saber whenever a map
// saber was applied; with a custom saber mod the map's model was not being
// drawn, so nothing was left: invisible sabers. Three things a saber mod does
// to the game's model object, which the map's model hangs under, undo it:
//  - it switches that object off or scales it to nothing: the map's model
//    moves up to the saber itself, which the mod leaves alone;
//  - it disables every renderer under it once its own saber has loaded, the
//    map's included: those are switched back on;
// If the model still cannot be seen, everything hidden for it comes back and
// hiding stops for this saber, so there is always a saber in the hand.
bool Runtime::EnsureMapSaberVisible(GlobalNamespace::SaberModelController* smc, GlobalNamespace::Saber* saber,
                                    VisualReplacement& replacement) {
  auto visible = [this, &replacement]() {
    for (auto* renderer : replacement.replacementRenderers) {
      if (!IsAlive(renderer) || !renderer->get_enabled()) continue;
      auto gameObject = renderer->get_gameObject();
      if (!IsAlive(gameObject.unsafePtr()) || !gameObject->get_activeInHierarchy()) continue;
      auto const scale = renderer->get_transform()->get_lossyScale();
      if (std::abs(scale.x) < 1e-5f && std::abs(scale.y) < 1e-5f && std::abs(scale.z) < 1e-5f) continue;
      return true;
    }
    return false;
  };
  if (replacement.replacementRenderers.empty()) return false;  // trail only: nothing to stand in
  // A saber the game itself has switched off -- the pause menu does -- shows
  // nothing whatever is under it, and says nothing about the map's model.
  // 0.15.6 took that for "cannot be shown" on every pause and gave the
  // player's own saber back (0.15.9).
  if (IsAlive(saber)) {
    auto saberObject = saber->get_gameObject();
    if (IsAlive(saberObject.unsafePtr()) && !saberObject->get_activeInHierarchy()) return true;
  }
  if (visible()) return true;

  // Renderers a saber mod switched off along with the game's model.
  int reenabled = 0;
  for (auto* renderer : replacement.replacementRenderers) {
    if (IsAlive(renderer) && !renderer->get_enabled()) {
      renderer->set_enabled(true);
      reenabled++;
    }
  }
  // A model object that is off or scaled away: hang the map's model on the
  // saber instead.
  int moved = 0;
  auto* saberTransform = IsAlive(saber) ? saber->get_transform().unsafePtr() : nullptr;
  auto* modelTransform = IsAlive(smc) ? smc->get_transform().unsafePtr() : nullptr;
  if (!visible() && IsAlive(saberTransform) && saberTransform != modelTransform) {
    for (auto* spawned : replacement.spawnedObjects) {
      if (!IsAlive(spawned)) continue;
      auto transform = spawned->get_transform();
      if (transform->get_parent().unsafePtr() != modelTransform) continue;
      transform->SetParent(saberTransform, false);
      moved++;
    }
  }
  bool const nowVisible = visible();
  if (reenabled > 0 || moved > 0 || !nowVisible) {
    PaperLogger.info("Vivify saber: the map's model was not being drawn (another saber mod hid or switched off "
                     "the game's model); re-enabled {} renderer(s), moved {} object(s) onto the saber, visible "
                     "now: {}", reenabled, moved, BoolText(nowVisible));
  }
  if (nowVisible) return true;
  // Give the player's saber back rather than leave nothing.
  for (auto* renderer : replacement.disabledRenderers) {
    if (IsAlive(renderer)) renderer->set_enabled(true);
  }
  replacement.disabledRenderers.clear();
  replacement.hideOriginal = false;
  PaperLogger.warn("Vivify saber: the map's saber model cannot be shown here; keeping your own saber visible");
  return false;
}

// Hides every renderer under the saber that is not the map's own: the game's
// model, and whatever a custom saber mod put there, beside the game's model or
// in place of it. The map's model stays a child of the saber, so anything that
// moves the saber itself -- a trick mod throwing or spinning it -- carries the
// map's model along. Hidden renderers come back with RestoreReplacementData.
void Runtime::HideOtherSaberRenderers(GlobalNamespace::SaberModelController* smc, GlobalNamespace::Saber* saber,
                                      VisualReplacement& replacement) {
  auto hideUnder = [this, &replacement](UnityEngine::GameObject* root) {
    if (!IsAlive(root)) return;
    auto renderers = root->GetComponentsInChildren<UnityEngine::Renderer*>(true);
    for (int i = 0; renderers && i < renderers.size(); i++) {
      auto* renderer = renderers[i];
      if (!IsAlive(renderer) || !renderer->get_enabled()) continue;
      auto* transform = renderer->get_transform().unsafePtr();
      bool ours = false;
      for (auto* spawned : replacement.spawnedObjects) {
        if (IsAlive(spawned) && transform->IsChildOf(spawned->get_transform())) {
          ours = true;
          break;
        }
      }
      // The map trail's own renderer is a separate object, which a saber mod
      // can have parented under the saber: never one of "the others".
      for (auto* trail : replacement.followedTrails) {
        auto* trailRenderer = IsAlive(trail) ? trail->____trailRenderer.unsafePtr() : nullptr;
        if (IsAlive(trailRenderer) && trailRenderer->____meshRenderer &&
            static_cast<UnityEngine::Renderer*>(trailRenderer->____meshRenderer.unsafePtr()) == renderer) {
          ours = true;
        }
      }
      if (ours) continue;
      renderer->set_enabled(false);
      if (std::find(replacement.disabledRenderers.begin(), replacement.disabledRenderers.end(), renderer) ==
          replacement.disabledRenderers.end()) {
        replacement.disabledRenderers.emplace_back(renderer);
      }
    }
  };
  if (IsAlive(smc)) hideUnder(smc->get_gameObject().unsafePtr());
  if (IsAlive(saber)) hideUnder(saber->get_gameObject().unsafePtr());
}

// A prefab's realtime reflection probes (0.15.8). Those the mod refreshes are
// remembered, and a converted map with any is marked like one with texture
// cameras: a probe draws into a cubemap, one view at a time, where the
// converted two-eye programs draw nothing -- Get Your Wish's water reflected
// the notes and none of the map. With the marker the map's single-view
// shaders are prepared at selection and swapped in while a probe renders
// (OnAnyCameraPreCull), before culling and depth generation.
void Runtime::NoteReflectionProbes(UnityEngine::GameObject* root) {
  if (!IsAlive(root)) return;
  int realtime = 0;
  auto probes = root->GetComponentsInChildren<UnityEngine::ReflectionProbe*>(true);
  for (int i = 0; probes && i < probes.size(); i++) {
    auto* probe = probes[i];
    if (!IsAlive(probe) || probe->get_mode().value__ != 1) continue;  // ReflectionProbeMode.Realtime
    realtime++;
    if (probe->get_refreshMode().value__ == 2 &&
        std::find(_slowProbes.begin(), _slowProbes.end(), probe) == _slowProbes.end()) {
      _slowProbes.push_back(probe);
    }
  }
  if (realtime > 0) {
    InstallCameraCallbacks();
    NoteTextureCameras(realtime);
  }
}

namespace {
#ifdef VIVIFY_GAME_1_45_3
struct UrpProbeCubeState {
  SafePtrUnity<UnityEngine::RenderTexture> rt;
  int32_t renderId = -1;
  int resolution = 0;
  bool createdLogged = false;
  bool finishedLogged = false;
  bool customBakedBound = false;
  bool renderFailLogged = false;
};

std::unordered_map<UnityEngine::ReflectionProbe*, UrpProbeCubeState> gUrpProbeCubes;
bool gSavedSpecCubeGlobals = false;
SafePtrUnity<UnityEngine::Texture> gPrevGlobalSpecCube0;
UnityEngine::Vector4 gPrevGlobalSpecCube0Hdr{0.0f, 0.0f, 0.0f, 0.0f};
bool gSavedCustomReflection = false;
SafePtrUnity<UnityEngine::Texture> gPrevCustomReflection;
UnityEngine::Rendering::DefaultReflectionMode gPrevDefaultReflectionMode{0};
SafePtrUnity<UnityEngine::RenderTexture> gActiveGlobalSpecCubeRt;
bool gSpecCubeGlobalLogged = false;
bool gSpecCubeCreateFailedLogged = false;

void DestroyUrpProbeCube(UrpProbeCubeState& state) {
  if (state.rt) {
    auto* rt = state.rt.ptr();
    if (IsManagedAlive(rt)) {
      if (rt->IsCreated()) rt->Release();
      UnityEngine::Object::Destroy(rt);
    }
  }
  state.rt = nullptr;
  state.renderId = -1;
  state.resolution = 0;
  state.customBakedBound = false;
}

UnityEngine::Experimental::Rendering::GraphicsFormat ChooseUrpProbeColorFormat(bool& useMipMaps) {
  using GF = UnityEngine::Experimental::Rendering::GraphicsFormat;
  using GFU = UnityEngine::Experimental::Rendering::GraphicsFormatUsage;
  // Prefer non-HDR 8-bit formats to match ReduceReflectionProbes (hdr=false) and keep memory small;
  // sRGB matches MainCamera's linear-space sampling.
  GF const kCandidates[] = {
      GF::R8G8B8A8_SRGB,
      GF::R8G8B8A8_UNorm,
      GF::R16G16B16A16_SFloat,
  };
  for (GF candidate : kCandidates) {
    if (UnityEngine::SystemInfo::IsFormatSupported(candidate, GFU::Render) &&
        UnityEngine::SystemInfo::IsFormatSupported(candidate, GFU::Sample)) {
      useMipMaps = UnityEngine::SystemInfo::IsFormatSupported(candidate, GFU::Linear);
      return candidate;
    }
  }
  useMipMaps = false;
  return GF::None;
}

UnityEngine::RenderTexture* EnsureUrpProbeCubeRT(UnityEngine::ReflectionProbe* probe, UrpProbeCubeState& state) {
  int const targetRes = std::clamp(probe->get_resolution(), 16, 128);
  if (state.rt) {
    auto* existing = state.rt.ptr();
    if (IsManagedAlive(existing) && existing->IsCreated() && state.resolution == targetRes) {
      return existing;
    }
  }
  DestroyUrpProbeCube(state);
  using GF = UnityEngine::Experimental::Rendering::GraphicsFormat;
  bool useMipMaps = false;
  GF const colorFormat = ChooseUrpProbeColorFormat(useMipMaps);
  if (colorFormat.value__ == GF::None.value__) {
    if (!gSpecCubeCreateFailedLogged) {
      gSpecCubeCreateFailedLogged = true;
      PaperLogger.warn("Vivify URP reflection probe: no supported cube RenderTexture format (Render+Sample)");
    }
    return nullptr;
  }
  UnityEngine::RenderTextureDescriptor desc{};
  desc._ctor(targetRes, targetRes, colorFormat, 16);
  desc.set_dimension(UnityEngine::Rendering::TextureDimension::Cube);
  desc.set_volumeDepth(1);
  desc.set_msaaSamples(1);
  desc.set_useMipMap(useMipMaps);
  desc.set_autoGenerateMips(useMipMaps);
  auto* rt = UnityEngine::RenderTexture::New_ctor(desc);
  if (!IsManagedAlive(rt)) return nullptr;
  rt->set_name(u"Vivify URP ReflectionProbe Cube");
  rt->set_hideFlags(UnityEngine::HideFlags::HideAndDontSave);
  rt->set_dimension(UnityEngine::Rendering::TextureDimension::Cube);
  rt->set_useMipMap(useMipMaps);
  rt->set_autoGenerateMips(useMipMaps);
  if (!rt->Create()) {
    if (useMipMaps) {
      rt->set_useMipMap(false);
      rt->set_autoGenerateMips(false);
      useMipMaps = false;
    }
    if (!rt->Create()) {
      UnityEngine::Object::Destroy(rt);
      if (!gSpecCubeCreateFailedLogged) {
        gSpecCubeCreateFailedLogged = true;
        PaperLogger.warn("Vivify URP reflection probe: failed to create {}x{} Cube RT (gf={})",
                         targetRes, targetRes, colorFormat.value__);
      }
      return nullptr;
    }
  }
  state.rt = rt;
  state.resolution = targetRes;
  state.renderId = -1;
  state.customBakedBound = false;
  if (!state.createdLogged) {
    state.createdLogged = true;
    auto go = probe->get_gameObject();
    PaperLogger.info("Vivify URP reflection probe: created {}x{} Cube RT (gf={}, mips={}) for '{}'",
                     targetRes, targetRes, colorFormat.value__, BoolText(useMipMaps),
                     IsManagedAlive(go.unsafePtr()) ? ToStdString(go->get_name()) : "?");
  }
  return rt;
}
#endif
}  // namespace

void ReleaseUrpProbeCubeTextures() {
#ifdef VIVIFY_GAME_1_45_3
  auto* activeRt = gActiveGlobalSpecCubeRt ? gActiveGlobalSpecCubeRt.ptr() : nullptr;
  if (gSavedSpecCubeGlobals) {
    auto* curTex = UnityEngine::Shader::GetGlobalTexture(StringW(u"unity_SpecCube0")).unsafePtr();
    if (curTex == nullptr || curTex == activeRt) {
      auto* prevTex = gPrevGlobalSpecCube0 ? gPrevGlobalSpecCube0.ptr() : nullptr;
      UnityEngine::Shader::SetGlobalTexture(StringW(u"unity_SpecCube0"), IsManagedAlive(prevTex) ? prevTex : nullptr);
    }
    UnityEngine::Shader::SetGlobalVector(StringW(u"unity_SpecCube0_HDR"), gPrevGlobalSpecCube0Hdr);
    gSavedSpecCubeGlobals = false;
    gPrevGlobalSpecCube0 = nullptr;
  }
  if (gSavedCustomReflection) {
    auto* curCustom = UnityEngine::RenderSettings::get_customReflectionTexture().unsafePtr();
    if (curCustom == nullptr || curCustom == activeRt) {
      auto* prevCustom = gPrevCustomReflection ? gPrevCustomReflection.ptr() : nullptr;
      UnityEngine::RenderSettings::set_customReflectionTexture(IsManagedAlive(prevCustom) ? prevCustom : nullptr);
    }
    UnityEngine::RenderSettings::set_defaultReflectionMode(gPrevDefaultReflectionMode);
    gSavedCustomReflection = false;
    gPrevCustomReflection = nullptr;
  }
  gActiveGlobalSpecCubeRt = nullptr;
  for (auto& [probe, state] : gUrpProbeCubes) {
    if (state.customBakedBound && IsManagedAlive(probe) && state.rt) {
      auto* rt = state.rt.ptr();
      if (IsManagedAlive(rt) && probe->get_customBakedTexture().unsafePtr() == rt) {
        probe->set_customBakedTexture(nullptr);
      }
    }
    DestroyUrpProbeCube(state);
  }
  gUrpProbeCubes.clear();
  gSpecCubeGlobalLogged = false;
  gSpecCubeCreateFailedLogged = false;
#endif
}

// Starts a refresh of each probe the mod drives, about once a second. A
// refresh spreads over several frames (one face a frame), so this is roughly
// an eighth of the work of refreshing continuously.
void Runtime::RefreshSlowProbes() {
  if (_slowProbes.empty() || _currentBeatmapData == nullptr || _isResetting) return;
  float const now = UnityEngine::Time::get_unscaledTime();
  if (now >= _lastSlowProbeRefresh && now - _lastSlowProbeRefresh < 1.0f) return;
  _lastSlowProbeRefresh = now;
  _slowProbes.erase(std::remove_if(_slowProbes.begin(), _slowProbes.end(),
                                   [this](UnityEngine::ReflectionProbe* probe) { return !IsAlive(probe); }),
                    _slowProbes.end());
#ifdef VIVIFY_GAME_1_45_3
  for (auto it = gUrpProbeCubes.begin(); it != gUrpProbeCubes.end();) {
    if (!IsAlive(it->first)) {
      DestroyUrpProbeCube(it->second);
      it = gUrpProbeCubes.erase(it);
    } else {
      ++it;
    }
  }
  UnityEngine::ReflectionProbe* bestProbe = nullptr;
  UnityEngine::RenderTexture* bestRt = nullptr;
  int bestImportance = 0;
#endif
  for (auto* probe : _slowProbes) {
    auto gameObject = probe->get_gameObject();
    if (!probe->get_enabled() || !IsAlive(gameObject.unsafePtr()) || !gameObject->get_activeInHierarchy()) continue;
#ifdef VIVIFY_GAME_1_45_3
    auto& state = gUrpProbeCubes[probe];
    auto* rt = EnsureUrpProbeCubeRT(probe, state);
    if (!IsManagedAlive(rt)) {
      probe->RenderProbe();
      continue;
    }
    bool const inFlight = state.renderId >= 0 && !probe->IsFinishedRendering(state.renderId);
    if (!inFlight) {
      if (state.renderId >= 0 && !state.finishedLogged) {
        state.finishedLogged = true;
        PaperLogger.info("Vivify URP reflection probe: Cube RT finished rendering (id={}, {}x{}) for '{}'",
                         state.renderId, state.resolution, state.resolution,
                         IsManagedAlive(gameObject.unsafePtr()) ? ToStdString(gameObject->get_name()) : "?");
      }
      state.renderId = probe->RenderProbe(rt);
      if (state.renderId < 0 && !state.renderFailLogged) {
        state.renderFailLogged = true;
        PaperLogger.warn("Vivify URP reflection probe: RenderProbe(cubeRT) returned {} for '{}'",
                         state.renderId,
                         IsManagedAlive(gameObject.unsafePtr()) ? ToStdString(gameObject->get_name()) : "?");
      }
    }
    if (!state.customBakedBound) {
      probe->set_customBakedTexture(rt);
      state.customBakedBound = true;
    }
    int const importance = probe->get_importance();
    if (bestProbe == nullptr || importance > bestImportance) {
      bestProbe = probe;
      bestRt = rt;
      bestImportance = importance;
    }
#else
    probe->RenderProbe();
#endif
  }
#ifdef VIVIFY_GAME_1_45_3
  if (IsManagedAlive(bestRt)) {
    if (!gSavedSpecCubeGlobals) {
      gSavedSpecCubeGlobals = true;
      gPrevGlobalSpecCube0 = UnityEngine::Shader::GetGlobalTexture(StringW(u"unity_SpecCube0")).unsafePtr();
      gPrevGlobalSpecCube0Hdr = UnityEngine::Shader::GetGlobalVector(StringW(u"unity_SpecCube0_HDR"));
    }
    // HDR decode formula: HDR.x * exp2(log2(HDR.w * (s.w - 1.0) + 1.0) * HDR.y).
    // With HDR = (1, 1, 0, 0), alpha term is 1.0 even when s.w == 0 (no log2(0) NaN),
    // and both linear/gamma DecodeHDR evaluate to 1.0 * rgb for our non-HDR Cube RT.
    UnityEngine::Shader::SetGlobalTexture(StringW(u"unity_SpecCube0"), static_cast<UnityEngine::Texture*>(bestRt));
    UnityEngine::Shader::SetGlobalVector(StringW(u"unity_SpecCube0_HDR"),
                                         UnityEngine::Vector4(1.0f, 1.0f, 0.0f, 0.0f));
    if (!gSavedCustomReflection) {
      gSavedCustomReflection = true;
      gPrevCustomReflection = UnityEngine::RenderSettings::get_customReflectionTexture().unsafePtr();
      gPrevDefaultReflectionMode = UnityEngine::RenderSettings::get_defaultReflectionMode();
    }
    UnityEngine::RenderSettings::set_customReflectionTexture(bestRt);
    UnityEngine::RenderSettings::set_defaultReflectionMode(UnityEngine::Rendering::DefaultReflectionMode::Custom);
    gActiveGlobalSpecCubeRt = bestRt;
    if (!gSpecCubeGlobalLogged) {
      gSpecCubeGlobalLogged = true;
      auto go = bestProbe->get_gameObject();
      PaperLogger.info("Vivify URP reflection probe: bound Cube RT ({}x{}) as unity_SpecCube0 + "
                       "RenderSettings.customReflectionTexture (HDR=(1,1,0,0), importance={}) from '{}'",
                       bestRt->get_width(), bestRt->get_height(), bestImportance,
                       IsManagedAlive(go.unsafePtr()) ? ToStdString(go->get_name()) : "?");
    }
  }
#endif
}

// The camera the Replay mod renders a replay with: VivifyMainCamera() picks it
// out while a replay renders, and it is never Camera.main.
bool Runtime::IsReplayRenderCamera(UnityEngine::Camera* camera) {
  if (!IsAlive(camera) || !GetReplayRendering()) return false;
  auto* main = UnityEngine::Camera::get_main().unsafePtr();
  return camera != main && camera == VivifyMainCamera();
}

// Called for every camera Unity renders, the hidden ones a reflection probe
// uses included: those draw with the map's single-view shaders.
void Runtime::OnAnyCameraPreCull(UnityEngine::Camera* camera) {
  PullHeadsetHud(camera);
  // The Replay mod's render camera draws one view into a flat texture, where
  // the separate-eye renderer cannot run: geometry and tessellation shaders
  // drew nothing in rendered replays. It draws with the mono donor instead,
  // as map-authored texture cameras do: full geometry, and tessellation
  // where both scene eyes translated it (0.15.31).
  if (_currentBeatmapData != nullptr && IsReplayRenderCamera(camera)) {
    bool const scoped = SeparateEye::BeginTextureCamera(camera, camera);
    if (scoped != _replayCameraScoped || !_replayCameraLogged) {
      _replayCameraLogged = true;
      PaperLogger.info("Vivify replay render: {}", scoped
          ? "drawing the map with the single-camera shader copies (geometry and tessellation kept)"
          : "the single-camera shader copies are not available (Separate-Eye Renderer off or not ready); "
            "geometry and tessellation shaders may not draw");
    }
    _replayCameraScoped = scoped;
    return;
  }
  if (_currentBeatmapData == nullptr || !GetSingleViewMapCameras()) return;
  if (!IsAlive(camera) || camera->get_cameraType().value__ != 16) return;  // CameraType.Reflection
  // Hidden probe cameras have no SingleViewCameraShaders component. Use the
  // same scoped, full-geometry mono donors as authored texture cameras.
  if (SeparateEye::BeginTextureCamera(camera, camera)) return;
  if (_singleViewSwaps.empty()) return;
  _probeCameraRendering = true;
  BeginSingleViewCamera();
}

void Runtime::OnAnyCameraPostRender(UnityEngine::Camera* camera) {
  if (IsAlive(camera) && _replayCameraScoped && IsReplayRenderCamera(camera)) {
    SeparateEye::EndTextureCamera(camera);
    _replayCameraScoped = false;
    return;
  }
  if (!IsAlive(camera) || camera->get_cameraType().value__ != 16) return;
  SeparateEye::EndTextureCamera(camera);
  if (!_probeCameraRendering) return;
  _probeCameraRendering = false;
  EndSingleViewCamera();
}

void Runtime::InstallCameraCallbacks() {
  static bool installed = false;
  if (installed) return;
  installed = true;
  auto pre = custom_types::MakeDelegate<UnityEngine::Camera_CameraCallback*>(
      std::function<void(UnityEngine::Camera*)>([](UnityEngine::Camera* camera) {
        try {
          Runtime::Instance().OnAnyCameraPreCull(camera);
        } catch (...) {
        }
      }));
  auto post = custom_types::MakeDelegate<UnityEngine::Camera_CameraCallback*>(
      std::function<void(UnityEngine::Camera*)>([](UnityEngine::Camera* camera) {
        try {
          Runtime::Instance().OnAnyCameraPostRender(camera);
        } catch (...) {
        }
      }));
  UnityEngine::Camera::setStaticF_onPreCull(reinterpret_cast<UnityEngine::Camera_CameraCallback*>(
      System::Delegate::Combine(reinterpret_cast<System::Delegate*>(UnityEngine::Camera::getStaticF_onPreCull()),
                                reinterpret_cast<System::Delegate*>(pre))));
  UnityEngine::Camera::setStaticF_onPostRender(reinterpret_cast<UnityEngine::Camera_CameraCallback*>(
      System::Delegate::Combine(reinterpret_cast<System::Delegate*>(UnityEngine::Camera::getStaticF_onPostRender()),
                                reinterpret_cast<System::Delegate*>(post))));
  PaperLogger.info("Vivify: watching cameras (reflection probes, the map's HUD)");
}

// Fall Away's HUD text, on layer 17, follows the head at the distance the map
// gives it, which in the headset put it behind the notes coming at the player
// (only their arrows showed through) and farther than is comfortable to read.
// Just before the main camera draws, each such object is pulled toward the
// camera to kHudDistance of its distance and scaled by the same amount: it
// looks the same size, only nearer (0.15.17). A map that sets the position
// every frame keeps doing so; one that leaves it alone is not pulled again
// on top of the last pull.
constexpr float kHudDistance = 0.7f;
constexpr int kHudLayer = 17;

namespace {
bool SameVector(UnityEngine::Vector3 const& a, UnityEngine::Vector3 const& b) {
  return std::abs(a.x - b.x) < 1e-5f && std::abs(a.y - b.y) < 1e-5f && std::abs(a.z - b.z) < 1e-5f;
}
}  // namespace

void Runtime::PullHeadsetHud(UnityEngine::Camera* camera) {
  if (_hudObjects.empty() || _currentBeatmapData == nullptr || _isResetting || !IsAlive(camera)) return;
  UnityW<UnityEngine::Camera> main(VivifyMainCamera());
  if (camera != main.unsafePtr()) return;
  auto const eye = camera->get_transform()->get_position();
  for (auto& hud : _hudObjects) {
    if (!IsAlive(hud.transform)) continue;
    auto const position = hud.transform->get_position();
    auto const scale = hud.transform->get_localScale();
    // Moved or rescaled by the map since the last pull: that is the new original.
    if (!hud.applied || !SameVector(position, hud.setPosition)) hud.originalPosition = position;
    if (!hud.applied || !SameVector(scale, hud.setScale)) hud.originalScale = scale;
    auto const& o = hud.originalPosition;
    hud.setPosition = UnityEngine::Vector3(eye.x + (o.x - eye.x) * kHudDistance, eye.y + (o.y - eye.y) * kHudDistance,
                                           eye.z + (o.z - eye.z) * kHudDistance);
    hud.setScale = UnityEngine::Vector3(hud.originalScale.x * kHudDistance, hud.originalScale.y * kHudDistance,
                                        hud.originalScale.z * kHudDistance);
    hud.transform->set_position(hud.setPosition);
    hud.transform->set_localScale(hud.setScale);
    hud.applied = true;
  }
}

void Runtime::NoteHeadsetLayers(UnityEngine::GameObject* root, std::string const& asset) {
  if (IsAlive(root)) {
    int added = 0;
    auto renderers = root->GetComponentsInChildren<UnityEngine::Renderer*>(true);
    for (int i = 0; renderers && i < renderers.size(); i++) {
      auto* renderer = renderers[i];
      if (!IsAlive(renderer)) continue;
      auto gameObject = renderer->get_gameObject();
      if (!IsAlive(gameObject.unsafePtr()) || gameObject->get_layer() != kHudLayer) continue;
      auto* transform = renderer->get_transform().unsafePtr();
      bool const known = std::any_of(_hudObjects.begin(), _hudObjects.end(),
                                     [transform](HudObject const& hud) { return hud.transform == transform; });
      if (known) continue;
      _hudObjects.push_back(HudObject{transform});
      added++;
    }
    if (added > 0) {
      InstallCameraCallbacks();
      PaperLogger.info("Vivify HUD: {} object(s) of '{}' on layer {} drawn at {:.0f}% of their distance",
                       added, asset, kHudLayer, kHudDistance * 100.0f);
    }
  }
  uint32_t const used = HeadsetLayersUsed(root);
  if ((used & ~_mapHeadsetLayers) == 0) return;
  _mapHeadsetLayers |= used;
  PaperLogger.info("Vivify prefab '{}' has objects on headset-only layer(s) 0x{:08x}; the main camera will draw "
                   "them, as the PC headset camera does", asset, used);
}

// Lights another mod hangs on the sabers (0.15.9). The logs show two point
// lights named "Light", intensity 1000, soft shadows, in every level: one per
// saber, from a saber mod. The game's own shaders ignore Unity lights, so they
// normally do nothing; a converted PC map's shaders are lit by them. Its
// objects light up around the sabers, the lights' shadows flicker on every
// surface (the "z-fighting"), and each shadowed point light costs six extra
// passes over the scene every frame. On PC there are no such lights. While a
// Vivify map plays they are switched off, unless "Saber Lights On Map
// Objects" is on, and come back when the level ends.
void Runtime::HideForeignSaberLights() {
  if (_currentBeatmapData != nullptr && !_isResetting) ApplyVivifyFoveation();
  if (_pauseMenuActive) return;
  SweepSaberMods();
  if (_currentBeatmapData == nullptr || _isResetting || GetSaberLightsOnMapObjects()) return;
  float const now = UnityEngine::Time::get_unscaledTime();
  if (now >= _lastSaberLightSweep && now - _lastSaberLightSweep < 1.0f) return;
  _lastSaberLightSweep = now;
  PurgeInvalidActiveSabers();
  if (_activeSabers.empty()) return;
  auto lights = UnityEngine::Object::FindObjectsOfType<UnityEngine::Light*>();
  for (int i = 0; lights && i < lights.size(); i++) {
    auto* light = lights[i];
    if (!IsAlive(light) || !light->get_enabled()) continue;
    auto* transform = light->get_transform().unsafePtr();
    if (!IsAlive(transform)) continue;
    bool onSaber = false;
    for (auto const& target : _activeSabers) {
      auto* saberTransform = target.saber->get_transform().unsafePtr();
      auto* hand = IsAlive(saberTransform) ? saberTransform->get_parent().unsafePtr() : nullptr;
      if ((IsAlive(hand) && transform->IsChildOf(hand)) || (IsAlive(saberTransform) && transform->IsChildOf(saberTransform))) {
        onSaber = true;
        break;
      }
    }
    if (!onSaber) continue;
    // A light the map's own saber prefab brings stays.
    bool mapsOwn = false;
    for (auto const& [controller, replacement] : _saberReplacements) {
      for (auto* spawned : replacement.spawnedObjects) {
        if (IsAlive(spawned) && transform->IsChildOf(spawned->get_transform())) mapsOwn = true;
      }
    }
    if (mapsOwn) continue;
    light->set_enabled(false);
    _disabledSaberLights.push_back(light);
    auto lightObject = light->get_gameObject();
    PaperLogger.info("Vivify: switched off a saber light from another mod for this level ('{}', intensity {:.0f}, "
                     "shadows {}); 'Saber Lights On Map Objects' in settings keeps them",
                     IsAlive(lightObject.unsafePtr()) ? ToStdString(lightObject->get_name()) : "?",
                     light->get_intensity(), light->get_shadows().value__ != 0 ? "on" : "off");
  }
}

// The headset's own foveated rendering for the length of a Vivify map
// (0.15.10): the edges of each eye's picture are shaded at lower detail by the
// system, which knows the lens layout of whichever Quest this is. Where the
// headset tracks the eyes (Quest Pro) the sharp area follows them. What the
// game had set comes back when the level ends. Screen effects are worked out
// in the mod's own textures and are not foveated by this.
void Runtime::ApplyVivifyFoveation() {
#ifdef VIVIFY_GAME_1_45_3
  // 1.45.3 runs on OpenXR: the level goes through Meta's foveation feature
  // (same Off/Low/Medium/High/HighTop scale). It has no eye-tracked switch.
  int const wanted = GetVivifyFoveationLevel();
  if (wanted <= 0 || _foveationApplied) return;
  try {
    using Feature = Meta::XR::MetaXRFoveationFeature;
    _foveationBefore = static_cast<int32_t>(Feature::get_foveatedRenderingLevel());
    _foveationEyeTracked = false;
    _eyeTrackedBefore = false;
    _foveationApplied = true;
    Feature::set_foveatedRenderingLevel(GlobalNamespace::OVRManager_FoveatedRenderingLevel(static_cast<int32_t>(wanted)));
    PaperLogger.info("Vivify foveated rendering (OpenXR): level {} for this map (was {}), now {}; device '{}'", wanted,
                     _foveationBefore, static_cast<int32_t>(Feature::get_foveatedRenderingLevel()),
                     ToStdString(UnityEngine::SystemInfo::get_deviceModel()));
  } catch (...) {
    RestoreVivifyFoveation();
    PaperLogger.warn("Vivify foveated rendering: the headset's foveation could not be set");
  }
#else
  int const wanted = GetVivifyFoveationLevel();
  if (wanted <= 0 || _foveationApplied) return;
  try {
    _foveationBefore = Unity::XR::Oculus::Utils::GetFoveationLevel();
    bool const eyeTracked = Unity::XR::Oculus::Utils::get_eyeTrackedFoveatedRenderingSupported();
    _eyeTrackedBefore = eyeTracked && Unity::XR::Oculus::Utils::get_eyeTrackedFoveatedRenderingEnabled();
    // Capture everything before the first mutation. Keep restoration pending
    // even if a native setter changes state and then throws.
    _foveationEyeTracked = eyeTracked && !_eyeTrackedBefore;
    _foveationApplied = true;
    if (_foveationEyeTracked) Unity::XR::Oculus::Utils::set_eyeTrackedFoveatedRenderingEnabled(true);
    bool const ok = Unity::XR::Oculus::Utils::SetFoveationLevel(wanted);
    if (!ok) {
      RestoreVivifyFoveation();
      PaperLogger.warn("Vivify foveated rendering: the requested level was not accepted; restoring the game's settings");
      return;
    }
    PaperLogger.info("Vivify foveated rendering: level {} for this map (was {}), eye-tracked {}, accepted {}; "
                     "device '{}'", wanted, _foveationBefore, BoolText(eyeTracked), BoolText(ok),
                     ToStdString(UnityEngine::SystemInfo::get_deviceModel()));
  } catch (...) {
    RestoreVivifyFoveation();
    PaperLogger.warn("Vivify foveated rendering: the headset's foveation could not be set");
  }
#endif
}

void Runtime::RestoreVivifyFoveation() {
#ifdef VIVIFY_GAME_1_45_3
  if (!_foveationApplied) return;
  try {
    Meta::XR::MetaXRFoveationFeature::set_foveatedRenderingLevel(
        GlobalNamespace::OVRManager_FoveatedRenderingLevel(static_cast<int32_t>(_foveationBefore)));
    _foveationApplied = false;  // a failed restore is retried by a later reset
  } catch (...) {
  }
#else
  if (!_foveationApplied) return;
  bool restored = false;
  try {
    restored = Unity::XR::Oculus::Utils::SetFoveationLevel(_foveationBefore);
  } catch (...) {
  }
  // Restore each setting independently: a failed level restore must not
  // prevent eye tracking rollback. Only write it if our setter changed it.
  if (_foveationEyeTracked) {
    try {
      if (Unity::XR::Oculus::Utils::get_eyeTrackedFoveatedRenderingEnabled() != _eyeTrackedBefore)
        Unity::XR::Oculus::Utils::set_eyeTrackedFoveatedRenderingEnabled(_eyeTrackedBefore);
      _foveationEyeTracked = false;
    } catch (...) {
      restored = false;
    }
  }
  // A later reset retries failed restoration using the original snapshot.
  if (restored && !_foveationEyeTracked) _foveationApplied = false;
#endif
}

// Game Mirrors off for this map (0.15.18). The game's mirrors render a
// reflection camera of their own, and in Lifelike, luminescent and "you" that
// reflection turns with the head (issue #81, with GraphicsTweaks' mirrors on).
// 0.15.18 switched their renderers off, which also took away the surfaces
// themselves: Lifelike's runway is the game's track mirror and went missing.
// Now each mirror draws with the plain material the game itself uses when
// mirrors are off in its graphics settings (_noMirrorMaterial), and its
// reflection component is stopped: the surface stays, without a reflection.
// Only a mirror with no such material is hidden. Swept about once a second,
// which catches a mirror the map turns on part way through; everything comes
// back when the level ends.
// Game Bloom: the game picks its main post effect (bloom and tone mapping,
// or none) from the graphics settings into a MainEffectContainerSO. For a
// Vivify map with Game Bloom on, the container gets the game's bloom effect
// and its post-process switch on; both come back at reset. Once a level.
void Runtime::ApplyForcedBloom() {
  if (_bloomTried || _currentBeatmapData == nullptr || _isResetting || !GetForceBloom()) return;
  _bloomTried = true;
  try {
    auto containers = UnityEngine::Resources::FindObjectsOfTypeAll<GlobalNamespace::MainEffectContainerSO*>();
    auto blooms = UnityEngine::Resources::FindObjectsOfTypeAll<GlobalNamespace::PyramidBloomMainEffectSO*>();
    if (containers.size() == 0 || blooms.size() == 0) {
      PaperLogger.warn("Vivify Game Bloom: the game's {} not found; bloom left as the game has it",
                       containers.size() == 0 ? "main effect container" : "bloom effect");
      return;
    }
    auto* container = containers[0];
    auto* bloom = static_cast<GlobalNamespace::MainEffectSO*>(blooms[0]);
    auto current = container->_mainEffect;
    auto enabled = container->_postProcessEnabled;
    _bloomContainer = container;
    _bloomPreviousEffect = current.unsafePtr();
    _bloomPreviousEnabled = IsManagedAlive(enabled.unsafePtr()) && enabled->get_value();
    container->_mainEffect = bloom;
    if (IsManagedAlive(enabled.unsafePtr())) enabled->set_value(true);
#ifdef VIVIFY_GAME_1_45_3
    container->OnEnableChanged();  // 1.45.3 resolves the effect in use from the two
#endif
    _bloomForced = true;
    PaperLogger.info("Vivify Game Bloom: bloom on for this map (the game had '{}', post-processing {})",
                     IsManagedAlive(current.unsafePtr()) ? ToStdString(current->get_name()) : "<none>",
                     _bloomPreviousEnabled ? "on" : "off");
  } catch (...) {
    PaperLogger.warn("Vivify Game Bloom: could not turn the game's bloom on");
  }
}

void Runtime::RestoreForcedBloom() {
  _bloomTried = false;
  if (!_bloomForced) return;
  _bloomForced = false;
  try {
    auto* container = _bloomContainer ? _bloomContainer.ptr() : nullptr;
    if (IsManagedAlive(container)) {
      container->_mainEffect = _bloomPreviousEffect ? _bloomPreviousEffect.ptr() : nullptr;
      auto enabled = container->_postProcessEnabled;
      if (IsManagedAlive(enabled.unsafePtr())) enabled->set_value(_bloomPreviousEnabled);
#ifdef VIVIFY_GAME_1_45_3
      container->OnEnableChanged();
#endif
    }
  } catch (...) {
    PaperLogger.warn("Vivify Game Bloom: putting the game's bloom setting back failed");
  }
  _bloomContainer = nullptr;
  _bloomPreviousEffect = nullptr;
}

void Runtime::UpdateNoteDrawDistance() {
  int const metres = GetNoteDrawDistance();
  auto setHidden = [](VisualReplacement& replacement, bool hidden) {
    if (replacement.distanceHidden == hidden) return;
    replacement.distanceHidden = hidden;
    if (hidden) {
      // Renderer.forceRenderingOff is stripped from the game; turn off only
      // what is on, and put back exactly that.
      for (auto* renderer : replacement.replacementRenderers)
        if (IsManagedAlive(renderer) && renderer->get_enabled()) {
          renderer->set_enabled(false);
          replacement.distanceDisabled.push_back(renderer);
        }
    } else {
      ShowDistanceHiddenNote(replacement);
    }
  };
  if (metres <= 0 || _currentBeatmapData == nullptr || _isResetting) {
    // Off: show anything this hid, once.
    if (_noteDrawDistanceActive) {
      for (auto& [note, replacement] : _noteReplacements) setHidden(replacement, false);
      _noteDrawDistanceActive = false;
    }
    return;
  }
  auto* camera = VivifyMainCamera();
  if (!IsAlive(camera)) return;
  _noteDrawDistanceActive = true;
  auto const eye = camera->get_transform()->get_position();
  float const limit = static_cast<float>(metres) * static_cast<float>(metres);
  for (auto& [note, replacement] : _noteReplacements) {
    if (!IsManagedAlive(note) || replacement.replacementRenderers.empty()) continue;
    auto const at = note->get_transform()->get_position();
    float const dx = at.x - eye.x, dy = at.y - eye.y, dz = at.z - eye.z;
    setHidden(replacement, dx * dx + dy * dy + dz * dz > limit);
  }
}

void Runtime::HideGameMirrors() {
  if (_currentBeatmapData == nullptr || _isResetting || GetGameMirrors()) return;
  float const now = UnityEngine::Time::get_unscaledTime();
  if (now >= _lastMirrorSweep && now - _lastMirrorSweep < 1.0f) return;
  _lastMirrorSweep = now;
  auto mirrors = UnityEngine::Object::FindObjectsOfType<GlobalNamespace::Mirror*>();
  int changed = 0;
  for (int i = 0; mirrors && i < mirrors.size(); i++) {
    auto* mirror = mirrors[i];
    if (!IsAlive(mirror)) continue;
    auto* renderer = mirror->____renderer.unsafePtr();
    if (!IsAlive(renderer)) continue;
    auto* plain = mirror->____noMirrorMaterial.unsafePtr();
    bool const known = std::any_of(_plainMirrors.begin(), _plainMirrors.end(),
                                   [mirror](PlainMirror const& entry) { return entry.mirror == mirror; });
    if (known) {
      // The game can put the mirror material back; keep it plain.
      if (IsAlive(plain) && renderer->get_sharedMaterial().unsafePtr() != plain) renderer->set_sharedMaterial(plain);
      continue;
    }
    if (!mirror->get_enabled() && !renderer->get_enabled()) continue;
    PlainMirror entry{mirror, renderer, renderer->get_sharedMaterial().unsafePtr(), false};
    mirror->set_enabled(false);
    if (IsAlive(plain)) {
      renderer->set_sharedMaterial(plain);
    } else if (renderer->get_enabled()) {
      renderer->set_enabled(false);
      entry.rendererWasHidden = true;
    }
    _plainMirrors.push_back(entry);
    changed++;
  }
  if (changed > 0) {
    PaperLogger.info("Vivify: {} game mirror(s) drawn without their reflection for this map (Game Mirrors is off "
                     "for it)", changed);
  }
}

void Runtime::RestoreGameMirrors() {
  for (auto const& entry : _plainMirrors) {
    if (IsAlive(entry.renderer)) {
      if (IsAlive(entry.material)) entry.renderer->set_sharedMaterial(entry.material);
      if (entry.rendererWasHidden) entry.renderer->set_enabled(true);
    }
    if (IsAlive(entry.mirror)) entry.mirror->set_enabled(true);
  }
  _plainMirrors.clear();
  _lastMirrorSweep = -1.0f;
}

// Other saber mods' sabers on a Vivify map with its own saber model or trail
// (0.15.51). CustomModels hangs its own saber ("LeftSaber"/"RightSaber", a
// Lapiz SaberModelController) and its own trail under the game's Saber;
// ReeSabers builds its own too. With them the map's model hung on their
// controller and its trail followed theirs: the map's trail did not show, and
// in a replay render the sabers did not move as recorded. Their objects are
// switched off for the level, by the namespace or name of their components
// (ReeSabers' source is not public; any class naming it is taken as its).
// Which saber mod a class is from (0.16.12): each has its own auto-off setting.
enum class SaberMod { None, CustomModels, ReeSabers };

static SaberMod SaberModOf(Il2CppClass const* klass) {
  for (int depth = 0; klass != nullptr && depth < 6; ++depth, klass = klass->parent) {
    std::string ns = klass->namespaze ? klass->namespaze : "";
    std::string name = klass->name ? klass->name : "";
    for (auto* text : {&ns, &name})
      std::transform(text->begin(), text->end(), text->begin(), [](unsigned char c) { return std::tolower(c); });
    if (ns.find("reesaber") != std::string::npos || name.find("reesaber") != std::string::npos)
      return SaberMod::ReeSabers;
    if (ns.starts_with("custommodels") || ns.starts_with("qosmetics")) return SaberMod::CustomModels;
  }
  return SaberMod::None;
}

static bool IsSaberModClass(Il2CppClass const* klass) {
  return SaberModOf(klass) != SaberMod::None;
}

// Whether this saber mod's auto-off setting is on.
static bool SaberModAutoOff(SaberMod mod) {
  switch (mod) {
    case SaberMod::CustomModels: return GetAutoOffCustomModelsForMapSabers();
    case SaberMod::ReeSabers: return GetAutoOffReeSabersForMapSabers();
    default: return false;
  }
}

static bool AutoOffClass(Il2CppClass const* klass) {
  return SaberModAutoOff(SaberModOf(klass));
}

static char const* AutoOffSettingName(Il2CppClass const* klass) {
  return SaberModOf(klass) == SaberMod::ReeSabers ? "Auto Off ReeSabers" : "Auto Off CustomModels";
}

// Whether any of a renderer's materials draws with a ReeSabers shader
// ("Ree/..."). 0.15.52 looked at the first material only, and a blade whose
// first material was another shader stayed on.
static bool DrawsWithReeShader(UnityEngine::Renderer* renderer) {
  auto materials = renderer->get_sharedMaterials();
  if (!materials) return false;
  for (auto entry : materials) {
    auto* material = entry.unsafePtr();
    auto* shader = IsManagedAlive(material) ? material->get_shader().unsafePtr() : nullptr;
    if (IsManagedAlive(shader) && ToStdString(shader->get_name()).starts_with("Ree/")) return true;
  }
  return false;
}

static std::string ClassLabel(Il2CppClass const* klass) {
  if (klass == nullptr) return "?";
  std::string ns = klass->namespaze ? klass->namespaze : "";
  return ns.empty() ? std::string(klass->name ? klass->name : "?") : ns + "::" + (klass->name ? klass->name : "?");
}

static std::string LowerClassName(Il2CppClass const* klass) {
  std::string name = klass && klass->name ? klass->name : "";
  std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
  return name;
}

// A saber mod's own saber or trail object (0.15.52). 0.15.51 switched off
// every object carrying any of these mods' components, and they put helpers on
// the game's own objects: CustomModels' NoteVisuals on every note and arrow,
// ReeSabers' InteropSaberController on the game's saber model (which carries
// the map's saber), CustomModels' ColorVisuals on trail renderers (the map
// trail's included), and ReeSabers' input, framerate and pause managers. Notes
// vanished until reused, sabers were invisible, map trails gone. Now only an
// object whose every script is the mod's, and whose class is a saber or trail
// (not a note, arrow, manager), is switched off.
namespace {
bool IsReeSaberController(Il2CppClass const* klass);
}

static bool IsSaberModSaberObject(UnityEngine::GameObject* gameObject, Il2CppClass const* klass) {
  if (!IsManagedAlive(gameObject) || !IsSaberModClass(klass)) return false;
  std::string const name = LowerClassName(klass);
  bool const saberLike = name.find("saber") != std::string::npos || name.find("trail") != std::string::npos;
  for (auto* word : {"note", "arrow", "bomb", "wall", "debris", "manager", "detector", "storage", "interop", "panel",
                      "menu", "editor", "preview", "button", "toggle", "field", "layout", "hover", "setting", "gizmo"})
    if (name.find(word) != std::string::npos) return false;
  if (!saberLike) return false;
  auto behaviours = gameObject->GetComponents<UnityEngine::MonoBehaviour*>();
  for (int i = 0; behaviours && i < behaviours.size(); i++) {
    auto* behaviour = behaviours[i];
    if (IsManagedAlive(behaviour) && !IsSaberModClass(reinterpret_cast<Il2CppObject*>(behaviour)->klass)) return false;
  }
  return true;
}

// Whether an object carries the map's own saber model or trail.
static bool HoldsMapSaber(UnityEngine::Transform* transform,
                          std::unordered_map<GlobalNamespace::SaberModelController*, VisualReplacement> const& replacements) {
  if (!IsManagedAlive(transform)) return false;
  for (auto const& [controller, replacement] : replacements) {
    for (auto* spawned : replacement.spawnedObjects)
      if (IsManagedAlive(spawned) && spawned->get_transform()->IsChildOf(transform)) return true;
    for (auto* trail : replacement.followedTrails) {
      auto* trailRenderer = IsManagedAlive(trail) ? trail->____trailRenderer.unsafePtr() : nullptr;
      if (IsManagedAlive(trailRenderer) && trailRenderer->get_transform()->IsChildOf(transform)) return true;
    }
  }
  return false;
}

bool Runtime::SuppressSaberMods(GlobalNamespace::SaberModelController* smc, GlobalNamespace::Saber* saber) {
  if (!GetTurnOffSaberModsForMapSabers() || !IsAlive(saber)) return false;
  auto* saberObject = saber->get_gameObject().unsafePtr();
  auto* saberTransform = saber->get_transform().unsafePtr();
  if (!IsAlive(saberObject) || !IsAlive(saberTransform)) return false;
  bool const controllerIsMods = IsAlive(smc) && AutoOffClass(reinterpret_cast<Il2CppObject*>(smc)->klass);
  auto behaviours = saberObject->GetComponentsInChildren<UnityEngine::MonoBehaviour*>(true);
  for (int i = 0; behaviours && i < behaviours.size(); i++) {
    auto* behaviour = behaviours[i];
    if (!IsAlive(behaviour)) continue;
    auto const* klass = reinterpret_cast<Il2CppObject*>(behaviour)->klass;
    auto* gameObject = behaviour->get_gameObject().unsafePtr();
    if (!IsAlive(gameObject) || gameObject == saberObject || !gameObject->get_activeSelf()) continue;
    // CustomModels' controller is the mod's whole saber; the map's model is
    // moved off it onto the game's saber by the caller before spawning.
    bool const isController = controllerIsMods && behaviour == static_cast<UnityEngine::MonoBehaviour*>(smc);
    // ReeSabers' per-hand saber, whatever else sits on its object (0.17.0):
    // one that also carried another script was neither switched off nor kept
    // for tricks, so that hand's tricks moved nothing.
    if (!isController && IsReeSaberController(klass) && GetAutoOffReeSabersForMapSabers() &&
        !HoldsMapSaber(gameObject->get_transform().unsafePtr(), _saberReplacements) &&
        KeepReeSaberForTricks(gameObject, klass))
      continue;
    if (!isController && !IsSaberModSaberObject(gameObject, klass)) continue;
    if (!isController && !AutoOffClass(klass)) continue;
    if (!isController && HoldsMapSaber(gameObject->get_transform().unsafePtr(), _saberReplacements)) continue;
    if (!isController && KeepReeSaberForTricks(gameObject, klass)) continue;
    gameObject->SetActive(false);
    _suppressedSaberModObjects.push_back(gameObject);
    if (_suppressedSaberModClasses.insert(ClassLabel(klass)).second)
      PaperLogger.info("Vivify: this map has its own saber, so '{}' ({}) from another saber mod is off for this "
                       "level; '{}' off in settings keeps it",
                       ToStdString(gameObject->get_name()), ClassLabel(klass), AutoOffSettingName(klass));
  }
  return controllerIsMods;
}

// Saber-mod sabers and trails that are not under the saber (ReeSabers'),
// looked for in the first seconds of a level and then every ten seconds.
// ReeSabers' blades and trails draw with its own "Ree/..." shaders: those
// renderers are switched off (0.15.52; its trails stayed with 0.15.51).
void Runtime::SweepSaberMods() {
  if (_currentBeatmapData == nullptr || _isResetting || _pauseMenuActive || !GetMapSabers() ||
      !GetTurnOffSaberModsForMapSabers() || !_mapSaberReplacesSaber)
    return;
  bool const mapSaber = std::any_of(_saberReplacements.begin(), _saberReplacements.end(), [](auto const& entry) {
    return !entry.second.spawnedObjects.empty() || !entry.second.followedTrails.empty();
  });
  if (!mapSaber) return;
  float const now = UnityEngine::Time::get_unscaledTime();
  // What was switched off stays off (0.16.12): ReeSabers turns its renderers
  // and objects back on (colour changes, a thrown saber coming back), and
  // they showed until the next sweep, up to ten seconds later.
  if (now < _lastSaberModReapply || now - _lastSaberModReapply >= 0.25f) {
    _lastSaberModReapply = now;
    for (auto* gameObject : _suppressedSaberModObjects)
      if (IsAlive(gameObject) && gameObject->get_activeSelf()) gameObject->SetActive(false);
    for (auto* renderer : _suppressedSaberModRenderers)
      if (IsAlive(renderer) && renderer->get_enabled()) renderer->set_enabled(false);
  }
  // Every second for the first five, every three until 15s into the level,
  // then back off to every ten seconds to avoid FindObjectsOfType churn.
  float const interval = _saberModSweeps < 5 ? 1.0f : ((_saberModSweeps < 10 && CurrentSongTime() < 15.0f) ? 3.0f : 10.0f);
  if (now >= _lastSaberModSweep && now - _lastSaberModSweep < interval) return;
  _lastSaberModSweep = now;
  _saberModSweeps++;
  auto behaviours = UnityEngine::Object::FindObjectsOfType<UnityEngine::MonoBehaviour*>();
  for (int i = 0; behaviours && i < behaviours.size(); i++) {
    auto* behaviour = behaviours[i];
    if (!IsAlive(behaviour)) continue;
    auto const* klass = reinterpret_cast<Il2CppObject*>(behaviour)->klass;
    auto* gameObject = behaviour->get_gameObject().unsafePtr();
    if (!IsAlive(gameObject) || !gameObject->get_activeSelf()) continue;
    bool const reeSaber = IsReeSaberController(klass) && GetAutoOffReeSabersForMapSabers();
    if (!reeSaber && (!IsSaberModSaberObject(gameObject, klass) || !AutoOffClass(klass))) continue;
    auto* transform = gameObject->get_transform().unsafePtr();
    // Never an object that holds a saber or the map's own model or trail.
    bool holdsOurs = HoldsMapSaber(transform, _saberReplacements);
    for (auto const& target : _activeSabers) {
      auto* saberTransform = IsAlive(target.saber) ? target.saber->get_transform().unsafePtr() : nullptr;
      if (IsAlive(saberTransform) && saberTransform->IsChildOf(transform)) holdsOurs = true;
    }
    if (holdsOurs) continue;
    if (KeepReeSaberForTricks(gameObject, klass)) continue;
    // A ReeSaber with another script on its object (tricks off): its
    // renderers go with the "Ree/" shader sweep below, the object stays.
    if (!IsSaberModSaberObject(gameObject, klass)) continue;
    gameObject->SetActive(false);
    _suppressedSaberModObjects.push_back(gameObject);
    if (_suppressedSaberModClasses.insert(ClassLabel(klass)).second)
      PaperLogger.info("Vivify: this map has its own saber, so '{}' ({}) from another saber mod is off for this "
                       "level; '{}' off in settings keeps it",
                       ToStdString(gameObject->get_name()), ClassLabel(klass), AutoOffSettingName(klass));
  }
  if (!GetAutoOffReeSabersForMapSabers()) return;
  int reeRenderers = 0;
  auto renderers = UnityEngine::Object::FindObjectsOfType<UnityEngine::Renderer*>();
  for (int i = 0; renderers && i < renderers.size(); i++) {
    auto* renderer = renderers[i];
    if (!IsAlive(renderer) || !renderer->get_enabled()) continue;
    if (!DrawsWithReeShader(renderer)) continue;
    if (HoldsMapSaber(renderer->get_transform().unsafePtr(), _saberReplacements)) continue;
    renderer->set_enabled(false);
    _suppressedSaberModRenderers.push_back(renderer);
    reeRenderers++;
  }
  if (reeRenderers > 0 && _suppressedSaberModClasses.insert("ReeSabers renderers").second)
    PaperLogger.info("Vivify: this map has its own saber, so {} ReeSabers renderer(s) (blades, trails) are off for "
                     "this level", reeRenderers);
}

// ---- ReeSabers tricks on map sabers (0.16.11) ------------------------------
// ReeSabers does its tricks (spin, throw; TrickSaber's, rebuilt) on its own
// per-hand saber, ReeSabers::ReeSaberController ("ReeSaber"). Switched off
// with the other saber mods, a trick moved nothing the player could see: the
// map's saber hangs on the game's saber, which tricks leave in the hand.
// ReeSaber now keeps running with its renderers off, and just before the main
// camera culls the map's saber objects are moved by how far ReeSaber is from
// where it rests relative to the game's saber, then put back next frame.
namespace {
bool IsReeSaberController(Il2CppClass const* klass) {
  return klass != nullptr && klass->name != nullptr && klass->namespaze != nullptr &&
         std::string_view(klass->namespaze) == "ReeSabers" && std::string_view(klass->name) == "ReeSaberController";
}

void HideRenderersUnder(UnityEngine::GameObject* gameObject, std::vector<UnityEngine::Renderer*>& hidden,
                        std::unordered_map<GlobalNamespace::SaberModelController*, VisualReplacement> const& replacements) {
  auto renderers = gameObject->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  for (int i = 0; renderers && i < renderers.size(); i++) {
    auto* renderer = renderers[i];
    if (!IsManagedAlive(renderer) || !renderer->get_enabled()) continue;
    if (HoldsMapSaber(renderer->get_transform().unsafePtr(), replacements)) continue;
    renderer->set_enabled(false);
    hidden.push_back(renderer);
  }
}

UnityEngine::Vector3 Sub(UnityEngine::Vector3 a, UnityEngine::Vector3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
UnityEngine::Vector3 Add(UnityEngine::Vector3 a, UnityEngine::Vector3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
float Length(UnityEngine::Vector3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
UnityEngine::Quaternion Mul(UnityEngine::Quaternion a, UnityEngine::Quaternion b) {
  return UnityEngine::Quaternion::op_Multiply(a, b);
}
UnityEngine::Vector3 Rotate(UnityEngine::Quaternion q, UnityEngine::Vector3 v) {
  return UnityEngine::Quaternion::op_Multiply(q, v);
}
UnityEngine::Quaternion Inverse(UnityEngine::Quaternion q) { return {-q.x, -q.y, -q.z, q.w}; }
float AngleDegrees(UnityEngine::Quaternion a, UnityEngine::Quaternion b) {
  float const dot = std::min(1.0f, std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w));
  return 2.0f * std::acos(dot) * 57.29578f;
}
// A frame that moves less than this against the game's saber counts as still
// while the rest is learnt; within the second pair of the rest is no trick.
constexpr float kReeRestStep = 0.01f;
constexpr float kReeRestTurn = 2.0f;
constexpr float kReeTrickDistance = 0.03f;
constexpr float kReeTrickAngle = 6.0f;
}  // namespace

bool Runtime::KeepReeSaberForTricks(UnityEngine::GameObject* gameObject, Il2CppClass const* klass) {
  // Not in a replay (0.16.12): a replay has no trick input, and ReeSaber kept
  // running there only showed through when it turned its renderers back on.
  if (!GetReeSabersTricksOnMapSabers() || GetReplayPlaying() || !IsReeSaberController(klass) || !IsAlive(gameObject))
    return false;
  auto* transform = gameObject->get_transform().unsafePtr();
  if (!IsAlive(transform)) return false;
  HideRenderersUnder(gameObject, _suppressedSaberModRenderers, _saberReplacements);
  for (auto const& entry : _reeTrickSabers)
    if (entry.ree == transform) return true;
  // Paired with a hand in FollowReeSabersTricks (0.17.0): when the first
  // ReeSaber turns up, the game may know only one of its sabers, and pairing
  // it then could give it the other hand's saber. Its offset from that saber
  // then never held still, no rest was learnt, and that hand never tricked.
  ReeTrickSaber entry;
  entry.ree = transform;
  _reeTrickSabers.push_back(std::move(entry));
  PaperLogger.info("Vivify: ReeSabers' saber '{}' keeps running unseen, so its tricks move the map's saber "
                   "('ReeSabers Tricks On Map Sabers')",
                   ToStdString(gameObject->get_name()));
  return true;
}

void Runtime::UndoReeTrickPoses() {
  for (auto& entry : _reeTrickSabers) {
    for (auto const& [transform, position, rotation] : entry.moved)
      if (IsAlive(transform)) transform->SetLocalPositionAndRotation(position, rotation);
    entry.moved.clear();
  }
}

// Each ReeSaber goes with the game saber nearest to it (the pairing with the
// least distance in total), until both have learnt where they rest; a saber
// in the middle of a trick is never re-paired, since it has a rest by then.
void Runtime::PairReeTrickSabers() {
  std::vector<GlobalNamespace::Saber*> sabers;
  for (auto const& target : _activeSabers)
    if (IsAlive(target.saber) && std::find(sabers.begin(), sabers.end(), target.saber) == sabers.end())
      sabers.push_back(target.saber);
  std::vector<ReeTrickSaber*> open;
  for (auto& entry : _reeTrickSabers) {
    if (!IsAlive(entry.ree)) continue;
    if (entry.hasRest && IsAlive(entry.saber)) {
      sabers.erase(std::remove(sabers.begin(), sabers.end(), entry.saber), sabers.end());
      continue;
    }
    open.push_back(&entry);
  }
  if (open.empty() || sabers.empty()) return;
  auto distance = [](ReeTrickSaber const* entry, GlobalNamespace::Saber* saber) {
    return Length(Sub(entry->ree->get_position(), saber->get_transform()->get_position()));
  };
  // The closest ReeSaber and saber go together first, then the next closest
  // (0.17.0): taken in turn, a third ReeSaber (a thrown copy, or one from
  // before the level) could take a hand, leaving the real one without it.
  std::vector<std::tuple<float, size_t, size_t>> pairs;
  for (size_t k = 0; k < open.size(); k++)
    for (size_t m = 0; m < sabers.size(); m++) pairs.emplace_back(distance(open[k], sabers[m]), k, m);
  std::sort(pairs.begin(), pairs.end());
  std::vector<GlobalNamespace::Saber*> chosen(open.size(), nullptr);
  std::vector<bool> saberTaken(sabers.size(), false);
  for (auto const& [d, k, m] : pairs) {
    if (chosen[k] != nullptr || saberTaken[m]) continue;
    chosen[k] = sabers[m];
    saberTaken[m] = true;
  }
  for (size_t k = 0; k < open.size(); k++)
    if (chosen[k] == nullptr) open[k]->saber = nullptr;
  for (size_t k = 0; k < open.size(); k++) {
    auto* entry = open[k];
    if (chosen[k] == nullptr || chosen[k] == entry->saber) continue;
    entry->saber = chosen[k];
    entry->hasLast = false;
    entry->stableFrames = 0;
    entry->watchedFrames = 0;
    entry->stillestScore = 1e9f;
    PaperLogger.info("Vivify: ReeSabers' saber goes with the {} hand",
                     chosen[k]->get_saberType().value__ == GlobalNamespace::SaberType::SaberA.value__ ? "left" : "right");
  }
}

void Runtime::FollowReeSabersTricks() {
  UndoReeTrickPoses();
  if (_reeTrickSabers.empty() || _currentBeatmapData == nullptr || _isResetting) return;
  PairReeTrickSabers();
  // ReeSabers can turn its renderers (or a thrown copy's) back on: every
  // frame now (0.16.12), not every 30th, which let them show for half a
  // second. A new renderer under it is looked for every 30th frame.
  bool const rescan = ++_reeTrickFrames % 30 == 0;
  for (auto* renderer : _suppressedSaberModRenderers)
    if (IsAlive(renderer) && renderer->get_enabled()) renderer->set_enabled(false);
  for (auto& entry : _reeTrickSabers) {
    if (!IsAlive(entry.ree) || !IsAlive(entry.saber)) continue;
    if (rescan) HideRenderersUnder(entry.ree->get_gameObject().unsafePtr(), _suppressedSaberModRenderers, _saberReplacements);
    auto* saberTransform = entry.saber->get_transform().unsafePtr();
    UnityEngine::Vector3 const saberPosition = saberTransform->get_position();
    UnityEngine::Quaternion const saberRotation = saberTransform->get_rotation();
    UnityEngine::Vector3 const reePosition = entry.ree->get_position();
    UnityEngine::Quaternion const reeRotation = entry.ree->get_rotation();
    UnityEngine::Quaternion const saberInverse = Inverse(saberRotation);
    // Where ReeSaber is relative to the game's saber this frame.
    UnityEngine::Vector3 const relativePosition = Rotate(saberInverse, Sub(reePosition, saberPosition));
    UnityEngine::Quaternion const relativeRotation = Mul(saberInverse, reeRotation);
    // At rest it keeps the same offset from the game's saber; a trick changes
    // it all the time. Learnt from 10 frames that hold nearly still (15
    // frames within 2 mm and 0.5 degrees before 0.17.0: ReeSabers smooths its
    // saber, so a hand that keeps moving never held that still and its tricks
    // never showed), or else from the stillest frame of the first 180.
    float const step = entry.hasLast ? Length(Sub(relativePosition, entry.lastPosition)) : 1e9f;
    float const turn = entry.hasLast ? AngleDegrees(relativeRotation, entry.lastRotation) : 1e9f;
    entry.lastPosition = relativePosition;
    entry.lastRotation = relativeRotation;
    entry.hasLast = true;
    bool const left = entry.saber->get_saberType().value__ == GlobalNamespace::SaberType::SaberA.value__;
    if (!entry.hasRest) {
      entry.watchedFrames++;
      if (step < 1e8f && step + turn * 0.01f < entry.stillestScore) {
        entry.stillestScore = step + turn * 0.01f;
        entry.stillestPosition = relativePosition;
        entry.stillestRotation = relativeRotation;
      }
      entry.stableFrames = step < kReeRestStep && turn < kReeRestTurn ? entry.stableFrames + 1 : 0;
      char const* how = nullptr;
      if (entry.stableFrames >= 10) {
        how = "held still";
      } else if (entry.watchedFrames >= 180 && entry.stillestScore < 1e8f) {
        how = "stillest of its first 180 frames";
      }
      if (how != nullptr) {
        bool const stillest = entry.stableFrames < 10;
        entry.restPosition = stillest ? entry.stillestPosition : relativePosition;
        entry.restRotation = stillest ? entry.stillestRotation : relativeRotation;
        entry.hasRest = true;
        PaperLogger.info("Vivify: ReeSabers' {} saber rests {:.3f} m from the game's saber ({})",
                         left ? "left" : "right", Length(entry.restPosition), how);
      } else if (entry.watchedFrames == 600) {
        PaperLogger.warn("Vivify: ReeSabers' {} saber has not held still against the game's saber in 10 s "
                         "(last move {:.3f} m, {:.1f} deg a frame); its tricks wait for that",
                         left ? "left" : "right", step, turn);
      }
      continue;
    }
    // Close to rest: smoothing or wobble, not a trick. The rest follows
    // ReeSabers' own offset as it drifts.
    if (Length(Sub(relativePosition, entry.restPosition)) < kReeTrickDistance &&
        AngleDegrees(relativeRotation, entry.restRotation) < kReeTrickAngle) {
      entry.restPosition = UnityEngine::Vector3::Lerp(entry.restPosition, relativePosition, 0.02f);
      entry.restRotation = UnityEngine::Quaternion::Slerp(entry.restRotation, relativeRotation, 0.02f);
      continue;
    }
    // The trick, as a move from where ReeSaber would rest to where it is.
    UnityEngine::Vector3 const restWorldPosition = Add(saberPosition, Rotate(saberRotation, entry.restPosition));
    UnityEngine::Quaternion const trick = Mul(reeRotation, Inverse(Mul(saberRotation, entry.restRotation)));
    for (auto const& active : _activeSabers) {
      if (active.saber != entry.saber) continue;
      auto found = _saberReplacements.find(active.controller);
      if (found == _saberReplacements.end()) continue;
      for (auto* spawned : found->second.spawnedObjects) {
        if (!IsAlive(spawned)) continue;
        auto* transform = spawned->get_transform().unsafePtr();
        entry.moved.emplace_back(transform, transform->get_localPosition(), transform->get_localRotation());
        UnityEngine::Vector3 const position = transform->get_position();
        UnityEngine::Quaternion const rotation = transform->get_rotation();
        transform->SetPositionAndRotation(Add(reePosition, Rotate(trick, Sub(position, restWorldPosition))),
                                          Mul(trick, rotation));
      }
    }
    if (!entry.moved.empty() && !entry.loggedTrick) {
      entry.loggedTrick = true;
      PaperLogger.info("Vivify: a ReeSabers trick moved the map's {} saber ({:.2f} m, {:.0f} deg from rest)",
                       left ? "left" : "right", Length(Sub(relativePosition, entry.restPosition)),
                       AngleDegrees(relativeRotation, entry.restRotation));
    }
  }
}

bool Runtime::ReeTrickPose(GlobalNamespace::Saber* saber, UnityEngine::Vector3& restWorld,
                           UnityEngine::Vector3& reePosition, UnityEngine::Quaternion& trick) {
  if (saber == nullptr || _reeTrickSabers.empty() || _currentBeatmapData == nullptr || _isResetting) return false;
  for (auto const& entry : _reeTrickSabers) {
    if (entry.saber != saber || !entry.hasRest || !IsAlive(entry.ree) || !IsAlive(entry.saber)) continue;
    auto* saberTransform = saber->get_transform().unsafePtr();
    UnityEngine::Vector3 const saberPosition = saberTransform->get_position();
    UnityEngine::Quaternion const saberRotation = saberTransform->get_rotation();
    reePosition = entry.ree->get_position();
    UnityEngine::Quaternion const reeRotation = entry.ree->get_rotation();
    UnityEngine::Quaternion const saberInverse = Inverse(saberRotation);
    UnityEngine::Vector3 const relativePosition = Rotate(saberInverse, Sub(reePosition, saberPosition));
    UnityEngine::Quaternion const relativeRotation = Mul(saberInverse, reeRotation);
    if (Length(Sub(relativePosition, entry.restPosition)) < kReeTrickDistance &&
        AngleDegrees(relativeRotation, entry.restRotation) < kReeTrickAngle)
      return false;
    restWorld = Add(saberPosition, Rotate(saberRotation, entry.restPosition));
    trick = Mul(reeRotation, Inverse(Mul(saberRotation, entry.restRotation)));
    return true;
  }
  return false;
}

void Runtime::RestoreReeSabersTricks() {
  UndoReeTrickPoses();
  _reeTrickSabers.clear();
  _reeTrickFrames = 0;
}

void Runtime::RestoreSaberMods() {
  RestoreReeSabersTricks();
  for (auto* gameObject : _suppressedSaberModObjects)
    if (IsAlive(gameObject)) gameObject->SetActive(true);
  for (auto* renderer : _suppressedSaberModRenderers)
    if (IsAlive(renderer)) renderer->set_enabled(true);
  _suppressedSaberModObjects.clear();
  _suppressedSaberModRenderers.clear();
  _suppressedSaberModClasses.clear();
  _lastSaberModSweep = -100.0f;
  _saberModSweeps = 0;
  _lastSaberModReapply = -100.0f;
  _mapSaberReplacesSaber = false;
}

void Runtime::RestoreForeignSaberLights() {
  for (auto* light : _disabledSaberLights) {
    if (IsAlive(light)) light->set_enabled(true);
  }
  _disabledSaberLights.clear();
}

// Sabers whose model controller never went through the game's Init, which is
// where Vivify learns of a saber: a saber mod that builds its own controller
// can skip it, and the map's sabers were then ignored outright. Looked for
// when a map assigns a saber and fewer than two are known (0.15.4).
void Runtime::DiscoverSabers() {
  if (!_selectedMapHasVivifyRequirement || _currentBeatmapData == nullptr || _isResetting) return;
  PurgeInvalidActiveSabers();
  if (_activeSabers.size() >= 2) return;
  auto sabers = UnityEngine::Object::FindObjectsOfType<GlobalNamespace::Saber*>();
  for (int i = 0; sabers && i < sabers.size(); i++) {
    auto* saber = sabers[i];
    if (!IsAlive(saber)) continue;
    bool const known = std::any_of(_activeSabers.begin(), _activeSabers.end(),
                                   [saber](ActiveSaberVisual const& target) { return target.saber == saber; });
    if (known) continue;
    auto* smc = saber->GetComponentInChildren<GlobalNamespace::SaberModelController*>(true);
    if (!IsAlive(smc)) continue;
    auto* parent = smc->get_transform().unsafePtr();
    if (!IsAlive(parent)) continue;
    PaperLogger.info("Vivify saber: found a saber (type {}) the game's setup did not announce; another saber mod "
                     "built it", (int)saber->get_saberType());
    _activeSabers.push_back(ActiveSaberVisual{.controller = smc, .saber = saber, .parent = parent});
  }
}

void Runtime::ReplaceNoteVisuals(GlobalNamespace::NoteController* noteController,
                                 std::vector<AssignedPrefabInfo*> const& infos) {
  if (GetDisableCustomNoteVisuals()) return;
  RestoreNoteVisuals(noteController);
  if (!IsAlive(noteController) || infos.empty()) return;
  UnityEngine::Transform* replacementParent = GetReplacementParent(noteController);
  if (!IsAlive(replacementParent)) return;
  std::vector<AssignedPrefabInfo*> validInfos = GetValidPrefabInfos(infos);
  if (validInfos.empty()) {

    VIVIFY_DEBUG("Vivify note replace: {} assignment(s) matched but no valid prefab asset loaded "
                 "(note shows default)", infos.size());
    return;
  }

  VisualReplacement replacement;
  bool hideOriginal = ShouldHideOriginal(validInfos);
  auto originalRenderers = noteController->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  for (auto* info : validInfos) {
    InstantiateReplacementPrefab(*info, replacementParent, replacement, /*inheritParentLayer=*/true);
  }
  if (replacement.spawnedObjects.empty() && replacement.disabledRenderers.empty()) {
    VIVIFY_DEBUG("Vivify note replace: {} valid prefab(s) but nothing spawned/hidden", validInfos.size());
    return;
  }

  bool const canRender = ReplacementCanRender(replacement);
  if (hideOriginal && !canRender) {
    // EvaluatePrefabRenderability already warned once, by name, for the asset
    // responsible. Repeating it here would print the same line for every note
    // in the song.
    VIVIFY_DEBUG("Vivify note replace: no spawned renderer has a usable shader, keeping the default note "
                 "visible instead of hiding it behind nothing");
    hideOriginal = false;
  }

  auto* mpb = GetReplacementMaterialPropertyBlockController(noteController, replacementParent);
  auto const noteColor = GetNoteColor(noteController);
  if (IsAlive(mpb)) {
    ApplyReplacementRenderersToMaterialBlock(mpb, replacement, hideOriginal, noteColor);
  } else {
    // No controller to borrow means nothing will ever write the note colour
    // onto these renderers, and they would draw in their material's own
    // colour -- white, for a note material authored to be tinted at runtime.
    ApplyColorToRenderers(replacement.replacementRenderers, noteColor);
  }
  if (hideOriginal) {
    DisableOriginalRenderers(originalRenderers, replacement);
  }
  VIVIFY_DEBUG("Vivify note replaced: valid={} spawned={} replacementRenderers={} hideOriginal={} hiddenOriginals={}",
               validInfos.size(), replacement.spawnedObjects.size(), replacement.replacementRenderers.size(),
               hideOriginal, replacement.disabledRenderers.size());
  replacement.hideOriginal = hideOriginal;
  replacement.appliedFingerprint = ComputePrefabFingerprint(infos);
  PinReplacement(noteController, replacement);
  _noteReplacements[noteController] = std::move(replacement);
}

void Runtime::TrackSaberModel(GlobalNamespace::SaberModelController* smc, GlobalNamespace::Saber* saber,
                              UnityEngine::Transform* initParent) {

  if (!_selectedMapHasVivifyRequirement) return;
  if (!IsAlive(smc) || !IsAlive(saber)) return;

  UnityEngine::Transform* parent = smc->get_transform().unsafePtr();
  if (!IsAlive(parent)) parent = saber->get_transform().unsafePtr();
  if (!IsAlive(parent) && IsAlive(initParent)) parent = initParent;
  if (!IsAlive(parent)) return;
  if (GetVivifyDebugLogging()) {

    auto dumpChain = [](char const* label, UnityEngine::Transform* t) {
      std::string chain;
      int depth = 0;
      while (IsManagedAlive(t) && depth < 8) {
        auto go = t->get_gameObject();
        auto pos = t->get_position();
        auto lpos = t->get_localPosition();
        chain += fmt::format("{}[w=({:.2f},{:.2f},{:.2f}) l=({:.2f},{:.2f},{:.2f})] <- ",
                             IsManagedAlive(go.unsafePtr()) ? ToStdString(go->get_name()) : std::string("?"),
                             pos.x, pos.y, pos.z, lpos.x, lpos.y, lpos.z);
        t = t->get_parent().unsafePtr();
        depth++;
      }
      PaperLogger.info("Vivify saber chain {}: {}", label, chain);
    };
    dumpChain("modelNode(smc)", parent);
    auto saberNode = saber->get_transform();
    if (IsAlive(saberNode.unsafePtr()) && saberNode.unsafePtr() != parent) dumpChain("saberNode", saberNode.unsafePtr());
    if (IsAlive(initParent) && initParent != parent) dumpChain("initParent", initParent);
  }
  PurgeInvalidActiveSabers();
  auto existing = std::find_if(_activeSabers.begin(), _activeSabers.end(), [smc](ActiveSaberVisual const& target) {
    return target.controller == smc;
  });
  if (existing == _activeSabers.end()) {
    _activeSabers.push_back(ActiveSaberVisual{.controller = smc, .saber = saber, .parent = parent});
  } else {
    existing->saber = saber;
    existing->parent = parent;
  }
  ApplySaberVisuals(smc, saber, parent);
}

void Runtime::ApplySaberVisualsToActive() {
  if (GetMapSabers()) DiscoverSabers();
  PurgeInvalidActiveSabers();
  for (auto const& target : _activeSabers) {
    ApplySaberVisuals(target.controller, target.saber, target.parent);
  }
}

void Runtime::ApplySaberVisuals(GlobalNamespace::SaberModelController* smc, GlobalNamespace::Saber* saber,
                                UnityEngine::Transform* parent) {
  if (!IsAlive(smc) || !IsAlive(saber) || !IsAlive(parent) || _currentBeatmapData == nullptr || _isResetting) {
    RestoreSaberVisuals(smc);
    return;
  }
  if (ShouldDisableVisualsForMultiplayer()) return;
  // "Use Map Sabers" off: the player's own sabers stay, model and trail.
  if (!GetMapSabers()) {
    RestoreSaberVisuals(smc);
    return;
  }
  int type = (int)saber->get_saberType();
  auto modelInfos = FindAssignedSaberPrefabs(type);
  auto trailInfos = FindAssignedSaberTrailPrefabs(type);
  auto existing = _saberReplacements.find(smc);
  if (existing != _saberReplacements.end() &&
      existing->second.appliedFingerprint == ComputeSaberFingerprint(modelInfos, trailInfos) &&
      ReplacementIntact(existing->second)) {
    ApplySaberReplacementColor(smc, saber, existing->second, true);
    return;
  }
  RestoreSaberVisuals(smc);
  auto validModelInfos = GetValidPrefabInfos(modelInfos);
  auto validTrailInfos = GetValidPrefabInfos(trailInfos);
  if (validModelInfos.empty() && validTrailInfos.empty()) {
    if (!modelInfos.empty() || !trailInfos.empty()) {
      VIVIFY_DEBUG("Vivify saber replace (type {}): {} model + {} trail assignment(s) matched but no asset "
                   "loaded (saber shows default)", type, modelInfos.size(), trailInfos.size());
    }
    return;
  }

  // Another saber mod's controller (CustomModels): its saber is switched off
  // and the map's model hangs on the game's saber instead (0.15.51). Only
  // for a map saber that replaces the saber: one loaded "Additive" goes on
  // top of the player's own (Through The Screen's glow), and switching the
  // player's saber mod off left no saber at all (0.16.0).
  bool const replacesSaber = ShouldHideOriginal(validModelInfos);
  if (replacesSaber) _mapSaberReplacesSaber = true;
  if (replacesSaber && SuppressSaberMods(smc, saber)) {
    auto* saberTransform = saber->get_transform().unsafePtr();
    if (IsAlive(saberTransform) && parent != saberTransform) {
      parent = saberTransform;
      for (auto& target : _activeSabers)
        if (target.controller == smc) target.parent = saberTransform;
    }
  }

  VisualReplacement replacement;
  // Capture the saber's own renderers before spawning, since the replacement is
  // parented under the same GameObject and must not be swept up by this list.
  auto originalRenderers = smc->get_gameObject()->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  for (auto* info : validModelInfos) {
    InstantiateReplacementPrefab(*info, parent, replacement);
  }
  if (ShouldHideOriginal(validModelInfos)) {
    if (ReplacementCanRender(replacement)) {
      DisableOriginalRenderers(originalRenderers, replacement);
      // Also what sits under the saber outside the game's model: a custom
      // saber mod's own model. Kept hidden by the sweep in
      // UpdateSaberReplacementColors.
      replacement.hideOriginal = true;
      if (EnsureMapSaberVisible(smc, saber, replacement)) HideOtherSaberRenderers(smc, saber, replacement);
    } else {
      PaperLogger.warn("Vivify saber replace (type {}): no spawned renderer has a usable shader, keeping the "
                       "default saber visible", type);
    }
  }
  ApplySaberTrailVisuals(smc, saber, validTrailInfos, replacement);
  ApplySaberReplacementColor(smc, saber, replacement, true);
  VIVIFY_DEBUG("Vivify saber replaced (type {}): models={} trails={} spawned={} renderers={} hiddenOriginals={}",
               type, validModelInfos.size(), validTrailInfos.size(), replacement.spawnedObjects.size(),
               replacement.replacementRenderers.size(), replacement.disabledRenderers.size());
  if (!replacement.spawnedObjects.empty() || !replacement.disabledRenderers.empty()) {
    replacement.appliedFingerprint = ComputeSaberFingerprint(modelInfos, trailInfos);
    PinReplacement(smc, replacement);
    _saberReplacements[smc] = std::move(replacement);
  }
}

// The game's trail renderer prefab, for a saber whose controller has no trail
// of its own (Custom Models' controller skips the game's Init through Lapiz, so
// its _saberTrail is never set). Any SaberTrail the game set up carries the
// prefab -- the default saber model asset does, and Custom Models keeps a
// disabled default saber under its model when no custom one is picked. Failing
// that, any loaded SaberTrailRenderer will do, as Instantiate copies what it is
// handed. Searched each time rather than cached: the asset can be unloaded with
// its scene.
GlobalNamespace::SaberTrailRenderer* Runtime::FindSaberTrailRendererPrefab(GlobalNamespace::SaberModelController* smc) {
  auto prefabOf = [this](ArrayW<GlobalNamespace::SaberTrail*> trails) -> GlobalNamespace::SaberTrailRenderer* {
    if (!trails) return nullptr;
    for (int i = 0; i < trails.size(); i++) {
      auto* trail = trails[i];
      if (!IsAlive(trail) || il2cpp_utils::try_cast<FollowedSaberTrail>(trail).has_value()) continue;
      auto* prefab = trail->____trailRendererPrefab.unsafePtr();
      if (IsAlive(prefab)) return prefab;
    }
    return nullptr;
  };
  if (IsAlive(smc)) {
    if (auto* prefab = prefabOf(smc->GetComponentsInChildren<GlobalNamespace::SaberTrail*>(true))) return prefab;
  }
  if (auto* prefab = prefabOf(UnityEngine::Resources::FindObjectsOfTypeAll<GlobalNamespace::SaberTrail*>())) {
    return prefab;
  }
  auto renderers = UnityEngine::Resources::FindObjectsOfTypeAll<GlobalNamespace::SaberTrailRenderer*>();
  for (int i = 0; renderers && i < renderers.size(); i++) {
    auto* renderer = renderers[i];
    if (IsAlive(renderer) && IsAlive(renderer->____meshRenderer.unsafePtr())) return renderer;
  }
  return nullptr;
}

void Runtime::ApplySaberTrailVisuals(GlobalNamespace::SaberModelController* smc, GlobalNamespace::Saber* saber,
                                     std::vector<AssignedPrefabInfo*> const& infos,
                                     VisualReplacement& replacement) {
  if (infos.empty() || !IsAlive(smc)) return;
  if (_skipMapTrails) {
    if (!_skipMapTrailsLogged) {
      PaperLogger.info("Vivify saber trail: skipped for this map (crash recovery); your own trail stays");
      _skipMapTrailsLogged = true;
    }
    return;
  }
  auto* sourceTrail = smc->____saberTrail.unsafePtr();
  // A saber mod's trail (CustomModels' CustomSaberTrail) is switched off with
  // its saber on a map with its own (0.15.51): follow the saber instead.
  bool const modsTrail = IsAlive(sourceTrail) && (AutoOffClass(reinterpret_cast<Il2CppObject*>(sourceTrail)->klass) ||
                                                  AutoOffClass(reinterpret_cast<Il2CppObject*>(smc)->klass));
  bool const hasOwnTrail = !modsTrail && IsAlive(sourceTrail) &&
                           IsAlive(sourceTrail->____trailRendererPrefab.unsafePtr()) &&
                           IsAlive(sourceTrail->____trailRenderer.unsafePtr());
  GlobalNamespace::SaberTrailRenderer* fallbackPrefab = nullptr;
  if (!hasOwnTrail) {
    fallbackPrefab = IsAlive(saber) ? FindSaberTrailRendererPrefab(smc) : nullptr;
    if (!IsAlive(fallbackPrefab)) {
      PaperLogger.warn("Vivify saber trail: the saber has no game trail to follow and no trail renderer was found; "
                       "the map's trail is skipped");
      return;
    }
    VIVIFY_DEBUG("Vivify saber trail: controller has no game trail (another saber mod); following the saber");
  }
  UnityEngine::Transform* parent = nullptr;
  auto existing = std::find_if(_activeSabers.begin(), _activeSabers.end(), [smc](ActiveSaberVisual const& target) {
    return target.controller == smc;
  });
  if (existing != _activeSabers.end()) {
    parent = existing->parent;
  }
  if (!IsAlive(parent)) {
    parent = smc->get_transform().unsafePtr();
  }
  if (!IsAlive(parent)) return;

  auto const defaultTop = UnityEngine::Vector3(0.0f, 0.0f, 1.0f);
  auto const defaultBottom = UnityEngine::Vector3(0.0f, 0.0f, 0.0f);
  for (auto* info : infos) {
    if (info == nullptr) continue;
    auto* material = GetAssetAs<UnityEngine::Material>(info->asset);
    if (!IsManagedAlive(material)) continue;
    RepairMaterialShader(material, info->asset);

    auto top = info->trailTopPos.value_or(defaultTop);
    auto bottom = info->trailBottomPos.value_or(defaultBottom);
    float duration = info->trailDuration.value_or(0.4f);
    if (!std::isfinite(duration)) duration = 0.4f;
    duration = std::clamp(duration, 0.01f, kMaxTrailDuration);
    int samplingFrequency = std::clamp(info->trailSamplingFrequency.value_or(50), 1, kMaxTrailSamplingFrequency);
    int granularity = std::clamp(info->trailGranularity.value_or(60), 1, kMaxTrailGranularity);

    auto* trailObject = UnityEngine::GameObject::New_ctor(u"VivifyFollowedSaberTrail");
    if (!IsAlive(trailObject)) continue;
    // On the game's saber itself, which no saber mod switches off (0.17.1).
    // Under the saber's model object, ReeSabers switches it off to hide the
    // game's saber, the trail's component never ran and the map's trail never
    // drew (no "drawing" line in any ReeSabers log). The trail's offsets still
    // go by `parent`, the model's transform.
    auto* holder = IsAlive(saber) ? saber->get_transform().unsafePtr() : parent;
    trailObject->get_transform()->SetParent(holder, false);
    auto* followedTrail = trailObject->AddComponent<FollowedSaberTrail*>();
    if (!IsAlive(followedTrail)) {
      UnityEngine::Object::Destroy(trailObject);
      continue;
    }
    bool initOk = true;
    try {
      if (hasOwnTrail) {
        followedTrail->InitFollowed(sourceTrail, parent, material, top, bottom, duration, samplingFrequency,
                                    granularity);
        followedTrail->SetColorSource(saber, smc);
      } else {
        followedTrail->InitFromSaber(saber, smc, fallbackPrefab, parent, material, GetSaberColor(smc, saber), top,
                                     bottom, duration, samplingFrequency, granularity);
      }
    } catch (std::exception const& ex) {
      PaperLogger.error("Vivify saber trail init threw: {}", ex.what());
      initOk = false;
    } catch (...) {
      PaperLogger.error("Vivify saber trail init threw");
      initOk = false;
    }
    if (!initOk || !IsAlive(followedTrail->____trailRenderer.unsafePtr()) || !followedTrail->____inited) {
      followedTrail->Cleanup();
      UnityEngine::Object::Destroy(trailObject);
      continue;
    }
    // The Separate-Eye Renderer draws only renderers it knows about with its
    // single-eye shaders; an unknown one keeps its two-eye shader, which
    // draws nothing in an eye camera. Map trails were never registered, so
    // they vanished whenever a geometry effect put the scene on the per-eye
    // path (0.15.32). Sabers and note replacements already are (0.15.35).
    SeparateEye::RememberRenderers(trailObject);
    RegisterSingleViewMaterials(trailObject);
    // The trail's mesh is drawn by a SaberTrailRenderer the trail instantiates
    // at the scene root (or beside the game's trail), not under trailObject,
    // so the registration above found nothing; and its material is the
    // renderer's own copy (set_material), which the Separate-Eye Renderer did
    // not know. Map trails kept their two-eye shader and vanished whenever a
    // geometry effect put the scene on the per-eye path (0.15.41).
    if (auto* trailRenderer = followedTrail->____trailRenderer.unsafePtr(); IsAlive(trailRenderer)) {
      auto* meshRenderer = static_cast<UnityEngine::Renderer*>(trailRenderer->____meshRenderer.unsafePtr());
      if (IsAlive(meshRenderer)) {
        auto materials = meshRenderer->get_sharedMaterials();
        for (auto trailMaterial : materials) SeparateEye::RememberMaterial(trailMaterial.unsafePtr());
      }
      auto rendererObject = trailRenderer->get_gameObject();
      SeparateEye::RememberRenderers(rendererObject.unsafePtr());
      RegisterSingleViewMaterials(rendererObject.unsafePtr());
    }
    replacement.spawnedObjects.emplace_back(trailObject);
    replacement.followedTrails.emplace_back(followedTrail);
  }

  if (!replacement.followedTrails.empty() && ShouldHideOriginal(infos)) {
    replacement.hideTrails = true;
    HideOtherSaberTrails(smc, saber, replacement);
  }
  if (!replacement.followedTrails.empty()) {
    // Fall Away, WHY'S THIS DEALER and 42-flux went down within a frame of
    // this in 0.15.9-0.15.14 (0.15.15): noted for crash recovery, and every
    // log line of the next seconds written to disk as it comes.
    Recovery::MapTrailStarted(CurrentSongTime(), static_cast<int64_t>(std::time(nullptr)));
    FlushVivifyLogsEveryLineFor(10);
    PaperLogger.info("Vivify saber trail: {} map trail(s) created ({})", replacement.followedTrails.size(),
                     hasOwnTrail ? "following the game's trail" : "following the saber");
  }
}

// Hides every saber trail that is not the map's, when the map replaces the
// trail. The game's own trail hangs off the model controller. Custom Models
// builds its trails (CustomSaberTrail, a SaberTrail) under its own saber
// model, which it parents to the saber rather than to the game's model, so
// looking only under the model controller missed them (0.15.8). A trail also
// switches its renderer back on a few frames after it starts, and whenever it
// is re-enabled, so this is repeated by the sweep in
// UpdateSaberReplacementColors: the player's trail no longer comes back over
// the map's.
void Runtime::HideOtherSaberTrails(GlobalNamespace::SaberModelController* smc, GlobalNamespace::Saber* saber,
                                   VisualReplacement& replacement) {
  auto hide = [this, &replacement](GlobalNamespace::SaberTrail* trail) {
    if (!IsAlive(trail) || il2cpp_utils::try_cast<FollowedSaberTrail>(trail).has_value()) return;
    auto* renderer = trail->____trailRenderer.unsafePtr();
    if (!IsAlive(renderer) || !renderer->____meshRenderer || !renderer->____meshRenderer->get_enabled()) return;
    auto* meshRenderer = static_cast<UnityEngine::Renderer*>(renderer->____meshRenderer.unsafePtr());
    meshRenderer->set_enabled(false);
    if (std::find(replacement.disabledRenderers.begin(), replacement.disabledRenderers.end(), meshRenderer) ==
        replacement.disabledRenderers.end()) {
      replacement.disabledRenderers.emplace_back(meshRenderer);
    }
  };
  if (IsAlive(smc)) {
    hide(smc->____saberTrail.unsafePtr());
    auto trails = smc->GetComponentsInChildren<GlobalNamespace::SaberTrail*>(true);
    for (int i = 0; trails && i < trails.size(); i++) hide(trails[i]);
  }
  if (IsAlive(saber)) {
    auto trails = saber->GetComponentsInChildren<GlobalNamespace::SaberTrail*>(true);
    for (int i = 0; trails && i < trails.size(); i++) hide(trails[i]);
  }
}

void Runtime::ReplaceDebrisVisuals(GlobalNamespace::NoteDebris* debris) {
  if (GetDisableCustomNoteVisuals() || ShouldDisableVisualsForMultiplayer()) return;
  RestoreDebrisVisuals(debris);
  if (!IsAlive(debris)) return;
  auto const& infos = _activeDebrisPrefabStack.empty() ? _lastCutDebrisPrefabs : _activeDebrisPrefabStack.back();
  if (infos.empty()) return;
  auto validInfos = GetValidPrefabInfos(infos);
  if (validInfos.empty()) return;
  UnityEngine::Transform* parent = debris->get_transform();
  if (!IsAlive(parent)) return;

  VisualReplacement replacement;
  auto originalRenderers = debris->get_gameObject()->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  for (auto* info : validInfos) {
    InstantiateReplacementPrefab(*info, parent, replacement);
  }
  bool const hideOriginal = ShouldHideOriginal(validInfos) && ReplacementCanRender(replacement);
  if (hideOriginal) {
    DisableOriginalRenderers(originalRenderers, replacement);
  }
  ApplyReplacementRenderersToMaterialBlock(debris->get_gameObject(), replacement, hideOriginal);
  if (!replacement.spawnedObjects.empty() || !replacement.disabledRenderers.empty()) {
    PinReplacement(debris, replacement);
    _debrisReplacements[debris] = std::move(replacement);
  }
}

void Runtime::ApplyReplacementRenderersToMaterialBlock(GlobalNamespace::MaterialPropertyBlockController* mpb,
                                                       VisualReplacement& replacement, bool hideOriginal,
                                                       std::optional<UnityEngine::Color> fallbackColor) {
  if (!IsAlive(mpb)) return;
  // The game has already written this object's colour into the controller's
  // block as `_Color` by the time the Init hooks run. Mirror it under the other
  // tint names so a stand-in shader that reads `_BaseColor` is coloured too
  // (see TintColorPropertyIds). A block that has no `_Color` yet reads back as
  // all zeros; then the colour the caller worked out is used instead of
  // leaving the replacement in its material's white.
  if (auto* block = mpb->get_materialPropertyBlock(); block != nullptr) {
    auto color = block->GetColor(ColorPropertyId());
    bool const unset = color.r == 0.0f && color.g == 0.0f && color.b == 0.0f && color.a == 0.0f;
    if (unset && fallbackColor.has_value()) {
      color = *fallbackColor;
      block->SetColor(ColorPropertyId(), color);
    }
    // Only a stand-in needs the aliases. A map's own shader -- from an Android
    // bundle, or translated -- reads `_Color` exactly as on PC, and may use
    // `_BaseColor`/`_TintColor` for something of its own (a glass tint, say),
    // which the note colour must not overwrite.
    replacement.tintAliases = UsesStandInShading(replacement.replacementRenderers);
    if ((!unset || fallbackColor.has_value()) && replacement.tintAliases) {
      SetTintColors(block, color);
    }
  }
  std::vector<UnityEngine::Renderer*> replacementRenderers;
  replacementRenderers.reserve(replacement.replacementRenderers.size());
  for (auto* renderer : replacement.replacementRenderers) {
    if (IsAlive(renderer)) {
      replacementRenderers.emplace_back(renderer);
    }
  }
  if (replacementRenderers.empty()) return;
  if (!replacement.hasOriginalMaterialBlockRenderers) {
    replacement.materialPropertyBlockController = mpb;
    replacement.originalMaterialBlockRenderers = mpb->____renderers;
    replacement.hasOriginalMaterialBlockRenderers = true;
  }

  std::vector<UnityEngine::Renderer*> originalRenderers;
  if (!hideOriginal && replacement.originalMaterialBlockRenderers) {
    originalRenderers.reserve(replacement.originalMaterialBlockRenderers.size());
    for (int i = 0; i < replacement.originalMaterialBlockRenderers.size(); i++) {
      auto* renderer = replacement.originalMaterialBlockRenderers[i].unsafePtr();
      if (IsAlive(renderer)) {
        originalRenderers.emplace_back(renderer);
      }
    }
  }
  auto convertedRenderers = ArrayW<UnityW<UnityEngine::Renderer>>(originalRenderers.size() + replacementRenderers.size());
  for (size_t i = 0; i < originalRenderers.size(); i++) {
    convertedRenderers[i] = originalRenderers[i];
  }
  for (size_t i = 0; i < replacementRenderers.size(); i++) {
    convertedRenderers[originalRenderers.size() + i] = replacementRenderers[i];
  }
  mpb->____renderers = convertedRenderers;
  try {
    mpb->ApplyChanges();
  } catch (std::exception const& ex) {
    PaperLogger.warn("Vivify MPB ApplyChanges skipped: context=ApplyReplacementRenderersToMaterialBlock error={}",
                      ex.what());
  } catch (...) {
    PaperLogger.warn(
        "Vivify MPB ApplyChanges skipped: context=ApplyReplacementRenderersToMaterialBlock error=unknown");
  }
}

void Runtime::ApplyReplacementRenderersToMaterialBlock(UnityEngine::GameObject* gameObject,
                                                       VisualReplacement& replacement, bool hideOriginal,
                                                       std::optional<UnityEngine::Color> fallbackColor) {
  if (!IsAlive(gameObject)) return;
  auto* mpb = gameObject->GetComponentInChildren<GlobalNamespace::MaterialPropertyBlockController*>(true);
  if (IsAlive(mpb)) {
    ApplyReplacementRenderersToMaterialBlock(mpb, replacement, hideOriginal, fallbackColor);
  } else if (fallbackColor.has_value()) {
    ApplyColorToRenderers(replacement.replacementRenderers, *fallbackColor);
  }
}

// Colour changes after spawn -- Chroma recolouring a note mid-flight, a
// colour-scheme event -- arrive as a new `_Color` in the controller's block
// followed by ApplyChanges. The aliases written at replace time would then be
// stale, and a stand-in reading `_BaseColor` would keep the old colour. This
// re-mirrors any block whose `_Color` has moved away from its `_BaseColor`.
// It is two property reads per replaced note per frame, and a write only on a
// change.
void Runtime::SyncReplacementTintColors() {
  static int const baseColorId = UnityEngine::Shader::PropertyToID(u"_BaseColor");
  auto sync = [this](VisualReplacement& replacement) {
    auto* mpb = replacement.materialPropertyBlockController;
    if (!replacement.tintAliases || !IsAlive(mpb) || replacement.replacementRenderers.empty()) return;
    auto* block = mpb->get_materialPropertyBlock();
    if (block == nullptr) return;
    auto const color = block->GetColor(ColorPropertyId());
    if (NearlySameColor(color, block->GetColor(baseColorId))) return;
    SetTintColors(block, color);
    try {
      mpb->ApplyChanges();
    } catch (...) {
      // Same reasoning as the other ApplyChanges call sites: never let a
      // native throw here unwind through the frame.
    }
  };
  for (auto& [controller, replacement] : _noteReplacements) {
    if (IsAlive(controller)) sync(replacement);
  }
  for (auto& [debris, replacement] : _debrisReplacements) {
    if (IsAlive(debris)) sync(replacement);
  }
}

void Runtime::PinReplacement(void const* key, VisualReplacement const& replacement) {
  _levelPins.Pin(key);
  for (auto* object : replacement.spawnedObjects) _levelPins.Pin(object);
  for (auto* renderer : replacement.disabledRenderers) _levelPins.Pin(renderer);
  for (auto* renderer : replacement.replacementRenderers) _levelPins.Pin(renderer);
  for (auto* trail : replacement.followedTrails) _levelPins.Pin(trail);
  _levelPins.Pin(replacement.materialPropertyBlockController);
  if (replacement.originalMaterialBlockRenderers) {
    _levelPins.Pin(replacement.originalMaterialBlockRenderers.convert());
  }
}

void Runtime::RestoreAllVisualReplacements() {
  for (auto& [_, replacement] : _noteReplacements) {
    ShowDistanceHiddenNote(replacement);
    RestoreReplacementData(replacement);
  }
  _noteReplacements.clear();
  _noteDrawDistanceActive = false;
  for (auto& [_, replacement] : _saberReplacements) RestoreReplacementData(replacement);
  _saberReplacements.clear();
  for (auto& [_, replacement] : _debrisReplacements) RestoreReplacementData(replacement);
  _debrisReplacements.clear();
}

void Runtime::PurgeInvalidActiveSabers() {
  _activeSabers.erase(std::remove_if(_activeSabers.begin(), _activeSabers.end(), [this](ActiveSaberVisual const& target) {
    return !IsAlive(target.controller) || !IsAlive(target.saber) || !IsAlive(target.parent);
  }), _activeSabers.end());
}

void Runtime::ForceGameObjectRenderersOnTop(UnityEngine::GameObject* gameObject) {
  if (!IsAlive(gameObject) || _currentBeatmapData == nullptr || _isResetting) return;
  auto renderers = gameObject->GetComponentsInChildren<UnityEngine::Renderer*>(true);
  _overlayRendererSortingOrders.reserve(_overlayRendererSortingOrders.size() + renderers.size());
  for (int i = 0; i < renderers.size(); i++) {
    ForceRendererOnTop(renderers[i]);
  }
}

void Runtime::ForceRendererOnTop(UnityEngine::Renderer* renderer) {
  if (!IsAlive(renderer)) return;
  if (!_overlayRendererSortingOrders.contains(renderer)) {
    _overlayRendererSortingOrders.emplace(renderer, renderer->get_sortingOrder());
  }
  renderer->set_sortingOrder(kGameplayOverlaySortingOrder);
}

void Runtime::RestoreOverlayRenderState() {
  for (auto const& [renderer, sortingOrder] : _overlayRendererSortingOrders) {
    if (IsAlive(renderer)) {
      renderer->set_sortingOrder(sortingOrder);
    }
  }
  _overlayRendererSortingOrders.clear();
}

void Runtime::SetLayerRecursively(UnityEngine::GameObject* gameObject, int layer) {
  if (!IsAlive(gameObject) || layer < 0 || layer > 31) return;
  gameObject->set_layer(layer);
  auto transform = gameObject->get_transform();
  if (!IsAlive(transform)) return;
  int const childCount = transform->get_childCount();
  for (int i = 0; i < childCount; i++) {
    auto* child = transform->GetChild(i).unsafePtr();
    if (!IsAlive(child)) continue;
    SetLayerRecursively(child->get_gameObject().unsafePtr(), layer);
  }
}

}
