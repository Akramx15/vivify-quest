#pragma once
#include "VivifyTypes.hpp"
#include "UnityEngine/Rendering/CommandBuffer.hpp"
#include "UnityEngine/Rendering/RenderTargetIdentifier.hpp"
#include "UnityEngine/Rendering/BuiltinRenderTextureType.hpp"

DECLARE_CLASS_CODEGEN_INTERFACES(Vivify, OffsetBladeMovementData, System::Object, GlobalNamespace::IBladeMovementData*) {
public:
  DECLARE_DEFAULT_CTOR();
  DECLARE_SIMPLE_DTOR();
  DECLARE_INSTANCE_METHOD(void, Init, GlobalNamespace::IBladeMovementData* followed, UnityEngine::Transform* parent,
                          UnityEngine::Vector3 topPos, UnityEngine::Vector3 bottomPos);
  DECLARE_OVERRIDE_METHOD_MATCH(float_t, get_bladeSpeed, &GlobalNamespace::IBladeMovementData::get_bladeSpeed);
  DECLARE_OVERRIDE_METHOD_MATCH(GlobalNamespace::BladeMovementDataElement, get_lastAddedData,
                                &GlobalNamespace::IBladeMovementData::get_lastAddedData);
  DECLARE_OVERRIDE_METHOD_MATCH(GlobalNamespace::BladeMovementDataElement, get_prevAddedData,
                                &GlobalNamespace::IBladeMovementData::get_prevAddedData);
public:
  // The game saber whose ReeSabers tricks the trail follows (0.17.0).
  void SetTrickSaber(GlobalNamespace::Saber* saber) { _trickSaber = saber; }
private:
  GlobalNamespace::IBladeMovementData* _followed = nullptr;
  GlobalNamespace::Saber* _trickSaber = nullptr;
  UnityEngine::Transform* _parent = nullptr;
  UnityEngine::Vector3 _topPos = UnityEngine::Vector3(0.0f, 0.0f, 1.0f);
  UnityEngine::Vector3 _bottomPos = UnityEngine::Vector3(0.0f, 0.0f, 0.0f);

  GlobalNamespace::BladeMovementDataElement Modify(GlobalNamespace::BladeMovementDataElement original);
};

DECLARE_CLASS_CODEGEN(Vivify, FollowedSaberTrail, GlobalNamespace::SaberTrail) {
public:
  DECLARE_DEFAULT_CTOR();
  DECLARE_SIMPLE_DTOR();
  DECLARE_INSTANCE_METHOD(void, Awake);
  DECLARE_INSTANCE_METHOD(void, SetColorSource, GlobalNamespace::Saber* saber,
                          GlobalNamespace::SaberModelController* controller);
  DECLARE_INSTANCE_METHOD(void, InitFollowed, GlobalNamespace::SaberTrail* followed, UnityEngine::Transform* parent,
                          UnityEngine::Material* material, UnityEngine::Vector3 topPos,
                          UnityEngine::Vector3 bottomPos, float_t duration, int32_t samplingFrequency,
                          int32_t granularity);
  DECLARE_INSTANCE_METHOD(void, Update);
  DECLARE_INSTANCE_METHOD(void, LateUpdate);
  DECLARE_INSTANCE_METHOD(void, Cleanup);

public:
  // Follows the saber's own movement instead of another trail: for a saber
  // whose model controller never ran the game's Init (Custom Models, through
  // Lapiz), so there is no trail on it to copy (0.14.27).
  void InitFromSaber(GlobalNamespace::Saber* saber, GlobalNamespace::SaberModelController* controller,
                     GlobalNamespace::SaberTrailRenderer* rendererPrefab, UnityEngine::Transform* parent,
                     UnityEngine::Material* material, UnityEngine::Color color, UnityEngine::Vector3 topPos,
                     UnityEngine::Vector3 bottomPos, float_t duration, int32_t samplingFrequency,
                     int32_t granularity);

private:
  void Setup(GlobalNamespace::IBladeMovementData* movementData, GlobalNamespace::SaberTrailRenderer* rendererPrefab,
             UnityEngine::Transform* rendererParent, UnityEngine::Transform* parent, UnityEngine::Material* material,
             UnityEngine::Vector3 topPos, UnityEngine::Vector3 bottomPos, float_t duration,
             int32_t samplingFrequency, int32_t granularity, float_t whiteSectionMaxDuration, UnityEngine::Color color);
  bool SourceAlive() const;
  UnityEngine::Color SourceColor();

  GlobalNamespace::SaberTrail* _followed = nullptr;
  GlobalNamespace::Saber* _saber = nullptr;
  GlobalNamespace::SaberModelController* _controller = nullptr;
  Vivify::OffsetBladeMovementData* _offsetMovementData = nullptr;
  UnityEngine::Color _lastAppliedColor;
  bool _hasLastAppliedColor = false;
  bool _reportedTurnedOff = false;  // something switched the trail's renderer off (logged once)
  bool _reportedMoved = false;      // its renderer object was off or under an object that is off (logged once)
  bool _reportedState = false;      // what the trail draws, logged once after it starts
  int _frames = 0;
  void KeepRendererDrawn(GlobalNamespace::SaberTrailRenderer* trailRenderer, UnityEngine::MeshRenderer* meshRenderer);
};

