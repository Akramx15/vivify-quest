#include "VivifyThermal.hpp"
#include "VivifyRelayWarning.hpp"
#include "VivifyRuntimeInternal.hpp"
#include <set>
#include "VivifyComponents.hpp"
#include "VivifySeparateEye.hpp"
#include "VivifySeparateEyePolicy.hpp"
#include "VivifyCameraBindings.hpp"
#include "GlobalNamespace/MirrorRendererSO.hpp"
#include "VivifyMirrorProbe.hpp"
#include <cstring>
#include "GlobalNamespace/UserInfo.hpp"
#include "GlobalNamespace/CutoutEffect.hpp"
#include "GlobalNamespace/ConditionalMaterialSwitcher.hpp"
#include "GlobalNamespace/NoteControllerBase.hpp"
#include <unordered_map>
#ifdef VIVIFY_GAME_1_45_3
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <unordered_set>
#include <vector>
#include "GlobalNamespace/MainEffectPostRenderPass.hpp"
#include "GlobalNamespace/MainEffectRendererFeature.hpp"
#include "UnityEngine/Color.hpp"
#include "UnityEngine/ColorSpace.hpp"
#include "UnityEngine/Experimental/Rendering/DefaultFormat.hpp"
#include "UnityEngine/Experimental/Rendering/GraphicsFormat.hpp"
#include "UnityEngine/Experimental/Rendering/GraphicsFormatUsage.hpp"
#include "UnityEngine/FilterMode.hpp"
#include "UnityEngine/Light.hpp"
#include "UnityEngine/LightType.hpp"
#include "UnityEngine/Mathf.hpp"
#include "UnityEngine/Matrix4x4.hpp"
#include "UnityEngine/Object.hpp"
#include "UnityEngine/QualitySettings.hpp"
#include "UnityEngine/Rect.hpp"
#include "UnityEngine/RenderSettings.hpp"
#include "UnityEngine/RenderTexture.hpp"
#include "UnityEngine/RenderTextureDescriptor.hpp"
#include "UnityEngine/Renderer.hpp"
#include "UnityEngine/RenderingPath.hpp"
#include "UnityEngine/Rendering/AmbientMode.hpp"
#include "UnityEngine/Rendering/BaseCommandBuffer.hpp"
#include "UnityEngine/Rendering/CommandBuffer.hpp"
#include "UnityEngine/Rendering/CommandBufferHelpers.hpp"
#include "UnityEngine/Rendering/RasterCommandBuffer.hpp"
#include "UnityEngine/Rendering/RTHandle.hpp"
#include "UnityEngine/Rendering/RenderGraphModule/RasterGraphContext.hpp"
#include "UnityEngine/Rendering/RenderGraphModule/RenderGraph.hpp"
#include "UnityEngine/Rendering/RenderGraphModule/RenderGraphResourceRegistry.hpp"
#include "UnityEngine/Rendering/RenderGraphModule/RenderTargetInfo.hpp"
#include "UnityEngine/Rendering/RenderGraphModule/ResourceHandle.hpp"
#include "UnityEngine/Rendering/RenderGraphModule/TextureHandle.hpp"
#include "UnityEngine/Rendering/RenderGraphModule/UnsafeGraphContext.hpp"
#include "UnityEngine/Rendering/RenderTargetIdentifier.hpp"
#include "UnityEngine/Rendering/RendererList.hpp"
#include "UnityEngine/Rendering/SHCoefficients.hpp"
#include "UnityEngine/Rendering/ScriptableRenderContext.hpp"
#include "UnityEngine/Rendering/ShaderTagId.hpp"
#include "UnityEngine/Rendering/SphericalHarmonicsL2.hpp"
#include "UnityEngine/Rendering/TextureDimension.hpp"
#include "UnityEngine/Rendering/Universal/CameraData.hpp"
#include "UnityEngine/Rendering/Universal/CameraExtensions.hpp"
#include "UnityEngine/Rendering/Universal/CameraOverrideOption.hpp"
#include "UnityEngine/Rendering/Universal/CopyDepthMode.hpp"
#include "UnityEngine/Rendering/Universal/Internal/CopyColorPass.hpp"
#include "UnityEngine/Rendering/Universal/Internal/CopyDepthPass.hpp"
#include "UnityEngine/Rendering/Universal/Internal/DrawObjectsPass.hpp"
#include "UnityEngine/Rendering/Universal/RenderingData.hpp"
#include "UnityEngine/Rendering/Universal/ScriptableRenderer.hpp"
#include "UnityEngine/Rendering/Universal/UniversalAdditionalCameraData.hpp"
#include "UnityEngine/Rendering/Universal/UniversalCameraData.hpp"
#include "UnityEngine/Rendering/Universal/UniversalLightData.hpp"
#include "UnityEngine/Rendering/Universal/UniversalRenderPipeline.hpp"
#include "UnityEngine/Rendering/Universal/UniversalRenderer.hpp"
#include "UnityEngine/Rendering/Universal/UniversalRenderingData.hpp"
#include "UnityEngine/Rendering/VisibleLight.hpp"
#include "UnityEngine/Rendering/UnsafeCommandBuffer.hpp"
#include "UnityEngine/Shader.hpp"
#include "UnityEngine/SystemInfo.hpp"
#include "UnityEngine/Texture.hpp"
#include "UnityEngine/Texture2D.hpp"
#include "UnityEngine/TextureFormat.hpp"
#include "UnityEngine/Time.hpp"
#include "UnityEngine/Transform.hpp"
#include "UnityEngine/Vector3.hpp"
#include "UnityEngine/Vector4.hpp"
#include "System/Collections/Generic/List_1.hpp"
#endif

using namespace Vivify;
using namespace std::string_view_literals;

