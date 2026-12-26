#pragma once
#include "VivifyRuntime.hpp"
#include "main.hpp"
#include "VivifyMaterialSpecialization.hpp"
#include "VivifyRenderTexturePolicy.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
#include <filesystem>
#include <fstream>
#include "GlobalNamespace/AudioTimeSyncController.hpp"
#include "GlobalNamespace/AlwaysVisibleQuad.hpp"
#include "GlobalNamespace/BeatmapCallbacksController.hpp"
#include "GlobalNamespace/BloomPrePass.hpp"
#include "GlobalNamespace/BpmController.hpp"
// 1.45.3 renders with URP and has no ImageEffectController.
#ifndef VIVIFY_GAME_1_45_3
#include "GlobalNamespace/ImageEffectController.hpp"
#endif
#include "GlobalNamespace/StaticBeatmapObjectSpawnMovementData.hpp"
#include "UnityEngine/Animator.hpp"
#include "UnityEngine/AnimatorUpdateMode.hpp"
#include "UnityEngine/AssetBundle.hpp"
#include "UnityEngine/Camera.hpp"
#include "UnityEngine/CameraClearFlags.hpp"
#include "UnityEngine/Component.hpp"
#include "UnityEngine/Color.hpp"
#include "UnityEngine/DepthTextureMode.hpp"
#include "UnityEngine/FilterMode.hpp"
#include "UnityEngine/FogMode.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/GL.hpp"
#include "UnityEngine/Graphics.hpp"
#include "UnityEngine/Light.hpp"
#include "UnityEngine/LightType.hpp"
#include "UnityEngine/Material.hpp"
#include "UnityEngine/MaterialPropertyType.hpp"
#include "UnityEngine/MaterialPropertyBlock.hpp"
#include "UnityEngine/MeshRenderer.hpp"
#include "UnityEngine/MonoBehaviour.hpp"
#include "UnityEngine/Object.hpp"
#include "UnityEngine/ParticleSystem.hpp"
#include "UnityEngine/QualitySettings.hpp"
#include "UnityEngine/Quaternion.hpp"
#include "UnityEngine/RenderBuffer.hpp"
#include "UnityEngine/Resources.hpp"
#include "UnityEngine/RenderSettings.hpp"
#include "UnityEngine/RenderTexture.hpp"
#include "UnityEngine/RenderTextureDescriptor.hpp"
#include "UnityEngine/RenderTextureFormat.hpp"
#include "UnityEngine/Rendering/AmbientMode.hpp"
#include "UnityEngine/Rendering/DefaultReflectionMode.hpp"
#include "UnityEngine/Shader.hpp"
#include "UnityEngine/StereoTargetEyeMask.hpp"
#include "UnityEngine/SystemInfo.hpp"
#include "UnityEngine/Texture.hpp"
#include "UnityEngine/Time.hpp"
#include "UnityEngine/Transform.hpp"
#include "UnityEngine/Vector3.hpp"
#include "UnityEngine/Vector4.hpp"
#include "UnityEngine/Renderer.hpp"
#include "UnityEngine/Rigidbody.hpp"
#include "UnityEngine/Collider.hpp"
#include "UnityEngine/Video/VideoPlayer.hpp"
#include "UnityEngine/XR/XRSettings.hpp"
#include "GlobalNamespace/SaberModelController.hpp"
#include "GlobalNamespace/Saber.hpp"
#include "GlobalNamespace/BladeMovementDataElement.hpp"
#include "GlobalNamespace/ColorManager.hpp"
#include "GlobalNamespace/IBladeMovementData.hpp"
#include "GlobalNamespace/SaberTrail.hpp"
#include "GlobalNamespace/SaberTrailRenderer.hpp"
#include "GlobalNamespace/SaberType.hpp"
#include "GlobalNamespace/ColorType.hpp"
#include "GlobalNamespace/NoteController.hpp"
#include "GlobalNamespace/GameNoteController.hpp"
#include "GlobalNamespace/BombNoteController.hpp"
#include "GlobalNamespace/BurstSliderGameNoteController.hpp"
#include "GlobalNamespace/NoteData.hpp"
#include "GlobalNamespace/NoteCutCoreEffectsSpawner.hpp"
#include "GlobalNamespace/NoteCutDirection.hpp"
#include "GlobalNamespace/NoteCutInfo.hpp"
#include "GlobalNamespace/NoteDebris.hpp"
#include "GlobalNamespace/NoteVisualModifierType.hpp"
#include "GlobalNamespace/MaterialPropertyBlockController.hpp"
#include "GlobalNamespace/NoteSpawnData.hpp"
#include "GlobalNamespace/GamePause.hpp"
#include "GlobalNamespace/LayerMasks.hpp"
#include "GlobalNamespace/PauseController.hpp"
#include "GlobalNamespace/PauseMenuManager.hpp"
#include "GlobalNamespace/VRCenterAdjust.hpp"
#include "GlobalNamespace/MainEffectController.hpp"
#include "GlobalNamespace/MainEffectContainerSO.hpp"
#include "GlobalNamespace/MainEffectSO.hpp"
#include "System/Object.hpp"
#include "VivifyCompat.hpp"
#include "custom-json-data/shared/CustomBeatmapData.h"
#include "custom-json-data/shared/CustomEventData.h"
#include "custom-types/shared/macros.hpp"
#include "paper2_scotland2/shared/logger.hpp"
#include "scotland2/shared/modloader.h"
#include "songcore/shared/Capabilities.hpp"
#include "songcore/shared/SongCore.hpp"
#include "tracks/shared/Animation/Easings.h"
#include "tracks/shared/Animation/GameObjectTrackController.hpp"
#include "tracks/shared/Animation/PointDefinition.h"
#include "tracks/shared/Animation/TransformData.hpp"
#include "tracks/shared/AssociatedData.h"
#include "tracks/shared/Constants.h"
#include "tracks/shared/StaticHolders.hpp"
#include "web-utils/shared/WebUtils.hpp"
#include "bsml/shared/BSML/MainThreadScheduler.hpp"
#ifdef VIVIFY_GAME_1_45_3
// MetaCore 2 moved its Beat Saber API into metacore-bs.
#include "metacore-bs/shared/game.hpp"
#else
#include "metacore/shared/game.hpp"
#endif