DECLARE_CLASS_CODEGEN(Vivify, RuntimeBehaviour, UnityEngine::MonoBehaviour) {
  DECLARE_DEFAULT_CTOR();
  DECLARE_SIMPLE_DTOR();
  DECLARE_INSTANCE_METHOD(void, Update);
#ifdef VIVIFY_GAME_1_45_3
  DECLARE_INSTANCE_METHOD(void, LateUpdate);
#endif
  DECLARE_INSTANCE_METHOD(void, OnDestroy);
};

DECLARE_CLASS_CODEGEN(Vivify, CullingCameraController, UnityEngine::MonoBehaviour) {
public:
  DECLARE_DEFAULT_CTOR();
  DECLARE_SIMPLE_DTOR();
  DECLARE_INSTANCE_METHOD(void, OnPreCull);
  DECLARE_INSTANCE_METHOD(void, OnPostRender);

public:

  void CullingPreCull();
  void CullingPostRender();

  void SetCullingData(bool whitelist, std::vector<TrackW> const& tracks) {
    _whitelist = whitelist;
    _tracks = tracks;
    _hasCullingData = true;
  }

  void ClearCullingData() {

    CullingPostRender();
    _whitelist = false;
    _tracks.clear();
    _hasCullingData = false;
  }

  bool HasCullingData() const { return _hasCullingData; }

private:
  UnityEngine::Camera* _camera = nullptr;
  std::optional<int> _cachedMask;
  bool _whitelist = false;
  std::vector<TrackW> _tracks;

  std::vector<std::pair<UnityEngine::GameObject*, int>> _cachedLayers;
  bool _hasCullingData = false;
  int _diagLogCount = 0;
};

DECLARE_CLASS_CODEGEN(Vivify, MultipassKeywordController, UnityEngine::MonoBehaviour) {
public:
  DECLARE_DEFAULT_CTOR();
  DECLARE_SIMPLE_DTOR();
  DECLARE_INSTANCE_METHOD(void, Awake);
  DECLARE_INSTANCE_METHOD(void, OnPreRender);
  DECLARE_INSTANCE_METHOD(void, OnDisable);

private:
  UnityEngine::Camera* _camera = nullptr;
};