namespace {
thread_local SeparateEye::MirrorRenderStack mirrorRenders;
// Reflections the game's mirror drew (RenderMirror calls that went through).
thread_local int mirrorDraws = 0;
struct MirrorRenderScope {
  MirrorRenderScope(GlobalNamespace::MirrorRendererSO* source, GlobalNamespace::MirrorRendererSO* target) {
    mirrorRenders.Push(reinterpret_cast<uintptr_t>(source), reinterpret_cast<uintptr_t>(target));
  }
  ~MirrorRenderScope() { mirrorRenders.Pop(); }
};

// Vivify's part of a hook, run so that nothing it throws leaves the hook
// (0.14.25). A hook sits in a chain shared with other mods (custom sabers and
// notes, Qosmetics, Chroma, Noodle): an exception from Vivify's code unwinding
// out of it skips whatever the other mods and the game still had to do there,
// and on Quest usually takes the game down. The game's own function -- the
// call into the rest of the chain -- is never inside this, so its behaviour,
// exceptions included, is exactly what it would be without Vivify.
template <typename Body>
void VivifyPart(std::string_view hook, Body&& body) {
  try {
    body();
  } catch (std::exception const& ex) {
    static std::set<std::string_view> sReported;
    if (sReported.insert(hook).second) {
      PaperLogger.error("Vivify: {} threw ({}); skipped Vivify's part of it, the game and other mods "
                        "carry on. Repeats are not logged", hook, ex.what());
    }
  } catch (...) {
    static std::set<std::string_view> sReported;
    if (sReported.insert(hook).second) {
      PaperLogger.error("Vivify: {} threw a non-std exception; skipped Vivify's part of it. Repeats are "
                        "not logged", hook);
    }
  }
}

#ifdef VIVIFY_GAME_1_45_3
// Screen effects on Beat Saber 1.45.3, which renders with URP's render graph:
// there is no OnRenderImage. The game's own post-processing pass
// (MainEffectPostRenderPass, bloom and tone mapping) runs once per camera
// with a command buffer and that camera's colour texture; Vivify's Blit
// effects are recorded into the same buffer just before the game's, so they
// run at that point of the frame.
namespace {
// The base camera URP is setting up passes for (texture cameras ignored so
// OrthoCam/LightMeshCam/ShadowCam cannot clobber MainCamera before
// ExecutePyramidBloomPass runs). Only compared, never dereferenced.
UnityEngine::Camera* gUrpCamera = nullptr;
std::string gUrpCameraName;
int gUrpRenderDepth = 0;
bool gReportedUrpEffects = false;
bool gReportedNoPostProcess = false;
bool gLoggedUrpMainMismatch = false;
bool gLoggedUrpNullColor = false;
bool gLoggedUrpActiveColorDiag = false;
bool IsUrpMainCamera() {
  auto* main = VivifyMainCamera();
  return gUrpCamera != nullptr && main != nullptr && gUrpCamera == main;
}
bool gUrpTagsAdded = false;
void const* gUrpTagsLogLevel = nullptr;
std::unordered_set<uintptr_t> gUrpTagsLoggedRenderers;
bool gUrpNonUniversalLogged = false;
bool gLoggedDepthPrimingSuppressed = false;
int32_t gForwardBaseTagId = 0;
int32_t gAlwaysTagId = 0;
int32_t gVertexTagId = 0;
int32_t gVivifyPass1TagId = 0;
int32_t gVivifyPass2TagId = 0;
int32_t gLightModeTagId = 0;
bool gUrpVertexLitCamera = false;
std::string gUrpVertexLitCamName;
bool gLoggedVertexLitTagSwap = false;
bool gLoggedLightMeshClearMultiPass = false;
int gLoggedLightMeshProjMask = 0;
bool gLoggedReflectionProbeSwap = false;
SafePtrUnity<UnityEngine::RenderTexture> gDiagLightMeshRt;
SafePtrUnity<UnityEngine::RenderTexture> gDiagOrthoPlayerRt;
bool gReadbackLightMeshDone = false;
bool gReadbackOrthoDone = false;
bool gLoggedPauseCenterReadback = false;
int gPauseDiagFrames = 0;
struct VertexLitClearEntry {
  SafePtr<UnityEngine::Renderer> renderer;
  SafePtr<UnityEngine::Material> material;
  int origLayer = 0;
  bool hidLayer = false;
  int vertexPassCount = 0;
  std::string name;
};
std::vector<VertexLitClearEntry> gVertexLitMultiPassClear;

UnityEngine::Rendering::ShaderTagId MakeShaderTagId(StringW name) {
  UnityEngine::Rendering::ShaderTagId tag;
  tag._ctor(name);
  return tag;
}
void EnsureUrpTagIds() {
  if (gForwardBaseTagId == 0) gForwardBaseTagId = MakeShaderTagId(u"ForwardBase").m_Id;
  if (gAlwaysTagId == 0) gAlwaysTagId = MakeShaderTagId(u"Always").m_Id;
  if (gVertexTagId == 0) gVertexTagId = MakeShaderTagId(u"Vertex").m_Id;
  if (gVivifyPass1TagId == 0) gVivifyPass1TagId = MakeShaderTagId(u"VivifyPass1").m_Id;
  if (gVivifyPass2TagId == 0) gVivifyPass2TagId = MakeShaderTagId(u"VivifyPass2").m_Id;
  if (gLightModeTagId == 0) gLightModeTagId = MakeShaderTagId(u"LightMode").m_Id;
}
bool ListContainsShaderTag(System::Collections::Generic::List_1<UnityEngine::Rendering::ShaderTagId>* list, int32_t id) {
  int32_t const count = list->get_Count();
  for (int32_t i = 0; i < count; ++i) {
    if (list->get_Item(i).m_Id == id) return true;
  }
  return false;
}
void RemoveShaderTag(System::Collections::Generic::List_1<UnityEngine::Rendering::ShaderTagId>* list, int32_t id) {
  for (int32_t i = list->get_Count() - 1; i >= 0; --i) {
    if (list->get_Item(i).m_Id == id) list->RemoveAt(i);
  }
}
void SyncUrpBuiltInShaderTags(UnityEngine::Rendering::Universal::ScriptableRenderer* renderer, bool wantVivifyTags) {
  if (renderer == nullptr) return;
  if (gUrpVertexLitCamera) return;
  auto universalOpt = il2cpp_utils::try_cast<UnityEngine::Rendering::Universal::UniversalRenderer>(renderer);
  if (!universalOpt.has_value() || *universalOpt == nullptr) {
    if (!gUrpNonUniversalLogged) {
      gUrpNonUniversalLogged = true;
      PaperLogger.warn("Vivify URP: active ScriptableRenderer is not UniversalRenderer; ForwardBase/Always/Vertex tags not injected");
    }
    return;
  }
  if (!wantVivifyTags && !gUrpTagsAdded) return;
  EnsureUrpTagIds();
  auto* universal = *universalOpt;
  UnityEngine::Rendering::Universal::Internal::DrawObjectsPass* passes[3] = {
      universal->___m_RenderOpaqueForwardPass,
      universal->___m_RenderOpaqueForwardOnlyPass,
      universal->___m_RenderTransparentForwardPass,
  };
  int touched = 0;
  for (auto* pass : passes) {
    if (pass == nullptr) continue;
    auto* list = pass->___m_ShaderTagIdList;
    if (list == nullptr) continue;
    if (wantVivifyTags) {
      bool changed = false;
      for (int32_t tagId : {gForwardBaseTagId, gAlwaysTagId, gVertexTagId, gVivifyPass1TagId, gVivifyPass2TagId}) {
        if (!ListContainsShaderTag(list, tagId)) {
          list->Add(UnityEngine::Rendering::ShaderTagId(tagId));
          changed = true;
        }
      }
      if (changed) touched++;
    } else {
      for (int32_t tagId : {gForwardBaseTagId, gAlwaysTagId, gVertexTagId, gVivifyPass1TagId, gVivifyPass2TagId}) {
        RemoveShaderTag(list, tagId);
      }
      touched++;
    }
  }
  if (wantVivifyTags) {
    auto const* level = Runtime::Instance().GetCurrentBeatmapData();
    if (level != gUrpTagsLogLevel) {
      gUrpTagsLogLevel = level;
      gUrpTagsLoggedRenderers.clear();
    }
    if (touched > 0 || !gUrpTagsAdded) {
      gUrpTagsAdded = true;
    }
    if (gUrpTagsLoggedRenderers.insert(reinterpret_cast<uintptr_t>(universal)).second) {
      int const opaqueTagCount =
          (universal->___m_RenderOpaqueForwardPass != nullptr &&
           universal->___m_RenderOpaqueForwardPass->___m_ShaderTagIdList != nullptr)
              ? universal->___m_RenderOpaqueForwardPass->___m_ShaderTagIdList->get_Count()
              : -1;
      PaperLogger.info("Vivify URP: added ForwardBase/Always/Vertex/VivifyPass1/VivifyPass2 shader tags on renderer={} (touched={}, opaqueTagCount={})",
                       static_cast<void*>(universal), touched, opaqueTagCount);
    }
  } else {
    gUrpTagsAdded = false;
    gUrpTagsLogLevel = nullptr;
    gUrpTagsLoggedRenderers.clear();
  }
}

// Built-in RP lighting/ambient globals for Unity 6 URP (converted Poiyomi and
// AreaLit shaders read these standalone uniforms, which URP never populates).
bool gBuiltInIdsReady = false;
int32_t gIdWorldSpaceLightPos0 = 0;
int32_t gIdLightColor0 = 0;
int32_t gIdSHAr = 0, gIdSHAg = 0, gIdSHAb = 0;
int32_t gIdSHBr = 0, gIdSHBg = 0, gIdSHBb = 0;
int32_t gIdSHC = 0;
int32_t gIdAmbientSky = 0, gIdAmbientEquator = 0, gIdAmbientGround = 0;
int32_t gIdCameraOpaqueTexture = 0;
int32_t gIdCameraDepthTexture = 0;
int32_t gIdGrabTexture = 0;
int32_t gIdMpsGrab = 0;
int32_t gIdSceneColor = 0;

bool gBuiltInLightingSet = false;
bool gSavedDirectionalKeyword = false;
bool gSavedDirectionalKeywordValue = false;
bool gLoggedUrpLightDataFallback = false;
struct UrpMainLightFallback {
  bool valid = false;
  int frame = -1000;
  UnityEngine::Vector4 pos{0.0f, 1.0f, 0.0f, 0.0f};
  UnityEngine::Vector4 color{0.0f, 0.0f, 0.0f, 0.0f};
};
UrpMainLightFallback gUrpMainLightFallback;
void const* gCurrentUrpMap = nullptr;
int gMapFirstFrame = -1;
int gLastBuiltInLightingFrame = -1;
int gDirLightLastScanFrame = -1000;
SafePtr<UnityEngine::Light> gCachedDirLight;
bool gMapHasGrabs = false;
int gLastGrabCheckFrame = -1000;
uint64_t gLastGrabScanRevision = UINT64_MAX;
bool gLoggedStereoGlobals = false;
int gLastNormalMainMask = 0;

bool gSavedRequiresColor = false;
SafePtr<UnityEngine::Camera> gSavedRequiresColorCam;
UnityEngine::Rendering::Universal::CameraOverrideOption gSavedRequiresColorOption =
    UnityEngine::Rendering::Universal::CameraOverrideOption::UsePipelineSettings;
bool gSavedRequiresDepth = false;
SafePtr<UnityEngine::Camera> gSavedRequiresDepthCam;
UnityEngine::Rendering::Universal::CameraOverrideOption gSavedRequiresDepthOption =
    UnityEngine::Rendering::Universal::CameraOverrideOption::UsePipelineSettings;
bool gSavedCopyDepthMode = false;
SafePtr<UnityEngine::Rendering::Universal::UniversalRenderer> gSavedCopyDepthRenderer;
UnityEngine::Rendering::Universal::CopyDepthMode gSavedCopyDepthModeValue =
    UnityEngine::Rendering::Universal::CopyDepthMode::AfterTransparents;
bool gLoggedCopyDepthAlias = false;
bool gLoggedCopyDepthMiss = false;
bool gLoggedCopyColorAlias = false;
bool gLoggedCopyColorMiss = false;
bool gLoggedEyeCopyColorAlias[2] = {false, false};
UnityEngine::Rendering::RenderGraphModule::TextureHandle gLastCopyColorDestHandle{};
int gLastCopyColorDestFrame = -1;
UnityEngine::Rendering::RenderGraphModule::TextureHandle gLastEyeCopyColorDestHandle[2]{};
int gLastEyeCopyColorDestFrame[2] = {-1, -1};
SafePtr<UnityEngine::Texture> gLastOpaqueAliasTex;
bool gAliasedGrabTextures = false;
struct GrabAliasEntry {
  int32_t texId = 0;
  int32_t texelSizeId = 0;
};
std::set<std::string> gCachedGrabNames;
std::vector<GrabAliasEntry> gMainGrabAliasIds;
std::unordered_set<int32_t> gMonoGrabAliasIds;
std::vector<GrabAliasEntry> gEyeGrabAliasIds[2];
std::unordered_set<int32_t> gAliasedGrabIds;
std::unordered_set<int32_t> gAliasedGrabTexelIds;
bool gStereoIdsReady = false;
int32_t gIdStereoW2C = 0, gIdStereoC2W = 0, gIdStereoCProj = 0, gIdStereoCInvProj = 0, gIdStereoScaleOff = 0;
bool gStereoInvProjValid = false;
bool gStereoScaleOffValid = false;
int gStereoValidateLastFrame = -1000;
SafePtr<Array<UnityEngine::Matrix4x4>> gStereoW2C, gStereoC2W, gStereoCProj, gStereoCInvProj;
SafePtr<Array<UnityEngine::Vector4>> gStereoSOff;
std::unordered_set<uintptr_t> gSanitizedPrefabRTs;
std::unordered_set<std::string> gLoggedPrefabTextureCams;

void EnsureBuiltInLightingIds() {
  if (gBuiltInIdsReady) return;
  gBuiltInIdsReady = true;
  gIdWorldSpaceLightPos0 = UnityEngine::Shader::PropertyToID(u"_WorldSpaceLightPos0");
  gIdLightColor0 = UnityEngine::Shader::PropertyToID(u"_LightColor0");
  gIdSHAr = UnityEngine::Shader::PropertyToID(u"unity_SHAr");
  gIdSHAg = UnityEngine::Shader::PropertyToID(u"unity_SHAg");
  gIdSHAb = UnityEngine::Shader::PropertyToID(u"unity_SHAb");
  gIdSHBr = UnityEngine::Shader::PropertyToID(u"unity_SHBr");
  gIdSHBg = UnityEngine::Shader::PropertyToID(u"unity_SHBg");
  gIdSHBb = UnityEngine::Shader::PropertyToID(u"unity_SHBb");
  gIdSHC = UnityEngine::Shader::PropertyToID(u"unity_SHC");
  gIdAmbientSky = UnityEngine::Shader::PropertyToID(u"unity_AmbientSky");
  gIdAmbientEquator = UnityEngine::Shader::PropertyToID(u"unity_AmbientEquator");
  gIdAmbientGround = UnityEngine::Shader::PropertyToID(u"unity_AmbientGround");
  gIdCameraOpaqueTexture = UnityEngine::Shader::PropertyToID(u"_CameraOpaqueTexture");
  gIdCameraDepthTexture = UnityEngine::Shader::PropertyToID(u"_CameraDepthTexture");
  gIdGrabTexture = UnityEngine::Shader::PropertyToID(u"_GrabTexture");
  gIdMpsGrab = UnityEngine::Shader::PropertyToID(u"_MPSGrab");
  gIdSceneColor = UnityEngine::Shader::PropertyToID(u"_SceneColor");
}

bool ContainsIgnoreCase(std::string_view hay, std::string_view needle) {
  if (needle.empty() || hay.size() < needle.size()) return false;
  auto const it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(), [](char a, char b) {
    return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
  });
  return it != hay.end();
}

float FiniteOrZero(float v) { return std::isfinite(v) ? v : 0.0f; }

void SanitizeVec4(UnityEngine::Vector4& v) {
  v.x = FiniteOrZero(v.x);
  v.y = FiniteOrZero(v.y);
  v.z = FiniteOrZero(v.z);
  v.w = FiniteOrZero(v.w);
}

void ClearUrpMapDiagnostics() {
  gReportedUrpEffects = false;
  gReportedNoPostProcess = false;
  gLoggedUrpMainMismatch = false;
  gLoggedUrpNullColor = false;
  gLoggedUrpActiveColorDiag = false;
  gLoggedCopyColorAlias = false;
  gLoggedCopyColorMiss = false;
  gLoggedCopyDepthAlias = false;
  gLoggedCopyDepthMiss = false;
  gLoggedDepthPrimingSuppressed = false;
  gLoggedUrpLightDataFallback = false;
  gLoggedEyeCopyColorAlias[0] = false;
  gLoggedEyeCopyColorAlias[1] = false;
  gLastCopyColorDestHandle = UnityEngine::Rendering::RenderGraphModule::TextureHandle{};
  gLastCopyColorDestFrame = -1;
  for (int i = 0; i < 2; ++i) {
    gLastEyeCopyColorDestHandle[i] = UnityEngine::Rendering::RenderGraphModule::TextureHandle{};
    gLastEyeCopyColorDestFrame[i] = -1;
  }
  gLoggedStereoGlobals = false;
  gSanitizedPrefabRTs.clear();
  gLoggedPrefabTextureCams.clear();
  gLoggedVertexLitTagSwap = false;
  gLoggedLightMeshClearMultiPass = false;
  gLoggedLightMeshProjMask = 0;
  gLoggedReflectionProbeSwap = false;
  gDiagLightMeshRt = nullptr;
  gDiagOrthoPlayerRt = nullptr;
  gReadbackLightMeshDone = false;
  gReadbackOrthoDone = false;
  gLoggedPauseCenterReadback = false;
  gPauseDiagFrames = 0;
  gMapHasGrabs = false;
  gLastGrabCheckFrame = -1000;
  gLastGrabScanRevision = UINT64_MAX;
  gStereoInvProjValid = false;
  gStereoScaleOffValid = false;
  gStereoValidateLastFrame = -1000;
  gLastNormalMainMask = 0;
  gMapFirstFrame = -1;
}

UnityEngine::Vector4 MakeTexelSize(int w, int h) {
  float const fw = static_cast<float>(std::max(1, w));
  float const fh = static_cast<float>(std::max(1, h));
  return UnityEngine::Vector4(1.0f / fw, 1.0f / fh, fw, fh);
}

void RestoreRequiresDepthAndCopyDepthMode() {
  if (gSavedRequiresDepth) {
    if (gSavedRequiresDepthCam && IsManagedAlive(gSavedRequiresDepthCam.ptr())) {
      auto addData = UnityEngine::Rendering::Universal::CameraExtensions::GetUniversalAdditionalCameraData(
                         gSavedRequiresDepthCam.ptr()).unsafe_ptr();
      if (IsManagedAlive(addData)) addData->set_requiresDepthOption(gSavedRequiresDepthOption);
    }
    gSavedRequiresDepth = false;
    gSavedRequiresDepthCam = nullptr;
  }
  if (gSavedCopyDepthMode) {
    if (gSavedCopyDepthRenderer && gSavedCopyDepthRenderer.ptr() != nullptr) {
      gSavedCopyDepthRenderer.ptr()->___m_CopyDepthMode = gSavedCopyDepthModeValue;
    }
    gSavedCopyDepthMode = false;
    gSavedCopyDepthRenderer = nullptr;
  }
}

void ClearAliasedGrabTextures() {
  if (gAliasedGrabTextures) {
    for (int32_t aliasId : gAliasedGrabIds) {
      auto* existing = UnityEngine::Shader::GetGlobalTexture(aliasId).unsafe_ptr();
      if (existing != nullptr && gLastOpaqueAliasTex && existing == gLastOpaqueAliasTex.ptr()) {
        UnityEngine::Shader::SetGlobalTexture(aliasId, static_cast<UnityEngine::Texture*>(nullptr));
      }
    }
    UnityEngine::Vector4 const zero(0.0f, 0.0f, 0.0f, 0.0f);
    for (int32_t texelId : gAliasedGrabTexelIds) {
      UnityEngine::Shader::SetGlobalVector(texelId, zero);
    }
    gAliasedGrabIds.clear();
    gAliasedGrabTexelIds.clear();
    gAliasedGrabTextures = false;
    gLastOpaqueAliasTex = nullptr;
  }
}

void RefreshGrabAliasIds(Runtime& runtime, bool force = false) {
  EnsureBuiltInLightingIds();
  if (!force && !gMainGrabAliasIds.empty() && !gCachedGrabNames.empty()) return;
  auto names = runtime.GrabTextureNames();
  if (!force && !gMainGrabAliasIds.empty() && names == gCachedGrabNames) return;
  gCachedGrabNames = std::move(names);
  gMainGrabAliasIds.clear();
  gMonoGrabAliasIds.clear();
  gEyeGrabAliasIds[0].clear();
  gEyeGrabAliasIds[1].clear();
  if (gCachedGrabNames.empty()) return;
  std::set<std::string> allBases = gCachedGrabNames;
  allBases.insert("_GrabTexture");
  allBases.insert("_MPSGrab");
  allBases.insert("_SceneColor");
  auto addUnique = [](std::vector<GrabAliasEntry>& out, std::string const& name) {
    int32_t const id = UnityEngine::Shader::PropertyToID(StringW(name));
    if (std::find_if(out.begin(), out.end(), [id](GrabAliasEntry const& e) { return e.texId == id; }) != out.end()) {
      return id;
    }
    int32_t const texelId = UnityEngine::Shader::PropertyToID(StringW(name + "_TexelSize"));
    out.push_back(GrabAliasEntry{id, texelId});
    return id;
  };
  for (auto const& base : allBases) {
    addUnique(gMainGrabAliasIds, base);
    int32_t const monoId = addUnique(gMainGrabAliasIds, base + "__VivifyMono");
    gMonoGrabAliasIds.insert(monoId);
    addUnique(gMainGrabAliasIds, base + "__VivifyNative");
    addUnique(gEyeGrabAliasIds[0], base);
    addUnique(gEyeGrabAliasIds[0], base + "__VivifyEye0");
    addUnique(gEyeGrabAliasIds[1], base);
    addUnique(gEyeGrabAliasIds[1], base + "__VivifyEye1");
  }
}

void AliasOpaqueTextureForGrabs() {
  if (!gMapHasGrabs) return;
  EnsureBuiltInLightingIds();
  RefreshGrabAliasIds(Runtime::Instance());
  auto* opaque = UnityEngine::Shader::GetGlobalTexture(gIdCameraOpaqueTexture).unsafe_ptr();
  if (!IsManagedAlive(opaque)) return;
  bool const opaqueIsArray =
      opaque->get_dimension().value__ == UnityEngine::Rendering::TextureDimension::Tex2DArray.value__;
  UnityEngine::Vector4 const texelSize = MakeTexelSize(opaque->get_width(), opaque->get_height());
  for (auto const& alias : gMainGrabAliasIds) {
    if (opaqueIsArray && gMonoGrabAliasIds.contains(alias.texId)) continue;
    auto* existing = UnityEngine::Shader::GetGlobalTexture(alias.texId).unsafe_ptr();
    if (!IsManagedAlive(existing) || (gLastOpaqueAliasTex && existing == gLastOpaqueAliasTex.ptr())) {
      UnityEngine::Shader::SetGlobalTexture(alias.texId, opaque);
      UnityEngine::Shader::SetGlobalVector(alias.texelSizeId, texelSize);
      gAliasedGrabIds.insert(alias.texId);
      gAliasedGrabTexelIds.insert(alias.texelSizeId);
      gAliasedGrabTextures = true;
    }
  }
  gLastOpaqueAliasTex = opaque;
}

void ResetBuiltInLightingGlobals() {
  EnsureBuiltInLightingIds();
  if (gBuiltInLightingSet) {
    UnityEngine::Vector4 const zero(0.0f, 0.0f, 0.0f, 0.0f);
    UnityEngine::Shader::SetGlobalVector(gIdWorldSpaceLightPos0, zero);
    UnityEngine::Shader::SetGlobalVector(gIdLightColor0, zero);
    UnityEngine::Shader::SetGlobalVector(gIdSHAr, zero);
    UnityEngine::Shader::SetGlobalVector(gIdSHAg, zero);
    UnityEngine::Shader::SetGlobalVector(gIdSHAb, zero);
    UnityEngine::Shader::SetGlobalVector(gIdSHBr, zero);
    UnityEngine::Shader::SetGlobalVector(gIdSHBg, zero);
    UnityEngine::Shader::SetGlobalVector(gIdSHBb, zero);
    UnityEngine::Shader::SetGlobalVector(gIdSHC, zero);
    UnityEngine::Shader::SetGlobalVector(gIdAmbientSky, zero);
    UnityEngine::Shader::SetGlobalVector(gIdAmbientEquator, zero);
    UnityEngine::Shader::SetGlobalVector(gIdAmbientGround, zero);
    gBuiltInLightingSet = false;
  }
  if (gSavedDirectionalKeyword) {
    if (gSavedDirectionalKeywordValue) UnityEngine::Shader::EnableKeyword(StringW("DIRECTIONAL"));
    else UnityEngine::Shader::DisableKeyword(StringW("DIRECTIONAL"));
    gSavedDirectionalKeyword = false;
  }
  gUrpMainLightFallback.valid = false;
  ClearAliasedGrabTextures();
  gCachedGrabNames.clear();
  gMainGrabAliasIds.clear();
  gMonoGrabAliasIds.clear();
  gEyeGrabAliasIds[0].clear();
  gEyeGrabAliasIds[1].clear();
  if (gSavedRequiresColor) {
    if (gSavedRequiresColorCam && IsManagedAlive(gSavedRequiresColorCam.ptr())) {
      auto addData = UnityEngine::Rendering::Universal::CameraExtensions::GetUniversalAdditionalCameraData(
                         gSavedRequiresColorCam.ptr()).unsafe_ptr();
      if (IsManagedAlive(addData)) addData->set_requiresColorOption(gSavedRequiresColorOption);
    }
    gSavedRequiresColor = false;
    gSavedRequiresColorCam = nullptr;
  }
  RestoreRequiresDepthAndCopyDepthMode();
  gCachedDirLight = nullptr;
  gCurrentUrpMap = nullptr;
  gLastBuiltInLightingFrame = -1;
  gDirLightLastScanFrame = -1000;
  gUrpCamera = nullptr;
  gUrpCameraName.clear();
  gUrpVertexLitCamera = false;
  gUrpVertexLitCamName.clear();
  gVertexLitMultiPassClear.clear();
  ClearUrpMapDiagnostics();
}

UnityEngine::Light* FindActiveDirectionalLight(int frame) {
  auto* sun = UnityEngine::RenderSettings::get_sun().unsafe_ptr();
  if (IsManagedAlive(sun) && sun->get_isActiveAndEnabled() &&
      sun->get_type().value__ == UnityEngine::LightType::Directional.value__) {
    gCachedDirLight = sun;
    return sun;
  }
  auto* cachedLight = gCachedDirLight ? gCachedDirLight.ptr() : nullptr;
  if (frame >= gDirLightLastScanFrame && frame - gDirLightLastScanFrame < 30) {
    if (IsManagedAlive(cachedLight) && cachedLight->get_isActiveAndEnabled() &&
        cachedLight->get_type().value__ == UnityEngine::LightType::Directional.value__) {
      return cachedLight;
    }
    if (cachedLight == nullptr) return nullptr;
  }
  gDirLightLastScanFrame = frame;
  UnityEngine::Light* best = nullptr;
  float bestIntensity = -1.0f;
  auto lights = UnityEngine::Object::FindObjectsOfType<UnityEngine::Light*>();
  for (int i = 0; lights && i < lights.size(); ++i) {
    auto* light = lights[i];
    if (!IsManagedAlive(light) || !light->get_isActiveAndEnabled()) continue;
    if (light->get_type().value__ != UnityEngine::LightType::Directional.value__) continue;
    float const intensity = light->get_intensity();
    if (best == nullptr || intensity > bestIntensity) {
      best = light;
      bestIntensity = intensity;
    }
  }
  gCachedDirLight = best;
  return best;
}

void SyncBuiltInLightingGlobals(Runtime& runtime, int frame) {
  auto* map = runtime.GetCurrentBeatmapData();
  bool const firstForMap = (gCurrentUrpMap != map);
  if (firstForMap) {
    ClearUrpMapDiagnostics();
    gCurrentUrpMap = map;
    gMapFirstFrame = frame;
    gCachedDirLight = nullptr;
    gDirLightLastScanFrame = -1000;
    gLastBuiltInLightingFrame = -1;
    gLastGrabScanRevision = runtime.GrabScanRevision();
    gMapHasGrabs = !runtime.GrabTextureNames().empty();
    gLastGrabCheckFrame = frame;
    if (gMapHasGrabs) {
      RefreshGrabAliasIds(runtime, true);
    } else {
      gCachedGrabNames.clear();
      gMainGrabAliasIds.clear();
      gMonoGrabAliasIds.clear();
      gEyeGrabAliasIds[0].clear();
      gEyeGrabAliasIds[1].clear();
    }
  } else if (frame < gLastGrabCheckFrame || frame - gLastGrabCheckFrame >= (gMapHasGrabs ? 60 : 15)) {
    gLastGrabCheckFrame = frame;
    uint64_t const rev = runtime.GrabScanRevision();
    if (rev != gLastGrabScanRevision) {
      gLastGrabScanRevision = rev;
      auto const grabNames = runtime.GrabTextureNames();
      bool const hasGrabs = !grabNames.empty();
      if (!hasGrabs) {
        gMapHasGrabs = false;
        ClearAliasedGrabTextures();
        gCachedGrabNames.clear();
        gMainGrabAliasIds.clear();
        gMonoGrabAliasIds.clear();
        gEyeGrabAliasIds[0].clear();
        gEyeGrabAliasIds[1].clear();
      } else if (!gMapHasGrabs || grabNames != gCachedGrabNames) {
        gMapHasGrabs = true;
        RefreshGrabAliasIds(runtime, true);
      }
    }
  }
  if (gLastBuiltInLightingFrame == frame) return;
  gLastBuiltInLightingFrame = frame;

  EnsureBuiltInLightingIds();
  UnityEngine::Vector4 preLightColor{};
  UnityEngine::Vector4 preSHAr{};
  if (firstForMap) {
    preLightColor = UnityEngine::Shader::GetGlobalVector(gIdLightColor0);
    preSHAr = UnityEngine::Shader::GetGlobalVector(gIdSHAr);
  }

  bool const isLinear =
      UnityEngine::QualitySettings::get_activeColorSpace().value__ == UnityEngine::ColorSpace::Linear.value__;

  UnityEngine::Vector4 lightPos(0.0f, 1.0f, 0.0f, 0.0f);
  UnityEngine::Vector4 lightColor(0.0f, 0.0f, 0.0f, 0.0f);
  std::string dirLightName = "<none>";
  float dirIntensity = 0.0f;
  UnityEngine::Light* dirLight = FindActiveDirectionalLight(frame);
  bool hasDirLight = IsManagedAlive(dirLight);
  if (hasDirLight) {
    auto tr = dirLight->get_transform().unsafe_ptr();
    if (IsManagedAlive(tr)) {
      UnityEngine::Vector3 const fwd = tr->get_forward();
      lightPos = UnityEngine::Vector4(-FiniteOrZero(fwd.x), -FiniteOrZero(fwd.y), -FiniteOrZero(fwd.z), 0.0f);
    }
    UnityEngine::Color col = dirLight->get_color();
    if (isLinear) col = col.get_linear();
    if (dirLight->get_useColorTemperature()) {
      // Mathf.CorrelatedColorTemperatureToRGB already returns linear RGB.
      UnityEngine::Color tc = UnityEngine::Mathf::CorrelatedColorTemperatureToRGB(dirLight->get_colorTemperature());
      col.r *= tc.r;
      col.g *= tc.g;
      col.b *= tc.b;
    }
    dirIntensity = std::max(0.0f, FiniteOrZero(dirLight->get_intensity()));
    lightColor = UnityEngine::Vector4(FiniteOrZero(col.r) * dirIntensity, FiniteOrZero(col.g) * dirIntensity,
                                      FiniteOrZero(col.b) * dirIntensity, 1.0f);
    if (firstForMap) {
      auto go = dirLight->get_gameObject().unsafe_ptr();
      dirLightName = IsManagedAlive(go) ? std::string(go->get_name()) : std::string("?");
    }
  } else if (gUrpMainLightFallback.valid && frame >= gUrpMainLightFallback.frame &&
             frame - gUrpMainLightFallback.frame <= 2) {
    lightPos = gUrpMainLightFallback.pos;
    lightColor = gUrpMainLightFallback.color;
    dirIntensity = std::max({lightColor.x, lightColor.y, lightColor.z});
    dirLightName = "<UniversalLightData>";
    hasDirLight = true;
    if (!gLoggedUrpLightDataFallback) {
      gLoggedUrpLightDataFallback = true;
      PaperLogger.info("Vivify URP lighting: using UniversalLightData mainLight fallback color=({:.3f},{:.3f},{:.3f}) dir=({:.2f},{:.2f},{:.2f})",
                       lightColor.x, lightColor.y, lightColor.z, lightPos.x, lightPos.y, lightPos.z);
    }
  }
  if (hasDirLight) {
    if (!gSavedDirectionalKeyword) {
      gSavedDirectionalKeyword = true;
      gSavedDirectionalKeywordValue = UnityEngine::Shader::IsKeywordEnabled(StringW("DIRECTIONAL"));
    }
    if (!UnityEngine::Shader::IsKeywordEnabled(StringW("DIRECTIONAL"))) {
      UnityEngine::Shader::EnableKeyword(StringW("DIRECTIONAL"));
    }
  } else if (gSavedDirectionalKeyword) {
    if (gSavedDirectionalKeywordValue) UnityEngine::Shader::EnableKeyword(StringW("DIRECTIONAL"));
    else UnityEngine::Shader::DisableKeyword(StringW("DIRECTIONAL"));
    gSavedDirectionalKeyword = false;
  }

  UnityEngine::Color sky = UnityEngine::RenderSettings::get_ambientSkyColor();
  UnityEngine::Color eq = UnityEngine::RenderSettings::get_ambientEquatorColor();
  UnityEngine::Color gr = UnityEngine::RenderSettings::get_ambientGroundColor();
  if (isLinear) {
    sky = sky.get_linear();
    eq = eq.get_linear();
    gr = gr.get_linear();
  }
  int32_t const mode = UnityEngine::RenderSettings::get_ambientMode().value__;
  float const ambInt = std::max(0.0f, FiniteOrZero(UnityEngine::RenderSettings::get_ambientIntensity()));

  auto probe = UnityEngine::RenderSettings::get_ambientProbe();
  UnityEngine::Rendering::SHCoefficients sh{};
  sh._ctor(probe);
  SanitizeVec4(sh.SHAr);
  SanitizeVec4(sh.SHAg);
  SanitizeVec4(sh.SHAb);
  SanitizeVec4(sh.SHBr);
  SanitizeVec4(sh.SHBg);
  SanitizeVec4(sh.SHBb);
  SanitizeVec4(sh.SHC);
  float const rawProbeDc = sh.SHAr.w + sh.SHAg.w + sh.SHAb.w;

  char const* ambientFallbackState = "no";
  if (!std::isfinite(rawProbeDc) || rawProbeDc < 0.02f) {
    UnityEngine::Rendering::SHCoefficients fb{};
    if (mode == UnityEngine::Rendering::AmbientMode::Flat.value__) {
      fb.SHAr.w = FiniteOrZero(sky.r);
      fb.SHAg.w = FiniteOrZero(sky.g);
      fb.SHAb.w = FiniteOrZero(sky.b);
    } else {
      float const scale = (mode == UnityEngine::Rendering::AmbientMode::Skybox.value__) ? ambInt : 1.0f;
      fb.SHAr.w = (0.25f * (FiniteOrZero(sky.r) + FiniteOrZero(gr.r)) + 0.5f * FiniteOrZero(eq.r)) * scale;
      fb.SHAg.w = (0.25f * (FiniteOrZero(sky.g) + FiniteOrZero(gr.g)) + 0.5f * FiniteOrZero(eq.g)) * scale;
      fb.SHAb.w = (0.25f * (FiniteOrZero(sky.b) + FiniteOrZero(gr.b)) + 0.5f * FiniteOrZero(eq.b)) * scale;
      fb.SHAr.y = 0.5f * (FiniteOrZero(sky.r) - FiniteOrZero(gr.r)) * scale;
      fb.SHAg.y = 0.5f * (FiniteOrZero(sky.g) - FiniteOrZero(gr.g)) * scale;
      fb.SHAb.y = 0.5f * (FiniteOrZero(sky.b) - FiniteOrZero(gr.b)) * scale;
    }
    if (!std::isfinite(rawProbeDc) || rawProbeDc <= 0.0f) {
      sh = fb;
      ambientFallbackState = "yes";
    } else {
      float const fbDc = fb.SHAr.w + fb.SHAg.w + fb.SHAb.w;
      if (fbDc > rawProbeDc) {
        float const t = std::clamp(1.0f - rawProbeDc / 0.02f, 0.0f, 1.0f);
        auto lerpV = [t](UnityEngine::Vector4& dst, UnityEngine::Vector4 const& src) {
          dst.x += (src.x - dst.x) * t;
          dst.y += (src.y - dst.y) * t;
          dst.z += (src.z - dst.z) * t;
          dst.w += (src.w - dst.w) * t;
        };
        lerpV(sh.SHAr, fb.SHAr);
        lerpV(sh.SHAg, fb.SHAg);
        lerpV(sh.SHAb, fb.SHAb);
        ambientFallbackState = "blend";
      }
    }
  }

  // NaN and fp16-FTZ guards for Poiyomi Toon/Pro dominant SH math on Adreno 740.
  if (sh.SHAr.w + sh.SHAg.w + sh.SHAb.w < 0.01f) {
    sh.SHAr.w = std::max(sh.SHAr.w, 0.005f);
    sh.SHAg.w = std::max(sh.SHAg.w, 0.005f);
    sh.SHAb.w = std::max(sh.SHAb.w, 0.005f);
  }
  sh.SHAr.w = std::max(sh.SHAr.w, 1e-3f);
  sh.SHAg.w = std::max(sh.SHAg.w, 1e-3f);
  sh.SHAb.w = std::max(sh.SHAb.w, 1e-3f);
  for (UnityEngine::Vector4* v : {&sh.SHAr, &sh.SHAg, &sh.SHAb}) {
    float const len2 = v->x * v->x + v->y * v->y + v->z * v->z;
    if (len2 < 1e-10f) v->y = std::min(1e-4f, 0.05f * v->w);
  }
  sh.SHC.w = 1.0f;

  UnityEngine::Shader::SetGlobalVector(gIdWorldSpaceLightPos0, lightPos);
  UnityEngine::Shader::SetGlobalVector(gIdLightColor0, lightColor);
  UnityEngine::Shader::SetGlobalVector(gIdSHAr, sh.SHAr);
  UnityEngine::Shader::SetGlobalVector(gIdSHAg, sh.SHAg);
  UnityEngine::Shader::SetGlobalVector(gIdSHAb, sh.SHAb);
  UnityEngine::Shader::SetGlobalVector(gIdSHBr, sh.SHBr);
  UnityEngine::Shader::SetGlobalVector(gIdSHBg, sh.SHBg);
  UnityEngine::Shader::SetGlobalVector(gIdSHBb, sh.SHBb);
  UnityEngine::Shader::SetGlobalVector(gIdSHC, sh.SHC);
  UnityEngine::Shader::SetGlobalVector(gIdAmbientSky, UnityEngine::Vector4(FiniteOrZero(sky.r), FiniteOrZero(sky.g), FiniteOrZero(sky.b), 1.0f));
  UnityEngine::Shader::SetGlobalVector(gIdAmbientEquator, UnityEngine::Vector4(FiniteOrZero(eq.r), FiniteOrZero(eq.g), FiniteOrZero(eq.b), 1.0f));
  UnityEngine::Shader::SetGlobalVector(gIdAmbientGround, UnityEngine::Vector4(FiniteOrZero(gr.r), FiniteOrZero(gr.g), FiniteOrZero(gr.b), 1.0f));
  gBuiltInLightingSet = true;

  if (firstForMap) {
    PaperLogger.info(
        "Vivify URP lighting: pre _LightColor0=({:.3f},{:.3f},{:.3f},{:.3f}) pre unity_SHAr=({:.3f},{:.3f},{:.3f},{:.3f}); "
        "linear={} sun='{}' intensity={:.2f} dir=({:.2f},{:.2f},{:.2f}) mode={} ambInt={:.2f} probeDC={:.4f} ambFallback={}; "
        "uploaded _LightColor0=({:.3f},{:.3f},{:.3f},{:.3f}) SHAr/g/b.w=({:.4f},{:.4f},{:.4f})",
        preLightColor.x, preLightColor.y, preLightColor.z, preLightColor.w,
        preSHAr.x, preSHAr.y, preSHAr.z, preSHAr.w,
        isLinear, dirLightName, dirIntensity, lightPos.x, lightPos.y, lightPos.z, mode, ambInt, rawProbeDc, ambientFallbackState,
        lightColor.x, lightColor.y, lightColor.z, lightColor.w,
        sh.SHAr.w, sh.SHAg.w, sh.SHAb.w);
  }
}

void SanitizePrefabRenderTarget(UnityEngine::Camera* cam) {
  auto* target = cam->get_targetTexture().unsafe_ptr();
  if (!IsManagedAlive(target)) return;
  uintptr_t const rtKey = reinterpret_cast<uintptr_t>(target);
  bool const firstForRt = gSanitizedPrefabRTs.insert(rtKey).second;
  auto go = cam->get_gameObject().unsafe_ptr();
  std::string const camName = IsManagedAlive(go) ? std::string(go->get_name()) : std::string("?");
  std::string const rtName = std::string(target->get_name());
  std::string const logKey = camName + "|" + rtName;
  bool const shouldLog = gLoggedPrefabTextureCams.insert(logKey).second;
  if (!firstForRt && !shouldLog) return;

  using GF = UnityEngine::Experimental::Rendering::GraphicsFormat;
  using GFU = UnityEngine::Experimental::Rendering::GraphicsFormatUsage;
  GF const gfBefore = target->get_graphicsFormat();
  int32_t const gfVal = gfBefore.value__;
  bool const renderSupported = UnityEngine::SystemInfo::IsFormatSupported(gfBefore, GFU::Render);
  bool const isSNorm = (gfVal >= 9 && gfVal <= 12) || (gfVal >= 25 && gfVal <= 28) || (gfVal == 60 || gfVal == 61);
  bool const isLightMesh = ContainsIgnoreCase(camName, "lightmesh") || ContainsIgnoreCase(rtName, "lightmesh");
  if (isLightMesh && !gDiagLightMeshRt) gDiagLightMeshRt = target;
  if (!gDiagOrthoPlayerRt &&
      (ContainsIgnoreCase(rtName, "orthocameraplayer") || ContainsIgnoreCase(camName, "orthocamera"))) {
    gDiagOrthoPlayerRt = target;
  }

  auto isRenderSampleSupported = [](GF gf, bool needsLinear) {
    return UnityEngine::SystemInfo::IsFormatSupported(gf, GFU::Render) &&
           UnityEngine::SystemInfo::IsFormatSupported(gf, GFU::Sample) &&
           (!needsLinear || UnityEngine::SystemInfo::IsFormatSupported(gf, GFU::Linear));
  };
  bool const filterNeedsLinear = target->get_filterMode().value__ != UnityEngine::FilterMode::Point.value__;
  bool const sampleOkBefore = UnityEngine::SystemInfo::IsFormatSupported(gfBefore, GFU::Sample) &&
                              (!filterNeedsLinear || UnityEngine::SystemInfo::IsFormatSupported(gfBefore, GFU::Linear));
  auto descBefore = target->get_descriptor();
  bool const useMipBefore = target->get_useMipMap();
  bool const autoGenBefore = descBefore.get_autoGenerateMips();

  GF gfAfter = gfBefore;
  if (!renderSupported || isSNorm || !sampleOkBefore) {
    if (gfVal >= 21 && gfVal <= 52) {
      gfAfter = isRenderSampleSupported(GF::R16G16B16A16_SFloat, filterNeedsLinear)
                    ? GF::R16G16B16A16_SFloat
                    : GF::R8G8B8A8_UNorm;
    } else {
      GF const candidate = target->get_sRGB() ? GF::R8G8B8A8_SRGB : GF::R8G8B8A8_UNorm;
      gfAfter = isRenderSampleSupported(candidate, filterNeedsLinear) ? candidate : GF::R8G8B8A8_UNorm;
    }
  }
  bool const rewritingGf = (gfAfter.value__ != gfBefore.value__);
  bool const disableMips = (useMipBefore || autoGenBefore) && (rewritingGf || !sampleOkBefore);
  int const aaBefore = target->get_antiAliasing();
  int aaAfter = aaBefore;
  if (aaBefore > 1 && (isLightMesh || !UnityEngine::SystemInfo::IsFormatSupported(gfAfter, GFU::MSAA2x))) {
    aaAfter = 1;
  }
  GF const dsBefore = target->get_depthStencilFormat();
  GF dsAfter = dsBefore;
  if (dsBefore.value__ == GF::None.value__) {
    GF const defDs = UnityEngine::SystemInfo::GetGraphicsFormat(
        UnityEngine::Experimental::Rendering::DefaultFormat::DepthStencil);
    if (defDs.value__ != GF::None.value__) dsAfter = defDs;
  }
  bool const repairDs = (dsAfter.value__ != dsBefore.value__);
  if (firstForRt && (rewritingGf || aaAfter != aaBefore || disableMips || repairDs)) {
    if (target->IsCreated()) target->Release();
    if (rewritingGf) target->set_graphicsFormat(gfAfter);
    if (aaAfter != aaBefore) target->set_antiAliasing(aaAfter);
    if (disableMips) {
      target->set_useMipMap(false);
      target->set_autoGenerateMips(false);
    }
    if (dsAfter.value__ != GF::None.value__) target->set_depthStencilFormat(dsAfter);
    target->Create();
  }
  if (shouldLog) {
    GF const finalGf = target->get_graphicsFormat();
    auto finalDesc = target->get_descriptor();
    bool const finalFilterLinear = target->get_filterMode().value__ != UnityEngine::FilterMode::Point.value__;
    bool const finalSampleOk = UnityEngine::SystemInfo::IsFormatSupported(finalGf, GFU::Sample) &&
                               (!finalFilterLinear || UnityEngine::SystemInfo::IsFormatSupported(finalGf, GFU::Linear));
    PaperLogger.info("Vivify URP prefab RT: cam='{}' rt='{}' ({}x{}, gf {}->{}, ds={}->{}, aa {}->{}, "
                     "mip={}->{} autoGen={}->{} filter={} sampleOk={}, rp={}, mask=0x{:08x}, created={}, renderOk={})",
                     camName, rtName, target->get_width(), target->get_height(),
                     gfBefore.value__, finalGf.value__, dsBefore.value__, target->get_depthStencilFormat().value__,
                     aaBefore, target->get_antiAliasing(),
                     useMipBefore, target->get_useMipMap(),
                     autoGenBefore, finalDesc.get_autoGenerateMips(),
                     static_cast<int>(target->get_filterMode().value__), finalSampleOk,
                     static_cast<int>(cam->get_renderingPath().value__),
                     static_cast<uint32_t>(cam->get_cullingMask()),
                     target->IsCreated(),
                     UnityEngine::SystemInfo::IsFormatSupported(finalGf, GFU::Render));
  }
}

std::string DescribeGlobalTex(StringW name) {
  auto* tex = UnityEngine::Shader::GetGlobalTexture(name).unsafe_ptr();
  if (!IsManagedAlive(tex)) return "<null>";
  auto* rt = il2cpp_utils::try_cast<UnityEngine::RenderTexture>(tex).value_or(nullptr);
  if (IsManagedAlive(rt)) {
    auto d = rt->get_descriptor();
    return std::string(rt->get_name()) + "(" + std::to_string(d.get_width()) + "x" + std::to_string(d.get_height()) +
           "x" + std::to_string(d.get_volumeDepth()) + ",dim=" + std::to_string(d.get_dimension().value__) +
           ",msaa=" + std::to_string(d.get_msaaSamples()) + ")";
  }
  return std::string(tex->get_name()) + "(dim=" + std::to_string(tex->get_dimension().value__) + ")";
}

void SyncMissingUrpStereoGlobals(UnityEngine::Camera* main, int frame) {
  if (!IsManagedAlive(main)) return;
  try {
    if (!gStereoIdsReady) {
      gStereoIdsReady = true;
      gIdStereoW2C = UnityEngine::Shader::PropertyToID(u"unity_StereoWorldToCamera");
      gIdStereoC2W = UnityEngine::Shader::PropertyToID(u"unity_StereoCameraToWorld");
      gIdStereoCProj = UnityEngine::Shader::PropertyToID(u"unity_StereoCameraProjection");
      gIdStereoCInvProj = UnityEngine::Shader::PropertyToID(u"unity_StereoCameraInvProjection");
      gIdStereoScaleOff = UnityEngine::Shader::PropertyToID(u"unity_StereoScaleOffset");
    }
    if (!gStereoW2C) gStereoW2C = static_cast<Array<UnityEngine::Matrix4x4>*>(ArrayW<UnityEngine::Matrix4x4>(static_cast<il2cpp_array_size_t>(2)));
    if (!gStereoC2W) gStereoC2W = static_cast<Array<UnityEngine::Matrix4x4>*>(ArrayW<UnityEngine::Matrix4x4>(static_cast<il2cpp_array_size_t>(2)));
    if (!gStereoCProj) gStereoCProj = static_cast<Array<UnityEngine::Matrix4x4>*>(ArrayW<UnityEngine::Matrix4x4>(static_cast<il2cpp_array_size_t>(2)));
    if (!gStereoCInvProj) gStereoCInvProj = static_cast<Array<UnityEngine::Matrix4x4>*>(ArrayW<UnityEngine::Matrix4x4>(static_cast<il2cpp_array_size_t>(2)));
    if (!gStereoSOff) gStereoSOff = static_cast<Array<UnityEngine::Vector4>*>(ArrayW<UnityEngine::Vector4>(static_cast<il2cpp_array_size_t>(2)));
    bool const recheck = (gStereoValidateLastFrame < 0 || frame < gStereoValidateLastFrame || frame - gStereoValidateLastFrame >= 60);
    if (recheck) {
      gStereoValidateLastFrame = frame;
      auto existingInvP = UnityEngine::Shader::GetGlobalMatrixArray(gIdStereoCInvProj);
      gStereoInvProjValid = existingInvP && existingInvP.size() >= 2 &&
                            (std::fabs(existingInvP[0].m00) > 1e-6f || std::fabs(existingInvP[1].m00) > 1e-6f);
      auto existingScaleOff = UnityEngine::Shader::GetGlobalVectorArray(gIdStereoScaleOff);
      gStereoScaleOffValid = existingScaleOff && existingScaleOff.size() >= 2 &&
                             (existingScaleOff[0].x != 0.0f || existingScaleOff[0].y != 0.0f ||
                              existingScaleOff[1].x != 0.0f || existingScaleOff[1].y != 0.0f);
    }
    bool const needInvP = !gStereoInvProjValid;
    bool const needScaleOff = !gStereoScaleOffValid;
    auto w2c = ArrayW<UnityEngine::Matrix4x4>(gStereoW2C.ptr());
    auto c2w = ArrayW<UnityEngine::Matrix4x4>(gStereoC2W.ptr());
    auto cproj = ArrayW<UnityEngine::Matrix4x4>(gStereoCProj.ptr());
    auto cinvproj = ArrayW<UnityEngine::Matrix4x4>(gStereoCInvProj.ptr());
    auto soff = ArrayW<UnityEngine::Vector4>(gStereoSOff.ptr());
    // unity_StereoCameraProjection / InvProjection use Unity's camera projection
    // convention (matching SeparateEye::UpdateStereo), NOT GL::GetGPUProjectionMatrix
    // (which applies to unity_StereoMatrixP / unity_StereoMatrixVP).
    for (int eye = 0; eye < 2; ++eye) {
      auto const e = eye == 0 ? UnityEngine::Camera_StereoscopicEye::Left : UnityEngine::Camera_StereoscopicEye::Right;
      UnityEngine::Matrix4x4 const view = main->GetStereoViewMatrix(e);
      UnityEngine::Matrix4x4 const proj = main->GetStereoProjectionMatrix(e);
      w2c[eye] = view;
      c2w[eye] = UnityEngine::Matrix4x4::Inverse(view);
      cproj[eye] = proj;
      if (needInvP) cinvproj[eye] = UnityEngine::Matrix4x4::Inverse(proj);
      if (needScaleOff) soff[eye] = UnityEngine::Vector4(1.0f, 1.0f, 0.0f, 0.0f);
    }
    UnityEngine::Shader::SetGlobalMatrixArray(gIdStereoW2C, w2c);
    UnityEngine::Shader::SetGlobalMatrixArray(gIdStereoC2W, c2w);
    UnityEngine::Shader::SetGlobalMatrixArray(gIdStereoCProj, cproj);
    if (needInvP) UnityEngine::Shader::SetGlobalMatrixArray(gIdStereoCInvProj, cinvproj);
    if (needScaleOff) UnityEngine::Shader::SetGlobalVectorArray(gIdStereoScaleOff, soff);
  } catch (...) {
  }
}

void RunOneShotRtReadbackDiagnostics(int frame) {
  if (gMapFirstFrame < 0 || frame < gMapFirstFrame + 30) return;
  using GF = UnityEngine::Experimental::Rendering::GraphicsFormat;
  using GFU = UnityEngine::Experimental::Rendering::GraphicsFormatUsage;
  auto readRowOrPixel = [](UnityEngine::RenderTexture* rt, char const* label, bool readRows) {
    if (!IsManagedAlive(rt) || !rt->IsCreated()) return;
    int const w = rt->get_width();
    int const h = rt->get_height();
    if (w < 2 || h < 1) return;
    GF const gf = rt->get_graphicsFormat();
    if (!UnityEngine::SystemInfo::IsFormatSupported(gf, GFU::ReadPixels)) {
      PaperLogger.info("Vivify URP RT readback '{}': {}x{} gf={} sRGB={} mip={} ReadPixels unsupported",
                       label, w, h, gf.value__, rt->get_sRGB(), rt->get_useMipMap());
      return;
    }
    UnityEngine::TextureFormat fmt = UnityEngine::TextureFormat::RGBA32;
    if ((gf.value__ == GF::R32G32B32A32_SFloat.value__ || gf.value__ == GF::R16G16B16A16_SFloat.value__) &&
        UnityEngine::SystemInfo::IsFormatSupported(gf, GFU::ReadPixels)) {
      fmt = UnityEngine::TextureFormat::RGBAFloat;
    }
    auto previous = UnityEngine::RenderTexture::get_active();
    UnityEngine::Texture2D* reader = nullptr;
    try {
      int const cols = readRows ? std::min(6, w) : 1;
      reader = UnityEngine::Texture2D::New_ctor(cols, 1, fmt, false);
      if (!IsManagedAlive(reader)) {
        UnityEngine::RenderTexture::set_active(previous);
        return;
      }
      UnityEngine::RenderTexture::set_active(rt);
      if (readRows) {
        int const rows = std::min(3, h);
        std::string summary;
        for (int r = 0; r < rows; ++r) {
          reader->ReadPixels(UnityEngine::Rect(0.0f, static_cast<float>(r), static_cast<float>(cols), 1.0f), 0, 0, false);
          summary += " row" + std::to_string(r) + "[0.." + std::to_string(cols - 1) + "]=";
          for (int c = 0; c < cols; ++c) {
            auto const p = reader->GetPixel(c, 0);
            summary += fmt::format("({:.3f},{:.3f},{:.3f},{:.3f})", p.r, p.g, p.b, p.a);
          }
        }
        PaperLogger.info("Vivify URP RT readback '{}' ('{}'): {}x{} gf={} sRGB={} mip={}{}",
                         label, std::string(rt->get_name()), w, h, gf.value__, rt->get_sRGB(), rt->get_useMipMap(),
                         summary);
      } else {
        int const cx = w / 2;
        int const cy = h / 2;
        reader->ReadPixels(UnityEngine::Rect(static_cast<float>(cx), static_cast<float>(cy), 1.0f, 1.0f), 0, 0, false);
        auto const p = reader->GetPixel(0, 0);
        PaperLogger.info("Vivify URP RT readback '{}' ('{}'): {}x{} gf={} sRGB={} mip={} "
                         "center({},{})=({:.4f},{:.4f},{:.4f},{:.4f})",
                         label, std::string(rt->get_name()), w, h, gf.value__, rt->get_sRGB(), rt->get_useMipMap(),
                         cx, cy, p.r, p.g, p.b, p.a);
      }
    } catch (...) {
      PaperLogger.warn("Vivify URP RT readback '{}' threw (fmt={})", label, fmt.value__);
    }
    UnityEngine::RenderTexture::set_active(previous);
    if (IsManagedAlive(reader)) UnityEngine::Object::Destroy(reader);
  };
  if (!gReadbackLightMeshDone && gDiagLightMeshRt) {
    gReadbackLightMeshDone = true;
    readRowOrPixel(gDiagLightMeshRt.ptr(), "LightMesh", true);
  }
  if (!gReadbackOrthoDone && gDiagOrthoPlayerRt) {
    gReadbackOrthoDone = true;
    readRowOrPixel(gDiagOrthoPlayerRt.ptr(), "OrthoCameraPlayer", false);
  }
}

void LogStereoGlobalsDiagnosticsOnce(UnityEngine::Camera* main, int frame) {
  if (gLoggedStereoGlobals || gMapFirstFrame < 0 || frame < gMapFirstFrame + 5) return;
  gLoggedStereoGlobals = true;
  EnsureBuiltInLightingIds();
  auto vpArr = UnityEngine::Shader::GetGlobalMatrixArray(u"unity_StereoMatrixVP");
  auto vArr = UnityEngine::Shader::GetGlobalMatrixArray(u"unity_StereoMatrixV");
  auto invVArr = UnityEngine::Shader::GetGlobalMatrixArray(u"unity_StereoMatrixInvV");
  auto c2wArr = UnityEngine::Shader::GetGlobalMatrixArray(u"unity_StereoCameraToWorld");
  auto invPArr = UnityEngine::Shader::GetGlobalMatrixArray(u"unity_StereoCameraInvProjection");
  auto scaleOffArr = UnityEngine::Shader::GetGlobalVectorArray(u"unity_StereoScaleOffset");
  auto posArr = UnityEngine::Shader::GetGlobalVectorArray(u"unity_StereoWorldSpaceCameraPos");
  auto matVal = [](ArrayW<UnityEngine::Matrix4x4> arr, int idx, int field) -> float {
    if (!arr || idx >= static_cast<int>(arr.size())) return 0.0f;
    return field == 0 ? arr[idx].m00 : arr[idx].m03;
  };
  auto vecVal = [](ArrayW<UnityEngine::Vector4> arr, int idx, int comp) -> float {
    if (!arr || idx >= static_cast<int>(arr.size())) return 0.0f;
    return comp == 0 ? arr[idx].x : arr[idx].z;
  };
  int const vpN = vpArr ? static_cast<int>(vpArr.size()) : 0;
  int const vN = vArr ? static_cast<int>(vArr.size()) : 0;
  int const invVN = invVArr ? static_cast<int>(invVArr.size()) : 0;
  int const c2wN = c2wArr ? static_cast<int>(c2wArr.size()) : 0;
  int const invPN = invPArr ? static_cast<int>(invPArr.size()) : 0;
  int const soN = scaleOffArr ? static_cast<int>(scaleOffArr.size()) : 0;
  int const posN = posArr ? static_cast<int>(posArr.size()) : 0;
  auto const monoVp = UnityEngine::Shader::GetGlobalMatrix(u"unity_MatrixVP");
  bool const hasOpaque = IsManagedAlive(UnityEngine::Shader::GetGlobalTexture(gIdCameraOpaqueTexture).unsafe_ptr());
  bool const hasMps = IsManagedAlive(UnityEngine::Shader::GetGlobalTexture(gIdMpsGrab).unsafe_ptr());
  bool const hasScene = IsManagedAlive(UnityEngine::Shader::GetGlobalTexture(gIdSceneColor).unsafe_ptr());
  std::string const depthDesc = DescribeGlobalTex(u"_CameraDepthTexture");
  std::string const grabDesc = DescribeGlobalTex(u"_GrabTexture");
  int reqColor = -1, reqDepth = -1;
  if (IsManagedAlive(main)) {
    auto addData = UnityEngine::Rendering::Universal::CameraExtensions::GetUniversalAdditionalCameraData(main).unsafe_ptr();
    if (IsManagedAlive(addData)) {
      reqColor = addData->get_requiresColorOption().value__;
      reqDepth = addData->get_requiresDepthOption().value__;
    }
  }
  PaperLogger.info(
      "Vivify URP diagnostics: VP[{}]=({:.3f},{:.3f}) V[{}].m03=({:.3f},{:.3f}) invV[{}].m03=({:.3f},{:.3f}) "
      "c2w[{}].m03=({:.3f},{:.3f}) invP[{}].m00=({:.3f},{:.3f}) scaleOff[{}]=({:.2f},{:.2f}; {:.2f},{:.2f}) "
      "camPos[{}].x=({:.3f},{:.3f}) monoVP.m00={:.3f}; opaque={} _MPSGrab={} _SceneColor={} "
      "_CameraDepthTexture={} _GrabTexture={} mapHasGrabs={} reqColor={} reqDepth={}",
      vpN, matVal(vpArr, 0, 0), matVal(vpArr, 1, 0),
      vN, matVal(vArr, 0, 1), matVal(vArr, 1, 1),
      invVN, matVal(invVArr, 0, 1), matVal(invVArr, 1, 1),
      c2wN, matVal(c2wArr, 0, 1), matVal(c2wArr, 1, 1),
      invPN, matVal(invPArr, 0, 0), matVal(invPArr, 1, 0),
      soN, vecVal(scaleOffArr, 0, 0), vecVal(scaleOffArr, 0, 1), vecVal(scaleOffArr, 1, 0), vecVal(scaleOffArr, 1, 1),
      posN, vecVal(posArr, 0, 0), vecVal(posArr, 1, 0), monoVp.m00,
      hasOpaque, hasMps, hasScene, depthDesc, grabDesc, gMapHasGrabs, reqColor, reqDepth);
}
}  // namespace