namespace Vivify {

// The game's main post effect (bloom, tone mapping) applied from `from` into
// `to`, with the controller's per-camera state set around it. 1.45.3 renders
// with URP, where the effect is a render-graph pass of its own and cannot be
// run from OnRenderImage, so there it is a plain copy.
inline void RenderMainEffect(GlobalNamespace::MainEffectController* controller, GlobalNamespace::MainEffectSO* effect,
                             UnityEngine::RenderTexture* from, UnityEngine::RenderTexture* to) {
#ifdef VIVIFY_GAME_1_45_3
  (void)controller; (void)effect;
  UnityEngine::Graphics::Blit(static_cast<UnityEngine::Texture*>(from), to);
#else
  controller->OnPreRender();
  try { effect->Render(from, to, controller->____fadeValue); }
  catch (...) { controller->OnPostRender(); throw; }
  controller->OnPostRender();
#endif
}
// The controller's per-camera shader state (bloom, fade) set for scene drawing.
inline void MainEffectPreRender(GlobalNamespace::MainEffectController* controller) {
#ifdef VIVIFY_GAME_1_45_3
  (void)controller;
#else
  controller->OnPreRender();
#endif
}
inline void MainEffectPostRender(GlobalNamespace::MainEffectController* controller) {
#ifdef VIVIFY_GAME_1_45_3
  (void)controller;
#else
  controller->OnPostRender();
#endif
}
struct FollowedSaberTrail;
using namespace std::string_view_literals;

inline constexpr std::string_view kCapability = "Vivify"sv;
inline constexpr std::string_view kBundleFile = "bundleAndroid2021.vivify"sv;

inline constexpr std::string_view kInstantiatePrefabEvent = "InstantiatePrefab"sv;
inline constexpr std::string_view kDestroyObjectEvent = "DestroyObject"sv;
inline constexpr std::string_view kSetMaterialPropertyEvent = "SetMaterialProperty"sv;
inline constexpr std::string_view kSetAnimatorPropertyEvent = "SetAnimatorProperty"sv;
inline constexpr std::string_view kSetGlobalPropertyEvent = "SetGlobalProperty"sv;
inline constexpr std::string_view kAssignObjectPrefabEvent = "AssignObjectPrefab"sv;
inline constexpr std::string_view kBlitEvent = "Blit"sv;

inline constexpr std::string_view kCreateCameraEvent = "CreateCamera"sv;
inline constexpr std::string_view kCreateScreenTextureEvent = "CreateScreenTexture"sv;
inline constexpr std::string_view kSetCameraPropertyEvent = "SetCameraProperty"sv;
inline constexpr std::string_view kSetRenderingSettingsEvent = "SetRenderingSettings"sv;
inline constexpr std::string_view kMainCameraId = "_Main"sv;
// How long to wait on a bundle download before giving up and converting a PC
// bundle instead. Generous enough for a slow connection, short enough that a
// request that never resolves does not strand the level.
inline constexpr float kAssetDownloadTimeoutSeconds = 45.0f;
inline constexpr int kMaxActiveBlitEffects = 96;
inline constexpr int kMaxRenderTextureSize = 4096;
inline constexpr float kMaxTrailDuration = 2.0f;
inline constexpr int kMaxTrailSamplingFrequency = 120;
inline constexpr int kMaxTrailGranularity = 240;
inline constexpr int kGameplayOverlaySortingOrder = 32767;
enum class MaterialPropertyKind {
  Unsupported,
  Texture,
  Color,
  Float,
  Int,
  Vector,
  Keyword,
};
enum class AnimatorPropertyKind {
  Unsupported,
  Bool,
  Float,
  Integer,
  Trigger,
};
using MaterialValue = std::variant<std::monostate, std::string, bool, float, int, PointDefinitionW>;
using AnimatorValue = std::variant<std::monostate, bool, float, int, PointDefinitionW>;
using SavedGlobalValue = std::variant<UnityEngine::Texture*, UnityEngine::Color, float, UnityEngine::Vector4>;
struct MaterialPropertyChange {
  std::variant<int, std::string> id;
  MaterialPropertyKind kind = MaterialPropertyKind::Unsupported;
  MaterialValue value;
};
struct AnimatorPropertyChange {