DECLARE_CLASS_CODEGEN(Vivify, SecondaryCameraController, UnityEngine::MonoBehaviour) {
public:
  DECLARE_DEFAULT_CTOR();
  DECLARE_SIMPLE_DTOR();
  DECLARE_INSTANCE_METHOD(void, OnPreCull);
  DECLARE_INSTANCE_METHOD(void, OnPostRender);
  DECLARE_INSTANCE_METHOD(void, OnRenderImage, UnityEngine::RenderTexture* src, UnityEngine::RenderTexture* dest);
  DECLARE_INSTANCE_METHOD(void, OnDestroy);

public:
  UnityEngine::Camera* GetCamera();
  void ReleaseGlobalBindings();

  std::unordered_map<int, UnityEngine::RenderTexture*> colorTextures;
  std::optional<int> colorKey;

  // Per-eye scene depth, captured as RFloat to match what upstream Vivify's
  // DepthBlit material produces on PC. Map shaders (raymarchers especially)
  // sample this expecting a single float channel, not a depth-format texture.
  std::unordered_map<int, UnityEngine::RenderTexture*> depthTextures;
  std::optional<int> depthKey;

private:
  std::unordered_map<int, RenderTexturePolicy::Descriptor> _colorAllocations, _depthAllocations;
  UnityEngine::RenderTexture* EnsureEyeTexture(std::unordered_map<int, UnityEngine::RenderTexture*>& textures,
                                               int eye, UnityEngine::RenderTexture* src, bool depth);

  UnityEngine::Camera* _camera = nullptr;
};

// On a map prefab's camera that renders into a texture (0.15.3): its render
// uses the single-view twins of the map's converted shaders.
DECLARE_CLASS_CODEGEN(Vivify, SingleViewCameraShaders, UnityEngine::MonoBehaviour) {
  DECLARE_DEFAULT_CTOR();
  DECLARE_SIMPLE_DTOR();
  DECLARE_INSTANCE_METHOD(void, OnPreCull);
  DECLARE_INSTANCE_METHOD(void, OnPreRender);
  DECLARE_INSTANCE_METHOD(void, OnPostRender);
  DECLARE_INSTANCE_METHOD(void, OnDisable);
private:
  bool _separateEyeScope = false;
  bool _legacyScope = false;
};

DECLARE_CLASS_CODEGEN(Vivify, SeparateEyeCapture, UnityEngine::MonoBehaviour) {
  DECLARE_DEFAULT_CTOR();
  DECLARE_SIMPLE_DTOR();
  DECLARE_INSTANCE_METHOD(void, OnRenderImage, UnityEngine::RenderTexture* src, UnityEngine::RenderTexture* dest);
};

DECLARE_CLASS_CODEGEN(Vivify, CameraApplier, UnityEngine::MonoBehaviour) {
  DECLARE_DEFAULT_CTOR();
  DECLARE_SIMPLE_DTOR();
  DECLARE_INSTANCE_METHOD(void, OnPreCull);
  DECLARE_INSTANCE_METHOD(void, OnPreRender);
  DECLARE_INSTANCE_METHOD(void, OnPostRender);
  DECLARE_INSTANCE_METHOD(void, OnDisable);
  DECLARE_INSTANCE_METHOD(void, OnRenderImage, UnityEngine::RenderTexture* src, UnityEngine::RenderTexture* dest);
public:
  void RenderEffects(UnityEngine::RenderTexture* src, UnityEngine::RenderTexture* dest);
  std::string cameraName = "_Main";
  bool hasMainEffect = false;
  GlobalNamespace::MainEffectController* mainEffectController = nullptr;
};

namespace Vivify {

GlobalNamespace::BloomPrePass* SyncCameraBloom(UnityEngine::Camera* source, UnityEngine::Camera* target,
                                             GlobalNamespace::BloomPrePass* previous = nullptr,
                                             bool inheritEnabled = true);

void SetMultipassShaderState(bool enabled,
                             UnityEngine::XR::XRSettings_StereoRenderingMode stereoMode =
                                 UnityEngine::XR::XRSettings_StereoRenderingMode::MultiPass,
                             int eye = 0);
void SetMultipassShaderStateForCamera(UnityEngine::Camera* camera);
}