MAKE_HOOK_MATCH(MainEffectRendererFeature_AddRenderPasses, &GlobalNamespace::MainEffectRendererFeature::AddRenderPasses, void,
                GlobalNamespace::MainEffectRendererFeature* self, UnityEngine::Rendering::Universal::ScriptableRenderer* renderer,
                by_ref<UnityEngine::Rendering::Universal::RenderingData> renderingData) {
  VivifyPart("MainEffectRendererFeature.AddRenderPasses", [&] {
    // Do NOT read renderingData->cameraData.get_camera(): under IL2CPP in 1.45.3
    // it returns a corrupt pointer (SIGSEGV reading "rClipPla"). gUrpCamera is
    // recorded from UniversalCameraData in RenderSingleCamera instead.
    SyncUrpBuiltInShaderTags(renderer, Runtime::Instance().GetCurrentBeatmapData() != nullptr);
  });
  MainEffectRendererFeature_AddRenderPasses(self, renderer, renderingData);
}

namespace {
struct UrpResolvedTexture {
  UnityEngine::RenderTexture* rt = nullptr;
  UnityEngine::Rendering::RenderTargetIdentifier targetId{};
  bool hasTargetId = false;
  UnityEngine::RenderTextureDescriptor desc{};
  bool hasDesc = false;
  bool validHandle = false;
  bool isBuiltin = false;
  bool gotRegistry = false;
  bool gotRtHandle = false;
  bool gotRt = false;
  bool gotExt = false;
  int32_t nameIdType = 0;
  int32_t nameIdInstance = 0;
  int rtW = 0, rtH = 0, rtDepth = 0, rtMsaa = 0, rtFmt = 0;
};

// Resolve RenderGraph TextureHandle safely via RenderGraphResourceRegistry.
// Never use TextureHandle implicit casts: bs-cordl 4503 omits return-type
// matching in find_method, so all op_Implicit overloads return RenderTargetIdentifier.
UrpResolvedTexture ResolveUrpTextureHandle(UnityEngine::Rendering::RenderGraphModule::TextureHandle handle) {
  UrpResolvedTexture res{};
  res.validHandle = handle.IsValid();
  res.isBuiltin = handle.IsBuiltin();
  if (!res.validHandle) return res;
  auto* registry = UnityEngine::Rendering::RenderGraphModule::RenderGraphResourceRegistry::get_current();
  if (registry == nullptr) return res;
  res.gotRegistry = true;
  try {
    auto* rtHandle = registry->GetTexture(
        by_ref<UnityEngine::Rendering::RenderGraphModule::TextureHandle const>(handle));
    if (rtHandle != nullptr) {
      res.gotRtHandle = true;
      res.targetId = rtHandle->get_nameID();
      res.hasTargetId = true;
      res.nameIdType = res.targetId.m_Type.value__;
      res.nameIdInstance = res.targetId.m_InstanceID;
      auto* rawRt = rtHandle->get_rt().unsafe_ptr();
      auto* castRt = rawRt ? il2cpp_utils::try_cast<UnityEngine::RenderTexture>(rawRt).value_or(nullptr) : nullptr;
      if (IsManagedAlive(castRt)) {
        res.rt = castRt;
        res.gotRt = true;
        res.desc = castRt->get_descriptor();
        res.hasDesc = true;
      } else {
        auto* ext = rtHandle->___m_ExternalTexture.unsafe_ptr();
        auto* castExt = ext ? il2cpp_utils::try_cast<UnityEngine::RenderTexture>(ext).value_or(nullptr) : nullptr;
        if (IsManagedAlive(castExt)) {
          res.rt = castExt;
          res.gotExt = true;
          res.desc = castExt->get_descriptor();
          res.hasDesc = true;
        }
      }
    }
  } catch (...) {
  }
  if (!res.hasDesc) {
    try {
      UnityEngine::Rendering::RenderGraphModule::RenderTargetInfo rtInfo{};
      registry->GetRenderTargetInfo(
          by_ref<UnityEngine::Rendering::RenderGraphModule::ResourceHandle const>(handle.handle),
          by_ref<UnityEngine::Rendering::RenderGraphModule::RenderTargetInfo>(rtInfo));
      res.rtW = rtInfo.width;
      res.rtH = rtInfo.height;
      res.rtDepth = rtInfo.volumeDepth;
      res.rtMsaa = rtInfo.msaaSamples;
      res.rtFmt = rtInfo.format.value__;
      if (rtInfo.width > 0 && rtInfo.height > 0) {
        UnityEngine::RenderTextureDescriptor d{};
        d._ctor(rtInfo.width, rtInfo.height, rtInfo.format, 0);
        d.set_volumeDepth(std::max(1, rtInfo.volumeDepth));
        d.set_msaaSamples(std::max(1, rtInfo.msaaSamples));
        d.set_dimension(rtInfo.volumeDepth > 1 ? UnityEngine::Rendering::TextureDimension::Tex2DArray
                                               : UnityEngine::Rendering::TextureDimension::Tex2D);
        res.desc = d;
        res.hasDesc = true;
      }
    } catch (...) {
    }
  }
  return res;
}
}  // namespace