  int id = 0;
  std::string name;
  AnimatorPropertyKind kind = AnimatorPropertyKind::Unsupported;
  AnimatorValue value;
};
struct InstantiatePrefabData {
  std::string asset;
  std::optional<std::string> id;
  Tracks::TransformData transformData;
  std::vector<TrackW> tracks;
  UnityEngine::GameObject* instance = nullptr;
};
struct LivePrefab {
  UnityEngine::GameObject* gameObject = nullptr;
  std::vector<TrackW> tracks;
  std::vector<UnityEngine::Animator*> animators;
  std::vector<UnityEngine::ParticleSystem*> particleSystems;
  std::vector<UnityEngine::Video::VideoPlayer*> videoPlayers;
};

struct SyncedObject {
  UnityEngine::GameObject* root = nullptr;
  float startTime = 0.0f;
  std::vector<UnityEngine::Video::VideoPlayer*> videoPlayers;
  std::vector<UnityEngine::Animator*> animators;
  std::vector<UnityEngine::ParticleSystem*> particleSystems;
};
struct ActiveMaterialAnimation {
  UnityEngine::Material* material = nullptr;
  std::vector<MaterialPropertyChange> properties;
  float startTime = 0.0f;
  float duration = 0.0f;
  float endTime = 0.0f;
  Functions easing = Functions::EaseLinear;
};
struct ActiveGlobalAnimation {
  std::vector<MaterialPropertyChange> properties;
  float startTime = 0.0f;
  float duration = 0.0f;
  float endTime = 0.0f;
  Functions easing = Functions::EaseLinear;
};
struct ActiveAnimatorAnimation {
  std::string prefabId;
  std::vector<AnimatorPropertyChange> properties;
  float startTime = 0.0f;
  float duration = 0.0f;
  float endTime = 0.0f;
  Functions easing = Functions::EaseLinear;
};

enum class PostProcessingOrder {
  BeforeSkybox,
  AfterSkybox,
  BeforeOpaque,
  AfterOpaque,
  BeforeAlpha,
  AfterAlpha,
  BeforeMainEffect,
  AfterMainEffect,
};
inline constexpr int kMidRenderOrderCount = 6;
struct BlitMaterialData {
  UnityEngine::Material* material = nullptr;
  int priority = 0;
  std::string source;
  std::vector<std::string> targets;
  int pass = -1;
  std::optional<int> frame;
  std::string asset;
  float eventBeat = 0.0f;
};
struct ActiveBlitEffect {
  BlitMaterialData data;
  float expireTime = 0.0f;
};
struct DeclaredTextureData {
  std::string name;
  int propertyId = 0;
  float xRatio = 1.0f;
  float yRatio = 1.0f;
  std::optional<int> width;
  std::optional<int> height;
  std::optional<UnityEngine::RenderTextureFormat> format;
  std::optional<UnityEngine::FilterMode> filterMode;
  UnityEngine::RenderTexture* texture = nullptr;
  std::optional<RenderTexturePolicy::Descriptor> allocation;
};

struct CullingMaskData {
  std::vector<TrackW> tracks;
  bool whitelist = false;
};
struct CameraPropertyData {
  std::optional<UnityEngine::DepthTextureMode> depthTextureMode;
  std::optional<UnityEngine::CameraClearFlags> clearFlags;
  std::optional<UnityEngine::Color> backgroundColor;
  std::optional<CullingMaskData> culling;
  std::optional<bool> bloomPrePass;
  std::optional<bool> mainEffect;
};
struct SecondaryCameraData {
  std::string name;
  std::optional<std::string> textureName;
  std::optional<std::string> depthTextureName;
  std::optional<int> texturePropertyId;
  std::optional<int> depthTexturePropertyId;
  CameraPropertyData properties;
  UnityEngine::Camera* camera = nullptr;
  UnityEngine::RenderTexture* colorRT = nullptr;
  UnityEngine::RenderTexture* depthRT = nullptr;
};
enum class RenderSettingKind { Float, Color, Bool, Int, Material, Light };
struct RenderSettingValue {
  std::string name;
  RenderSettingKind kind = RenderSettingKind::Float;
  std::variant<std::monostate, float, UnityEngine::Color, int, bool, std::string, PointDefinitionW> value;
};
struct SavedRenderSetting {
  std::string name;
  RenderSettingKind kind;
  std::variant<float, UnityEngine::Color, int, bool, UnityEngine::Material*, UnityEngine::Light*> saved;
};
struct ActiveRenderSettingAnimation {
  std::vector<RenderSettingValue> settings;
  float startTime = 0.0f;
  float duration = 0.0f;
  float endTime = 0.0f;
  Functions easing = Functions::EaseLinear;
};
enum class AssignedPrefabKind { Object, AnyDirectionObject, Debris, Trail };

// Whether instantiating a replacement prefab can produce anything at all on
// this device.
//
// A note prefab whose shaders no GLES driver will run draws nothing, so the
// original note is kept visible and the spawned copy sits invisibly on top of
// it. Doing that once is a wasted Instantiate; doing it for every note in a
// song is thousands of them, plus a warning line each. Classifying the prefab
// asset once lets the useless ones be skipped outright.
enum class PrefabRenderability {
  // At least one renderer carries a shader this GPU can actually run.
  Renderable,
  // Nothing draws, but the prefab still emits light or sound, so it has to be
  // spawned anyway.
  SideEffectsOnly,
  // Nothing draws and nothing else happens: spawning it is pure cost.
  Inert,
};
struct AssignedPrefabInfo {
  std::string asset;
  std::vector<TrackW> tracks;
  std::string objectType;
  std::optional<int> saberType;
  AssignedPrefabKind kind = AssignedPrefabKind::Object;
  bool additive = false;
  std::optional<UnityEngine::Vector3> trailTopPos;
  std::optional<UnityEngine::Vector3> trailBottomPos;
  std::optional<float> trailDuration;
  std::optional<int> trailSamplingFrequency;
  std::optional<int> trailGranularity;
};
struct VisualReplacement {
  std::vector<UnityEngine::GameObject*> spawnedObjects;
  std::vector<UnityEngine::Renderer*> disabledRenderers;
  std::vector<UnityEngine::Renderer*> replacementRenderers;
  std::vector<FollowedSaberTrail*> followedTrails;
  GlobalNamespace::MaterialPropertyBlockController* materialPropertyBlockController = nullptr;
  ArrayW<UnityW<UnityEngine::Renderer>> originalMaterialBlockRenderers;
  bool hasOriginalMaterialBlockRenderers = false;
  // Note Draw Distance: the replacement renderers it turned off while too far.
  bool distanceHidden = false;
  std::vector<UnityEngine::Renderer*> distanceDisabled;
  UnityEngine::Color lastSaberColor;
  bool hasLastSaberColor = false;

