#include "VivifyRuntimeInternal.hpp"
#include "VivifyMirrorProbe.hpp"
#include "VivifySeparateEye.hpp"
#include "VivifyComponents.hpp"
#include "VivifyAudioLink.hpp"
#include "VivifyRenderTextureDescriptor.hpp"
#include "VivifyTextureBindings.hpp"
#include "UnityEngine/Renderer.hpp"
#include "UnityEngine/Matrix4x4.hpp"
#include "UnityEngine/Camera.hpp"
#include "UnityEngine/Mesh.hpp"
#include "UnityEngine/MeshRenderer.hpp"
#include "UnityEngine/Material.hpp"
#include "UnityEngine/Shader.hpp"
// Defines SaberMovementData's interface conversion that InitFromSaber calls;
// Saber.hpp only declares it, which compiles and then fails to link.
#include "GlobalNamespace/SaberMovementData.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#ifdef VIVIFY_GAME_1_45_3
#include "GlobalNamespace/TimeHelper.hpp"
#include "GlobalNamespace/DeterminismConfig.hpp"
#include "Zenject/DiContainer.hpp"
#include "UnityEngine/Resources.hpp"
#endif

DEFINE_TYPE(Vivify, OffsetBladeMovementData);
DEFINE_TYPE(Vivify, FollowedSaberTrail);
DEFINE_TYPE(Vivify, RuntimeBehaviour);
DEFINE_TYPE(Vivify, MultipassKeywordController);
DEFINE_TYPE(Vivify, CameraApplier);
DEFINE_TYPE(Vivify, SeparateEyeCapture);
DEFINE_TYPE(Vivify, SingleViewCameraShaders);
DEFINE_TYPE(Vivify, CullingCameraController);
DEFINE_TYPE(Vivify, SecondaryCameraController);