MAKE_HOOK_MATCH(MainEffectPostRenderPass_ExecutePyramidBloomPass, &GlobalNamespace::MainEffectPostRenderPass::ExecutePyramidBloomPass,
                void, GlobalNamespace::MainEffectPostRenderPass_PassData* data,
                UnityEngine::Rendering::RenderGraphModule::UnsafeGraphContext* context) {
  VivifyPart("MainEffectPostRenderPass.ExecutePyramidBloomPass", [&] {
    auto& runtime = Runtime::Instance();
    if (!IsUrpMainCamera() || data == nullptr || context == nullptr) {
      if (runtime.GetCurrentBeatmapData() != nullptr && !IsUrpMainCamera() && !gLoggedUrpMainMismatch) {
        gLoggedUrpMainMismatch = true;
        auto* main = VivifyMainCamera();
        auto mainGo = IsManagedAlive(main) ? main->get_gameObject().unsafe_ptr() : nullptr;
        PaperLogger.warn("Vivify URP: ExecutePyramidBloomPass camera mismatch: gUrpCamera={} ('{}') vs main={} ('{}')",
                         static_cast<void*>(gUrpCamera), gUrpCameraName,
                         static_cast<void*>(main), IsManagedAlive(mainGo) ? std::string(mainGo->get_name()) : std::string("<null>"));
      }
      runtime.RecordScreenEffects(nullptr, nullptr, 0);  // still frees last frame's temporaries
      return;
    }
    auto* commands = UnityEngine::Rendering::CommandBufferHelpers::GetNativeCommandBuffer(context->cmd);
    auto active = ResolveUrpTextureHandle(data->activeColorTexture);
    if (!gLoggedUrpActiveColorDiag && runtime.GetCurrentBeatmapData() != nullptr) {
      gLoggedUrpActiveColorDiag = true;
      auto copy = ResolveUrpTextureHandle(data->copyColor);
      PaperLogger.info("Vivify URP activeColorTexture: valid={} builtin={} reg={} rtHandle={} rt={} ext={} "
                       "nameIdType={} inst={} info={}x{}x{} msaa={} fmt={}; copyColor valid={} rt={}",
                       active.validHandle, active.isBuiltin, active.gotRegistry, active.gotRtHandle,
                       active.gotRt, active.gotExt, active.nameIdType, active.nameIdInstance,
                       active.rtW, active.rtH, active.rtDepth, active.rtMsaa, active.rtFmt,
                       copy.validHandle, copy.gotRt);
    }
    if (!IsManagedAlive(active.rt) && !(active.hasTargetId && active.hasDesc) &&
        runtime.GetCurrentBeatmapData() != nullptr && !gLoggedUrpNullColor) {
      gLoggedUrpNullColor = true;
      PaperLogger.warn("Vivify URP: activeColorTexture resolved to neither RenderTexture nor target/desc "
                       "(valid={} builtin={} reg={} rtHandle={} rt={} ext={} nameIdType={} inst={} info={}x{}x{})",
                       active.validHandle, active.isBuiltin, active.gotRegistry, active.gotRtHandle,
                       active.gotRt, active.gotExt, active.nameIdType, active.nameIdInstance,
                       active.rtW, active.rtH, active.rtDepth);
    }
    if (runtime.GetCurrentBeatmapData() != nullptr && runtime.IsPauseMenuActive() &&
        !gLoggedPauseCenterReadback && IsManagedAlive(active.rt) && active.rt->IsCreated() &&
        ++gPauseDiagFrames >= 2) {
      gLoggedPauseCenterReadback = true;
      using GFU = UnityEngine::Experimental::Rendering::GraphicsFormatUsage;
      auto const gf = active.rt->get_graphicsFormat();
      if (UnityEngine::SystemInfo::IsFormatSupported(gf, GFU::ReadPixels)) {
        auto previous = UnityEngine::RenderTexture::get_active();
        UnityEngine::Texture2D* reader = nullptr;
        try {
          reader = UnityEngine::Texture2D::New_ctor(1, 1, UnityEngine::TextureFormat::RGBA32, false);
          if (IsManagedAlive(reader)) {
            int const w = active.rt->get_width();
            int const h = active.rt->get_height();
            UnityEngine::RenderTexture::set_active(active.rt);
            reader->ReadPixels(UnityEngine::Rect(0.0f, 0.0f, 1.0f, 1.0f), 0, 0, false);
            auto const corner = reader->GetPixel(0, 0);
            reader->ReadPixels(UnityEngine::Rect(static_cast<float>(w / 2), static_cast<float>(h / 2), 1.0f, 1.0f), 0, 0, false);
            auto const center = reader->GetPixel(0, 0);
            PaperLogger.info("Vivify URP pause readback '{}': {}x{} gf={} corner=({:.3f},{:.3f},{:.3f},{:.3f}) center=({:.3f},{:.3f},{:.3f},{:.3f})",
                             std::string(active.rt->get_name()), w, h, gf.value__,
                             corner.r, corner.g, corner.b, corner.a,
                             center.r, center.g, center.b, center.a);
          }
        } catch (...) {
          PaperLogger.warn("Vivify URP pause readback threw");
        }
        UnityEngine::RenderTexture::set_active(previous);
        if (IsManagedAlive(reader)) UnityEngine::Object::Destroy(reader);
      }
    }
    AliasOpaqueTextureForGrabs();
    // The Separate-Eye Renderer's two eye images, drawn before the frame
    // (UrpPrepareFrame), go into the main image first.
    if (IsManagedAlive(active.rt)) {
      SeparateEye::NoteUrpPostPass(gUrpCamera, active.rt);
      SeparateEye::UrpPresent(commands, active.rt);
    } else if (active.hasDesc && active.hasTargetId) {
      SeparateEye::NoteUrpPostPassDescriptor(gUrpCamera, active.desc);
      SeparateEye::UrpPresentTarget(commands, active.targetId, "CameraTarget");
    } else {
      SeparateEye::NoteUrpPostPass(gUrpCamera, nullptr);
    }
    // All of the map's effects go before the game's bloom: where the game
    // writes its result is not known here, and effects drawn into a texture
    // it no longer reads would be lost. A post-bloom effect gets bloom over
    // it instead.
    if (!runtime.HasScreenEffects(0)) {
      runtime.RecordScreenEffects(nullptr, nullptr, 0);
      return;
    }
    if (IsManagedAlive(active.rt)) {
      runtime.RecordScreenEffects(commands, active.rt, 0);
    } else if (active.hasTargetId && active.hasDesc) {
      runtime.RecordScreenEffectsTarget(commands, active.targetId, active.desc, 0);
    } else {
      runtime.RecordScreenEffects(nullptr, nullptr, 0);
    }
    if (!gReportedUrpEffects) {
      gReportedUrpEffects = true;
      PaperLogger.info("Vivify screen effects (URP): recorded into the game's post-processing pass on '{}'",
                       IsManagedAlive(active.rt) ? std::string(active.rt->get_name())
                                                 : (active.hasTargetId ? std::string("<CameraTarget>")
                                                                       : std::string("<no colour texture>")));
    }
  });
  MainEffectPostRenderPass_ExecutePyramidBloomPass(data, context);
}

