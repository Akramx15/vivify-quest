#include "VivifyAudioLink.hpp"

#include "main.hpp"

#include "GlobalNamespace/AudioTimeSyncController.hpp"
#include "GlobalNamespace/GameplayCoreInstaller.hpp"
#include "GlobalNamespace/GameplayCoreSceneSetupData.hpp"
#include "UnityEngine/Resources.hpp"
#include "GlobalNamespace/ColorScheme.hpp"
#include "GlobalNamespace/SongPreviewPlayer.hpp"
#include "System/Reflection/MemberInfo.hpp"
#include "System/Type.hpp"
#include "UnityEngine/AssetBundle.hpp"
#include "UnityEngine/AudioClip.hpp"
#include "UnityEngine/AudioSource.hpp"
#include "UnityEngine/Color.hpp"
#ifdef VIVIFY_GAME_1_45_3
#include "UnityEngine/Experimental/Rendering/GraphicsFormat.hpp"
#include "UnityEngine/Experimental/Rendering/GraphicsFormatUsage.hpp"
#endif
#include "UnityEngine/FilterMode.hpp"
#include "UnityEngine/GL.hpp"
#include "UnityEngine/Graphics.hpp"
#include "UnityEngine/HideFlags.hpp"
#include "UnityEngine/Material.hpp"
#include "UnityEngine/MaterialPropertyBlock.hpp"
#include "UnityEngine/Matrix4x4.hpp"
#include "UnityEngine/MeshTopology.hpp"
#include "UnityEngine/Object.hpp"
#include "UnityEngine/RenderTexture.hpp"
#include "UnityEngine/RenderTextureDescriptor.hpp"
#include "UnityEngine/RenderTextureFormat.hpp"
#include "UnityEngine/Rendering/CommandBuffer.hpp"
#include "UnityEngine/Rendering/RenderTargetIdentifier.hpp"
#include "UnityEngine/Shader.hpp"
#include "UnityEngine/SystemInfo.hpp"
#include "UnityEngine/Texture.hpp"
#include "UnityEngine/TextureWrapMode.hpp"
#include "UnityEngine/Time.hpp"
#include "UnityEngine/Transform.hpp"
#include "UnityEngine/Vector2.hpp"
#include "UnityEngine/Vector3.hpp"
#include "UnityEngine/Vector4.hpp"
#include "VivifyCompat.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

// The converted AudioLink bundle, linked into the library (VivifyAudioLinkBundle.cpp).
extern "C" unsigned char const vivify_audiolink_bundle_start[];
extern "C" unsigned char const vivify_audiolink_bundle_end[];

namespace Vivify::AudioLink {
namespace {

constexpr char const* kBundlePath = "/sdcard/ModData/com.beatgames.beatsaber/Mods/Vivify/AudioLink.bundle";
constexpr char const* kMaterialAsset = "assets/com.llealloo.audiolink/runtime/materials/mat_audiolink.mat";
constexpr char const* kTextureAsset = "assets/com.llealloo.audiolink/runtime/rendertextures/rt_audiolink.asset";

// AudioLink.cs: AudioLinkVersionNumberMajor / Minor.
constexpr float kVersionMajor = 3.00f;
constexpr float kVersionMinor = 1.02f;

constexpr int kSamplesPerArray = 1023;
constexpr int kFrames = kSamplesPerArray * 4;
constexpr int kRightChannelTestDelay = 300;
constexpr int kGlobalStringMaxLength = 32;
constexpr int kPingPongWidth = 128;
constexpr int kPingPongHeight = 64;

// Exact m_UpdateZones from rt_AudioLink (AudioLink 3.1.2, pixel space 128x64).
struct UpdateZone {
  float cx, cy, sx, sy;
  int pass;
  bool needSwap;
};

constexpr std::array<UpdateZone, 11> kAudioLinkZones = {{
    {64.0f, 50.0f, 128.0f, 16.0f, 1, true},
    {64.0f, 59.0f, 128.0f, 2.0f, 0, true},
    {64.0f, 62.0f, 128.0f, 4.0f, 2, false},
    {6.0f, 41.0f, 12.0f, 2.0f, 3, false},
    {24.0f, 41.0f, 24.0f, 2.0f, 4, true},
    {64.0f, 36.0f, 128.0f, 1.0f, 5, false},
    {64.0f, 39.0f, 128.0f, 1.0f, 6, false},
    {64.0f, 38.0f, 128.0f, 2.0f, 7, false},
    {12.0f, 34.0f, 24.0f, 4.0f, 8, false},
    {32.0f, 34.0f, 16.0f, 4.0f, 9, false},
    {44.0f, 34.0f, 8.0f, 4.0f, 10, false},
}};

// AudioLink.cs defaults (its serialized fields), which BSAudioLink keeps.
struct Settings {
  float gain = 1.0f;
  float bass = 1.0f;
  float treble = 1.0f;
  float x0 = 0.0f, x1 = 0.25f, x2 = 0.5f, x3 = 0.75f;
  float threshold0 = 0.45f, threshold1 = 0.45f, threshold2 = 0.45f, threshold3 = 0.45f;
  float fadeLength = 0.25f;
  float fadeExpFalloff = 0.75f;
  bool autogain = true;
  float autogainDerate = 0.1f;
};

struct PropertyIds {
  int audioTexture, fadeLength, fadeExpFalloff, gain, bass, treble, x0, x1, x2, x3;
  int threshold0, threshold1, threshold2, threshold3, autogain, autogainDerate;
  int sourceVolume, sourceSpatialBlend, sourcePosition;
  int themeColorMode, customThemeColor0, customThemeColor1, customThemeColor2, customThemeColor3;
  int stringLocalPlayer, stringMasterPlayer, stringCustom1, stringCustom2;
  int advancedTimeProps0, advancedTimeProps1, playerCountAndData, versionNumberAndFps;
  int mediaVolume, mediaTime, mediaPlaying, mediaLoop;
  int selfTexture2D, selfTexture2DTexelSize;
  int crtCenters, crtSizesAndRotations, crtPrimitiveIds, crtParameters, crtInfo;
  std::array<int, 4> samplesL, samplesR;
};

struct State {
  bool attempted = false;     // tried to load (whether or not it worked)
  bool active = false;        // _AudioTexture is published
  bool usePingPongFallback = false;
  bool pingPongReady = false;
  UnityEngine::Material* material = nullptr;
  UnityEngine::RenderTexture* texture = nullptr;
  SafePtrUnity<UnityEngine::Material> materialRoot;
  SafePtrUnity<UnityEngine::RenderTexture> pingPongWork;
  SafePtrUnity<UnityEngine::RenderTexture> pingPongPublish;
  std::optional<SafePtr<UnityEngine::Rendering::CommandBuffer>> commandBuffer;
  std::array<std::optional<SafePtr<UnityEngine::MaterialPropertyBlock>>, kAudioLinkZones.size()> zoneMpbs{};
  PropertyIds ids{};