  std::string appliedFingerprint;
  bool hideOriginal = false;
  // The map replaces the saber trail: other trails are kept hidden.
  bool hideTrails = false;
  // True when a replacement wears a stand-in shader and so gets its colour
  // mirrored under _BaseColor/_TintColor/_MainColor as well as _Color.
  bool tintAliases = false;
};
// A note, debris or saber replacement kept inactive for reuse, with its fresh state.
struct PooledReplacement {
  std::string key;
  bool inPool = false;
  UnityEngine::Vector3 localPosition;
  UnityEngine::Quaternion localRotation;
  UnityEngine::Vector3 localScale;
  std::vector<UnityEngine::Renderer*> renderers;
  std::vector<bool> rendererEnabled;
  std::vector<UnityEngine::Animator*> animators;
  std::vector<UnityEngine::ParticleSystem*> particleSystems;
};
struct ActiveSaberVisual {
  GlobalNamespace::SaberModelController* controller = nullptr;
  GlobalNamespace::Saber* saber = nullptr;
  UnityEngine::Transform* parent = nullptr;
};
// Legacy aliases for the Blit event. Older maps authored against earlier Vivify
// versions used these names before the community settled on "Blit"; PC Vivify no
// longer emits them but Quest map authors have shipped maps using them, so we keep
// accepting them for compatibility (ported from the rbatteries1-design/Lars27110 base).
inline constexpr std::string_view kPostProcessEvent = "PostProcess"sv;
inline constexpr std::string_view kPostProcessingEvent = "PostProcessing"sv;
inline constexpr std::string_view kScreenEffectEvent = "ScreenEffect"sv;
inline bool IsPostProcessingEvent(std::string_view type) {
  return type == kBlitEvent || type == kPostProcessEvent ||
         type == kPostProcessingEvent || type == kScreenEffectEvent;
}
inline bool IsVivifyEvent(std::string_view type) {
  static std::unordered_set<std::string_view> const kVivifyEvents = {
      kInstantiatePrefabEvent, kDestroyObjectEvent, kSetMaterialPropertyEvent,
      kSetAnimatorPropertyEvent, kSetGlobalPropertyEvent, kAssignObjectPrefabEvent,
      kBlitEvent, kPostProcessEvent, kPostProcessingEvent, kScreenEffectEvent,
      kCreateCameraEvent, kCreateScreenTextureEvent,
      kSetCameraPropertyEvent, kSetRenderingSettingsEvent,
  };
  return kVivifyEvents.count(type) > 0;
}
inline std::string NormalizeAssetKey(std::string_view input) {
  std::string key(input);
  for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return key;
}
inline std::string JoinPath(std::string_view left, std::string_view right) {
  std::string result(left);
  if (!result.empty() && result.back() != '/' && result.back() != '\\') {
    result.push_back('/');
  }
  result.append(right);
  return result;
}
inline std::optional<std::string_view> ReadStringView(rapidjson::Value const& object, std::string_view key) {
  auto member = object.FindMember(key.data());
  if (member == object.MemberEnd() || !member->value.IsString()) {
    return std::nullopt;
  }
  return member->value.GetString();
}
inline std::optional<float> ReadFloat(rapidjson::Value const& object, std::string_view key) {
  auto member = object.FindMember(key.data());
  if (member == object.MemberEnd()) {
    return std::nullopt;
  }
  if (member->value.IsNumber()) {
    return member->value.GetFloat();
  }
  if (member->value.IsBool()) {
    return member->value.GetBool() ? 1.0f : 0.0f;
  }
  return std::nullopt;
}
inline std::optional<int> ReadInt(rapidjson::Value const& object, std::string_view key) {
  auto member = object.FindMember(key.data());
  if (member == object.MemberEnd()) {
    return std::nullopt;
  }
  if (member->value.IsInt()) {
    return member->value.GetInt();
  }
  if (member->value.IsNumber()) {
    return static_cast<int>(member->value.GetFloat());
  }
  return std::nullopt;
}
inline std::optional<bool> ReadBool(rapidjson::Value const& object, std::string_view key) {
  auto member = object.FindMember(key.data());
  if (member == object.MemberEnd()) {
    return std::nullopt;
  }
  auto const& value = member->value;
  if (value.IsBool()) {
    return value.GetBool();
  }
  if (value.IsNumber()) {
    return value.GetFloat() != 0.0f;
  }
  if (value.IsString()) {
    return std::string_view(value.GetString()) == "true"sv;
  }
  return std::nullopt;
}
inline std::optional<UnityEngine::Vector3> ReadVector3(rapidjson::Value const& object, std::string_view key) {
  auto member = object.FindMember(key.data());
  if (member == object.MemberEnd() || !member->value.IsArray() || member->value.Size() < 3) {
    return std::nullopt;
  }
  auto arr = member->value.GetArray();
  if (!arr[0].IsNumber() || !arr[1].IsNumber() || !arr[2].IsNumber()) {
    return std::nullopt;
  }
  return UnityEngine::Vector3(arr[0].GetFloat(), arr[1].GetFloat(), arr[2].GetFloat());
}

inline std::optional<UnityEngine::Color> ReadColorArray(rapidjson::Value const& value) {
  if (!value.IsArray() || value.Size() < 3 || value.Size() > 4) {
    return std::nullopt;
  }
  auto arr = value.GetArray();
  for (auto const& entry : arr) {
    if (!entry.IsNumber()) return std::nullopt;
  }
  return UnityEngine::Color(arr[0].GetFloat(), arr[1].GetFloat(), arr[2].GetFloat(),
                            value.Size() > 3 ? arr[3].GetFloat() : 1.0f);
}
inline rapidjson::Value const* ReadValuePtr(rapidjson::Value const& object, std::string_view key) {
  auto member = object.FindMember(key.data());
  return member == object.MemberEnd() ? nullptr : &member->value;
}
enum class AssetValueState { Missing, Null, String };
struct AssetValue {
  AssetValueState state = AssetValueState::Missing;
  std::string value;
};
inline AssetValue ReadAssetValue(rapidjson::Value const& object, std::string_view key) {
  auto* value = ReadValuePtr(object, key);
  if (value == nullptr) {
    return {};
  }
  if (value->IsNull()) {
    return {.state = AssetValueState::Null};
  }
  if (value->IsString()) {
    return {.state = AssetValueState::String, .value = value->GetString()};
  }
  return {};
}
inline std::vector<std::string> ReadStringListOrSingle(rapidjson::Value const& object, std::string_view key) {
  std::vector<std::string> result;
  auto value = ReadValuePtr(object, key);
  if (value == nullptr) {
    return result;
  }
  if (value->IsString()) {
    result.emplace_back(value->GetString());
    return result;
  }
  if (!value->IsArray()) {
    return result;
  }
  result.reserve(value->Size());
  for (auto const& entry : value->GetArray()) {
    if (entry.IsString()) {
      result.emplace_back(entry.GetString());
    }
  }
  return result;
}
inline Functions ParseEasing(std::string_view easing) {
  static std::unordered_map<std::string_view, Functions> const kEasingMap = {
      {"easeStep"sv, Functions::EaseStep},
      {"easeInQuad"sv, Functions::EaseInQuad},
      {"easeOutQuad"sv, Functions::EaseOutQuad},
      {"easeInOutQuad"sv, Functions::EaseInOutQuad},
      {"easeInCubic"sv, Functions::EaseInCubic},
      {"easeOutCubic"sv, Functions::EaseOutCubic},
      {"easeInOutCubic"sv, Functions::EaseInOutCubic},
      {"easeInQuart"sv, Functions::EaseInQuart},
      {"easeOutQuart"sv, Functions::EaseOutQuart},
      {"easeInOutQuart"sv, Functions::EaseInOutQuart},
      {"easeInQuint"sv, Functions::EaseInQuint},
      {"easeOutQuint"sv, Functions::EaseOutQuint},
      {"easeInOutQuint"sv, Functions::EaseInOutQuint},
      {"easeInSine"sv, Functions::EaseInSine},
      {"easeOutSine"sv, Functions::EaseOutSine},
      {"easeInOutSine"sv, Functions::EaseInOutSine},
      {"easeInCirc"sv, Functions::EaseInCirc},
      {"easeOutCirc"sv, Functions::EaseOutCirc},
      {"easeInOutCirc"sv, Functions::EaseInOutCirc},
      {"easeInExpo"sv, Functions::EaseInExpo},
      {"easeOutExpo"sv, Functions::EaseOutExpo},
      {"easeInOutExpo"sv, Functions::EaseInOutExpo},
      {"easeInElastic"sv, Functions::EaseInElastic},
      {"easeOutElastic"sv, Functions::EaseOutElastic},
      {"easeInOutElastic"sv, Functions::EaseInOutElastic},
      {"easeInBack"sv, Functions::EaseInBack},
      {"easeOutBack"sv, Functions::EaseOutBack},
      {"easeInOutBack"sv, Functions::EaseInOutBack},
      {"easeInBounce"sv, Functions::EaseInBounce},
      {"easeOutBounce"sv, Functions::EaseOutBounce},
      {"easeInOutBounce"sv, Functions::EaseInOutBounce},
  };
  auto it = kEasingMap.find(easing);
  return it != kEasingMap.end() ? it->second : Functions::EaseLinear;
}
inline MaterialPropertyKind ParseMaterialPropertyKind(std::string_view kind) {
  static std::unordered_map<std::string_view, MaterialPropertyKind> const kMap = {
      {"Texture"sv, MaterialPropertyKind::Texture},
      {"Color"sv, MaterialPropertyKind::Color},
      {"Float"sv, MaterialPropertyKind::Float},
      {"Int"sv, MaterialPropertyKind::Int},
      {"Vector"sv, MaterialPropertyKind::Vector},
      {"Keyword"sv, MaterialPropertyKind::Keyword},
  };
  auto it = kMap.find(kind);
  return it != kMap.end() ? it->second : MaterialPropertyKind::Unsupported;
}
inline AnimatorPropertyKind ParseAnimatorPropertyKind(std::string_view kind) {
  static std::unordered_map<std::string_view, AnimatorPropertyKind> const kMap = {
      {"Bool"sv, AnimatorPropertyKind::Bool},
      {"Float"sv, AnimatorPropertyKind::Float},
      {"Integer"sv, AnimatorPropertyKind::Integer},
      {"Trigger"sv, AnimatorPropertyKind::Trigger},
  };
  auto it = kMap.find(kind);
  return it != kMap.end() ? it->second : AnimatorPropertyKind::Unsupported;
}
inline UnityEngine::Color VectorToColor(NEVector::Vector4 value) {
  return UnityEngine::Color(value.x, value.y, value.z, value.w);
}
inline UnityEngine::Vector4 ToUnityVector(NEVector::Vector4 value) {
  return UnityEngine::Vector4(value.x, value.y, value.z, value.w);
}
inline int ColorPropertyId() {
  static int id = UnityEngine::Shader::PropertyToID(u"_Color");
  return id;
}
// The colour names a replacement's shader may read its tint from, `_Color`
// first. Vivify on PC only ever writes `_Color` into a note's or saber's
// MaterialPropertyBlock, which is enough while the map's own shader runs. A
// stand-in shader for a converted bundle is chosen for carrying *a* colour --
// `_Color` or `_BaseColor` -- and one that reads `_BaseColor` never sees the
// note colour at all, so the note draws in whatever its material says, which
// for a note material is nearly always the default white. That is the
// "blocks are white" report on converted maps. Writing the same colour under
// every alias costs a few property writes per block and reaches whichever
// name the shader actually declares; a shader that declares none of them
// ignores the extra entries.
inline std::array<int, 4> const& TintColorPropertyIds() {
  static std::array<int, 4> const ids = {
      UnityEngine::Shader::PropertyToID(u"_Color"),
      UnityEngine::Shader::PropertyToID(u"_BaseColor"),
      UnityEngine::Shader::PropertyToID(u"_TintColor"),
      UnityEngine::Shader::PropertyToID(u"_MainColor"),
  };
  return ids;
}
// Brings an HDR colour back into displayable range without losing its hue.
//
// PC maps routinely author glow as an HDR colour -- (6, 0.8, 0.3) and the
// like -- and rely on bloom to turn the overflow into a halo. Quest renders
// LDR with no bloom, so every channel above 1 clamps: that example becomes
// (1, 0.8, 0.3), and anything brighter than about 3x on two channels comes out
// white. Scaling the colour so its brightest channel is exactly 1 keeps the
// hue the author picked, which is the part that survives the trip.
inline UnityEngine::Color NormalizeHdrColor(UnityEngine::Color color) {
  float const peak = std::max({color.r, color.g, color.b});
  if (!(peak > 1.0f) || !std::isfinite(peak)) return color;
  return UnityEngine::Color(color.r / peak, color.g / peak, color.b / peak, std::clamp(color.a, 0.0f, 1.0f));
}
inline void SetTintColors(UnityEngine::MaterialPropertyBlock* block, UnityEngine::Color color) {
  if (block == nullptr) return;
  for (int id : TintColorPropertyIds()) {
    block->SetColor(id, color);
  }
}
inline bool IsManagedAlive(UnityEngine::Object* object) {
  return object != nullptr && UnityEngine::Object::op_Implicit_bool(object);
}
inline bool NearlySameColor(UnityEngine::Color a, UnityEngine::Color b) {
  return std::fabs(a.r - b.r) < 0.001f &&
         std::fabs(a.g - b.g) < 0.001f &&
         std::fabs(a.b - b.b) < 0.001f &&
         std::fabs(a.a - b.a) < 0.001f;
}
inline std::string ToStdString(::StringW value) {
  return value ? il2cpp_utils::detail::to_string(value) : std::string("<null>");
}
inline std::string BoolText(bool value) {
  return value ? "true" : "false";
}
inline std::string ShaderNameForLog(UnityEngine::Shader* shader) {
  if (!IsManagedAlive(shader)) return "<null>";
  return MaterialSpecialization::Canonical(ToStdString(shader->get_name()));
}
inline bool IsInternalErrorShaderName(std::string_view shaderName) {
  return shaderName.find("Hidden/InternalErrorShader") != std::string_view::npos;
}
inline UnityEngine::Vector3 AddVectors(UnityEngine::Vector3 left, UnityEngine::Vector3 right) {
  return UnityEngine::Vector3(left.x + right.x, left.y + right.y, left.z + right.z);
}
inline void ClearRenderTexture(UnityEngine::RenderTexture* rt) {
  if (!IsManagedAlive(rt)) return;
  UnityEngine::RenderTexture* prevActive = UnityEngine::RenderTexture::get_active().unsafePtr();
  UnityEngine::RenderTexture::set_active(rt);
  UnityEngine::GL::Clear(true, true, UnityEngine::Color(0.0f, 0.0f, 0.0f, 0.0f));
  UnityEngine::RenderTexture::set_active(prevActive);
}
}