MAKE_HOOK_MATCH(CopyColorPass_AddDownsampleAndCopyColorRenderPass,
                &UnityEngine::Rendering::Universal::Internal::CopyColorPass::AddDownsampleAndCopyColorRenderPass,
                void,
                UnityEngine::Rendering::Universal::Internal::CopyColorPass* self,
                UnityEngine::Rendering::RenderGraphModule::RenderGraph* renderGraph,
                by_ref<UnityEngine::Rendering::RenderGraphModule::TextureHandle const> destination,
                by_ref<UnityEngine::Rendering::RenderGraphModule::TextureHandle const> source,
                bool useProceduralBlit,
                StringW passName) {
  VivifyPart("CopyColorPass.AddDownsampleAndCopyColorRenderPass", [&] {
    int const activeEye = SeparateEye::UrpActiveEyeIndex();
    bool const isEyeCam = (activeEye == 0 || activeEye == 1);
    if ((IsUrpMainCamera() || isEyeCam) && gMapHasGrabs) {
      int const frame = UnityEngine::Time::get_frameCount();
      if (isEyeCam) {
        gLastEyeCopyColorDestHandle[activeEye] = *destination;
        gLastEyeCopyColorDestFrame[activeEye] = frame;
      } else {
        gLastCopyColorDestHandle = *destination;
        gLastCopyColorDestFrame = frame;
      }
    }
  });
  CopyColorPass_AddDownsampleAndCopyColorRenderPass(self, renderGraph, destination, source, useProceduralBlit, passName);
}

MAKE_HOOK_MATCH(CopyColorPass_ExecutePass,
                &UnityEngine::Rendering::Universal::Internal::CopyColorPass::ExecutePass,
                void,
                UnityEngine::Rendering::RasterCommandBuffer* cmd,
                UnityEngine::Rendering::Universal::Internal::CopyColorPass_PassData* passData,
                UnityEngine::Rendering::RTHandle* source,
                bool useDrawProceduralBlit) {
  CopyColorPass_ExecutePass(cmd, passData, source, useDrawProceduralBlit);
  VivifyPart("CopyColorPass.ExecutePass", [&] {
    int const activeEye = SeparateEye::UrpActiveEyeIndex();
    bool const isEyeCam = (activeEye == 0 || activeEye == 1);
    if ((!IsUrpMainCamera() && !isEyeCam) || !gMapHasGrabs || cmd == nullptr || passData == nullptr) return;
    EnsureBuiltInLightingIds();
    RefreshGrabAliasIds(Runtime::Instance());
    auto dest = ResolveUrpTextureHandle(passData->___destination);
    int const frame = UnityEngine::Time::get_frameCount();
    auto const& fallbackHandle = isEyeCam ? gLastEyeCopyColorDestHandle[activeEye] : gLastCopyColorDestHandle;
    int const fallbackFrame = isEyeCam ? gLastEyeCopyColorDestFrame[activeEye] : gLastCopyColorDestFrame;
    if (!IsManagedAlive(dest.rt) && fallbackFrame >= frame - 1) {
      dest = ResolveUrpTextureHandle(fallbackHandle);
    }
    if (!IsManagedAlive(dest.rt)) {
      if (!isEyeCam && !gLoggedCopyColorMiss) {
        gLoggedCopyColorMiss = true;
        auto cached = ResolveUrpTextureHandle(fallbackHandle);
        PaperLogger.warn("Vivify URP CopyColorPass: destination unresolved (cached valid={} rtHandle={} rt={} nameIdType={} hasTargetId={})",
                         cached.validHandle, cached.gotRtHandle, cached.gotRt, cached.nameIdType, cached.hasTargetId);
      }
      return;
    }
    auto destId = UnityEngine::Rendering::RenderTargetIdentifier::op_Implicit___UnityEngine__Rendering__RenderTargetIdentifier(dest.rt);
    auto d = dest.rt->get_descriptor();
    bool const destIsArray = (d.get_dimension() == UnityEngine::Rendering::TextureDimension::Tex2DArray);
    if (destIsArray) destId.m_DepthSlice = -1;
    UnityEngine::Vector4 const texelSize = MakeTexelSize(d.get_width(), d.get_height());
    auto* nativeCmd = cmd->___m_WrappedCommandBuffer;
    auto const& aliasIds = isEyeCam ? gEyeGrabAliasIds[activeEye] : gMainGrabAliasIds;
    for (auto const& alias : aliasIds) {
      if (!isEyeCam && destIsArray && gMonoGrabAliasIds.contains(alias.texId)) continue;
      if (nativeCmd != nullptr) {
        nativeCmd->SetGlobalTexture(alias.texId, destId);
        nativeCmd->SetGlobalVector(alias.texelSizeId, texelSize);
      }
      UnityEngine::Shader::SetGlobalTexture(alias.texId, dest.rt);
      UnityEngine::Shader::SetGlobalVector(alias.texelSizeId, texelSize);
      gAliasedGrabIds.insert(alias.texId);
      gAliasedGrabTexelIds.insert(alias.texelSizeId);
    }
    if (!isEyeCam) gLastOpaqueAliasTex = dest.rt;
    gAliasedGrabTextures = true;
    if (isEyeCam) {
      if (!gLoggedEyeCopyColorAlias[activeEye]) {
        gLoggedEyeCopyColorAlias[activeEye] = true;
        PaperLogger.info("Vivify URP CopyColorPass (eye {}): aliased '{}' ({}x{}x{}, dim={}, msaa={}) -> {} grab ID(s) incl. __VivifyEye{}",
                         activeEye, std::string(dest.rt->get_name()), d.get_width(), d.get_height(), d.get_volumeDepth(),
                         d.get_dimension().value__, d.get_msaaSamples(), aliasIds.size(), activeEye);
      }
    } else if (!gLoggedCopyColorAlias) {
      gLoggedCopyColorAlias = true;
      std::string const depthDesc = DescribeGlobalTex(u"_CameraDepthTexture");
      PaperLogger.info("Vivify URP CopyColorPass: aliased '{}' ({}x{}x{}, dim={}, msaa={}) -> {} grab ID(s) (mono aliases {}); _CameraDepthTexture={}",
                       std::string(dest.rt->get_name()), d.get_width(), d.get_height(), d.get_volumeDepth(),
                       d.get_dimension().value__, d.get_msaaSamples(), aliasIds.size(),
                       destIsArray ? "skipped for Tex2DArray" : "bound", depthDesc);
      if (destIsArray) {
        auto* depthTex = UnityEngine::Shader::GetGlobalTexture(u"_CameraDepthTexture").unsafe_ptr();
        if (!IsManagedAlive(depthTex) ||
            depthTex->get_dimension().value__ != UnityEngine::Rendering::TextureDimension::Tex2DArray.value__) {
          PaperLogger.warn("Vivify URP: _CameraDepthTexture is {} during multiview grab render; no Tex2DArray depth texture available yet",
                           depthDesc);
        }
      }
    }
  });
}

MAKE_HOOK_MATCH(CopyDepthPass_ExecutePass,
                &UnityEngine::Rendering::Universal::Internal::CopyDepthPass::ExecutePass,
                void,
                UnityEngine::Rendering::RasterCommandBuffer* cmd,
                UnityEngine::Rendering::Universal::Internal::CopyDepthPass_PassData* passData,
                UnityEngine::Rendering::RTHandle* source,
                bool yflip) {
  CopyDepthPass_ExecutePass(cmd, passData, source, yflip);
  VivifyPart("CopyDepthPass.ExecutePass", [&] {
    if (!IsUrpMainCamera() || !Runtime::Instance().MapShadersNeedSceneDepth().value_or(false) ||
        cmd == nullptr || passData == nullptr) {
      return;
    }
    EnsureBuiltInLightingIds();
    auto dest = ResolveUrpTextureHandle(passData->___destination);
    if (!IsManagedAlive(dest.rt)) {
      if (!gLoggedCopyDepthMiss) {
        gLoggedCopyDepthMiss = true;
        PaperLogger.warn("Vivify URP CopyDepthPass: destination unresolved (valid={} rtHandle={} rt={} nameIdType={} hasTargetId={})",
                         dest.validHandle, dest.gotRtHandle, dest.gotRt, dest.nameIdType, dest.hasTargetId);
      }
      return;
    }
    auto destId = UnityEngine::Rendering::RenderTargetIdentifier::op_Implicit___UnityEngine__Rendering__RenderTargetIdentifier(dest.rt);
    auto d = dest.rt->get_descriptor();
    bool const destIsArray = (d.get_dimension() == UnityEngine::Rendering::TextureDimension::Tex2DArray);
    if (destIsArray) destId.m_DepthSlice = -1;
    auto* nativeCmd = cmd->___m_WrappedCommandBuffer;
    if (nativeCmd != nullptr) nativeCmd->SetGlobalTexture(gIdCameraDepthTexture, destId);
    UnityEngine::Shader::SetGlobalTexture(gIdCameraDepthTexture, dest.rt);
    if (!gLoggedCopyDepthAlias) {
      gLoggedCopyDepthAlias = true;
      PaperLogger.info("Vivify URP CopyDepthPass: bound '{}' ({}x{}x{}, dim={}, msaa={}) -> _CameraDepthTexture",
                       std::string(dest.rt->get_name()), d.get_width(), d.get_height(), d.get_volumeDepth(),
                       d.get_dimension().value__, d.get_msaaSamples());
    }
  });
}

MAKE_HOOK_MATCH(DrawObjectsPass_CanDisableZWrite,
                &UnityEngine::Rendering::Universal::Internal::DrawObjectsPass::CanDisableZWrite,
                bool,
                UnityEngine::Rendering::Universal::UniversalCameraData* cameraData,
                bool isOpaque) {
  bool const result = DrawObjectsPass_CanDisableZWrite(cameraData, isOpaque);
  bool suppress = false;
  VivifyPart("DrawObjectsPass.CanDisableZWrite", [&] {
    if (result && Runtime::Instance().GetCurrentBeatmapData() != nullptr) {
      suppress = true;
      if (!gLoggedDepthPrimingSuppressed) {
        gLoggedDepthPrimingSuppressed = true;
        PaperLogger.info("Vivify URP: suppressed DrawObjectsPass.CanDisableZWrite (isOpaque={}) so legacy shaders keep depth writes/tests",
                         isOpaque);
      }
    }
  });
  return suppress ? false : result;
}

MAKE_HOOK_MATCH(UniversalRenderer_SetupRenderGraphLights,
                &UnityEngine::Rendering::Universal::UniversalRenderer::SetupRenderGraphLights,
                void,
                UnityEngine::Rendering::Universal::UniversalRenderer* self,
                UnityEngine::Rendering::RenderGraphModule::RenderGraph* renderGraph,
                UnityEngine::Rendering::Universal::UniversalRenderingData* renderingData,
                UnityEngine::Rendering::Universal::UniversalCameraData* cameraData,
                UnityEngine::Rendering::Universal::UniversalLightData* lightData) {
  VivifyPart("UniversalRenderer.SetupRenderGraphLights", [&] {
    if (Runtime::Instance().GetCurrentBeatmapData() == nullptr || cameraData == nullptr || lightData == nullptr) return;
    auto* cam = cameraData->camera.unsafe_ptr();
    if (!IsManagedAlive(cam) || cam != VivifyMainCamera()) return;
    auto lights = lightData->___visibleLights;
    int const idx = lightData->___mainLightIndex;
    int const frame = UnityEngine::Time::get_frameCount();
    if (lights.get_IsCreated() && idx >= 0 && idx < lights.get_Length()) {
      auto vl = lights.get_Item(idx);
      if (vl.m_LightType.value__ == UnityEngine::LightType::Directional.value__) {
        auto const fwd4 = vl.m_LocalToWorldMatrix.GetColumn(2);
        UnityEngine::Vector4 pos(-FiniteOrZero(fwd4.x), -FiniteOrZero(fwd4.y), -FiniteOrZero(fwd4.z), 0.0f);
        // VisibleLight.finalColor is already intensity-scaled in the active color space.
        UnityEngine::Vector4 col(std::max(0.0f, FiniteOrZero(vl.m_FinalColor.r)),
                                 std::max(0.0f, FiniteOrZero(vl.m_FinalColor.g)),
                                 std::max(0.0f, FiniteOrZero(vl.m_FinalColor.b)),
                                 1.0f);
        gUrpMainLightFallback = {true, frame, pos, col};
        return;
      }
    }
    gUrpMainLightFallback.valid = false;
  });
  UniversalRenderer_SetupRenderGraphLights(self, renderGraph, renderingData, cameraData, lightData);
}