namespace Vivify {

GlobalNamespace::BloomPrePass* SyncCameraBloom(UnityEngine::Camera* sourceCamera, UnityEngine::Camera* target,
                                             GlobalNamespace::BloomPrePass* previous, bool inheritEnabled) {
  if (!IsManagedAlive(sourceCamera) || !IsManagedAlive(target)) return previous;
  auto* source = sourceCamera->GetComponent<GlobalNamespace::BloomPrePass*>();
  auto* copy = IsManagedAlive(previous) ? previous : target->GetComponent<GlobalNamespace::BloomPrePass*>();
  if (!IsManagedAlive(source)) {
    if (IsManagedAlive(copy)) copy->set_enabled(false);
    return copy;
  }
  bool const enabled = inheritEnabled ? source->get_enabled() : (!IsManagedAlive(copy) || copy->get_enabled());
  bool const changed = IsManagedAlive(copy) &&
      (copy->____bloomPrepassRenderer != source->____bloomPrepassRenderer ||
       copy->____bloomPrePassEffectContainer != source->____bloomPrePassEffectContainer ||
       copy->____bloomPrePassRenderData != source->____bloomPrePassRenderData);
  if (changed) { copy->set_enabled(false); UnityEngine::Object::Destroy(copy); copy = nullptr; }
  if (!IsManagedAlive(copy)) {
    // The same serialized fields PC Vivify copies onto LateBloomPrePass.
    // Quest 1.40.8 initializes in LazyInit, so supplying them before its
    // first OnPreRender preserves a private _renderData and render texture.
    copy = target->get_gameObject()->AddComponent<GlobalNamespace::BloomPrePass*>();
    copy->set_enabled(false);
    copy->____bloomPrepassRenderer = source->____bloomPrepassRenderer;
    copy->____bloomPrePassEffectContainer = source->____bloomPrePassEffectContainer;
    copy->____bloomPrePassRenderData = source->____bloomPrePassRenderData;
  }
  copy->____mode = source->____mode;
  copy->set_enabled(enabled);
  return copy;
}

namespace {
inline int StereoActiveEyePropertyId() {

  static int id = UnityEngine::Shader::PropertyToID(u"_StereoActiveEye");
  return id;
}

// The game's SaberTrail.LateUpdate adds one trail sample for every
// 1/samplingFrequency s between _lastTrailElementTime and the newest saber
// data in one frame. If a bogus timestamp creates a huge gap (e.g. millions of
// seconds), LateUpdate spins for seconds inside TrailElementCollection. The
// trail only keeps CeilToInt(duration * frequency) + 3 samples, so starting
// the loop at most that many samples back draws the same trail without the
// stall (YukonGMD e0c2bf32a).
void LimitSaberTrailSampleGap(GlobalNamespace::SaberTrail* trail, GlobalNamespace::SaberTrail* followed) {
  if (trail == nullptr || trail->____framesPassed <= 4 || trail->____movementData == nullptr) return;
  int const frequency = trail->____samplingFrequency;
  if (frequency <= 0) return;
  auto const last = trail->____movementData->get_lastAddedData();
  float const behind = last.time - trail->____lastTrailElementTime;
  int const capacity =
      static_cast<int>(std::ceil(std::max(trail->____trailDuration, 0.0f) * static_cast<float>(frequency))) + 3;
  float const allowed = static_cast<float>(capacity + 2) / static_cast<float>(frequency);
  if (!std::isfinite(behind) || behind <= allowed) return;
  float const was = trail->____lastTrailElementTime;
  trail->____lastTrailElementTime = last.time - static_cast<float>(capacity) / static_cast<float>(frequency);
  static int logged = 0;
  if (behind > 10.0f && logged < 5) {
    logged++;
    float followedLast = std::numeric_limits<float>::quiet_NaN();
    float followedTime = std::numeric_limits<float>::quiet_NaN();
    if (IsManagedAlive(followed)) {
      followedLast = followed->____lastTrailElementTime;
      if (followed->____movementData != nullptr) followedTime = followed->____movementData->get_lastAddedData().time;
    }
    PaperLogger.warn("Vivify saber trail: would have added {:.0f} samples in one frame (newest data {:.3f} s, "
                     "last sample {:.3f} s, {} per s, {} frames in); started {} samples back instead "
                     "(followed last {:.3f} s, newest {:.3f} s)",
                     static_cast<double>(behind) * frequency, last.time, was, frequency, trail->____framesPassed,
                     capacity, followedLast, followedTime);
  }
}
}

void SetMultipassShaderState(bool enabled, UnityEngine::XR::XRSettings_StereoRenderingMode stereoMode, int eye) {
  static int lastEye = -2;
  if (lastEye == eye) return;
  lastEye = eye;

  (void)enabled;
  (void)stereoMode;
  UnityEngine::Shader::SetGlobalInt(StereoActiveEyePropertyId(), eye);
}

void SetMultipassShaderStateForCamera(UnityEngine::Camera* camera) {
  bool const hasCamera = IsManagedAlive(camera);
  auto const stereoMode = UnityEngine::XR::XRSettings::get_stereoRenderingMode();
  bool const isStereoCamera = hasCamera && UnityEngine::XR::XRSettings::get_enabled() &&
                              camera->get_stereoTargetEye().value__ != UnityEngine::StereoTargetEyeMask::None.value__;
  int const activeEye = hasCamera ? camera->get_stereoActiveEye().value__ : 0;
  SetMultipassShaderState(isStereoCamera, stereoMode, activeEye);
}

void OffsetBladeMovementData::Init(GlobalNamespace::IBladeMovementData* followed, UnityEngine::Transform* parent,
                                   UnityEngine::Vector3 topPos, UnityEngine::Vector3 bottomPos) {
  _followed = followed;
  _parent = parent;
  _topPos = topPos;
  _bottomPos = bottomPos;
}

float_t OffsetBladeMovementData::get_bladeSpeed() {
  return 0.0f;
}

GlobalNamespace::BladeMovementDataElement OffsetBladeMovementData::get_lastAddedData() {
  if (_followed == nullptr) return {};
  return Modify(_followed->get_lastAddedData());
}

GlobalNamespace::BladeMovementDataElement OffsetBladeMovementData::get_prevAddedData() {
  if (_followed == nullptr) return {};
  return Modify(_followed->get_prevAddedData());
}

GlobalNamespace::BladeMovementDataElement OffsetBladeMovementData::Modify(GlobalNamespace::BladeMovementDataElement original) {
  if (!IsManagedAlive(_parent)) return original;
  UnityEngine::Vector3 top = AddVectors(original.bottomPos, _parent->TransformVector(_topPos));
  UnityEngine::Vector3 bottom = AddVectors(original.bottomPos, _parent->TransformVector(_bottomPos));
  UnityEngine::Vector3 normal = original.segmentNormal;
  // A ReeSabers trick turns the map's saber away from the game's (0.17.0):
  // the trail goes with it, or it stayed where the saber would have been.
  UnityEngine::Vector3 restWorld, reePosition;
  UnityEngine::Quaternion trick;
  if (IsManagedAlive(_trickSaber) && Runtime::Instance().ReeTrickPose(_trickSaber, restWorld, reePosition, trick)) {
    top = UnityEngine::Vector3::op_Addition(reePosition,
                                           UnityEngine::Quaternion::op_Multiply(trick, UnityEngine::Vector3::op_Subtraction(top, restWorld)));
    bottom = UnityEngine::Vector3::op_Addition(
        reePosition, UnityEngine::Quaternion::op_Multiply(trick, UnityEngine::Vector3::op_Subtraction(bottom, restWorld)));
    normal = UnityEngine::Quaternion::op_Multiply(trick, normal);
  }
  return GlobalNamespace::BladeMovementDataElement(original.time, original.segmentAngle, top, bottom, normal);
}

void FollowedSaberTrail::Awake() {}

#ifdef VIVIFY_GAME_1_45_3
namespace {
void CopySaberTrailDependencies(GlobalNamespace::SaberTrail* dest,
                                GlobalNamespace::SaberTrail* source,
                                GlobalNamespace::SaberTrailRenderer* rendererPrefab) {
  if (dest == nullptr) return;
  dest->____trailRendererPrefab = rendererPrefab;
  if (IsManagedAlive(source)) {
    if (IsManagedAlive(source->____timeHelper.unsafePtr())) dest->____timeHelper = source->____timeHelper;
    if (source->____container != nullptr) dest->____container = source->____container;
    if (source->____determinismConfig != nullptr) dest->____determinismConfig = source->____determinismConfig;
  }
  if (!IsManagedAlive(dest->____timeHelper.unsafePtr())) {
    auto trails = UnityEngine::Resources::FindObjectsOfTypeAll<GlobalNamespace::SaberTrail*>();
    for (int i = 0; i < trails.size(); ++i) {
      auto* candidate = trails[i];
      if (candidate == nullptr || candidate == dest) continue;
      if (il2cpp_utils::try_cast<FollowedSaberTrail>(candidate).has_value()) continue;
      if (IsManagedAlive(candidate->____timeHelper.unsafePtr())) {
        dest->____timeHelper = candidate->____timeHelper;
        if (dest->____container == nullptr && candidate->____container != nullptr) dest->____container = candidate->____container;
        if (dest->____determinismConfig == nullptr && candidate->____determinismConfig != nullptr) dest->____determinismConfig = candidate->____determinismConfig;
        break;
      }
    }
  }
  if (!IsManagedAlive(dest->____timeHelper.unsafePtr())) {
    auto helpers = UnityEngine::Resources::FindObjectsOfTypeAll<GlobalNamespace::TimeHelper*>();
    if (helpers.size() > 0 && IsManagedAlive(helpers[0])) dest->____timeHelper = helpers[0];
  }
}
}  // namespace
#endif

void FollowedSaberTrail::InitFollowed(GlobalNamespace::SaberTrail* followed, UnityEngine::Transform* parent,
                                      UnityEngine::Material* material, UnityEngine::Vector3 topPos,
                                      UnityEngine::Vector3 bottomPos, float_t duration,
                                      int32_t samplingFrequency, int32_t granularity) {
  if (!IsManagedAlive(followed) || !IsManagedAlive(parent) || !IsManagedAlive(material)) return;
  auto* followedRenderer = followed->____trailRenderer.unsafePtr();
  auto* rendererPrefab = followed->____trailRendererPrefab.unsafePtr();
  if (!IsManagedAlive(followedRenderer) || !IsManagedAlive(rendererPrefab)) return;

  _followed = followed;
  _saber = nullptr;
  _controller = nullptr;
#ifdef VIVIFY_GAME_1_45_3
  CopySaberTrailDependencies(this, followed, rendererPrefab);
#endif
  auto sourceParent = followedRenderer->get_transform()->get_parent();
  Setup(followed->____movementData, rendererPrefab, sourceParent.unsafePtr(), parent, material, topPos, bottomPos,
        duration, samplingFrequency, granularity, followed->____whiteSectionMaxDuration, followed->____color);
}

void FollowedSaberTrail::InitFromSaber(GlobalNamespace::Saber* saber, GlobalNamespace::SaberModelController* controller,
                                       GlobalNamespace::SaberTrailRenderer* rendererPrefab,
                                       UnityEngine::Transform* parent, UnityEngine::Material* material,
                                       UnityEngine::Color color, UnityEngine::Vector3 topPos,
                                       UnityEngine::Vector3 bottomPos, float_t duration,
                                       int32_t samplingFrequency, int32_t granularity) {
  if (!IsManagedAlive(saber) || !IsManagedAlive(parent) || !IsManagedAlive(material) ||
      !IsManagedAlive(rendererPrefab)) {
    return;
  }
  // The same data the game hands its own trail in SaberModelController.Init.
  auto* movementData = saber->get_movementDataForVisualEffects();
  if (movementData == nullptr) return;

  _followed = nullptr;
  _saber = saber;
  _controller = controller;
  // 0.03 is the white section the game's saber prefab serialises.
  if (_offsetMovementData == nullptr) _offsetMovementData = OffsetBladeMovementData::New_ctor();
  _offsetMovementData->SetTrickSaber(saber);
#ifdef VIVIFY_GAME_1_45_3
  auto* sourceTrail = IsManagedAlive(controller) ? controller->____saberTrail.unsafePtr() : nullptr;
  CopySaberTrailDependencies(this, sourceTrail, rendererPrefab);
#endif
  Setup(movementData->i___GlobalNamespace__IBladeMovementData(), rendererPrefab, nullptr, parent, material, topPos,
        bottomPos, duration, samplingFrequency, granularity, 0.03f, color);
}

void FollowedSaberTrail::Setup(GlobalNamespace::IBladeMovementData* movementData,
                               GlobalNamespace::SaberTrailRenderer* rendererPrefab,
                               UnityEngine::Transform* rendererParent, UnityEngine::Transform* parent,
                               UnityEngine::Material* material, UnityEngine::Vector3 topPos,
                               UnityEngine::Vector3 bottomPos, float_t duration, int32_t samplingFrequency,
                               int32_t granularity, float_t whiteSectionMaxDuration, UnityEngine::Color color) {
  if (_offsetMovementData == nullptr) {
    _offsetMovementData = OffsetBladeMovementData::New_ctor();
  }
  _offsetMovementData->Init(movementData, parent, topPos, bottomPos);

  ____trailDuration = duration;
  ____samplingFrequency = samplingFrequency;
  ____granularity = granularity;
  ____whiteSectionMaxDuration = whiteSectionMaxDuration;
  ____movementData = reinterpret_cast<GlobalNamespace::IBladeMovementData*>(_offsetMovementData);
  ____color = color;

  auto* trailRenderer = ____trailRenderer.unsafePtr();
  if (!IsManagedAlive(trailRenderer)) {
    trailRenderer = UnityEngine::Object::Instantiate<GlobalNamespace::SaberTrailRenderer*>(
        rendererPrefab, UnityEngine::Vector3(0.0f, 0.0f, 0.0f), UnityEngine::Quaternion::get_identity());
    ____trailRenderer = trailRenderer;
    if (!IsManagedAlive(trailRenderer)) return;
    // At the scene's root, as the game makes its own (0.17.0): the trail's
    // mesh is in world space, so under a parent that moves it was drawn
    // away from the saber, and under one ReeSabers switched off, not at all.
    (void)rendererParent;
  }

  if (trailRenderer->____meshRenderer) {
    trailRenderer->____meshRenderer->set_material(material);
  }
  // The renderer is copied from whatever trail renderer the game has loaded
  // when the saber has no trail of its own. With ReeSabers that is a vanilla
  // trail ReeSabers switched off (object, renderer or layer), and the map's
  // copy came out switched off as well: no map trail with ReeSabers (0.17.0).
  // It is switched on, on the saber's layer.
  if (auto rendererObject = trailRenderer->get_gameObject(); IsManagedAlive(rendererObject.unsafePtr())) {
    rendererObject->SetActive(true);
    if (IsManagedAlive(parent)) rendererObject->set_layer(parent->get_gameObject()->get_layer());
  }
  if (auto* meshRenderer = trailRenderer->____meshRenderer.unsafePtr(); IsManagedAlive(meshRenderer))
    meshRenderer->set_enabled(true);

  try {
    Init();
    Update();
  } catch (std::exception const& ex) {
    PaperLogger.error("Vivify FollowedSaberTrail::Setup failed: {}", ex.what());
    Cleanup();
    return;
  } catch (...) {
    PaperLogger.error("Vivify FollowedSaberTrail::Setup failed");
    Cleanup();
    return;
  }
  auto gameObject = get_gameObject();
  if (IsManagedAlive(gameObject.unsafePtr())) {
    gameObject->SetActive(true);
  }
}

bool FollowedSaberTrail::SourceAlive() const {
  return _followed != nullptr ? IsManagedAlive(_followed) : IsManagedAlive(_saber);
}

UnityEngine::Color FollowedSaberTrail::SourceColor() {
  // The saber's colour from the game's colour manager first (0.15.9). The
  // game trail's own colour is not reliable: a custom saber mod hides that
  // trail by making its colour transparent, and the map's trail, copying it,
  // went invisible too.
  if (IsManagedAlive(_controller) && _controller->____colorManager != nullptr && IsManagedAlive(_saber)) {
    return _controller->____colorManager->ColorForSaberType(_saber->get_saberType());
  }
  if (_followed != nullptr && _followed->____color.a > 0.01f) return _followed->____color;
  return ____color;
}

void FollowedSaberTrail::SetColorSource(GlobalNamespace::Saber* saber,
                                        GlobalNamespace::SaberModelController* controller) {
  _saber = saber;
  if (_offsetMovementData != nullptr) _offsetMovementData->SetTrickSaber(saber);
  _controller = controller;
  _hasLastAppliedColor = false;
}

void FollowedSaberTrail::Update() {
  if (!SourceAlive()) return;
  auto* trailRenderer = ____trailRenderer.unsafePtr();
  if (!IsManagedAlive(trailRenderer) || !trailRenderer->____meshRenderer) return;
  ____color = SourceColor();
  if (_hasLastAppliedColor && NearlySameColor(____color, _lastAppliedColor)) return;

  auto* block = UnityEngine::MaterialPropertyBlock::New_ctor();
  if (block == nullptr) return;
  block->SetColor(ColorPropertyId(), ____color);
  trailRenderer->____meshRenderer->SetPropertyBlock(block);
  _lastAppliedColor = ____color;
  _hasLastAppliedColor = true;
}

void FollowedSaberTrail::LateUpdate() {
  auto* trailRenderer = ____trailRenderer.unsafePtr();
  auto* meshRenderer = IsManagedAlive(trailRenderer) ? trailRenderer->____meshRenderer.unsafePtr() : nullptr;
  bool missingDeps = false;
#ifdef VIVIFY_GAME_1_45_3
  missingDeps = !IsManagedAlive(____timeHelper.unsafePtr());
#endif
  if (!SourceAlive() || ____movementData == nullptr || !IsManagedAlive(meshRenderer) || !____inited || missingDeps) {
    Cleanup();
    auto gameObject = get_gameObject();
    if (IsManagedAlive(gameObject.unsafePtr())) {
      gameObject->SetActive(false);
    }
    return;
  }
  _frames++;
  KeepRendererDrawn(trailRenderer, meshRenderer);
  try {
    LimitSaberTrailSampleGap(this, _followed);
    static_cast<GlobalNamespace::SaberTrail*>(this)->LateUpdate();
  } catch (std::exception const& ex) {
    static bool reported = false;
    if (!reported) { reported = true; PaperLogger.error("Vivify FollowedSaberTrail::LateUpdate threw: {}", ex.what()); }
    Cleanup();
    auto gameObject = get_gameObject();
    if (IsManagedAlive(gameObject.unsafePtr())) gameObject->SetActive(false);
    return;
  } catch (...) {
    static bool reported = false;
    if (!reported) { reported = true; PaperLogger.error("Vivify FollowedSaberTrail::LateUpdate threw"); }
    Cleanup();
    auto gameObject = get_gameObject();
    if (IsManagedAlive(gameObject.unsafePtr())) gameObject->SetActive(false);
    return;
  }
  if (!_reportedState && _frames >= 120) {
    _reportedState = true;
    auto* mesh = trailRenderer->____mesh.unsafePtr();
    auto* camera = UnityEngine::Camera::get_main().unsafePtr();
    int const layer = trailRenderer->get_gameObject()->get_layer();
    PaperLogger.info("Vivify saber trail: drawing ({} vertices, layer {}{}, {}, shader '{}')",
                     IsManagedAlive(mesh) ? mesh->get_vertexCount() : -1, layer,
                     IsManagedAlive(camera) && (camera->get_cullingMask() & (1 << layer)) == 0 ? " the camera skips" : "",
                     ____inited ? "started" : "not started",
                     IsManagedAlive(meshRenderer->get_sharedMaterial().unsafePtr())
                         ? ToStdString(meshRenderer->get_sharedMaterial()->get_shader()->get_name())
                         : std::string("none"));
  }
}

// Another saber mod hides every trail renderer it finds (ReeSabers): the
// map's is put back on each frame, before the cameras draw (0.17.0), with its
// object, at the root of the scene, where the camera draws it (0.17.0).
void FollowedSaberTrail::KeepRendererDrawn(GlobalNamespace::SaberTrailRenderer* trailRenderer,
                                           UnityEngine::MeshRenderer* meshRenderer) {
  if (!meshRenderer->get_enabled()) {
    meshRenderer->set_enabled(true);
    if (!_reportedTurnedOff) {
      _reportedTurnedOff = true;
      PaperLogger.info("Vivify saber trail: something switched the map's trail renderer off; it is kept on");
    }
  }
  if (_frames % 10 != 0) return;
  auto rendererObject = trailRenderer->get_gameObject();
  auto* transform = trailRenderer->get_transform().unsafePtr();
  if (!IsManagedAlive(rendererObject.unsafePtr()) || !IsManagedAlive(transform)) return;
  bool moved = false;
  if (!rendererObject->get_activeSelf()) {
    rendererObject->SetActive(true);
    moved = true;
  }
  if (transform->get_parent() != nullptr) {
    transform->SetParent(nullptr, false);
    moved = true;
  }
  if (!rendererObject->get_activeInHierarchy()) moved = true;
  transform->SetPositionAndRotation(UnityEngine::Vector3(0.0f, 0.0f, 0.0f), UnityEngine::Quaternion::get_identity());
  transform->set_localScale(UnityEngine::Vector3(1.0f, 1.0f, 1.0f));
  // On a layer the player's camera draws: the saber's own layer may be one
  // that camera leaves out.
  if (auto* camera = UnityEngine::Camera::get_main().unsafePtr(); IsManagedAlive(camera)) {
    int const mask = camera->get_cullingMask();
    if ((mask & (1 << rendererObject->get_layer())) == 0 && (mask & 1) != 0) {
      rendererObject->set_layer(0);
      moved = true;
    }
  }
  if (moved && !_reportedMoved) {
    _reportedMoved = true;
    PaperLogger.info("Vivify saber trail: the map's trail renderer was off, under another object or on a layer "
                     "the camera skips; it is put back");
  }
}

void FollowedSaberTrail::Cleanup() {
  auto* trailRenderer = ____trailRenderer.unsafePtr();
  if (IsManagedAlive(trailRenderer)) {
    UnityEngine::Object::Destroy(trailRenderer->get_gameObject());
  }
  ____trailRenderer = nullptr;
  _followed = nullptr;
  _saber = nullptr;
  _controller = nullptr;
  _hasLastAppliedColor = false;
}

namespace {

constexpr int kCullingLayer = 22;

bool HasOwnedCullingScope(UnityEngine::MonoBehaviour* self) {
  auto go = self->get_gameObject();
  if (!IsManagedAlive(go.unsafePtr())) return false;
  return go->GetComponent<SecondaryCameraController*>() != nullptr ||
         go->GetComponent<SingleViewCameraShaders*>() != nullptr;
}
}

void CullingCameraController::OnPreCull() {
  if (HasOwnedCullingScope(this)) return;
  CullingPreCull();
}

void CullingCameraController::OnPostRender() {
  if (HasOwnedCullingScope(this)) return;
  CullingPostRender();
}

void CullingCameraController::CullingPreCull() {
  if (_camera == nullptr) _camera = GetComponent<UnityEngine::Camera*>();
  if (!IsManagedAlive(_camera)) return;
  if (!_hasCullingData) return;

  CullingPostRender();

  if (_whitelist) {
    _cachedMask = _camera->get_cullingMask();
    _camera->set_cullingMask(1 << kCullingLayer);
  }

  std::unordered_set<UnityEngine::GameObject*> seen;
  int trackedGameObjects = 0;
  for (auto const& track : _tracks) {
    if (!track) continue;
    for (auto* go : track.GetGameObjects()) {
      if (!IsManagedAlive(go)) continue;
      trackedGameObjects++;
      auto renderers = go->GetComponentsInChildren<UnityEngine::Renderer*>(true);
      if (!renderers) continue;
      for (auto* renderer : renderers) {
        if (!IsManagedAlive(renderer)) continue;
        auto renderGo = renderer->get_gameObject();
        auto* renderGoPtr = renderGo.unsafePtr();
        if (!IsManagedAlive(renderGoPtr)) continue;
        if (!seen.emplace(renderGoPtr).second) continue;
        _cachedLayers.emplace_back(renderGoPtr, renderGoPtr->get_layer());
        renderGoPtr->set_layer(kCullingLayer);
      }
    }
  }

  if (_diagLogCount < 3 && GetVivifyDebugLogging()) {
    _diagLogCount++;
    auto go = get_gameObject();
    PaperLogger.info("Vivify culling pass on '{}': whitelist={} tracks={} trackedGOs={} movedGOs={} camMask=0x{:08x}",
                     IsManagedAlive(go.unsafePtr()) ? ToStdString(go->get_name()) : std::string("?"),
                     BoolText(_whitelist), _tracks.size(), trackedGameObjects, _cachedLayers.size(),
                     static_cast<uint32_t>(_camera->get_cullingMask()));
  }
}

void CullingCameraController::CullingPostRender() {
  if (_camera != nullptr && UnityEngine::Object::op_Implicit_bool(_camera) && _cachedMask.has_value()) {
    _camera->set_cullingMask(_cachedMask.value());
    _cachedMask.reset();
  }
  for (auto const& [go, layer] : _cachedLayers) {
    if (IsManagedAlive(go)) {
      go->set_layer(layer);
    }
  }
  _cachedLayers.clear();
}

void SecondaryCameraController::OnPreCull() {
  auto* camera = GetCamera();
  if (!IsManagedAlive(camera)) return;
  UnityW<UnityEngine::Camera> mainCam(VivifyMainCamera());
  auto* other = mainCam.unsafePtr();
  if (IsManagedAlive(other) && other != camera) {
    SyncCameraBloom(other, camera, nullptr, false);

    // Match PC RefreshCamera: aspect, eye target, depth or culling distances
    // can change without changing the mask/FOV/clips. Refresh every copied
    // property so secondary color/depth captures never keep that stale state.
    camera->set_stereoTargetEye(other->get_stereoTargetEye());
    camera->set_fieldOfView(other->get_fieldOfView());
    camera->set_aspect(other->get_aspect());
    camera->set_depth(other->get_depth() - 1.0f);
    camera->set_nearClipPlane(other->get_nearClipPlane());
    camera->set_farClipPlane(other->get_farClipPlane());
    camera->set_layerCullDistances(other->get_layerCullDistances());
    camera->set_targetTexture(nullptr);
    camera->set_cullingMask(other->get_cullingMask());
    auto transform = get_transform();
    if (IsManagedAlive(transform.unsafePtr())) {
      transform->set_localPosition(UnityEngine::Vector3::get_zero());
      transform->set_localRotation(UnityEngine::Quaternion::get_identity());
    }
    // Both eyes' views for a headset camera (0.15.16): its mono projection is
    // narrower than either eye at the outer edge, and objects there were
    // culled from what this camera captures.
    auto const culling = other->get_stereoEnabled()
        ? BothEyesCulling(other->GetStereoProjectionMatrix(UnityEngine::Camera_StereoscopicEye(0)),
                          other->GetStereoProjectionMatrix(UnityEngine::Camera_StereoscopicEye(1)))
        : other->get_projectionMatrix();
    camera->set_cullingMatrix(UnityEngine::Matrix4x4::op_Multiply(culling, other->get_worldToCameraMatrix()));
    camera->set_projectionMatrix(other->get_projectionMatrix());
    camera->set_nonJitteredProjectionMatrix(other->get_nonJitteredProjectionMatrix());
    camera->set_worldToCameraMatrix(other->get_worldToCameraMatrix());
  }

  auto* culling = GetComponent<CullingCameraController*>();
  if (IsManagedAlive(culling)) {
    culling->CullingPreCull();
  }
}

void SecondaryCameraController::OnPostRender() {
  auto* culling = GetComponent<CullingCameraController*>();
  if (IsManagedAlive(culling)) {
    culling->CullingPostRender();
  }
}

UnityEngine::Camera* SecondaryCameraController::GetCamera() {
  if (!IsManagedAlive(_camera)) {
    auto go = get_gameObject();
    _camera = IsManagedAlive(go.unsafePtr()) ? go->GetComponent<UnityEngine::Camera*>() : nullptr;
  }
  return _camera;
}

// Creates (or re-creates) the per-eye capture texture for this camera.
//
// Depth captures use RenderTextureFormat::RFloat rather than a depth format,
// matching what upstream Vivify's DepthBlit material writes on PC. A map's
// shader samples the texture it named in CreateCamera as an ordinary single
// channel float; handing it a depth-format texture instead reads back as
// something else entirely, which is why depth-driven effects (raymarchers)
// produced nothing at all.
UnityEngine::RenderTexture* SecondaryCameraController::EnsureEyeTexture(
    std::unordered_map<int, UnityEngine::RenderTexture*>& textures, int eye, UnityEngine::RenderTexture* src,
    bool depth) {
  if (!IsManagedAlive(src)) return nullptr;
  auto descriptor = src->get_descriptor();
  descriptor.set_msaaSamples(1);
  if (depth) {
    descriptor.set_colorFormat(UnityEngine::SystemInfo::SupportsRenderTextureFormat(UnityEngine::RenderTextureFormat::RFloat)
                                   ? UnityEngine::RenderTextureFormat::RFloat
                                   : UnityEngine::RenderTextureFormat::ARGBHalf);
    descriptor.set_depthBufferBits(0);
  }
  auto const requested = RenderTexturePolicy::Describe(descriptor);
  auto& allocations = depth ? _depthAllocations : _colorAllocations;
  auto it = textures.find(eye);
  UnityEngine::RenderTexture* tex = it == textures.end() ? nullptr : it->second;
  auto allocation = allocations.find(eye);
  std::optional<RenderTexturePolicy::Descriptor> prior;
  if (allocation != allocations.end()) prior = allocation->second;
  bool const alive = IsManagedAlive(tex);
  if (!RenderTexturePolicy::NeedsAllocation(prior, requested, alive, alive && tex->IsCreated())) return tex;
  // Reallocation is also a release path. Do not leave the retired image bound
  // if replacement allocation fails, or erase a different camera's binding.
  auto const key = depth ? depthKey : colorKey;
  if (key) ClearOwnedTextureBinding(*key, tex);
  if (alive) {
    tex->Release();
    UnityEngine::Object::Destroy(tex);
  }
  textures.erase(eye); allocations.erase(eye);
  tex = ClampWrap(UnityEngine::RenderTexture::New_ctor(descriptor));
  if (!IsManagedAlive(tex)) return nullptr;
  if (!tex->Create()) { UnityEngine::Object::Destroy(tex); return nullptr; }
  textures[eye] = tex;
  allocations[eye] = requested;
  return tex;
}

void SecondaryCameraController::OnRenderImage(UnityEngine::RenderTexture* src, UnityEngine::RenderTexture* dest) {
  auto* camera = GetCamera();
  int const stereoActiveEye = IsManagedAlive(camera) ? camera->get_stereoActiveEye().value__ : 0;

  if (colorKey.has_value()) {
    if (auto* tex = EnsureEyeTexture(colorTextures, stereoActiveEye, src, false); IsManagedAlive(tex)) {
      if (!Runtime::Instance().RenderSecondaryCameraMainEffect(camera, src, tex)) UnityEngine::Graphics::Blit(src, tex);
    }
  }

  if (depthKey.has_value()) {
    if (auto* tex = EnsureEyeTexture(depthTextures, stereoActiveEye, src, true); IsManagedAlive(tex)) {
      Runtime::Instance().CaptureSecondaryDepth(tex);
    }
  }

  // PC's capture controller writes its named textures, not the headset target.
  // Copying this scene into dest adds a full-screen pass and leaks the capture
  // into a main camera that clears only depth (or does not clear at all).
  (void)dest;
}

void SecondaryCameraController::ReleaseGlobalBindings() {
  auto clear = [](std::optional<int> key, auto const& textures) {
    if (!key) return;
    for (auto const& [_, texture] : textures)
      if (ClearOwnedTextureBinding(*key, texture)) break;
  };
  clear(colorKey, colorTextures);
  clear(depthKey, depthTextures);
}

void SecondaryCameraController::OnDestroy() {
  ReleaseGlobalBindings();
  _colorAllocations.clear(); _depthAllocations.clear();
  for (auto* textures : {&colorTextures, &depthTextures}) {
    for (auto& [eye, tex] : *textures) {
      if (IsManagedAlive(tex)) {
        tex->Release();
        UnityEngine::Object::Destroy(tex);
      }
    }
    textures->clear();
  }
}

void MultipassKeywordController::Awake() {
  auto gameObject = get_gameObject();
  if (IsManagedAlive(gameObject.unsafePtr())) {
    _camera = gameObject->GetComponent<UnityEngine::Camera*>();
  }
}

void MultipassKeywordController::OnPreRender() {
  if (!IsManagedAlive(_camera)) {
    auto gameObject = get_gameObject();
    _camera = IsManagedAlive(gameObject.unsafePtr()) ? gameObject->GetComponent<UnityEngine::Camera*>() : nullptr;
  }
  SetMultipassShaderStateForCamera(_camera);
}

void MultipassKeywordController::OnDisable() {
  SetMultipassShaderState(false);
}

#ifdef VIVIFY_MENU_DIAGNOSTICS
void PollMenuDiagnostics();
#endif

void RuntimeBehaviour::Update() {
#ifdef VIVIFY_MENU_DIAGNOSTICS
  PollMenuDiagnostics();
#endif
  Runtime::Instance().ValidateFixedMaterialFeatures();
  // Before the runtime's own update, which returns early in the menu and when
  // its watchdog stands down; AudioLink has to run regardless (song previews).
  try {
    AudioLink::Tick();
  } catch (std::exception const& ex) {
    static int reported = 0;
    if (reported++ < 3) PaperLogger.error("Vivify AudioLink update threw: {}", ex.what());
  } catch (...) {
    static int reported = 0;
    if (reported++ < 3) PaperLogger.error("Vivify AudioLink update threw a non-std exception");
  }
  try {
    Runtime::Instance().PollShaderWarmup();
  } catch (...) {
    static int reported = 0;
    if (reported++ < 3) PaperLogger.error("Vivify shader preparation threw");
  }
  try {
    Runtime::Instance().PollBlitCompanion();
    Runtime::Instance().PollBlitCompanionPrefabs();
    SeparateEye::Poll();
  } catch (...) {
    static int reported = 0;
    if (reported++ < 3) PaperLogger.error("Vivify Blit companion update threw");
  }
  Runtime::Instance().Update();
}

// Beat Saber 1.45.3 (URP): the Separate-Eye Renderer draws its eye images
// here, after everything has moved and before URP renders the frame; camera
// renders are not allowed inside URP's render loop.
#ifdef VIVIFY_GAME_1_45_3
void RuntimeBehaviour::LateUpdate() {
  try {
    SeparateEye::UrpPrepareFrame(VivifyMainCamera());
  } catch (...) {
    static bool reported = false;
    if (!reported) { reported = true; PaperLogger.error("Vivify separate-eye (URP): frame preparation threw"); }
  }
}
#endif

void RuntimeBehaviour::OnDestroy() {
  Runtime::Instance().OnBehaviourDestroyed(this);
}

void SingleViewCameraShaders::OnPreCull() {
  if (Runtime::Instance().IsPauseMenuActive()) return;
  if (auto* culling = GetComponent<CullingCameraController*>(); IsManagedAlive(culling)) culling->CullingPreCull();
  Runtime::Instance().ValidateFixedMaterialFeatures();
  if (!_separateEyeScope) _separateEyeScope = SeparateEye::BeginTextureCamera(this, GetComponent<UnityEngine::Camera*>());
}

void SingleViewCameraShaders::OnPreRender() {
  if (Runtime::Instance().IsPauseMenuActive()) return;
  if (!_separateEyeScope && !_legacyScope && GetSingleViewMapCameras()) {
    Runtime::Instance().BeginSingleViewCamera();
    _legacyScope = true;
  }
}

void SingleViewCameraShaders::OnPostRender() {
  if (_separateEyeScope) SeparateEye::EndTextureCamera(this);
  if (_legacyScope) Runtime::Instance().EndSingleViewCamera();
  _separateEyeScope = _legacyScope = false;
  if (auto* culling = GetComponent<CullingCameraController*>(); IsManagedAlive(culling)) culling->CullingPostRender();
}

void SingleViewCameraShaders::OnDisable() {
  OnPostRender();
}

void SeparateEyeCapture::OnRenderImage(UnityEngine::RenderTexture* src, UnityEngine::RenderTexture* dest) {
  SeparateEye::RenderEyeImage(GetComponent<UnityEngine::Camera*>(), src, dest);
}

void CameraApplier::OnPreCull() {
  Runtime::Instance().ValidateFixedMaterialFeatures();
  if (cameraName == "_Main") Runtime::Instance().FollowReeSabersTricks();
  if (cameraName == "_Main") Runtime::Instance().FieldOfViewPreCull(GetComponent<UnityEngine::Camera*>());

  Runtime::Instance().RestoreSecondaryCullingLayers();
  if (cameraName == "_Main") SeparateEye::PrepareFrame(GetComponent<UnityEngine::Camera*>(), this);
}

void CameraApplier::OnPreRender() {

  auto& runtime = Runtime::Instance();
  runtime.BindSecondaryCameraTextures();

  auto go = get_gameObject();
  auto* camera = IsManagedAlive(go.unsafePtr()) ? go->GetComponent<UnityEngine::Camera*>() : nullptr;
  runtime.AddMidRenderCommandBuffers(camera);
  if (cameraName == "_Main") runtime.FieldOfViewPreRender(camera);
}

void CameraApplier::OnPostRender() {
  if (cameraName == "_Main") SeparateEye::RestoreMainCamera(GetComponent<UnityEngine::Camera*>());
  Runtime::Instance().RemoveMidRenderCommandBuffers();
}

void CameraApplier::OnDisable() {
  if (cameraName == "_Main") SeparateEye::CancelFrame();
}

void CameraApplier::OnRenderImage(UnityEngine::RenderTexture* src, UnityEngine::RenderTexture* dest) {
  // Unity calls this through il2cpp; a C++ exception leaving it ends in
  // std::terminate and the game is gone (0.15.43: every screen effect). One
  // that throws now costs this frame its effects instead (0.15.44).
  try {
    auto& runtime = Runtime::Instance();
    if (cameraName == "_Main" && runtime.GetCurrentBeatmapData() != nullptr) MirrorProbe::Run(src);
    if (cameraName == "_Main" && GetExperimentalSeparateEye()) {
      auto go = get_gameObject();
      auto* camera = IsManagedAlive(go.unsafePtr()) ? go->GetComponent<UnityEngine::Camera*>() : nullptr;
      if (SeparateEye::TryRender(camera, src, this)) {
        runtime.CacheMainRenderDescriptor(src);
        runtime.ApplyBlits(src, dest, cameraName, -1);
        return; // both eye images already include pre/main/post effects
      }
    }
    RenderEffects(src, dest);
    return;
  } catch (std::exception const& e) {
    static int reported = 0;
    if (reported++ < 5) PaperLogger.error("Vivify screen effects threw ({}); this frame is drawn without them", e.what());
  } catch (...) {
    static int reported = 0;
    if (reported++ < 5) PaperLogger.error("Vivify screen effects threw; this frame is drawn without them");
  }
  try {
    if (IsManagedAlive(src)) UnityEngine::Graphics::Blit(src, dest);
  } catch (...) {
  }
}

void CameraApplier::RenderEffects(UnityEngine::RenderTexture* src, UnityEngine::RenderTexture* dest) {
  auto& runtime = Runtime::Instance();
  runtime.CacheMainRenderDescriptor(src);
  if (hasMainEffect && IsManagedAlive(mainEffectController) &&
      mainEffectController->_mainEffectContainer.ptr() != nullptr &&
      IsManagedAlive(mainEffectController->_mainEffectContainer)) {
    auto mainEffectSO = mainEffectController->_mainEffectContainer->get_mainEffect();
    if (mainEffectSO.ptr() != nullptr && IsManagedAlive(mainEffectSO) && mainEffectSO->get_hasPostProcessEffect()) {
      auto renderMain = [&](UnityEngine::RenderTexture* from, UnityEngine::RenderTexture* to) {
        RenderMainEffect(mainEffectController, mainEffectSO.ptr(), from, to);
      };
      if (runtime.IsResetting() || GetDisableAllBlits() ||
          (runtime.GetPreEffectsEmpty() && runtime.GetPostEffectsEmpty())) {
        renderMain(src, dest);
        return;
      }
      auto desc = src->get_descriptor();
      desc.set_msaaSamples(1);
      desc.set_depthBufferBits(0);
      struct Temporary {
        SafePtr<UnityEngine::RenderTexture> value;
        explicit Temporary(UnityEngine::RenderTextureDescriptor descriptor) : value(ClampWrap(UnityEngine::RenderTexture::GetTemporary(descriptor).unsafePtr())) {}
        ~Temporary() { if (value && IsManagedAlive(value.ptr())) UnityEngine::RenderTexture::ReleaseTemporary(value.ptr()); }
        UnityEngine::RenderTexture* unsafePtr() const { return value ? value.ptr() : nullptr; }
      };
      Temporary temp(desc), temp2(desc);

      bool const tempValid = IsManagedAlive(temp.unsafePtr());
      bool const temp2Valid = IsManagedAlive(temp2.unsafePtr());

      if (tempValid && temp2Valid) {
        runtime.ApplyBlits(src, temp.unsafePtr(), cameraName, 1);
        renderMain(temp.unsafePtr(), temp2.unsafePtr());
        runtime.ApplyBlits(temp2.unsafePtr(), dest, cameraName, 2);
      } else if (tempValid) {
        runtime.ApplyBlits(src, temp.unsafePtr(), cameraName, 1);
        renderMain(temp.unsafePtr(), dest);
        runtime.ApplyBlits(dest, dest, cameraName, 2);
      } else {
        renderMain(src, dest);
        runtime.ApplyBlits(dest, dest, cameraName, 2);
      }

      return;
    }
  }
  runtime.ApplyBlits(src, dest, cameraName, 0);
}

}