  // Managed arrays reused every frame instead of allocating eight per frame.
  std::optional<SafePtr<Array<float>>> samples;
  std::optional<SafePtr<Array<UnityEngine::Vector4>>> stringVectors;
  std::array<float, kFrames> framesL{};
  std::array<float, kFrames> framesR{};
  std::optional<SafePtr<Array<float>>> framesArray;

  UnityEngine::AudioSource* source = nullptr;
  int lastSourceSearchFrame = -1000;
  GlobalNamespace::ColorScheme* appliedScheme = nullptr;

  double elapsedTime = 0.0;
  double elapsedTimeMSW = 0.0;
  int networkTimeMS = 0;
  double networkTimeMSAccumulatedError = 0.0;
  double fpsTime = 0.0;
  int fpsCount = 0;
  int rightChannelTestCounter = kRightChannelTestDelay;
  bool ignoreRightChannel = false;
};

State& S() {
  static State state;
  return state;
}

bool Alive(UnityEngine::Object* object) {
  return object != nullptr && object->m_CachedPtr.m_value != nullptr;
}

int Id(char const* name) {
  return UnityEngine::Shader::PropertyToID(StringW(name));
}

void InitIds(PropertyIds& ids) {
  ids.audioTexture = Id("_AudioTexture");
  ids.fadeLength = Id("_FadeLength");
  ids.fadeExpFalloff = Id("_FadeExpFalloff");
  ids.gain = Id("_Gain");
  ids.bass = Id("_Bass");
  ids.treble = Id("_Treble");
  ids.x0 = Id("_X0");
  ids.x1 = Id("_X1");
  ids.x2 = Id("_X2");
  ids.x3 = Id("_X3");
  ids.threshold0 = Id("_Threshold0");
  ids.threshold1 = Id("_Threshold1");
  ids.threshold2 = Id("_Threshold2");
  ids.threshold3 = Id("_Threshold3");
  ids.autogain = Id("_Autogain");
  ids.autogainDerate = Id("_AutogainDerate");
  ids.sourceVolume = Id("_SourceVolume");
  ids.sourceSpatialBlend = Id("_SourceSpatialBlend");
  ids.sourcePosition = Id("_SourcePosition");
  ids.themeColorMode = Id("_ThemeColorMode");
  ids.customThemeColor0 = Id("_CustomThemeColor0");
  ids.customThemeColor1 = Id("_CustomThemeColor1");
  ids.customThemeColor2 = Id("_CustomThemeColor2");
  ids.customThemeColor3 = Id("_CustomThemeColor3");
  ids.stringLocalPlayer = Id("_StringLocalPlayer");
  ids.stringMasterPlayer = Id("_StringMasterPlayer");
  ids.stringCustom1 = Id("_StringCustom1");
  ids.stringCustom2 = Id("_StringCustom2");
  ids.advancedTimeProps0 = Id("_AdvancedTimeProps0");
  ids.advancedTimeProps1 = Id("_AdvancedTimeProps1");
  ids.playerCountAndData = Id("_PlayerCountAndData");
  ids.versionNumberAndFps = Id("_VersionNumberAndFPSProperty");
  ids.mediaVolume = Id("_MediaVolume");
  ids.mediaTime = Id("_MediaTime");
  ids.mediaPlaying = Id("_MediaPlaying");
  ids.mediaLoop = Id("_MediaLoop");
  ids.selfTexture2D = Id("_SelfTexture2D");
  ids.selfTexture2DTexelSize = Id("_SelfTexture2D_TexelSize");
  ids.crtCenters = Id("CustomRenderTextureCenters");
  ids.crtSizesAndRotations = Id("CustomRenderTextureSizesAndRotations");
  ids.crtPrimitiveIds = Id("CustomRenderTexturePrimitiveIDs");
  ids.crtParameters = Id("CustomRenderTextureParameters");
  ids.crtInfo = Id("_CustomRenderTextureInfo");
  char const* left[] = {"_Samples0L", "_Samples1L", "_Samples2L", "_Samples3L"};
  char const* right[] = {"_Samples0R", "_Samples1R", "_Samples2R", "_Samples3R"};
  for (int i = 0; i < 4; i++) {
    ids.samplesL[static_cast<size_t>(i)] = Id(left[i]);
    ids.samplesR[static_cast<size_t>(i)] = Id(right[i]);
  }
}

// The embedded bundle is written out once (again only if it changed) and
// loaded from disk: this game build does not expose AssetBundle.LoadFromMemory.
bool WriteBundleFile() {
  size_t const size = static_cast<size_t>(vivify_audiolink_bundle_end - vivify_audiolink_bundle_start);
  if (size == 0) return false;
  std::error_code ec;
  if (std::filesystem::exists(kBundlePath, ec) && std::filesystem::file_size(kBundlePath, ec) == size && !ec) {
    std::ifstream existing(kBundlePath, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(existing)), {});
    if (bytes.size() == size && std::equal(bytes.begin(), bytes.end(), vivify_audiolink_bundle_start)) return true;
  }
  std::filesystem::create_directories(std::filesystem::path(kBundlePath).parent_path(), ec);
  std::ofstream out(kBundlePath, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out.write(reinterpret_cast<char const*>(vivify_audiolink_bundle_start), static_cast<std::streamsize>(size));
  return static_cast<bool>(out);
}

// AudioLink.cs UpdateSettings.
void ApplySettings(State& s) {
  Settings const settings;
  auto* m = s.material;
  m->SetFloat(s.ids.gain, settings.gain);
  m->SetFloat(s.ids.fadeLength, settings.fadeLength);
  m->SetFloat(s.ids.fadeExpFalloff, settings.fadeExpFalloff);
  m->SetFloat(s.ids.bass, settings.bass);
  m->SetFloat(s.ids.treble, settings.treble);
  m->SetFloat(s.ids.x0, settings.x0);
  m->SetFloat(s.ids.x1, settings.x1);
  m->SetFloat(s.ids.x2, settings.x2);
  m->SetFloat(s.ids.x3, settings.x3);
  m->SetFloat(s.ids.threshold0, settings.threshold0);
  m->SetFloat(s.ids.threshold1, settings.threshold1);
  m->SetFloat(s.ids.threshold2, settings.threshold2);
  m->SetFloat(s.ids.threshold3, settings.threshold3);
  m->SetFloat(s.ids.autogain, settings.autogain ? 1.0f : 0.0f);
  m->SetFloat(s.ids.autogainDerate, settings.autogainDerate);
}

// AudioLink.cs UpdateThemeColors, fed the way BSAudioLink's SetColorScheme
// does: the scheme's environment colours, and their boost colours when it has
// them. Before any scheme is known AudioLink's own defaults stand.
void ApplyThemeColors(State& s, GlobalNamespace::ColorScheme* scheme) {
  auto* m = s.material;
  UnityEngine::Color c0{1.0f, 1.0f, 0.0f, 1.0f}, c1{0.0f, 0.0f, 1.0f, 1.0f};
  UnityEngine::Color c2{1.0f, 0.0f, 0.0f, 1.0f}, c3{0.0f, 1.0f, 0.0f, 1.0f};
  int mode = 0;
  if (scheme != nullptr) {
    mode = 1;
    c0 = scheme->get_environmentColor0();
    c1 = scheme->get_environmentColor1();
    bool const boost = scheme->get_supportsEnvironmentColorBoost();
    c2 = boost ? scheme->get_environmentColor0Boost() : c0;
    c3 = boost ? scheme->get_environmentColor1Boost() : c1;
  }
  m->SetFloat(s.ids.themeColorMode, static_cast<float>(mode));
  m->SetColor(s.ids.customThemeColor0, c0);
  m->SetColor(s.ids.customThemeColor1, c1);
  m->SetColor(s.ids.customThemeColor2, c2);
  m->SetColor(s.ids.customThemeColor3, c3);
}

// AudioLink.cs UpdateGlobalString: up to 32 code points, 24 bits each, packed
// as denormal floats into eight float4s.
void ApplyGlobalString(State& s, int id, std::u32string const& text) {
  ArrayW<UnityEngine::Vector4> vectors(static_cast<Array<UnityEngine::Vector4>*>(s.stringVectors->ptr()));
  for (size_t i = 0; i < vectors.size(); i++) vectors[i] = UnityEngine::Vector4{0, 0, 0, 0};
  auto pack = [](char32_t codePoint) {
    uint32_t const fraction = static_cast<uint32_t>(codePoint) & 0x007FFFFFu;
    return (static_cast<float>(fraction) / 8388608.0f) * 1.1754944e-38f;
  };
  size_t const length = std::min<size_t>(text.size(), kGlobalStringMaxLength);
  for (size_t j = 0; j < length; j++) {
    auto& v = vectors[j / 4];
    float const packed = pack(text[j]);
    switch (j % 4) {
      case 0: v.x = packed; break;
      case 1: v.y = packed; break;
      case 2: v.z = packed; break;
      default: v.w = packed; break;
    }
  }
  s.material->SetVectorArray(id, vectors);
}

std::string DescribeRawObjectType(UnityEngine::Object* obj) {
  if (obj == nullptr) return "<null>";
  if (!Alive(obj)) return "<dead>";
  auto* type = obj->GetType();
  if (type == nullptr) return "<type-null>";
  auto name = type->get_Name();
  return name ? il2cpp_utils::detail::to_string(name) : std::string("<name-null>");
}

UnityEngine::RenderTexture* PublishedTexture(State& s) {
  if (s.usePingPongFallback) {
    return s.pingPongPublish ? s.pingPongPublish.ptr() : nullptr;
  }
  return s.texture;
}

void ReleasePingPong(State& s) {
  auto destroyRt = [](SafePtrUnity<UnityEngine::RenderTexture>& slot) {
    if (slot) {
      auto* rt = slot.ptr();
      if (Alive(rt)) {
        if (rt->IsCreated()) rt->Release();
        UnityEngine::Object::Destroy(rt);
      }
    }
    slot = nullptr;
  };
  destroyRt(s.pingPongWork);
  destroyRt(s.pingPongPublish);
  s.commandBuffer.reset();
  for (auto& mpb : s.zoneMpbs) mpb.reset();
  s.pingPongReady = false;
}

UnityEngine::RenderTexture* CreatePingPongRT(char const* name) {
  UnityEngine::RenderTextureDescriptor desc{};
#ifdef VIVIFY_GAME_1_45_3
  using GF = UnityEngine::Experimental::Rendering::GraphicsFormat;
  using GFU = UnityEngine::Experimental::Rendering::GraphicsFormatUsage;
  GF colorFormat = GF::None;
  if (UnityEngine::SystemInfo::IsFormatSupported(GF::R32G32B32A32_SFloat, GFU::Render) &&
      UnityEngine::SystemInfo::IsFormatSupported(GF::R32G32B32A32_SFloat, GFU::Sample)) {
    colorFormat = GF::R32G32B32A32_SFloat;
  } else if (UnityEngine::SystemInfo::IsFormatSupported(GF::R16G16B16A16_SFloat, GFU::Render) &&
             UnityEngine::SystemInfo::IsFormatSupported(GF::R16G16B16A16_SFloat, GFU::Sample)) {
    colorFormat = GF::R16G16B16A16_SFloat;
    PaperLogger.warn("Vivify AudioLink: R32G32B32A32_SFloat unsupported; falling back to R16G16B16A16_SFloat");
  } else {
    PaperLogger.warn("Vivify AudioLink: neither R32G32B32A32_SFloat nor R16G16B16A16_SFloat is supported");
    return nullptr;
  }
  desc._ctor(kPingPongWidth, kPingPongHeight, colorFormat, 0);
#else
  UnityEngine::RenderTextureFormat rtFormat = UnityEngine::RenderTextureFormat::ARGBFloat;
  if (!UnityEngine::SystemInfo::SupportsRenderTextureFormat(rtFormat)) {
    rtFormat = UnityEngine::RenderTextureFormat::ARGBHalf;
    if (!UnityEngine::SystemInfo::SupportsRenderTextureFormat(rtFormat)) {
      PaperLogger.warn("Vivify AudioLink: neither ARGBFloat nor ARGBHalf is supported");
      return nullptr;
    }
    PaperLogger.warn("Vivify AudioLink: ARGBFloat unsupported; falling back to ARGBHalf");
  }
  desc = UnityEngine::RenderTextureDescriptor(kPingPongWidth, kPingPongHeight, rtFormat, 0);
#endif
  desc.set_msaaSamples(1);
  desc.set_useMipMap(false);
  desc.set_autoGenerateMips(false);
  auto* rt = UnityEngine::RenderTexture::New_ctor(desc);
  if (!Alive(rt)) return nullptr;
  rt->set_name(StringW(name));
  rt->set_filterMode(UnityEngine::FilterMode::Point);
  rt->set_wrapMode(UnityEngine::TextureWrapMode::Clamp);
  rt->set_useMipMap(false);
  rt->set_autoGenerateMips(false);
  rt->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
  if (!rt->Create()) {
    UnityEngine::Object::Destroy(rt);
    PaperLogger.warn("Vivify AudioLink: failed to create ping-pong RenderTexture '{}'", name);
    return nullptr;
  }
  return rt;
}

bool InitPingPongFallback(State& s) {
  ReleasePingPong(s);
  auto* work = CreatePingPongRT("VivifyAudioLinkWork");
  auto* pub = CreatePingPongRT("VivifyAudioLinkPublish");
  if (!Alive(work) || !Alive(pub)) {
    if (Alive(work)) {
      if (work->IsCreated()) work->Release();
      UnityEngine::Object::Destroy(work);
    }
    if (Alive(pub)) {
      if (pub->IsCreated()) pub->Release();
      UnityEngine::Object::Destroy(pub);
    }
    return false;
  }
  s.pingPongWork = work;
  s.pingPongPublish = pub;

  // Clear both ping-pong textures once to black, preserving the active RT.
  auto prevActive = UnityEngine::RenderTexture::GetActive();
  auto* prevActivePtr = prevActive.unsafePtr();
  UnityEngine::RenderTexture::SetActive(work);
  UnityEngine::GL::Clear(false, true, UnityEngine::Color{0.0f, 0.0f, 0.0f, 0.0f});
  UnityEngine::RenderTexture::SetActive(pub);
  UnityEngine::GL::Clear(false, true, UnityEngine::Color{0.0f, 0.0f, 0.0f, 0.0f});
  UnityEngine::RenderTexture::SetActive(Alive(prevActivePtr) ? prevActivePtr : nullptr);

  auto* cb = UnityEngine::Rendering::CommandBuffer::New_ctor();
  if (cb == nullptr) {
    ReleasePingPong(s);
    return false;
  }
  s.commandBuffer.emplace(cb);

  constexpr il2cpp_array_size_t kCrtArraySize = 16;
  for (size_t i = 0; i < kAudioLinkZones.size(); i++) {
    auto const& z = kAudioLinkZones[i];
    auto* mpb = UnityEngine::MaterialPropertyBlock::New_ctor();
    if (mpb == nullptr) {
      ReleasePingPong(s);
      return false;
    }
    ArrayW<UnityEngine::Vector4> centers(kCrtArraySize);
    ArrayW<UnityEngine::Vector4> sizes(kCrtArraySize);
    ArrayW<UnityEngine::Vector4> primIds(kCrtArraySize);
    for (size_t k = 0; k < kCrtArraySize; k++) {
      centers[k] = UnityEngine::Vector4{0.0f, 0.0f, 0.0f, 0.0f};
      sizes[k] = UnityEngine::Vector4{0.0f, 0.0f, 0.0f, 0.0f};
      primIds[k] = UnityEngine::Vector4{0.0f, 0.0f, 0.0f, 0.0f};
    }
    centers[0] = UnityEngine::Vector4{z.cx, z.cy, 0.5f, 0.0f};
    sizes[0] = UnityEngine::Vector4{z.sx, z.sy, 1.0f, 0.0f};
    mpb->SetVectorArray(s.ids.crtCenters, centers);
    mpb->SetVectorArray(s.ids.crtSizesAndRotations, sizes);
    mpb->SetVectorArray(s.ids.crtPrimitiveIds, primIds);
    mpb->SetVector(s.ids.crtParameters, UnityEngine::Vector4{1.0f, 1.0f, 0.0f, 0.0f});
    mpb->SetVector(s.ids.crtInfo,
                   UnityEngine::Vector4{static_cast<float>(kPingPongWidth), static_cast<float>(kPingPongHeight), 1.0f,
                                        0.0f});
    s.zoneMpbs[i].emplace(mpb);
  }
  s.pingPongReady = true;
  PaperLogger.info("Vivify AudioLink: using {}x{} ping-pong RenderTexture fallback (flipY={})", kPingPongWidth,
                   kPingPongHeight, !UnityEngine::SystemInfo::get_graphicsUVStartsAtTop());
  return true;
}

void UpdatePingPong(State& s) {
  if (!s.usePingPongFallback || !s.pingPongReady || !Alive(s.material)) return;
  auto* work = s.pingPongWork ? s.pingPongWork.ptr() : nullptr;
  auto* pub = s.pingPongPublish ? s.pingPongPublish.ptr() : nullptr;
  auto* cb = s.commandBuffer.has_value() && *s.commandBuffer ? s.commandBuffer->ptr() : nullptr;
  auto* shader = s.material->get_shader().unsafePtr();
  if (!Alive(work) || !Alive(pub) || cb == nullptr || !Alive(shader) || !shader->get_isSupported()) return;

  int const passCount = shader->get_passCount();
  bool const flipY = !UnityEngine::SystemInfo::get_graphicsUVStartsAtTop();
  auto prevActive = UnityEngine::RenderTexture::GetActive();
  auto* prevActivePtr = prevActive.unsafePtr();

  // Sample last written buffer via _SelfTexture2D while rendering into work.
  s.material->SetTexture(s.ids.selfTexture2D, static_cast<UnityEngine::Texture*>(pub));
  s.material->SetVector(
      s.ids.selfTexture2DTexelSize,
      UnityEngine::Vector4{1.0f / static_cast<float>(kPingPongWidth), 1.0f / static_cast<float>(kPingPongHeight),
                           static_cast<float>(kPingPongWidth), static_cast<float>(kPingPongHeight)});

  auto workId = UnityEngine::Rendering::RenderTargetIdentifier::
      op_Implicit___UnityEngine__Rendering__RenderTargetIdentifier(static_cast<UnityEngine::Texture*>(work));
  auto pubId = UnityEngine::Rendering::RenderTargetIdentifier::
      op_Implicit___UnityEngine__Rendering__RenderTargetIdentifier(static_cast<UnityEngine::Texture*>(pub));

  auto publish = [&]() {
    if (flipY) {
      UnityEngine::Graphics::Blit(static_cast<UnityEngine::Texture*>(work), pub, UnityEngine::Vector2{1.0f, -1.0f},
                                  UnityEngine::Vector2{0.0f, 1.0f});
    } else {
      cb->Clear();
      cb->CopyTexture(workId, pubId);
      UnityEngine::Graphics::ExecuteCommandBuffer(cb);
    }
  };
  auto flushDraws = [&](size_t startIdx, size_t endIdx) {
    if (startIdx >= endIdx) return;
    cb->Clear();
    cb->SetRenderTarget(workId);
    auto const identity = UnityEngine::Matrix4x4::get_identity();
    for (size_t i = startIdx; i < endIdx; i++) {
      auto const& z = kAudioLinkZones[i];
      if (z.pass < 0 || z.pass >= passCount) continue;
      auto* mpb = s.zoneMpbs[i].has_value() && *s.zoneMpbs[i] ? s.zoneMpbs[i]->ptr() : nullptr;
      if (mpb == nullptr) continue;
      cb->DrawProcedural(identity, s.material, z.pass, UnityEngine::MeshTopology::Triangles, 6, 1, mpb);
    }
    UnityEngine::Graphics::ExecuteCommandBuffer(cb);
  };

  // Respect m_UpdateZones needSwap boundaries so later passes see earlier outputs.
  size_t batchStart = 0;
  for (size_t i = 0; i < kAudioLinkZones.size(); i++) {
    if (i > batchStart && kAudioLinkZones[i].needSwap) {
      flushDraws(batchStart, i);
      publish();
      batchStart = i;
    }
  }
  flushDraws(batchStart, kAudioLinkZones.size());
  publish();
  UnityEngine::RenderTexture::SetActive(Alive(prevActivePtr) ? prevActivePtr : nullptr);
}

bool Load(State& s) {
  s.attempted = true;
  if (!WriteBundleFile()) {
    PaperLogger.warn("Vivify AudioLink: could not write the AudioLink bundle to '{}'", kBundlePath);
    return false;
  }
  auto bundle = UnityEngine::AssetBundle::LoadFromFile(StringW(kBundlePath));
  if (!Alive(bundle.unsafePtr())) {
    PaperLogger.warn("Vivify AudioLink: the AudioLink bundle did not load");
    return false;
  }
  auto* rawMaterial = bundle->LoadAsset(StringW(kMaterialAsset)).unsafePtr();
  auto* rawTexture = bundle->LoadAsset(StringW(kTextureAsset)).unsafePtr();
  auto* material = il2cpp_utils::try_cast<UnityEngine::Material>(rawMaterial).value_or(nullptr);
  auto* texture = il2cpp_utils::try_cast<UnityEngine::RenderTexture>(rawTexture).value_or(nullptr);
  std::string const rawMaterialType = DescribeRawObjectType(rawMaterial);
  std::string const rawTextureType = DescribeRawObjectType(rawTexture);
  PaperLogger.info("Vivify AudioLink: bundle assets rawMat={} (type='{}', cast={}) rawTex={} (type='{}', cast={})",
                   rawMaterial != nullptr, rawMaterialType, Alive(material), rawTexture != nullptr, rawTextureType,
                   Alive(texture));
  bundle->Unload(false);
  if (!Alive(material)) {
    PaperLogger.warn("Vivify AudioLink: the bundle has no AudioLink material (rawType='{}')", rawMaterialType);
    return false;
  }
  // Nothing managed references these once the bundle is gone, and a scene
  // change's Resources.UnloadUnusedAssets would otherwise take them.
  material->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
  s.materialRoot = material;
  auto* shader = material->get_shader().unsafePtr();
  bool const shaderAlive = Alive(shader);
  bool const shaderSupported = shaderAlive && shader->get_isSupported();
  std::string const shaderName =
      shaderAlive && shader->get_name() ? il2cpp_utils::detail::to_string(shader->get_name()) : std::string("<none>");
  PaperLogger.info("Vivify AudioLink: mat_AudioLink shader='{}' alive={} isSupported={} passes={}", shaderName,
                   shaderAlive, shaderSupported, shaderAlive ? shader->get_passCount() : 0);
  if (!shaderSupported) {
    PaperLogger.warn("Vivify AudioLink: this GPU rejects the AudioLink shader; AudioLink stays off");
    return false;
  }

  InitIds(s.ids);
  s.material = material;
  if (Alive(texture)) {
    texture->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
    s.texture = texture;
    s.usePingPongFallback = false;
  } else {
    PaperLogger.warn(
        "Vivify AudioLink: CustomRenderTexture unavailable (rawType='{}'); attempting ping-pong RenderTexture fallback",
        rawTextureType);
    s.texture = nullptr;
    s.usePingPongFallback = true;
    if (!InitPingPongFallback(s)) {
      PaperLogger.warn("Vivify AudioLink: ping-pong RenderTexture fallback failed; AudioLink stays off");
      s.usePingPongFallback = false;
      return false;
    }
  }
  s.samples.emplace(static_cast<Array<float>*>(ArrayW<float>(static_cast<il2cpp_array_size_t>(kSamplesPerArray))));
  s.stringVectors.emplace(static_cast<Array<UnityEngine::Vector4>*>(
      ArrayW<UnityEngine::Vector4>(static_cast<il2cpp_array_size_t>(kGlobalStringMaxLength / 4))));
  s.framesArray.emplace(static_cast<Array<float>*>(ArrayW<float>(static_cast<il2cpp_array_size_t>(kFrames))));
  ApplySettings(s);
  ApplyThemeColors(s, nullptr);
  ApplyGlobalString(s, s.ids.stringLocalPlayer, U"");
  ApplyGlobalString(s, s.ids.stringMasterPlayer, U"");
  ApplyGlobalString(s, s.ids.stringCustom1, U"");
  ApplyGlobalString(s, s.ids.stringCustom2, U"");
  auto* published = PublishedTexture(s);
  if (!Alive(published)) {
    ReleasePingPong(s);
    return false;
  }
  // AudioLink.cs SetAudioLinkGlobalTexture. When CustomRenderTexture loads,
  // its update mode is Realtime in the bundle itself; otherwise UpdatePingPong
  // drives the 11 AudioLink zones manually.
  UnityEngine::Shader::SetGlobalTexture(s.ids.audioTexture, static_cast<UnityEngine::Texture*>(published));
  s.active = true;
  PaperLogger.info("Vivify AudioLink: running (AudioLink 3.1.2 shader, mode={}), publishing _AudioTexture",
                   s.usePingPongFallback ? "ping-pong" : "CustomRenderTexture");
  return true;
}

void Unpublish(State& s) {
  if (s.active) {
    UnityEngine::Shader::SetGlobalTexture(s.ids.audioTexture, static_cast<UnityEngine::Texture*>(nullptr));
    s.active = false;
    PaperLogger.info("Vivify AudioLink: turned off");
  }
  if (s.usePingPongFallback && s.pingPongReady) {
    ReleasePingPong(s);
  }
}

// The song while playing a level, the menu's preview otherwise -- what
// BSAudioLink's GameProvider and MenuProvider hand AudioLink.
void FindSource(State& s) {
  int const frame = UnityEngine::Time::get_frameCount();
  if (Alive(s.source) && s.source->get_isPlaying()) return;
  if (frame - s.lastSourceSearchFrame < 30) return;
  s.lastSourceSearchFrame = frame;
  s.source = nullptr;
  GlobalNamespace::ColorScheme* scheme = nullptr;
  auto* sync = UnityEngine::Object::FindObjectOfType<GlobalNamespace::AudioTimeSyncController*>();
  if (Alive(sync) && Alive(sync->____audioSource.unsafePtr())) {
    s.source = sync->____audioSource.unsafePtr();
    // The level's colour scheme (overrides and map colours already applied),
    // from the installer that set the gameplay scene up. ColorManager itself
    // is a plain Zenject-bound class that FindObjectOfType cannot see.
    auto installers = UnityEngine::Resources::FindObjectsOfTypeAll<GlobalNamespace::GameplayCoreInstaller*>();
    for (auto* installer : installers) {
      if (!Alive(installer) || installer->____sceneSetupData == nullptr) continue;
      scheme = installer->____sceneSetupData->colorScheme;
      if (scheme != nullptr) break;
    }
  } else {
    auto* preview = UnityEngine::Object::FindObjectOfType<GlobalNamespace::SongPreviewPlayer*>();
    if (Alive(preview) && preview->____audioSourceControllers) {
      auto controllers = preview->____audioSourceControllers;
      int const channel = preview->____activeChannel;
      if (channel >= 0 && static_cast<size_t>(channel) < controllers.size() && controllers[channel] != nullptr) {
        auto* audio = controllers[channel]->audioSource.unsafePtr();
        if (Alive(audio)) s.source = audio;
      }
    }
  }
  if (scheme != s.appliedScheme) {
    s.appliedScheme = scheme;
    ApplyThemeColors(s, scheme);
  }
}

// AudioLink.cs FPSUpdate.
void FpsUpdate(State& s) {
  s.material->SetVector(s.ids.versionNumberAndFps,
                        UnityEngine::Vector4{3.02f, kVersionMajor, static_cast<float>(s.fpsCount), kVersionMinor});
  s.material->SetVector(s.ids.playerCountAndData, UnityEngine::Vector4{0, 0, 0, 0});
  s.fpsCount = 0;
  s.fpsTime++;
  constexpr double kElapsedTimeMSWBoundary = 1024;
  if (s.elapsedTime >= kElapsedTimeMSWBoundary) {
    s.fpsTime = 0;
    s.elapsedTime -= kElapsedTimeMSWBoundary;
    s.elapsedTimeMSW++;
  }
  int const now = static_cast<int>(UnityEngine::Time::get_time() * 1000.0f);
  int const delta = now - s.networkTimeMS;
  if (delta > 3000 || delta < -3000) {
    s.networkTimeMS = now;
  } else {
    s.networkTimeMS += delta / 20;
  }
}

// AudioLink.cs SendAudioOutputData, with its right-channel test for sources
// whose right channel stays silent.
void SendAudio(State& s) {
  auto* source = s.source;
  ArrayW<float> frames(static_cast<Array<float>*>(s.framesArray->ptr()));
  source->GetOutputData(frames, 0);
  std::copy(frames.begin(), frames.end(), s.framesL.begin());
  if (s.rightChannelTestCounter > 0) {
    if (s.ignoreRightChannel) {
      s.framesR = s.framesL;
    } else {
      source->GetOutputData(frames, 1);
      std::copy(frames.begin(), frames.end(), s.framesR.begin());
    }
    s.rightChannelTestCounter--;
  } else {
    s.rightChannelTestCounter = kRightChannelTestDelay;
    frames[0] = 0.0f;
    source->GetOutputData(frames, 1);
    std::copy(frames.begin(), frames.end(), s.framesR.begin());
    s.ignoreRightChannel = s.framesR[0] == 0.0f;
    if (s.ignoreRightChannel) s.framesR = s.framesL;
  }
  ArrayW<float> samples(static_cast<Array<float>*>(s.samples->ptr()));
  for (int i = 0; i < 4; i++) {
    auto const offset = static_cast<size_t>(i * kSamplesPerArray);
    std::copy_n(s.framesL.begin() + offset, kSamplesPerArray, samples.begin());
    s.material->SetFloatArray(s.ids.samplesL[static_cast<size_t>(i)], samples);
    std::copy_n(s.framesR.begin() + offset, kSamplesPerArray, samples.begin());
    s.material->SetFloatArray(s.ids.samplesR[static_cast<size_t>(i)], samples);
  }
}

// AudioLink.cs Update.
void Update(State& s) {
  double const delta = UnityEngine::Time::get_deltaTime();
  s.elapsedTime += delta;
  {
    double const deltaMS = delta * 1000.0;
    int advance = static_cast<int>(deltaMS);
    s.networkTimeMSAccumulatedError += deltaMS - advance;
    if (s.networkTimeMSAccumulatedError > 1) {
      s.networkTimeMSAccumulatedError--;
      advance++;
    }
    s.networkTimeMS += advance;
  }
  s.fpsCount++;
  if (s.elapsedTime >= s.fpsTime) FpsUpdate(s);

  auto const now = std::chrono::system_clock::now();
  std::time_t const wall = std::chrono::system_clock::to_time_t(now);
  std::tm local{};
  localtime_r(&wall, &local);
  double const subSecond =
      std::chrono::duration<double>(now.time_since_epoch()).count() - static_cast<double>(wall);
  double const localSeconds = local.tm_hour * 3600.0 + local.tm_min * 60.0 + local.tm_sec + subSecond;
  s.material->SetVector(s.ids.advancedTimeProps0,
                        UnityEngine::Vector4{static_cast<float>(s.elapsedTime), static_cast<float>(s.elapsedTimeMSW),
                                             static_cast<float>(localSeconds), 0.0f});
  double const utcSecondsUnix = std::chrono::duration<double>(now.time_since_epoch()).count();
  s.material->SetVector(s.ids.advancedTimeProps1,
                        UnityEngine::Vector4{static_cast<float>(s.networkTimeMS & 65535),
                                             static_cast<float>(s.networkTimeMS >> 16),
                                             static_cast<float>(std::floor(utcSecondsUnix / 86400.0)),
                                             static_cast<float>(std::fmod(utcSecondsUnix, 86400.0))});

  FindSource(s);
  if (!Alive(s.source)) return;
  SendAudio(s);
  // Beat Saber's music sources are 2D: no spatial falloff to evaluate, so the
  // volume goes through unchanged and the spatial blend is zero.
  float const volume = s.source->get_volume();
  s.material->SetFloat(s.ids.sourceVolume, volume);
  s.material->SetFloat(s.ids.sourceSpatialBlend, 0.0f);
  auto const position = s.source->get_transform()->get_position();
  s.material->SetVector(s.ids.sourcePosition, UnityEngine::Vector4{position.x, position.y, position.z, 0.0f});
  // AudioLink.cs autoSetMediaState.
  s.material->SetFloat(s.ids.mediaVolume, volume);
  float time = 0.0f;
  auto* clip = s.source->get_clip().unsafePtr();
  if (Alive(clip) && clip->get_length() > 0.0f) time = s.source->get_time() / clip->get_length();
  s.material->SetFloat(s.ids.mediaTime, time);
  s.material->SetFloat(s.ids.mediaPlaying, s.source->get_isPlaying() ? 1.0f : 3.0f);  // Playing / Stopped
  s.material->SetFloat(s.ids.mediaLoop, s.source->get_loop() ? 1.0f : 0.0f);
  if (s.usePingPongFallback) UpdatePingPong(s);
}

}  // namespace

bool IsActive() {
  return S().active;
}

void Tick() {
  auto& s = S();
  if (!GetAudioLinkEnabled()) {
    Unpublish(s);
    return;
  }
  if (!s.active) {
    if (s.attempted && Alive(s.material) && (Alive(s.texture) || s.usePingPongFallback)) {
      // Turned back on in the settings.
      if (s.usePingPongFallback && !s.pingPongReady) {
        auto* shader = s.material->get_shader().unsafePtr();
        if (!Alive(shader) || !shader->get_isSupported() || !InitPingPongFallback(s)) return;
      }
      auto* published = PublishedTexture(s);
      if (!Alive(published)) return;
      UnityEngine::Shader::SetGlobalTexture(s.ids.audioTexture, static_cast<UnityEngine::Texture*>(published));
      s.active = true;
    } else if (!s.attempted) {
      if (!Load(s)) return;
    } else {
      return;
    }
  }
  if (!Alive(s.material) || !Alive(PublishedTexture(s))) {
    Unpublish(s);
    return;
  }
  Update(s);
}

}  // namespace Vivify::AudioLink