// IL2CPP 1.45.3 dead-arg-eliminated objectsWithErrorRendererList (x3 is null at
// the call site). Because RendererList is 0x18 bytes (> 16, non-HFA), ARM64
// AAPCS64 passes both args as indirect pointers; forward them verbatim instead
// of copying RendererList by value.
static_assert(sizeof(UnityEngine::Rendering::RendererList) > 16,
              "RendererList must be passed indirectly on ARM64 AAPCS64");
MAKE_HOOK(
    DrawObjectsPass_ExecutePass,
    (::i2c::metadata_getter<
        &UnityEngine::Rendering::Universal::Internal::DrawObjectsPass::ExecutePass>::method_info()),
    void,
    UnityEngine::Rendering::RasterCommandBuffer* cmd,
    UnityEngine::Rendering::Universal::Internal::DrawObjectsPass_PassData* data,
    void* rendererListPtr,
    void* objectsWithErrorRendererListPtr,
    bool yFlip) {
  VivifyPart("DrawObjectsPass.ExecutePass", [&] {
    if (!gUrpVertexLitCamera || cmd == nullptr || data == nullptr) return;
    int const passBit = data->___isOpaque ? 1 : 2;
    if ((gLoggedLightMeshProjMask & passBit) == 0 && ContainsIgnoreCase(gUrpVertexLitCamName, "lightmesh")) {
      gLoggedLightMeshProjMask |= passBit;
      auto const projParams = UnityEngine::Shader::GetGlobalVector(u"_ProjectionParams");
      auto const orthoParams = UnityEngine::Shader::GetGlobalVector(u"unity_OrthoParams");
      PaperLogger.info("Vivify URP LightMeshCam diag: cam='{}' yFlip={} isOpaque={} _ProjectionParams.x={:.2f} "
                       "unity_OrthoParams=({:.2f},{:.2f},{:.2f},{:.2f}) clearEntries={}",
                       gUrpVertexLitCamName, yFlip, static_cast<bool>(data->___isOpaque),
                       projParams.x, orthoParams.x, orthoParams.y, orthoParams.z, orthoParams.w,
                       gVertexLitMultiPassClear.size());
    }
    if (data->___isOpaque || gVertexLitMultiPassClear.empty()) {
      return;
    }
    for (auto const& entry : gVertexLitMultiPassClear) {
      auto* r = entry.renderer ? entry.renderer.ptr() : nullptr;
      auto* m = entry.material ? entry.material.ptr() : nullptr;
      if (!IsManagedAlive(r) || !IsManagedAlive(m)) continue;
      // If we couldn't hide the renderer on layer 31, the original RendererList draws pass 0.
      int const startPass = entry.hidLayer ? 0 : 1;
      for (int p = startPass; p < entry.vertexPassCount; ++p) {
        cmd->DrawRenderer(r, m, 0, p);
      }
      if (!gLoggedLightMeshClearMultiPass) {
        gLoggedLightMeshClearMultiPass = true;
        PaperLogger.info("Vivify URP: drew LightMeshClear '{}' passes {}..{} on VertexLit camera '{}' (hidLayer={})",
                         entry.name, startPass, entry.vertexPassCount - 1, gUrpVertexLitCamName, entry.hidLayer);
      }
    }
  });
  DrawObjectsPass_ExecutePass(cmd, data, rendererListPtr, objectsWithErrorRendererListPtr, yFlip);
}

MAKE_HOOK_MATCH(UniversalRenderPipeline_RenderSingleCamera,
                static_cast<void(*)(UnityEngine::Rendering::ScriptableRenderContext,
                                    UnityEngine::Rendering::Universal::UniversalCameraData*)>(
                    &UnityEngine::Rendering::Universal::UniversalRenderPipeline::RenderSingleCamera),
                void,
                UnityEngine::Rendering::ScriptableRenderContext context,
                UnityEngine::Rendering::Universal::UniversalCameraData* cameraData) {
  SingleViewCameraShaders* sv = nullptr;
  CullingCameraController* cull = nullptr;
  MultipassKeywordController* mp = nullptr;
  bool ranSv = false;
  bool ranCull = false;
  bool ranMp = false;
  bool ranProbeSv = false;
  bool ranProbeLegacySv = false;
  UnityEngine::Camera* probeOwner = nullptr;
  bool restoreUrpCamera = false;
  UnityEngine::Camera* prevUrpCamera = gUrpCamera;
  std::string prevUrpCameraName;
  bool restoreVertexLit = false;
  bool prevVertexLit = false;
  std::string prevVertexLitCamName;
  struct SavedTagList {
    System::Collections::Generic::List_1<UnityEngine::Rendering::ShaderTagId>* list = nullptr;
    std::vector<UnityEngine::Rendering::ShaderTagId> tags;
  };
  std::vector<SavedTagList> savedTagLists;
  std::vector<VertexLitClearEntry> prevClearEntries;
  bool const nestedRender = (gUrpRenderDepth > 0);
  ++gUrpRenderDepth;
  VivifyPart("UniversalRenderPipeline.RenderSingleCamera.Pre", [&] {
    auto& runtime = Runtime::Instance();
    if (runtime.GetCurrentBeatmapData() == nullptr) {
      if (gBuiltInLightingSet || gSavedRequiresColor || gSavedRequiresDepth || gSavedCopyDepthMode ||
          gSavedDirectionalKeyword || gAliasedGrabTextures || gCurrentUrpMap != nullptr) {
        ResetBuiltInLightingGlobals();
        prevUrpCamera = nullptr;
      }
      if (cameraData != nullptr) {
        auto* cam = cameraData->camera.unsafe_ptr();
        if (IsManagedAlive(cam) && !IsManagedAlive(cameraData->targetTexture.unsafe_ptr()) && gUrpCamera != cam) {
          if (nestedRender) {
            prevUrpCamera = gUrpCamera;
            prevUrpCameraName = gUrpCameraName;
            restoreUrpCamera = true;
          }
          gUrpCamera = cam;
          if (cam == VivifyMainCamera()) {
            auto go = cam->get_gameObject().unsafe_ptr();
            gUrpCameraName = IsManagedAlive(go) ? std::string(go->get_name()) : std::string("?");
          } else {
            gUrpCameraName.clear();
          }
        }
      }
      return;
    }
    if (cameraData == nullptr) return;
    auto* cam = cameraData->camera.unsafe_ptr();
    if (!IsManagedAlive(cam)) return;
    bool const hasTargetTex = IsManagedAlive(cameraData->targetTexture.unsafe_ptr());
    int const frame = UnityEngine::Time::get_frameCount();
    // Do NOT clear these in PostGuard: URP submits GPU draws after RenderSingleCamera returns.
    SyncBuiltInLightingGlobals(runtime, frame);
    bool const isReflectionCam = (cam->get_cameraType().value__ == 16);
    bool const isMain = !isReflectionCam && (cam == VivifyMainCamera());
    if (isMain && !hasTargetTex) {
      if (nestedRender) {
        prevUrpCamera = gUrpCamera;
        prevUrpCameraName = gUrpCameraName;
        restoreUrpCamera = true;
      }
      gUrpCamera = cam;
      auto go = cam->get_gameObject().unsafe_ptr();
      gUrpCameraName = IsManagedAlive(go) ? std::string(go->get_name()) : std::string("?");
      int const mask = cam->get_cullingMask();
      if (mask != 0) gLastNormalMainMask = mask;
      if (gMapHasGrabs) {
        auto addData = UnityEngine::Rendering::Universal::CameraExtensions::GetUniversalAdditionalCameraData(cam).unsafe_ptr();
        if (IsManagedAlive(addData) &&
            addData->get_requiresColorOption().value__ != UnityEngine::Rendering::Universal::CameraOverrideOption::On.value__) {
          if (!gSavedRequiresColor) {
            gSavedRequiresColor = true;
            gSavedRequiresColorCam = cam;
            gSavedRequiresColorOption = addData->get_requiresColorOption();
          }
          addData->set_requiresColorOption(UnityEngine::Rendering::Universal::CameraOverrideOption::On);
          PaperLogger.info("Vivify URP: enabled requiresColorOption=On on MainCamera for map grab textures");
        }
        AliasOpaqueTextureForGrabs();
      } else if (gSavedRequiresColor) {
        if (gSavedRequiresColorCam && IsManagedAlive(gSavedRequiresColorCam.ptr())) {
          auto addData = UnityEngine::Rendering::Universal::CameraExtensions::GetUniversalAdditionalCameraData(
                             gSavedRequiresColorCam.ptr()).unsafe_ptr();
          if (IsManagedAlive(addData)) addData->set_requiresColorOption(gSavedRequiresColorOption);
        }
        gSavedRequiresColor = false;
        gSavedRequiresColorCam = nullptr;
      }
      if (GetSceneDepthTexture() && runtime.MapShadersNeedSceneDepth().value_or(true)) {
        auto addData = UnityEngine::Rendering::Universal::CameraExtensions::GetUniversalAdditionalCameraData(cam).unsafe_ptr();
        if (IsManagedAlive(addData) &&
            addData->get_requiresDepthOption().value__ != UnityEngine::Rendering::Universal::CameraOverrideOption::On.value__) {
          if (!gSavedRequiresDepth) {
            gSavedRequiresDepth = true;
            gSavedRequiresDepthCam = cam;
            gSavedRequiresDepthOption = addData->get_requiresDepthOption();
          }
          addData->set_requiresDepthOption(UnityEngine::Rendering::Universal::CameraOverrideOption::On);
          PaperLogger.info("Vivify URP: enabled requiresDepthOption=On on MainCamera for map scene depth");
        }
        cameraData->___requiresDepthTexture = true;
        auto universalOpt = il2cpp_utils::try_cast<UnityEngine::Rendering::Universal::UniversalRenderer>(cameraData->___renderer);
        if (universalOpt.has_value() && *universalOpt != nullptr) {
          auto* universal = *universalOpt;
          if (universal->___m_CopyDepthMode.value__ != UnityEngine::Rendering::Universal::CopyDepthMode::AfterOpaques.value__) {
            if (!gSavedCopyDepthMode) {
              gSavedCopyDepthMode = true;
              gSavedCopyDepthRenderer = universal;
              gSavedCopyDepthModeValue = universal->___m_CopyDepthMode;
            }
            universal->___m_CopyDepthMode = UnityEngine::Rendering::Universal::CopyDepthMode::AfterOpaques;
            PaperLogger.info("Vivify URP: set UniversalRenderer.m_CopyDepthMode=AfterOpaques (was {}) for map scene depth",
                             gSavedCopyDepthModeValue.value__);
          }
        }
      } else if (gSavedRequiresDepth || gSavedCopyDepthMode) {
        RestoreRequiresDepthAndCopyDepthMode();
        PaperLogger.info("Vivify URP: restored requiresDepthOption/m_CopyDepthMode (scene depth not needed)");
      }
      SyncMissingUrpStereoGlobals(cam, frame);
      LogStereoGlobalsDiagnosticsOnce(cam, frame);
      RunOneShotRtReadbackDiagnostics(frame);
    } else if (hasTargetTex) {
      SanitizePrefabRenderTarget(cam);
      if (cam->get_renderingPath().value__ == UnityEngine::RenderingPath::VertexLit.value__) {
        EnsureUrpTagIds();
        restoreVertexLit = true;
        prevVertexLit = gUrpVertexLitCamera;
        prevVertexLitCamName = gUrpVertexLitCamName;
        prevClearEntries = std::move(gVertexLitMultiPassClear);
        gVertexLitMultiPassClear.clear();
        gUrpVertexLitCamera = true;
        auto camGo = cam->get_gameObject().unsafe_ptr();
        gUrpVertexLitCamName = IsManagedAlive(camGo) ? std::string(camGo->get_name()) : std::string("?");

        auto universalOpt = il2cpp_utils::try_cast<UnityEngine::Rendering::Universal::UniversalRenderer>(cameraData->___renderer);
        if (universalOpt.has_value() && *universalOpt != nullptr) {
          auto* universal = *universalOpt;
          UnityEngine::Rendering::Universal::Internal::DrawObjectsPass* passes[3] = {
              universal->___m_RenderOpaqueForwardPass,
              universal->___m_RenderOpaqueForwardOnlyPass,
              universal->___m_RenderTransparentForwardPass,
          };
          for (auto* pass : passes) {
            if (pass == nullptr) continue;
            auto* list = pass->___m_ShaderTagIdList;
            if (list == nullptr) continue;
            SavedTagList saved;
            saved.list = list;
            int32_t const count = list->get_Count();
            saved.tags.reserve(static_cast<size_t>(std::max(0, count)));
            for (int32_t i = 0; i < count; ++i) saved.tags.push_back(list->get_Item(i));
            savedTagLists.push_back(std::move(saved));
            list->Clear();
            list->Add(UnityEngine::Rendering::ShaderTagId(gVertexTagId));
          }
          if (!gLoggedVertexLitTagSwap && !savedTagLists.empty()) {
            gLoggedVertexLitTagSwap = true;
            PaperLogger.info("Vivify URP: VertexLit camera '{}' restricted {} DrawObjectsPass(es) to Vertex tag only",
                             gUrpVertexLitCamName, savedTagLists.size());
          }
        }

        uint32_t const camMask = static_cast<uint32_t>(cam->get_cullingMask());
        bool const canHideOnLayer31 = (camMask & (1u << 31)) == 0;
        auto renderers = cam->GetComponentsInChildren<UnityEngine::Renderer*>(true);
        if (!renderers || renderers.size() == 0) {
          auto tr = cam->get_transform().unsafe_ptr();
          auto root = IsManagedAlive(tr) ? tr->get_root().unsafe_ptr() : nullptr;
          if (IsManagedAlive(root)) renderers = root->GetComponentsInChildren<UnityEngine::Renderer*>(true);
        }
        for (int i = 0; renderers && i < renderers.size(); ++i) {
          auto* r = renderers[i];
          if (!IsManagedAlive(r) || !r->get_enabled()) continue;
          auto* rGo = r->get_gameObject().unsafe_ptr();
          if (!IsManagedAlive(rGo) || !rGo->get_activeInHierarchy()) continue;
          int const origLayer = rGo->get_layer();
          if (origLayer < 0 || origLayer >= 32 || (camMask & (1u << static_cast<uint32_t>(origLayer))) == 0) continue;
          auto* mat = r->get_sharedMaterial().unsafe_ptr();
          if (!IsManagedAlive(mat)) continue;
          int const passCount = mat->get_passCount();
          if (passCount < 2) continue;
          auto* sh = mat->get_shader().unsafe_ptr();
          if (!IsManagedAlive(sh)) continue;
          std::string const shName = std::string(sh->get_name());
          bool const isLightMeshClear = ContainsIgnoreCase(shName, "lightmeshclear");
          if (!isLightMeshClear && passCount < 7) continue;
          int leadingVertex = 0;
          UnityEngine::Rendering::ShaderTagId const lmTag(gLightModeTagId);
          for (int p = 0; p < passCount; ++p) {
            if (sh->FindPassTagValue(p, lmTag).m_Id == gVertexTagId) leadingVertex++;
            else break;
          }
          int vertexPassCount = leadingVertex;
          if (isLightMeshClear && vertexPassCount < 2) {
            vertexPassCount = std::min(passCount - 1, 7);
          }
          if (vertexPassCount < 2) continue;
          bool hidLayer = false;
          if (canHideOnLayer31 && origLayer != 31) {
            rGo->set_layer(31);
            hidLayer = true;
          }
          gVertexLitMultiPassClear.push_back(VertexLitClearEntry{
              SafePtr<UnityEngine::Renderer>(r), SafePtr<UnityEngine::Material>(mat),
              origLayer, hidLayer, vertexPassCount, std::string(rGo->get_name())});
        }
      }
    }
    if (isReflectionCam && !runtime.IsPauseMenuActive() && GetSingleViewMapCameras()) {
      if (SeparateEye::BeginTextureCamera(cam, cam)) {
        ranProbeSv = true;
        probeOwner = cam;
      } else {
        runtime.BeginSingleViewCamera();
        ranProbeLegacySv = true;
      }
      if (!gLoggedReflectionProbeSwap) {
        gLoggedReflectionProbeSwap = true;
        PaperLogger.info("Vivify URP: ReflectionProbe camera '{}' using {} single-view swap",
                         std::string(cam->get_name()), ranProbeSv ? "SeparateEye" : "legacy");
      }
    } else {
      sv = cam->GetComponent<SingleViewCameraShaders*>();
      if (IsManagedAlive(sv) && sv->get_enabled()) {
        if (!runtime.IsPauseMenuActive()) {
          sv->OnPreCull();
          sv->OnPreRender();
          ranSv = true;
        }
      } else {
        cull = cam->GetComponent<CullingCameraController*>();
        if (IsManagedAlive(cull) && cull->get_enabled()) {
          cull->CullingPreCull();
          ranCull = true;
        }
      }
    }
    // Unity 6 URP never calls MonoBehaviour::OnPreRender; drive MultipassKeywordController explicitly.
    if (GetMultipassRenderingEnabled()) {
      mp = cam->GetComponent<MultipassKeywordController*>();
      if (IsManagedAlive(mp) && mp->get_enabled()) {
        mp->OnPreRender();
        ranMp = true;
      }
    }
    if (isMain) {
      runtime.RestoreSecondaryCullingLayers();
      runtime.BindSecondaryCameraTextures();
      runtime.FieldOfViewPreCull(cam);
      runtime.FollowReeSabersTricks();
    }
  });
  struct PostGuard {
    SingleViewCameraShaders* sv;
    CullingCameraController* cull;
    bool ranSv;
    bool ranCull;
    bool ranMp;
    bool ranProbeSv;
    bool ranProbeLegacySv;
    UnityEngine::Camera* probeOwner;
    bool restoreUrpCamera;
    UnityEngine::Camera* prevUrpCamera;
    std::string const& prevUrpCameraName;
    bool restoreVertexLit;
    bool prevVertexLit;
    std::string const& prevVertexLitCamName;
    std::vector<SavedTagList> const& savedTagLists;
    std::vector<VertexLitClearEntry>& prevClearEntries;
    ~PostGuard() {
      VivifyPart("UniversalRenderPipeline.RenderSingleCamera.Post", [&] {
        if (ranMp) {
          if (restoreUrpCamera && IsManagedAlive(prevUrpCamera)) SetMultipassShaderStateForCamera(prevUrpCamera);
          else SetMultipassShaderState(false);
        }
        if (ranProbeSv) SeparateEye::EndTextureCamera(probeOwner);
        if (ranProbeLegacySv) Runtime::Instance().EndSingleViewCamera();
        if (ranSv && IsManagedAlive(sv)) sv->OnPostRender();
        else if (ranCull && IsManagedAlive(cull)) cull->CullingPostRender();
        if (restoreVertexLit) {
          for (auto const& entry : gVertexLitMultiPassClear) {
            if (!entry.hidLayer || !entry.renderer) continue;
            auto* r = entry.renderer.ptr();
            if (!IsManagedAlive(r)) continue;
            auto* rGo = r->get_gameObject().unsafe_ptr();
            if (IsManagedAlive(rGo)) rGo->set_layer(entry.origLayer);
          }
          for (auto const& saved : savedTagLists) {
            if (saved.list == nullptr) continue;
            saved.list->Clear();
            for (auto const& tag : saved.tags) saved.list->Add(tag);
          }
          gVertexLitMultiPassClear = std::move(prevClearEntries);
          gUrpVertexLitCamera = prevVertexLit;
          try { gUrpVertexLitCamName = prevVertexLitCamName; } catch (...) { gUrpVertexLitCamName.clear(); }
        }
      });
      if (restoreUrpCamera) {
        gUrpCamera = prevUrpCamera;
        try { gUrpCameraName = prevUrpCameraName; } catch (...) { gUrpCameraName.clear(); }
      }
      if (gUrpRenderDepth > 0) --gUrpRenderDepth;
    }
  } guard{sv, cull, ranSv, ranCull, ranMp, ranProbeSv, ranProbeLegacySv, probeOwner,
          restoreUrpCamera, prevUrpCamera, prevUrpCameraName,
          restoreVertexLit, prevVertexLit, prevVertexLitCamName, savedTagLists, prevClearEntries};
  UniversalRenderPipeline_RenderSingleCamera(context, cameraData);
}

MAKE_HOOK_MATCH(MainEffectPostRenderPass_ExecuteNoPostProcessPass, &GlobalNamespace::MainEffectPostRenderPass::ExecuteNoPostProcessPass,
                void, GlobalNamespace::MainEffectPostRenderPass_PassData* data,
                UnityEngine::Rendering::RenderGraphModule::RasterGraphContext context) {
  VivifyPart("MainEffectPostRenderPass.ExecuteNoPostProcessPass", [&] {
    if (!gReportedNoPostProcess && IsUrpMainCamera() && Runtime::Instance().HasScreenEffects(0)) {
      gReportedNoPostProcess = true;
      PaperLogger.warn("Vivify screen effects (URP): this map has screen effects, but the game's bloom/post-processing "
                       "is off, and Vivify draws them in that pass; they are not shown");
    }
  });
  MainEffectPostRenderPass_ExecuteNoPostProcessPass(data, context);
}
#endif

#ifdef VIVIFY_GAME_1_45_3
// 1.45.3 added the model name.
MAKE_HOOK_MATCH(SaberModelController_Init, &GlobalNamespace::SaberModelController::Init, void, GlobalNamespace::SaberModelController* self, UnityEngine::Transform* parent, GlobalNamespace::Saber* saber, UnityEngine::Color trailTintColor, StringW modelName) {
  SaberModelController_Init(self, parent, saber, trailTintColor, modelName);
#else
MAKE_HOOK_MATCH(SaberModelController_Init, &GlobalNamespace::SaberModelController::Init, void, GlobalNamespace::SaberModelController* self, UnityEngine::Transform* parent, GlobalNamespace::Saber* saber, UnityEngine::Color trailTintColor) {
  SaberModelController_Init(self, parent, saber, trailTintColor);
#endif
  VivifyPart("SaberModelController.Init", [&] { Runtime::Instance().TrackSaberModel(self, saber, parent); });
}

MAKE_HOOK_MATCH(GameNoteController_Init, &GlobalNamespace::GameNoteController::Init, void, GlobalNamespace::GameNoteController* self, GlobalNamespace::NoteData* noteData, VIVIFY_IN(GlobalNamespace::NoteSpawnData) noteSpawnData, GlobalNamespace::NoteVisualModifierType noteVisualModifierType, float cutAngleTolerance, float uniformScale) {
  GameNoteController_Init(self, noteData, noteSpawnData, noteVisualModifierType, cutAngleTolerance, uniformScale);
  VivifyPart("GameNoteController.Init", [&] { Runtime::Instance().ApplyNotePrefabFor(self); });
}

MAKE_HOOK_MATCH(BombNoteController_Init, &GlobalNamespace::BombNoteController::Init, void, GlobalNamespace::BombNoteController* self, GlobalNamespace::NoteData* noteData, VIVIFY_IN(GlobalNamespace::NoteSpawnData) noteSpawnData) {
  BombNoteController_Init(self, noteData, noteSpawnData);
  VivifyPart("BombNoteController.Init", [&] { Runtime::Instance().ApplyNotePrefabFor(self); });
}

MAKE_HOOK_MATCH(BurstSliderGameNoteController_Init, &GlobalNamespace::BurstSliderGameNoteController::Init, void, GlobalNamespace::BurstSliderGameNoteController* self, GlobalNamespace::NoteData* noteData, VIVIFY_IN(GlobalNamespace::NoteSpawnData) noteSpawnData, GlobalNamespace::NoteVisualModifierType noteVisualModifierType, float uniformScale) {
  BurstSliderGameNoteController_Init(self, noteData, noteSpawnData, noteVisualModifierType, uniformScale);
  VivifyPart("BurstSliderGameNoteController.Init", [&] { Runtime::Instance().ApplyNotePrefabFor(self); });
}

MAKE_HOOK_MATCH(NoteCutCoreEffectsSpawner_SpawnNoteCutEffect, &GlobalNamespace::NoteCutCoreEffectsSpawner::SpawnNoteCutEffect, void, GlobalNamespace::NoteCutCoreEffectsSpawner* self, VIVIFY_IN(GlobalNamespace::NoteCutInfo) noteCutInfo, GlobalNamespace::NoteController* noteController, int32_t sparkleParticlesCount, int32_t explosionParticlesCount) {

  bool pushed = false;
  VivifyPart("NoteCutCoreEffectsSpawner.SpawnNoteCutEffect", [&] {
    bool const customDebris = Runtime::Instance().GetCurrentBeatmapData() != nullptr &&
                              !Runtime::Instance().IsResetting() && !Runtime::Instance().IsReduceDebrisEnabled();
    if (customDebris) {
      Runtime::Instance().PushActiveDebrisPrefabs(
          Runtime::Instance().FindAssignedDebrisPrefabs(noteCutInfo->noteData));
      pushed = true;
    }
  });
  NoteCutCoreEffectsSpawner_SpawnNoteCutEffect(self, noteCutInfo, noteController, sparkleParticlesCount, explosionParticlesCount);
  if (pushed) {
    VivifyPart("NoteCutCoreEffectsSpawner.SpawnNoteCutEffect", [&] { Runtime::Instance().PopActiveDebrisPrefabs(); });
  }
}

MAKE_HOOK_MATCH(NoteDebris_Init, &GlobalNamespace::NoteDebris::Init, void, GlobalNamespace::NoteDebris* self, GlobalNamespace::ColorType colorType, UnityEngine::Vector3 notePos, UnityEngine::Quaternion noteRot, UnityEngine::Vector3 noteMoveVec, UnityEngine::Vector3 noteScale, UnityEngine::Vector3 positionOffset, UnityEngine::Quaternion rotationOffset, UnityEngine::Vector3 cutPoint, UnityEngine::Vector3 cutNormal, UnityEngine::Vector3 force, UnityEngine::Vector3 torque, float lifeTime, UnityEngine::Vector3 cutoutOffset, bool forceOnlySimplePhysics) {
  NoteDebris_Init(self, colorType, notePos, noteRot, noteMoveVec, noteScale, positionOffset, rotationOffset, cutPoint, cutNormal, force, torque, lifeTime, cutoutOffset, forceOnlySimplePhysics);
  VivifyPart("NoteDebris.Init", [&] {
    Runtime::Instance().RestoreDebrisVisuals(self);
    if (Runtime::Instance().GetCurrentBeatmapData() == nullptr || Runtime::Instance().IsResetting()) return;
    Runtime::Instance().ReplaceDebrisVisuals(self);
  });
}

MAKE_HOOK_MATCH(AlwaysVisibleQuad_OnEnable, &GlobalNamespace::AlwaysVisibleQuad::OnEnable, void, GlobalNamespace::AlwaysVisibleQuad* self) {
  AlwaysVisibleQuad_OnEnable(self);
  VivifyPart("AlwaysVisibleQuad.OnEnable", [&] {
    if (Runtime::Instance().GetCurrentBeatmapData() == nullptr || Runtime::Instance().IsResetting()) return;
    if (!IsManagedAlive(self)) return;
    auto transform = self->get_transform();
    if (!IsManagedAlive(transform.unsafePtr())) return;
    transform->set_position(UnityEngine::Vector3(0.0f, -1000.0f, 0.0f));
  });
}

// Fully dissolved notes stayed visible (0.16.4, Through The Screen). Quest
// Noodle Extensions gives a note its dissolve-capable material
// (ConditionalMaterialSwitcher._material1) only while its dissolve is above
// 0, then sets the cutout to 1 - dissolve. At exactly dissolve 0 -- fully
// gone, which Through The Screen gives its real notes while copies are
// shown on the TV -- the note keeps its plain material, where the cutout does
// nothing, and is drawn whole. While a Vivify map plays, a note whose cutout
// is set above 0 is given the dissolve-capable material.
namespace {
struct NoteSwitchers {
  std::vector<GlobalNamespace::ConditionalMaterialSwitcher*> switchers;
};
std::unordered_map<GlobalNamespace::CutoutEffect*, NoteSwitchers> gNoteSwitchers;
void const* gNoteSwitchersLevel = nullptr;
bool gNoteDissolveLogged = false;

void KeepDissolveMaterial(GlobalNamespace::CutoutEffect* effect, float cutout) {
  auto* level = Runtime::Instance().GetCurrentBeatmapData();
  if (level == nullptr || Runtime::Instance().IsResetting()) return;
  if (level != gNoteSwitchersLevel) {
    gNoteSwitchers.clear();
    gNoteSwitchersLevel = level;
  }
  if (!(cutout > 0.001f) || !IsManagedAlive(effect)) return;
  auto found = gNoteSwitchers.find(effect);
  if (found == gNoteSwitchers.end()) {
    NoteSwitchers entry;
    auto* note = effect->GetComponentInParent<GlobalNamespace::NoteControllerBase*>();
    if (IsManagedAlive(note)) {
      auto switchers = note->GetComponentsInChildren<GlobalNamespace::ConditionalMaterialSwitcher*>(true);
      for (int i = 0; switchers && i < switchers.size(); i++)
        if (IsManagedAlive(switchers[i])) entry.switchers.push_back(switchers[i]);
    }
    found = gNoteSwitchers.emplace(effect, std::move(entry)).first;
  }
  int switched = 0;
  for (auto* switcher : found->second.switchers) {
    if (!IsManagedAlive(switcher)) continue;
    auto* renderer = switcher->_renderer.unsafePtr();
    auto* dissolving = switcher->_material1.unsafePtr();
    if (!IsManagedAlive(renderer) || !IsManagedAlive(dissolving)) continue;
    if (renderer->get_sharedMaterial().unsafePtr() == dissolving) continue;
    renderer->set_sharedMaterial(dissolving);
    switched++;
  }
  if (switched > 0 && !gNoteDissolveLogged) {
    gNoteDissolveLogged = true;
    PaperLogger.info("Vivify notes: a note dissolved to cutout {:.2f} was on its plain material; gave it the "
                     "dissolving one (fully dissolved notes stay hidden)", cutout);
  }
}
}  // namespace

MAKE_HOOK_MATCH(CutoutEffect_SetCutout,
                static_cast<void (GlobalNamespace::CutoutEffect::*)(float_t)>(&GlobalNamespace::CutoutEffect::SetCutout),
                void, GlobalNamespace::CutoutEffect* self, float_t cutout) {
  CutoutEffect_SetCutout(self, cutout);
  VivifyPart("CutoutEffect.SetCutout", [&] { KeepDissolveMaterial(self, cutout); });
}

#ifndef VIVIFY_GAME_1_45_3
MAKE_HOOK_MATCH(ImageEffectController_OnRenderImage, &GlobalNamespace::ImageEffectController::OnRenderImage, void, GlobalNamespace::ImageEffectController* self, UnityEngine::RenderTexture* src, UnityEngine::RenderTexture* dest) {
  bool bypass = false;
  VivifyPart("ImageEffectController.OnRenderImage", [&] {
    if (Runtime::Instance().GetCurrentBeatmapData() != nullptr) MirrorProbe::Run(src);
    bypass = Runtime::Instance().ShouldBypassImageEffect(self);
  });
  if (bypass) {
    UnityEngine::Graphics::Blit(static_cast<UnityEngine::Texture*>(src), dest);
    return;
  }
  ImageEffectController_OnRenderImage(self, src, dest);
}
#endif

// 1.45.3 renders mirrors with URP's PlanarMirrorRenderPass; these hooks
// are for 1.40.8's MirrorRendererSO.
#ifndef VIVIFY_GAME_1_45_3
MAKE_HOOK_MATCH(MirrorRendererSO_RenderMirrorTexture, &GlobalNamespace::MirrorRendererSO::RenderMirrorTexture,
                UnityW<UnityEngine::Texture>, GlobalNamespace::MirrorRendererSO* self,
                UnityEngine::Vector3 position, UnityEngine::Vector3 normal) {
  auto* target = self;
  CameraBindings bindings;
  VivifyPart("MirrorRendererSO.RenderMirrorTexture", [&] {
    auto active = mirrorRenders.Resolve(reinterpret_cast<uintptr_t>(self));
    auto* candidate = active ? reinterpret_cast<GlobalNamespace::MirrorRendererSO*>(active) : SeparateEye::MirrorForCurrentCamera(self);
    if (candidate != self) bindings.Capture(UnityEngine::Camera::get_current().unsafePtr());
    target = candidate;
  });
  MirrorRenderScope const scope(self, target);
  int const drawsBefore = mirrorDraws;
  auto result = MirrorRendererSO_RenderMirrorTexture(target, position, normal);
  if (!bindings.Restore()) SeparateEye::RejectCameraBindings();
  // Freshly drawn (not the frame's cached copy) and measured as read upside
  // down by the mirror's shader: turn it over (0.15.54).
  VivifyPart("MirrorRendererSO.RenderMirrorTexture", [&] {
    if (mirrorDraws == drawsBefore || Runtime::Instance().GetCurrentBeatmapData() == nullptr ||
        !GetMeasuredMirrorLayout())
      return;
    auto* camera = UnityEngine::Camera::get_current().unsafePtr();
    bool const stereo = IsManagedAlive(camera) && camera->get_stereoEnabled();
    auto const* stereoRemedy = MirrorProbe::Stereo();
    auto const* monoRemedy = MirrorProbe::Mono();
    bool const flip = stereo ? (stereoRemedy && stereoRemedy->flipV) : (monoRemedy && monoRemedy->flipV);
    if (flip) MirrorProbe::FlipVertically(result.unsafePtr());
  });
  return result;
}
// The game's mirror draws its reflection once per eye, into the left and
// right halves of its stereo texture, from a head pose it works out itself
// (0.15.40). In Lifelike (its runway and water) and luminescent (the lake) the
// reflection is the game's floor mirror, and on the Quest it turned and slid
// with the head: the pose the mirror drew from was not the one the headset
// drew that eye with. Each half is now drawn from the eye's own view and
// projection, the ones the frame itself uses. Where the game's pose was
// already right this changes nothing; the first stereo draw of each level
// logs how far apart the two were.
namespace {
void const* mirrorPoseLevel = nullptr;
void const* mirrorLayoutLevel = nullptr;
void const* mirrorMonoLevel = nullptr;
void const* mirrorAsGameLevel = nullptr;
}
MAKE_HOOK_MATCH(MirrorRendererSO_RenderMirror, &GlobalNamespace::MirrorRendererSO::RenderMirror,
                void, GlobalNamespace::MirrorRendererSO* self, UnityEngine::Vector3 camPosition,
                UnityEngine::Quaternion camRotation, UnityEngine::Matrix4x4 camProjectionMatrix,
                UnityEngine::Rect screenRect, UnityEngine::Vector3 planePosition, UnityEngine::Vector3 planeNormal) {
  bool skip = false;
  VivifyPart("MirrorRendererSO.RenderMirror", [&] {
    auto& runtime = Runtime::Instance();
    if (runtime.GetCurrentBeatmapData() == nullptr) return;
    auto* camera = UnityEngine::Camera::get_current().unsafePtr();
    if (!IsManagedAlive(camera)) return;
    void const* level = runtime.GetCurrentBeatmapData();
    if (!GetMeasuredMirrorLayout()) {
      // Measured Mirror Layout off for this map (0.17.0): the game's own
      // pose, layout and orientation, untouched.
      if (level != mirrorAsGameLevel) {
        mirrorAsGameLevel = level;
        PaperLogger.info("Vivify mirror: Measured Mirror Layout is off for this map; '{}' ({}) draws the reflection "
                         "as the game does, rect=({:.2f},{:.2f},{:.2f},{:.2f})",
                         ToStdString(camera->get_name()), camera->get_stereoEnabled() ? "two-eye" : "one-eye",
                         screenRect.get_x(), screenRect.get_y(), screenRect.get_width(), screenRect.get_height());
      }
      return;
    }
    if (!camera->get_stereoEnabled()) {
      // A one-eye camera (the Separate-Eye Renderer's eye cameras, map
      // cameras). The Quest game's mirror shader reads only one half of the
      // reflection texture even in its one-eye form (mirror test, 0.15.55
      // log), so a reflection drawn across the whole texture showed doubled
      // in width and out of place. It is drawn into that half (0.16.0).
      auto const* mono = MirrorProbe::Mono();
      if (!mono || mono->half < 0) return;
      float const width = screenRect.get_width() * 0.5f;
      screenRect = UnityEngine::Rect(screenRect.get_x() + mono->half * width, screenRect.get_y(), width,
                                     screenRect.get_height());
      if (level != mirrorMonoLevel) {
        mirrorMonoLevel = level;
        PaperLogger.info("Vivify mirror: one-eye camera '{}' draws the reflection into the {} half{} (the mirror "
                         "test's reading; Measured Mirror Layout off in this map's settings draws it as the game "
                         "does)",
                         ToStdString(camera->get_name()), mono->half == 0 ? "left" : "right",
                         mono->flipV ? ", turned over" : "");
      }
      return;
    }
    float const x = screenRect.get_x(), width = screenRect.get_width();
    bool half = false;
    int eye = 0;
    if (width > 0.0f && width <= 1.0f) {
      half = width < 0.75f;
      eye = x >= 0.25f ? 1 : 0;
    } else if (width > 1.0f && self->____stereoTextureWidth > 0) {
      half = width < self->____stereoTextureWidth * 0.75f;
      eye = x >= self->____stereoTextureWidth * 0.25f ? 1 : 0;
    }
    if (!half) return;
    struct Pose {
      UnityEngine::Vector3 position;
      UnityEngine::Quaternion rotation;
      UnityEngine::Matrix4x4 projection;
    };
    auto poseOf = [&](int which) {
      auto const stereoEye = UnityEngine::Camera_StereoscopicEye(which);
      auto inverse = UnityEngine::Matrix4x4::Inverse(camera->GetStereoViewMatrix(stereoEye));
      auto const position4 = inverse.GetColumn(3);
      auto const back = inverse.GetColumn(2);
      auto const up = inverse.GetColumn(1);
      return Pose{UnityEngine::Vector3(position4.x, position4.y, position4.z),
                  UnityEngine::Quaternion::LookRotation(UnityEngine::Vector3(-back.x, -back.y, -back.z),
                                                        UnityEngine::Vector3(up.x, up.y, up.z)),
                  camera->GetStereoProjectionMatrix(stereoEye)};
    };
    // How the mirror's shader reads the reflection on this headset, measured
    // once by drawing it over a test texture (0.15.54, VivifyMirrorProbe).
    // The game's layout (each eye its own half) is kept where it is right.
    auto const* remedy = MirrorProbe::Stereo();
    auto const mode = remedy ? remedy->mode : MirrorLayout::StereoMode::AsGame;
    Pose pose = poseOf(mode == MirrorLayout::StereoMode::Swapped ? 1 - eye : eye);
    if (mode == MirrorLayout::StereoMode::FullWidth) {
      // Both eyes read the whole texture: one reflection from between the
      // eyes fills it, drawn with the left eye's call; the right eye's goes.
      if (eye == 1) {
        skip = true;
        return;
      }
      Pose const other = poseOf(1);
      pose.position = UnityEngine::Vector3((pose.position.x + other.position.x) * 0.5f,
                                           (pose.position.y + other.position.y) * 0.5f,
                                           (pose.position.z + other.position.z) * 0.5f);
      static_assert(sizeof(UnityEngine::Matrix4x4) == sizeof(float) * 16);
      float a[16], b[16];
      std::memcpy(a, &pose.projection, sizeof(a));
      std::memcpy(b, &other.projection, sizeof(b));
      for (int i = 0; i < 16; i++) a[i] = (a[i] + b[i]) * 0.5f;
      std::memcpy(&pose.projection, a, sizeof(a));
      screenRect = UnityEngine::Rect(0.0f, screenRect.get_y(), width * 2.0f, screenRect.get_height());
    } else if (mode == MirrorLayout::StereoMode::OverUnder) {
      float const height = screenRect.get_height() * 0.5f;
      screenRect = UnityEngine::Rect(0.0f, screenRect.get_y() + remedy->row[eye] * height, width * 2.0f, height);
    }
    auto const& position = pose.position;
    auto const& rotation = pose.rotation;
    if (remedy && level != mirrorLayoutLevel && eye == 0) {
      mirrorLayoutLevel = level;
      PaperLogger.info("Vivify mirror: drawing the reflection as this headset's mirror shader reads it: {}{}",
                       MirrorLayout::ModeName(mode), remedy->flipV ? ", turned over" : "");
    }
    if (level != mirrorPoseLevel && eye == 1) {
      mirrorPoseLevel = level;
      float const dx = camPosition.x - position.x, dy = camPosition.y - position.y, dz = camPosition.z - position.z;
      PaperLogger.info("Vivify mirror: eye pose used for the reflection (right eye): the game's was {:.3f} m and "
                       "{:.2f} degrees from the eye's own; rect=({:.2f},{:.2f})",
                       std::sqrt(dx * dx + dy * dy + dz * dz), UnityEngine::Quaternion::Angle(camRotation, rotation),
                       x, width);
    }
    camPosition = position;
    camRotation = rotation;
    camProjectionMatrix = pose.projection;
  });
  if (skip) return;
  mirrorDraws++;
  MirrorProbe::NoteMirrorDrawn();
  MirrorRendererSO_RenderMirror(self, camPosition, camRotation, camProjectionMatrix, screenRect, planePosition,
                                planeNormal);
}
MAKE_HOOK_MATCH(MirrorRendererSO_PrepareForNextFrame, &GlobalNamespace::MirrorRendererSO::PrepareForNextFrame,
                void, GlobalNamespace::MirrorRendererSO* self) {
  MirrorRendererSO_PrepareForNextFrame(self);
  VivifyPart("MirrorRendererSO.PrepareForNextFrame", [&] {
    for (auto* copy : SeparateEye::MirrorCopies(self)) MirrorRendererSO_PrepareForNextFrame(copy);
  });
}
MAKE_HOOK_MATCH(MirrorRendererSO_OnDisable, &GlobalNamespace::MirrorRendererSO::OnDisable,
                void, GlobalNamespace::MirrorRendererSO* self) {
  VivifyPart("MirrorRendererSO.OnDisable", [&] { SeparateEye::ForgetMirrorCopies(self); });
  MirrorRendererSO_OnDisable(self);
}
MAKE_HOOK_MATCH(MirrorRendererSO_CreateOrUpdateMirrorCamera, &GlobalNamespace::MirrorRendererSO::CreateOrUpdateMirrorCamera,
                void, GlobalNamespace::MirrorRendererSO* self, UnityEngine::Camera* camera, UnityEngine::RenderTexture* texture) {
  MirrorRendererSO_CreateOrUpdateMirrorCamera(self, camera, texture);
  VivifyPart("MirrorRendererSO.CreateOrUpdateMirrorCamera", [&] {
    if (SeparateEye::IsPrivateMirror(self)) Runtime::Instance().ConfigureMirrorCamera(self->____mirrorCamera.unsafePtr());
  });
}
#endif

MAKE_HOOK_MATCH(PauseController_Pause, &GlobalNamespace::PauseController::Pause, void, GlobalNamespace::PauseController* self) {
  VivifyPart("PauseController_Pause", [] { Runtime::Instance().SetPauseMenuActive(true); });
  PauseController_Pause(self);
}

MAKE_HOOK_MATCH(PauseMenuManager_ShowMenu, &GlobalNamespace::PauseMenuManager::ShowMenu, void, GlobalNamespace::PauseMenuManager* self) {
  VivifyPart("PauseMenuManager_ShowMenu", [] { Runtime::Instance().SetPauseMenuActive(true); });
  PauseMenuManager_ShowMenu(self);
}

MAKE_HOOK_MATCH(PauseMenuManager_MenuButtonPressed, &GlobalNamespace::PauseMenuManager::MenuButtonPressed, void, GlobalNamespace::PauseMenuManager* self) {
  VivifyPart("PauseMenuManager_MenuButtonPressed", [] { Runtime::Instance().SetPauseMenuActive(true); });
  PauseMenuManager_MenuButtonPressed(self);
}

MAKE_HOOK_MATCH(PauseController_HandlePauseMenuManagerDidPressMenuButton, &GlobalNamespace::PauseController::HandlePauseMenuManagerDidPressMenuButton, void, GlobalNamespace::PauseController* self) {
  VivifyPart("PauseController_HandlePauseMenuManagerDidPressMenuButton", [] { Runtime::Instance().SetPauseMenuActive(true); });
  PauseController_HandlePauseMenuManagerDidPressMenuButton(self);
}

MAKE_HOOK_MATCH(PauseController_HandlePauseMenuManagerDidFinishResumeAnimation, &GlobalNamespace::PauseController::HandlePauseMenuManagerDidFinishResumeAnimation, void, GlobalNamespace::PauseController* self) {
  PauseController_HandlePauseMenuManagerDidFinishResumeAnimation(self);
  VivifyPart("PauseController_HandlePauseMenuManagerDidFinishResumeAnimation", [] { Runtime::Instance().SetPauseMenuActive(false); });
}

MAKE_HOOK_MATCH(GamePause_Resume, &GlobalNamespace::GamePause::Resume, void, GlobalNamespace::GamePause* self) {
  GamePause_Resume(self);
  VivifyPart("GamePause_Resume", [] { Runtime::Instance().SetPauseMenuActive(false); });
}

// Ported from the rbatteries1-design/Lars27110 base. VRCenterAdjust drives the
// automatic room-scale recenter/floor-offset. Its methods touch
// _settingsManager / _settingsApplicator fields that aren't always populated
// this early in scene setup, and Vivify's own world-space cameras/effects are
// positioned relative to room space -- letting a recenter run underneath them
// (or running these methods against a not-yet-initialized instance) can shift
// world-space visuals out of alignment with gameplay. bailing out here (and
// via the "Disable VR Center Adjust Handling" settings toggle) keeps that from
// happening; skipped calls just fall through to Beat Saber's stock behavior on
// the next legitimate call once the fields are populated.
struct DeferredVRCenterAdjust {
  bool onEnable = false;
  bool start = false;
};
std::unordered_map<GlobalNamespace::VRCenterAdjust*, DeferredVRCenterAdjust> gDeferredVRCenterAdjust;
void const* gDeferredVRCenterAdjustMap = nullptr;

bool ShouldSkipVRCenterAdjust(GlobalNamespace::VRCenterAdjust* self, std::string_view method) {
  if (!IsManagedAlive(self)) return true;
  // Only while a Vivify map plays (0.14.25). Everywhere else -- the menu,
  // ordinary maps -- the game's recentering runs exactly as without Vivify;
  // until now it was skipped there too, whenever its fields were not yet set,
  // which they are not in the menu.
  auto* map = Runtime::Instance().GetCurrentBeatmapData();
  if (map == nullptr) {
    gDeferredVRCenterAdjust.clear();
    gDeferredVRCenterAdjustMap = nullptr;
    return false;
  }
  if (gDeferredVRCenterAdjustMap != map) {
    gDeferredVRCenterAdjust.clear();
    gDeferredVRCenterAdjustMap = map;
  }
  bool const missingSettingsManager = self->____settingsManager == nullptr;
  bool const missingSettingsApplicator = !IsManagedAlive(self->____settingsApplicator.unsafePtr());
  if (GetDisableVRCenterAdjust()) {
    if (GetVivifyDebugLogging()) {
      // Once per method: Update logged it every frame (0.16.8).
      static std::set<std::string> logged;
      if (logged.insert(std::string(method)).second)
        PaperLogger.info("VRCenterAdjust.{} skipped: isolation toggle enabled (logged once)", method);
    }
    return true;
  }
  if (missingSettingsManager || missingSettingsApplicator) {
    // Update runs every frame, and with debug logging on this line alone was
    // 21,790 of a 25,005-line session log. Once per method is enough to know.
    static std::set<std::string_view> sReported;
    if (sReported.insert(method).second) {
      PaperLogger.warn("VRCenterAdjust.{} skipped: missing _settingsManager={} _settingsApplicator={}",
                       method, BoolText(missingSettingsManager), BoolText(missingSettingsApplicator));
    }
    if (method == "OnEnable") {
      gDeferredVRCenterAdjust[self].onEnable = true;
    } else if (method == "Start") {
      gDeferredVRCenterAdjust[self].start = true;
    } else if (method == "OnDisable") {
      if (auto it = gDeferredVRCenterAdjust.find(self); it != gDeferredVRCenterAdjust.end()) it->second.onEnable = false;
    }
    return true;
  }
  if (method == "OnEnable" || method == "OnDisable") {
    if (auto it = gDeferredVRCenterAdjust.find(self); it != gDeferredVRCenterAdjust.end()) it->second.onEnable = false;
  }
  return false;
}

void RunDeferredVRCenterAdjust(GlobalNamespace::VRCenterAdjust* self) {
  auto it = gDeferredVRCenterAdjust.find(self);
  if (it == gDeferredVRCenterAdjust.end()) return;
  DeferredVRCenterAdjust const deferred = it->second;
  gDeferredVRCenterAdjust.erase(it);
  if (!deferred.onEnable && !deferred.start) return;
  PaperLogger.info("VRCenterAdjust: replaying skipped{}{} now that settings fields are populated",
                   deferred.onEnable ? " OnEnable" : "", deferred.start ? " Start" : "");
  VivifyPart("VRCenterAdjust deferred OnEnable/Start", [&] {
    if (!IsManagedAlive(self)) return;
    if (deferred.onEnable) self->OnEnable();
    if (deferred.start) self->Start();
  });
}

MAKE_HOOK_MATCH(VRCenterAdjust_Start, &GlobalNamespace::VRCenterAdjust::Start, void, GlobalNamespace::VRCenterAdjust* self) {
  if (ShouldSkipVRCenterAdjust(self, "Start")) return;
  VRCenterAdjust_Start(self);
}

MAKE_HOOK_MATCH(VRCenterAdjust_OnEnable, &GlobalNamespace::VRCenterAdjust::OnEnable, void, GlobalNamespace::VRCenterAdjust* self) {
  if (ShouldSkipVRCenterAdjust(self, "OnEnable")) return;
  VRCenterAdjust_OnEnable(self);
}

MAKE_HOOK_MATCH(VRCenterAdjust_OnDisable, &GlobalNamespace::VRCenterAdjust::OnDisable, void, GlobalNamespace::VRCenterAdjust* self) {
  if (ShouldSkipVRCenterAdjust(self, "OnDisable")) return;
  VRCenterAdjust_OnDisable(self);
}

MAKE_HOOK_MATCH(VRCenterAdjust_Update, &GlobalNamespace::VRCenterAdjust::Update, void, GlobalNamespace::VRCenterAdjust* self) {
  if (ShouldSkipVRCenterAdjust(self, "Update")) return;
  if (!gDeferredVRCenterAdjust.empty()) RunDeferredVRCenterAdjust(self);
  VRCenterAdjust_Update(self);
}

MAKE_HOOK_MATCH(VRCenterAdjust_ResetRoom, &GlobalNamespace::VRCenterAdjust::ResetRoom, void, GlobalNamespace::VRCenterAdjust* self) {
  if (ShouldSkipVRCenterAdjust(self, "ResetRoom")) return;
  VRCenterAdjust_ResetRoom(self);
}

MAKE_HOOK_MATCH(VRCenterAdjust_SetRoomTransformOffset, &GlobalNamespace::VRCenterAdjust::SetRoomTransformOffset, void, GlobalNamespace::VRCenterAdjust* self) {
  if (ShouldSkipVRCenterAdjust(self, "SetRoomTransformOffset")) return;
  VRCenterAdjust_SetRoomTransformOffset(self);
}

}

namespace Vivify {

void LateLoad() {
  Runtime::Instance().LateLoad();
  INSTALL_HOOK(PaperLogger, SaberModelController_Init);
  Thermal::InstallHooks();
  RelayWarning::InstallHooks();
#ifdef VIVIFY_GAME_1_45_3
  INSTALL_HOOK(PaperLogger, MainEffectRendererFeature_AddRenderPasses);
  INSTALL_HOOK(PaperLogger, MainEffectPostRenderPass_ExecutePyramidBloomPass);
  INSTALL_HOOK(PaperLogger, MainEffectPostRenderPass_ExecuteNoPostProcessPass);
  INSTALL_HOOK(PaperLogger, CopyColorPass_AddDownsampleAndCopyColorRenderPass);
  INSTALL_HOOK(PaperLogger, CopyColorPass_ExecutePass);
  INSTALL_HOOK(PaperLogger, CopyDepthPass_ExecutePass);
  INSTALL_HOOK(PaperLogger, DrawObjectsPass_CanDisableZWrite);
  INSTALL_HOOK(PaperLogger, DrawObjectsPass_ExecutePass);
  INSTALL_HOOK(PaperLogger, UniversalRenderer_SetupRenderGraphLights);
  INSTALL_HOOK(PaperLogger, UniversalRenderPipeline_RenderSingleCamera);
#endif
  INSTALL_HOOK(PaperLogger, GameNoteController_Init);
  INSTALL_HOOK(PaperLogger, BombNoteController_Init);
  INSTALL_HOOK(PaperLogger, BurstSliderGameNoteController_Init);
  INSTALL_HOOK(PaperLogger, NoteCutCoreEffectsSpawner_SpawnNoteCutEffect);
  INSTALL_HOOK(PaperLogger, NoteDebris_Init);
  INSTALL_HOOK(PaperLogger, CutoutEffect_SetCutout);
  INSTALL_HOOK(PaperLogger, AlwaysVisibleQuad_OnEnable);
#ifndef VIVIFY_GAME_1_45_3
  INSTALL_HOOK(PaperLogger, ImageEffectController_OnRenderImage);
#endif
#ifndef VIVIFY_GAME_1_45_3
  INSTALL_HOOK(PaperLogger, MirrorRendererSO_RenderMirrorTexture);
  INSTALL_HOOK(PaperLogger, MirrorRendererSO_PrepareForNextFrame);
  INSTALL_HOOK(PaperLogger, MirrorRendererSO_RenderMirror);
  INSTALL_HOOK(PaperLogger, MirrorRendererSO_OnDisable);
  INSTALL_HOOK(PaperLogger, MirrorRendererSO_CreateOrUpdateMirrorCamera);
#endif
  INSTALL_HOOK(PaperLogger, VRCenterAdjust_Start);
  INSTALL_HOOK(PaperLogger, VRCenterAdjust_OnEnable);
  INSTALL_HOOK(PaperLogger, VRCenterAdjust_OnDisable);
  INSTALL_HOOK(PaperLogger, VRCenterAdjust_Update);
  INSTALL_HOOK(PaperLogger, VRCenterAdjust_ResetRoom);
  INSTALL_HOOK(PaperLogger, VRCenterAdjust_SetRoomTransformOffset);
  INSTALL_HOOK(PaperLogger, PauseController_Pause);
  INSTALL_HOOK(PaperLogger, PauseMenuManager_ShowMenu);
  INSTALL_HOOK(PaperLogger, PauseMenuManager_MenuButtonPressed);
  INSTALL_HOOK(PaperLogger, PauseController_HandlePauseMenuManagerDidPressMenuButton);
  INSTALL_HOOK(PaperLogger, PauseController_HandlePauseMenuManagerDidFinishResumeAnimation);
  INSTALL_HOOK(PaperLogger, GamePause_Resume);
}

void RefreshMultipassRendering() {
  Runtime::Instance().RefreshMultipassRendering();
}

void RefreshIsolationSettings() {
  Runtime::Instance().RefreshIsolationSettings();
}

}
