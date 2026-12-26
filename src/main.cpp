#include "VivifyUpdater.hpp"
#include "VivifyPrepProgress.hpp"
#include "main.hpp"
#include "VivifySeparateEye.hpp"
#include "VivifyGlobalLog.hpp"
#include "VivifyCrashReport.hpp"
#include "VivifyLogUpload.hpp"
#include "VivifyReplayRecorder.hpp"
#include "bsml/shared/BSML.hpp"
#include "bsml/shared/BSML/MainThreadScheduler.hpp"
#include "songcore/shared/SongCore.hpp"
#include "bsml/shared/BSML/Components/ModalView.hpp"
#include "bsml/shared/BSML/Components/Settings/ToggleSetting.hpp"
#include "bsml/shared/BSML/Components/Settings/IncrementSetting.hpp"
#include <sstream>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <algorithm>
#include <ctime>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include "VivifyRuntime.hpp"
#include "VivifyRuntimeInternal.hpp"
#include "VivifyReport.hpp"
#include "VivifyRecovery.hpp"
#include "VivifyGeometryRouting.hpp"
#include "VivifyBundleIntegrity.hpp"
#include <string>
#include <string_view>
#include <fstream>
#include <chrono>
#include <atomic>
#include <mutex>
#include <filesystem>
#include "HMUI/ViewController.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Transform.hpp"
#include "bsml/shared/BSML-Lite/Creation/Buttons.hpp"
#include "bsml/shared/BSML-Lite/Creation/Layout.hpp"
#include "bsml/shared/BSML-Lite/Creation/Misc.hpp"
#include "bsml/shared/BSML-Lite/Creation/Settings.hpp"
#include "bsml/shared/BSML/Components/Settings/DropdownListSetting.hpp"
#include "bsml/shared/BSML-Lite/Creation/Text.hpp"
#include "VivifyCompat.hpp"
#include "HMUI/CurvedTextMeshPro.hpp"
#include "TMPro/TextMeshProUGUI.hpp"
#include "TMPro/TextOverflowModes.hpp"
#include "UnityEngine/RectTransform.hpp"
#include "UnityEngine/UI/LayoutElement.hpp"
#include "UnityEngine/RectOffset.hpp"
#include "UnityEngine/UI/VerticalLayoutGroup.hpp"
#include "bsml/shared/BSML/Settings/BSMLSettings.hpp"
#include "custom-types/shared/register.hpp"
#include "scotland2/shared/modloader.h"
#include <dlfcn.h>
#include <vector>

static modloader::ModInfo modInfo{MOD_ID, VERSION, 0};
// A rebuild of the same version, shown beside it in the menu and the logs.
constexpr char const* kBuildLabel = "";
// The Beat Saber build this library targets, in the log headers (issue #166:
// a report named only the game version, and no log said which build it was).
#ifdef VIVIFY_GAME_1_45_3
constexpr char const* kGameLabel = " for Beat Saber 1.45.3";
#else
constexpr char const* kGameLabel = " for Beat Saber 1.40.8";
#endif

// Defined below, outside this namespace; the settings reset button re-applies it.
void EnsureConfigDefaults();

namespace {
constexpr std::string_view kMultipassRenderingConfigKey = "multipassRendering";
constexpr std::string_view kVivifyDebugLoggingConfigKey = "vivifyDebugLogging";
constexpr std::string_view kDisableBeat0FilmgrainBlitConfigKey = "disableBeat0FilmgrainBlit";
constexpr std::string_view kDisableAllBlitsConfigKey = "disableAllBlits";
constexpr std::string_view kDisableCreateCameraDepthConfigKey = "disableCreateCameraDepth";
// Ported from the rbatteries1-design/Lars27110 base.
constexpr std::string_view kDisableCustomNoteVisualsConfigKey = "disableCustomNoteVisuals";
constexpr std::string_view kDisableVisualsInMultiplayerConfigKey = "disableVisualsInMultiplayer";
constexpr std::string_view kDisableVRCenterAdjustConfigKey = "disableVRCenterAdjust";
constexpr std::string_view kConvertPcBundlesOnDeviceConfigKey = "convertPcBundlesOnDevice";
constexpr std::string_view kStandInShadingConfigKey = "standInShading";
constexpr std::string_view kSceneDepthConfigKey = "sceneDepthTexture";
constexpr std::string_view kSubmitScoresConfigKey = "submitScoresOnVivifyMaps";
constexpr std::string_view kTranslateShadersConfigKey = "translateShadersOnConversion";
constexpr std::string_view kAudioLinkConfigKey = "audioLink";
constexpr std::string_view kMapRealtimeShadowsConfigKey = "mapRealtimeShadows";
// On by default again since 0.15.3, reduced (see VivifyObjectPrefabs.cpp's
// ReduceReflectionProbes) unless "Full Reflection Probes" is on. A new key, so
// the saved "off" of 0.15.1-0.15.2 does not stick: Get Your Wish's water
// reflects the map through its probe, and with probes off it reflected only
// the notes (#102).
constexpr std::string_view kMapReflectionProbesConfigKey = "mapReflectionProbesV2";
constexpr std::string_view kFullReflectionProbesConfigKey = "fullReflectionProbes";
constexpr std::string_view kSingleViewMapCamerasConfigKey = "singleViewMapCameras";
constexpr std::string_view kAutoEffectResolutionConfigKey = "autoEffectResolution";
constexpr std::string_view kSeparateEyeFollowsEffectResolutionConfigKey = "separateEyeFollowsEffectResolution";
constexpr std::string_view kSeparateEyeKeepSceneDepthConfigKey = "separateEyeKeepSceneDepth";
constexpr std::string_view kCrashRecoveryConfigKey = "crashRecovery";
// On by default from 0.15.19 (new key): it acts only while Replay renders.
constexpr std::string_view kReplayRenderModeConfigKey = "replayRenderModeV2";
constexpr std::string_view kBlitFixConfigKey = "blitScreenTextureFix";
// Map sabers (AssignObjectPrefab saber) replace the player's own, custom saber
// mods included. Off keeps the player's sabers on every map (0.15.4).
constexpr std::string_view kMapSabersConfigKey = "mapSabers";
// Field Of View % during Vivify maps: 100 is the headset's own (0.15.12).
constexpr std::string_view kFieldOfViewConfigKey = "fieldOfViewPercent";
// The headset's fixed foveated rendering level during Vivify maps: 0 leaves
// the game's own setting alone, 1-4 are the system's low to high-top (0.15.10).
constexpr std::string_view kFoveationConfigKey = "vivifyFoveationLevel";
// Lets lights another mod puts on the sabers light a Vivify map's objects.
// Off by default: they are switched off while a Vivify map plays (0.15.9).
constexpr std::string_view kSaberLightsConfigKey = "saberLightsOnMapObjects";
// On a Vivify map that brings its own saber model or trail, other saber mods'
// sabers (CustomModels, ReeSabers) are switched off for the level, so the
// map's model and trail are what is drawn and follow the saber (0.15.51).
constexpr std::string_view kTurnOffSaberModsConfigKey = "turnOffSaberModsForMapSabers";
// The same, one setting per saber mod (0.16.12): CustomModels (and Qosmetics)
// and ReeSabers. They start from turnOffSaberModsForMapSabers, which is kept
// only for that.
constexpr std::string_view kAutoOffCustomModelsConfigKey = "autoOffCustomModelsForMapSabers";
constexpr std::string_view kAutoOffReeSabersConfigKey = "autoOffReeSabersForMapSabers";
// SHA-256 corruption protection on every bundle (0.16.12).
constexpr std::string_view kBundleIntegrityConfigKey = "bundleIntegrityChecks";
// Metalit's Replay switched off for Replay4Vivify (0.16.12, Maintenance).
constexpr std::string_view kReplaceReplayConfigKey = "replaceReplayWithReplay4Vivify";
// ReeSabers' tricks (spin, throw) move the map's saber too (0.16.11): its own
// saber keeps running, unseen, and the map's follows what a trick does to it.
constexpr std::string_view kReeSabersTricksConfigKey = "reeSabersTricksOnMapSabers";
// Accessibility (0.17.0, VivifyAccessibility.cpp): a photosensitivity warning
// for maps with many screen effects, and two vertigo aids.
constexpr std::string_view kEpilepsyWarningConfigKey = "showEpilepsyWarning";
constexpr std::string_view kEpilepsyChoiceKey = "epilepsyWarningChoice";  // per map: 1 proceed, 2 blits off
constexpr std::string_view kForceNativeRunwayConfigKey = "forceNativeRunway";
constexpr std::string_view kHighRefreshRateConfigKey = "highRefreshRate";
// Switches off a screen effect that turns a normal picture into one flat
// colour for three seconds, and logs what went in and out (0.15.7).
constexpr std::string_view kFlatScreenGuardConfigKey = "flatScreenGuard";
// Renamed in 0.14.18 so every install starts with it off: 0.14.15 saved it
// as on, and it may be what froze converted maps in the menu.
constexpr std::string_view kPrepareShadersConfigKey = "prepareShadersInMenu";
constexpr std::string_view kGeometryEffectsConfigKey = "drawGeometryShaderEffects";
// The CPU Geometry Shader Patch switch. The key keeps its V3 name so existing
// installs retain their saved preference; which patch version runs is its
// own setting below.
constexpr std::string_view kGeometryBothEyesConfigKey = "geometryCpuPatchV3";
// Which CPU Geometry Shader Patch the switch above runs (3 or 4), and who
// chose it: "default" (follows the build default), "user" (the setting) or
// "watchdog" (V4 fell back to V3 after a low-frame-rate trip).
// docs/GEOMETRY_CPU_PATCH_V4.md, "Default migration".
constexpr std::string_view kGeometryPatchVersionConfigKey = "geometryCpuPatchVersion";
constexpr std::string_view kGeometryPatchVersionSourceConfigKey = "geometryCpuPatchVersionSource";
// V3 stays the shipped default until the Quest validation matrix is complete.
// Build with -DVIVIFY_GEOMETRY_V4_DEFAULT to make V4 the default; installs
// whose version was never chosen by the player then move to V4, and V3 stays
// available as the fallback.
#ifdef VIVIFY_GEOMETRY_V4_DEFAULT
constexpr int kGeometryPatchBuildDefault = 4;
#else
constexpr int kGeometryPatchBuildDefault = 3;
#endif
// Geometry-shader effects drawn a second time for the right eye (0.15.12).
constexpr std::string_view kGeometryEyeCopyConfigKey = "geometryRightEyeCopy";
constexpr std::string_view kPcShadersForEmptyConfigKey = "pcShadersForEmptyQuestShaders";
constexpr std::string_view kStandInShaderNameConfigKey = "standInShaderName";
// Send Logs (0.15.20), and the address of the log relay that commits them to
// the LOGS branch. The address comes from the build (repository variable
// VIVIFY_LOG_RELAY_URL) unless the config sets one.
constexpr std::string_view kSendLogsConfigKey = "sendLogs";
constexpr std::string_view kLogRelayUrlConfigKey = "logRelayUrl";
#ifndef VIVIFY_LOG_RELAY_URL
#define VIVIFY_LOG_RELAY_URL ""
#endif
constexpr std::string_view kEffectResolutionConfigKey = "effectResolutionPercent";
// Offscreen Culling is off by default since 0.15.3, under a new key so that
// everyone's saved "on" from earlier builds is reset once: an animator frozen
// while its objects are out of view never brings into view an object it
// animates from scale 0 or from a disabled renderer. Get Your Wish's lyrics
// and other elements only appeared with culling off (#102).
constexpr std::string_view kOffscreenCullingConfigKey = "offscreenCullingV2";
constexpr std::string_view kPoolReplacementsConfigKey = "poolNoteReplacements";
constexpr std::string_view kCrashGuardConfigKey = "crashGuard";
constexpr std::string_view kPcBundleForMissingShadersConfigKey = "pcBundleForMissingShaders";
constexpr std::string_view kFarCullingConfigKey = "farCullingDistance";
constexpr std::string_view kNoteDrawDistanceConfigKey = "noteDrawDistance";
bool gMultipassRenderingEnabled = true;
bool gExperimentalSeparateEye = false;
constexpr std::string_view kExperimentalSeparateEyeKey = "experimentalSeparateEyeRenderer";
std::string gGeometrySeparateEyeLevel;
bool gUniformTriangleTessellation = false;
constexpr std::string_view kUniformTriangleTessellationKey = "uniformTriangleTessellation";
// Maps whose shaders tessellate (Lifelike's Bytesized/Grass) get the
// Separate-Eye Renderer and Triangle Tessellation by themselves (0.16.11):
// with both off, which is the default, their grass never drew.
bool gAutoTessellationMaps = true;
constexpr std::string_view kAutoTessellationMapsConfigKey = "autoTessellationMaps";
bool gVivifyDebugLogging = false;
bool gSendLogs = true;
// Set when the in-game updater installed a dev (latest main) or nightly
// build, cleared when it installs a release (0.15.21). "Update Vivify" then
// asks for a second press, since it would go back to an older stable build.
bool gInstalledPrereleaseBuild = false;
// Replay recorder (0.15.22): on by default; with BeatLeader installed it
// records its own, so Vivify does not unless asked.
bool gRecordReplays = true;
constexpr std::string_view kRecordReplaysConfigKey = "recordReplays";
bool gRecordReplaysWithBeatLeader = false;
constexpr std::string_view kRecordReplaysWithBeatLeaderConfigKey = "recordReplaysWithBeatLeader";
constexpr std::string_view kInstalledPrereleaseConfigKey = "installedPrereleaseBuild";
std::string gLogRelayUrl;
bool gDisableBeat0FilmgrainBlit = false;
bool gDisableAllBlits = false;
bool gDisableCreateCameraDepth = false;
bool gDisableCustomNoteVisuals = false;
// Defaults to true, matching the base this was ported from: Vivify's world-space
// note/saber/debris replacements aren't validated for multiplayer lobbies, so they
// stay off there unless the player opts back in.
bool gDisableVisualsInMultiplayer = true;
bool gDisableVRCenterAdjust = false;
// Replaces the old "allowUnsafeWindowsBundleFallback" toggle. That one handed a
// PC-built AssetBundle straight to Unity, which simply reports no assets on
// Android. This one instead retargets the archive to Android on device first
// (see VivifyBundleConvert), so the geometry/prefabs in it actually load.
// Defaults on: it only ever runs when a map has no Android bundle at all and no
// downloadable one, i.e. when the alternative is an unplayable map.
bool gConvertPcBundlesOnDevice = true;
// When a bundle's shader cannot run on this GPU, Vivify swaps in a generic
// stand-in so the mesh is at least visible. That trades "invisible" for
// "visible but wrong", and for a converted PC bundle "wrong" often means flat
// white. Turning this off leaves such meshes undrawn instead, which also means
// notes and sabers keep the game's own visuals rather than a white stand-in.
bool gStandInShading = true;
// Estimated Look (0.15.27): stand-ins chosen to draw the way each material
// was meant to (alpha-cut, alpha-blended, additive) rather than one opaque one.
bool gEstimatedLook = true;
constexpr std::string_view kEstimatedLookConfigKey = "estimatedLook";
bool gSceneDepth = true;
// Vivify does not change note timing, scoring, or anything else a leaderboard
// cares about -- it changes how a map looks. Submission was nevertheless being
// turned off for every map carrying the Vivify requirement, and with it off
// BeatLeader and ScoreSaber record no replay, so Vivify maps had no replays to
// watch or render at all.
bool gSubmitScores = true;
// On-device conversion now cross-compiles a PC bundle's DirectX shader programs
// to GLSL ES (VivifyDxbc) rather than only retargeting the archive, so a
// converted map can render its own shading instead of a stand-in. A shader
// using anything outside the translated subset is left exactly as it was, so
// the worst case is the behaviour this replaces. Turning this off falls back to
// the retarget-only conversion, which is the escape hatch if a translated
// bundle turns out worse than an unshaded one -- no new build required, just
// reconvert.
bool gTranslateShaders = true;
bool gAudioLink = true;
bool gMapRealtimeShadows = false;
bool gMapReflectionProbes = true;
bool gMapSabers = true;
bool gSaberLights = false;
bool gTurnOffSaberMods = true;
bool gAutoOffCustomModels = true;
bool gAutoOffReeSabers = true;
bool gBundleIntegrity = true;
bool gReplaceReplay = false;
bool gReeSabersTricks = true;
bool gShowEpilepsyWarning = true;
bool gForceNativeRunway = false;
bool gHighRefreshRate = false;
bool gFlatScreenGuard = true;
// The game's own mirrors during a Vivify map (0.15.18); per map only.
bool gGameMirrors = true;
// Measured Mirror Layout (0.17.0); per map only. Off: the game's mirrors are
// drawn exactly as the game draws them, without the mirror test's changes.
bool gMeasuredMirrorLayout = true;
// Game Bloom (0.15.45): turn the game's bloom post-processing on while a
// Vivify map plays, whatever the game's graphics setting. Some maps only show
// parts drawn as glow with it (Lifelike's runway text). Per map too.
bool gForceBloom = false;
bool gFullReflectionProbes = false;
bool gSingleViewMapCameras = true;
bool gAutoEffectResolution = true;

// Auto Effect Resolution (0.15.3). Final Slaughter (#100) runs a three-pass
// full-screen effect at full resolution on top of a depth pass for most of
// the song; the Quest falls behind, its frame synthesis fills in, and notes
// look like they stop and slide back and forth. When frames stay slow against
// the best this level has managed, map effects step down 10% at a time (to
// 40% at least) and back up once there is room again. Frame times are only
// compared with each other, so 72, 90 and 120 Hz all work.
std::atomic<int> gAutoEffectPercent{100};
struct AutoEffectState {
  double average = 0.0;      // exponential moving average of frame time, s
  double best = 0.0;         // fastest average this level
  double slowFor = 0.0;      // how long the average has been well above best
  double fastFor = 0.0;      // how long it has been close to best
  double elapsed = 0.0;
} gAutoEffect;

// Separate-eye resolution (0.15.38). The Separate-Eye Renderer draws the scene
// once per eye; with Aether's ambient section (geometry effect, glass rocks,
// a bokeh blur) that held the game at 33-37 fps, and the headset showing each
// frame twice made everything that moved ghost. Automatic (the default): while
// the eyes are drawn separately and frames stay slow against the best this
// level has managed, the eye images step down 10% at a time (to 50% at least),
// and back up after a stretch at full speed. A raise that is slow again within
// 3 s ends the raising for the level, so it does not see-saw. Off by default,
// "Separate Eyes Follow Effect Resolution" uses the Effect Resolution % instead.
bool gSeparateEyeFollowsEffectResolution = false;
// Separate-Eye Renderer: keep the main camera drawing the scene (0.15.45). Off
// (default), the eye images replace its scene draw, two scene draws a frame,
// and map effects that read scene depth get none. On, a third draw supplies
// that depth -- slow.
bool gSeparateEyeKeepSceneDepth = false;
std::atomic<int> gSeparateEyePercent{100};
struct SeparateEyeAutoState {
  double average = 0.0;
  double best = 0.0;
  double slowFor = 0.0;
  double fastFor = 0.0;
  double elapsed = 0.0;
  double sinceRaise = 1e9;
  int ceiling = 100;
} gSeparateEyeAuto;
bool gCrashRecovery = true;
std::atomic<bool> gRecoveryModeActive{false};
bool gReplayRenderMode = true;
bool gBlitFix = false;
bool gPrepareShaders = true;
bool gGeometryEffects = false;
bool gGeometryBothEyes = true;
int gGeometryPatchVersion = kGeometryPatchBuildDefault;
std::string gGeometryPatchVersionSource{Vivify::GeometryRouting::kVersionSourceDefault};
bool gGeometryEyeCopy = true;
bool gPcShadersForEmpty = true;
// Which shader to use as the stand-in, by name, overriding the automatic pick.
//
// Empty means "choose automatically". This exists because the right answer
// depends on what a particular Beat Saber build actually ships, and that list
// is only knowable from a headset: several builds shipped with a stand-in that
// turned out to render black on the device. The session log prints every
// runnable shader name, so a name from that list can be dropped in here and
// tried immediately rather than waiting for another build.
std::string gStandInShaderName;
// Percent of the eye resolution map post-process effects render at.
int gEffectResolution = 100;
// Animators in a map's prefabs skip updating while none of their renderers is
// on screen (0.14.23).
bool gOffscreenCulling = false;
bool gPoolReplacements = true;
// Two loads of a converted bundle that never finish put it into the
// untranslated (grey) fallback; off, that never happens (0.14.24).
bool gCrashGuard = true;
// A Quest bundle missing shaders its PC build has is played from the converted
// PC build instead of being patched (0.14.24).
bool gPcBundleForMissingShaders = false;
// Metres beyond which the main camera draws nothing; 0 is off (0.14.23).
int gFarCullingDistance = 0;
// Note Draw Distance (0.15.45): a map's own note models are not drawn while
// farther than this from the player; 0 is off. Notes only, unlike Far
// Culling: Aether's wireframe notes cost frames while still far away.
int gNoteDrawDistance = 0;
int gFoveationLevel = 0;
int gFieldOfView = 100;

// Both diagnostic files live beside the mod's own data, and both are .txt.
//
// This used to be Logs/Vivify.log. A .log file has no default handler on Android
// or Windows, so tapping it does nothing and it looks like no log exists at all
// -- and it sat in a different directory from the per-level report, so there
// were two places to look. One directory, two .txt files, both openable.
constexpr std::string_view kVivifyLogDir = "/sdcard/ModData/com.beatgames.beatsaber/Mods/Vivify";
constexpr std::string_view kVivifyLogPath =
    "/sdcard/ModData/com.beatgames.beatsaber/Mods/Vivify/VivifySession.txt";

// A session log must not fill a headset, and it is truncated at launch anyway,
// so this only has to bound one play session.
constexpr std::streamoff kVivifyLogMaxBytes = 13 * 1024 * 1024;

std::ofstream gVivifyLogFile;
std::mutex gVivifyLogMutex;
// vivify_global.txt: every session appended, never truncated; 9 MB parts
// (vivify_global-p2.txt, ...), the older half deleted past 1 GB in total.
Vivify::GlobalLog gVivifyGlobalLog(std::string(kVivifyLogDir), "vivify_global", 9ull * 1024 * 1024,
                                   1024ull * 1024 * 1024);

std::string WallClockText() {
  std::time_t const now = std::time(nullptr);
  std::tm local{};
  localtime_r(&now, &local);
  char buffer[32];
  std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &local);
  return buffer;
}
bool gVivifyLogSinkInstalled = false;
bool gVivifyLogCapped = false;
std::chrono::steady_clock::time_point gVivifyLogLastFlush{};
std::atomic<int64_t> gVivifyFlushEveryLineUntil{0};  // steady_clock ticks

void InstallVivifyFileLogSink() {
  if (gVivifyLogSinkInstalled) return;
  gVivifyLogSinkInstalled = true;
  std::error_code ec;
  std::filesystem::create_directories(std::string(kVivifyLogDir), ec);

  // Each of the three files is opened on its own: one that cannot be opened
  // used to return from here before the others were even tried.
  errno = 0;
  gVivifyLogFile.open(std::string(kVivifyLogPath), std::ios::out | std::ios::trunc);
  int const sessionOpenErrno = errno;
  if (gVivifyLogFile.is_open()) {
    gVivifyLogFile << "=== Vivify " << VERSION << kBuildLabel << (kLiteBuild ? " (lite)" : "") << kGameLabel << " session log, started "
                   << WallClockText() << " ===\n";
    gVivifyLogFile.flush();
  }
  gVivifyLogLastFlush = std::chrono::steady_clock::now();
  try {
    gVivifyGlobalLog.Open("=== Vivify " + std::string(VERSION) + kBuildLabel + (kLiteBuild ? " (lite)" : "") + kGameLabel + " session started " +
                          WallClockText() + " ===");
  } catch (...) {
  }

  Paper::Logger::AddLogSink([](Paper::LogData const& data) {
    if (!data.tag.has_value() || *data.tag != std::string_view(MOD_ID)) return;
    std::lock_guard<std::mutex> lock(gVivifyLogMutex);
    bool const important = data.level >= Paper::LogLevel::WRN;
    auto const now = std::chrono::steady_clock::now();
    bool const everyLine = now.time_since_epoch().count() < gVivifyFlushEveryLineUntil.load();
    Vivify::CrashReport::NoteLine(data.message);
    if (gVivifyGlobalLog.IsOpen()) {
      gVivifyGlobalLog.Write(WallClockText() + " [" + std::string(Paper::format_as(data.level)) + "] " +
                             std::string(data.message));
      if (important || everyLine) gVivifyGlobalLog.Flush();
    }
    if (!gVivifyLogFile.is_open() || gVivifyLogCapped) return;

    gVivifyLogFile << '[' << Paper::format_as(data.level) << "] " << data.message << '\n';

    if (gVivifyLogFile.tellp() > kVivifyLogMaxBytes) {
      gVivifyLogFile << "=== log capped at " << (kVivifyLogMaxBytes / (1024 * 1024))
                     << "MB; further lines go to logcat only ===\n";
      gVivifyLogFile.flush();
      gVivifyLogCapped = true;
      return;
    }

    // Flushing every line meant an sdcard write per log line, on whichever
    // thread logged -- including the main thread mid-gameplay, where Vivify can
    // be noisy. Warnings and errors still flush immediately, because those are
    // the lines that matter if the game stops before the buffer is written;
    // ordinary lines are flushed at most a few times a second.
    if (important || everyLine || now - gVivifyLogLastFlush > std::chrono::milliseconds(250)) {
      gVivifyLogFile.flush();
      gVivifyGlobalLog.Flush();
      gVivifyLogLastFlush = now;
    }
  });

  // Where each file went, or exactly why it did not, as the first lines every
  // file that did open will carry. A report of "the global log is never
  // created" can then be answered from the session log alone.
  if (gVivifyLogFile.is_open()) {
    PaperLogger.info("Vivify log files: session -> {}", kVivifyLogPath);
  } else {
    PaperLogger.warn("Vivify log files: session log could not be opened at {}: {}", kVivifyLogPath,
                     sessionOpenErrno != 0 ? std::strerror(sessionOpenErrno) : "unknown error");
  }
  if (gVivifyGlobalLog.IsOpen()) {
    PaperLogger.info("Vivify log files: global -> {}", gVivifyGlobalLog.CurrentPath().string());
  } else {
    PaperLogger.warn("Vivify log files: global log could not be opened: {}",
                     gVivifyGlobalLog.LastError().empty() ? "unknown reason" : gVivifyGlobalLog.LastError());
  }
  if (Vivify::Report::Append("SESSION STARTED", "Vivify " + std::string(VERSION) + (kLiteBuild ? " (lite)" : "") +
                                                    "; one block per level follows.\n")) {
    PaperLogger.info("Vivify log files: report -> {}", Vivify::Report::FilePath());
  } else {
    PaperLogger.warn("Vivify log files: report could not be written at {}: {}", Vivify::Report::FilePath(),
                     Vivify::Report::LastError());
  }
}

}  // namespace

// Writes everything logged so far to the session and global logs now. For the
// steps around a level's end (0.15.0): a native crash there loses whatever is
// still buffered, and the last step that reached the file is the clue.
void FlushVivifyLogsEveryLineFor(int seconds) {
  auto const until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  gVivifyFlushEveryLineUntil.store(until.time_since_epoch().count());
  FlushVivifyLogs();
}

void FlushVivifyLogs() {
  std::lock_guard<std::mutex> lock(gVivifyLogMutex);
  if (gVivifyLogFile.is_open()) gVivifyLogFile.flush();
  gVivifyGlobalLog.Flush();
}

namespace {
void EnsureConfigObject() {
  auto& doc = getConfig().config;
  if (!doc.IsObject()) {
    doc.SetObject();
  }
}

// The string equivalent of EnsureBoolConfigValue, for settings whose value is a
// name rather than a switch.
bool EnsureStringConfigValue(std::string_view key, std::string const& defaultValue,
                             std::string& value) {
  auto& doc = getConfig().config;
  auto it = doc.FindMember(key.data());
  if (it != doc.MemberEnd() && it->value.IsString()) {
    value.assign(it->value.GetString(), it->value.GetStringLength());
    return false;
  }

  auto& allocator = doc.GetAllocator();
  value = defaultValue;
  rapidjson::Value stored(defaultValue.c_str(), static_cast<rapidjson::SizeType>(defaultValue.size()),
                          allocator);
  if (it == doc.MemberEnd()) {
    doc.AddMember(rapidjson::Value(key.data(), allocator), stored, allocator);
  } else {
    it->value = stored;
  }
  return true;
}

// The integer equivalent of EnsureBoolConfigValue; a stored value outside
// [minValue, maxValue] is replaced by the default.
bool EnsureIntConfigValue(std::string_view key, int defaultValue, int minValue, int maxValue, int& value) {
  auto& doc = getConfig().config;
  auto it = doc.FindMember(key.data());
  if (it != doc.MemberEnd() && it->value.IsInt() && it->value.GetInt() >= minValue &&
      it->value.GetInt() <= maxValue) {
    value = it->value.GetInt();
    return false;
  }

  auto& allocator = doc.GetAllocator();
  value = defaultValue;
  if (it == doc.MemberEnd()) {
    doc.AddMember(rapidjson::Value(key.data(), allocator), rapidjson::Value(defaultValue), allocator);
  } else {
    it->value.SetInt(defaultValue);
  }
  return true;
}

bool EnsureBoolConfigValue(std::string_view key, bool defaultValue, bool& value) {
  auto& doc = getConfig().config;
  auto it = doc.FindMember(key.data());
  if (it != doc.MemberEnd() && it->value.IsBool()) {
    value = it->value.GetBool();
    return false;
  }

  auto& allocator = doc.GetAllocator();
  value = defaultValue;
  if (it == doc.MemberEnd()) {
    doc.AddMember(rapidjson::Value(key.data(), allocator), rapidjson::Value(defaultValue), allocator);
  } else {
    it->value.SetBool(defaultValue);
  }
  return true;
}

// True only while the settings view controller is being constructed.
//
// BSML toggles are live the moment they exist, and a toggle that fires its
// change callback while it is still being set up writes that transient value
// straight through to the config file -- which is how "Stand-In Shading" went
// from on to off mid-session without anybody touching it, and with it every
// converted map's geometry stopped being repaired. A player cannot tap a
// control that is not on screen yet, so any change arriving in this window is
// construction noise and is dropped.
bool gSettingsMenuBuilding = false;

void SetBoolConfigValue(std::string_view key, bool enabled, bool& value) {
  if (gSettingsMenuBuilding) {
    PaperLogger.info("Vivify settings: ignoring a '{}' change to {} that arrived while the menu was "
                     "still being built",
                     key, enabled ? "on" : "off");
    return;
  }
  auto& config = getConfig();
  auto& doc = config.config;
  EnsureConfigObject();
  auto& allocator = doc.GetAllocator();
  auto it = doc.FindMember(key.data());
  if (it == doc.MemberEnd()) {
    doc.AddMember(rapidjson::Value(key.data(), allocator), rapidjson::Value(enabled), allocator);
  } else {
    it->value.SetBool(enabled);
  }
  value = enabled;
  config.Write();
}

// "Use Windows Bundle For This Map" (0.14.29): song folder names whose PC
// bundle is converted and played even though they ship a Quest bundle.
constexpr char const* kWindowsBundleMapsConfigKey = "windowsBundleMaps";
// Use Windows Bundle For All Maps (0.16.3): on top of the list above, which
// it leaves untouched.
constexpr std::string_view kWindowsBundleAllMapsConfigKey = "windowsBundleAllMaps";
bool gWindowsBundleAllMaps = false;

std::string MapKeyOf(std::string const& levelPath) {
  std::string trimmed = levelPath;
  while (!trimmed.empty() && (trimmed.back() == '/' || trimmed.back() == '\\')) trimmed.pop_back();
  return std::filesystem::path(trimmed).filename().string();
}

// Per-map settings (0.15.18). For each map (by song folder name) a few
// settings can be set On or Off instead of following the global value:
//   "mapSettings": { "<song folder>": { "<setting's config key>": true, ... } }
// The value stored is the setting's own value (disableAllBlits=true means
// effects off). Only settings read while a map plays are offered: the
// geometry ones decide how a bundle is converted, and a conversion running
// for another map would pick up this map's choice.
constexpr char const* kMapSettingsConfigKey = "mapSettings";
constexpr std::string_view kGameMirrorsConfigKey = "gameMirrors";
constexpr std::string_view kMeasuredMirrorLayoutConfigKey = "measuredMirrorLayout";
constexpr std::string_view kForceBloomConfigKey = "forceBloom";

std::mutex gMapOverridesMutex;
std::string gMapOverridesFor;  // song folder name the cache below is for
std::string gGrabMapKey;  // map whose shaders read a named screen grab (NoteMapGrabsScreen)
std::string gTessMapKey;  // map whose shaders tessellate (NoteMapNeedsTessellation)
std::unordered_map<std::string, bool> gMapOverrides;
// Number settings set for the map (0.16.3): Effect Resolution, Field Of
// View and the rest of Performance, stored as JSON numbers beside the bools.
std::unordered_map<std::string, int> gMapIntOverrides;

void LoadMapOverridesLocked(std::string const& mapKey) {
  gMapOverridesFor = mapKey;
  gMapOverrides.clear();
  gMapIntOverrides.clear();
  if (mapKey.empty()) return;
  auto const& doc = getConfig().config;
  if (!doc.IsObject()) return;
  auto all = doc.FindMember(kMapSettingsConfigKey);
  if (all == doc.MemberEnd() || !all->value.IsObject()) return;
  auto map = all->value.FindMember(mapKey.c_str());
  if (map == all->value.MemberEnd() || !map->value.IsObject()) return;
  for (auto const& member : map->value.GetObject()) {
    if (member.value.IsBool()) gMapOverrides[member.name.GetString()] = member.value.GetBool();
    else if (member.value.IsInt()) gMapIntOverrides[member.name.GetString()] = member.value.GetInt();
  }
}

// The selected map's own value for a setting, if it has one.
std::optional<bool> MapOverride(std::string_view key) {
  std::lock_guard lock(gMapOverridesMutex);
  if (gMapOverrides.empty()) return std::nullopt;
  auto it = gMapOverrides.find(std::string(key));
  if (it == gMapOverrides.end()) return std::nullopt;
  return it->second;
}

// Export / Import Settings (0.17.0): every Vivify setting, each map's own
// settings included, as one JSON file a player can keep, share or copy to
// another headset. Written as {"vivifyVersion", "exported", "settings"}; a
// bare settings object (the config file itself) imports too.
constexpr char const* kSettingsExportPath = "/sdcard/ModData/com.beatgames.beatsaber/Mods/Vivify/VivifySettings.json";

std::string ExportSettingsJson() {
  try {
    auto const& doc = getConfig().config;
    if (!doc.IsObject()) return "Nothing to export: no settings loaded";
    rapidjson::Document out;
    out.SetObject();
    auto& allocator = out.GetAllocator();
    out.AddMember("vivifyVersion", rapidjson::Value(VERSION, allocator), allocator);
    out.AddMember("exported", rapidjson::Value(static_cast<int64_t>(std::time(nullptr))), allocator);
    rapidjson::Value settings;
    settings.CopyFrom(doc, allocator);
    out.AddMember("settings", settings, allocator);
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
    out.Accept(writer);
    std::filesystem::create_directories(std::filesystem::path(kSettingsExportPath).parent_path());
    std::string const temp = std::string(kSettingsExportPath) + ".tmp";
    {
      std::ofstream file(temp, std::ios::binary | std::ios::trunc);
      file.write(buffer.GetString(), static_cast<std::streamsize>(buffer.GetSize()));
      if (!file) return "Export failed: could not write " + std::string(kSettingsExportPath);
    }
    std::filesystem::rename(temp, kSettingsExportPath);
    int maps = 0;
    if (auto all = doc.FindMember(kMapSettingsConfigKey); all != doc.MemberEnd() && all->value.IsObject())
      maps = static_cast<int>(all->value.MemberCount());
    PaperLogger.info("Vivify settings exported to {} ({} settings, {} maps with their own)", kSettingsExportPath,
                     doc.MemberCount(), maps);
    return "Exported " + std::to_string(doc.MemberCount()) + " settings (" + std::to_string(maps) +
           " maps with their own) to Mods/Vivify/VivifySettings.json";
  } catch (std::exception const& e) {
    return std::string("Export failed: ") + e.what();
  }
}

std::string ImportSettingsJson() {
  try {
    std::ifstream file(kSettingsExportPath, std::ios::binary);
    if (!file) return "No Mods/Vivify/VivifySettings.json to import";
    std::string const text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (text.size() > 4 * 1024 * 1024) return "Import refused: the file is over 4 MB";
    rapidjson::Document in;
    in.Parse(text.c_str(), text.size());
    if (in.HasParseError() || !in.IsObject()) return "Import refused: the file is not a JSON object";
    rapidjson::Value const* settings = &in;
    if (auto wrapped = in.FindMember("settings"); wrapped != in.MemberEnd()) {
      if (!wrapped->value.IsObject()) return "Import refused: \"settings\" is not an object";
      settings = &wrapped->value;
    }
    auto& doc = getConfig().config;
    EnsureConfigObject();
    auto& allocator = doc.GetAllocator();
    int imported = 0;
    for (auto const& member : settings->GetObject()) {
      // Only values a setting can hold; anything else is left out.
      auto const& value = member.value;
      if (!(value.IsBool() || value.IsNumber() || value.IsString() || value.IsObject() || value.IsArray())) continue;
      rapidjson::Value copy;
      copy.CopyFrom(value, allocator);
      if (auto it = doc.FindMember(member.name); it != doc.MemberEnd()) it->value = copy;
      else doc.AddMember(rapidjson::Value(member.name.GetString(), allocator), copy, allocator);
      imported++;
    }
    // Into the values the mod runs on, with defaults for anything missing.
    EnsureConfigDefaults();
    getConfig().Write();
    {
      std::lock_guard lock(gMapOverridesMutex);
      gMapOverridesFor.clear();
      gMapOverrides.clear();
      gMapIntOverrides.clear();
    }
    PaperLogger.info("Vivify settings imported from {} ({} values)", kSettingsExportPath, imported);
    return "Imported " + std::to_string(imported) + " settings. Reopen this menu to see them";
  } catch (std::exception const& e) {
    return std::string("Import failed: ") + e.what();
  }
}

bool MapBool(std::string_view key, bool global) {
  auto const value = MapOverride(key);
  return value.has_value() ? *value : global;
}

int MapInt(std::string_view key, int global) {
  std::lock_guard lock(gMapOverridesMutex);
  if (gMapIntOverrides.empty()) return global;
  auto it = gMapIntOverrides.find(std::string(key));
  return it == gMapIntOverrides.end() ? global : it->second;
}

std::optional<int> GetMapIntSetting(std::string const& levelPath, std::string_view key) {
  std::string const mapKey = MapKeyOf(levelPath);
  std::lock_guard lock(gMapOverridesMutex);
  if (mapKey != gMapOverridesFor) LoadMapOverridesLocked(mapKey);
  auto it = gMapIntOverrides.find(std::string(key));
  if (it == gMapIntOverrides.end()) return std::nullopt;
  return it->second;
}

std::optional<bool> GetMapSetting(std::string const& levelPath, std::string_view key) {
  std::string const mapKey = MapKeyOf(levelPath);
  std::lock_guard lock(gMapOverridesMutex);
  if (mapKey != gMapOverridesFor) LoadMapOverridesLocked(mapKey);
  auto it = gMapOverrides.find(std::string(key));
  if (it == gMapOverrides.end()) return std::nullopt;
  return it->second;
}

void LoadMapOverridesFor(std::string const& levelPath) {
  std::lock_guard lock(gMapOverridesMutex);
  LoadMapOverridesLocked(MapKeyOf(levelPath));
}

// Stores (or with nullopt removes) one setting of one map; `value` is a JSON
// bool or number.
void SetMapSettingValue(std::string const& levelPath, std::string_view key, std::optional<rapidjson::Value> value) {
  std::string const mapKey = MapKeyOf(levelPath);
  if (mapKey.empty()) return;
  auto& config = getConfig();
  auto& doc = config.config;
  if (!doc.IsObject()) doc.SetObject();
  auto& allocator = doc.GetAllocator();
  auto all = doc.FindMember(kMapSettingsConfigKey);
  if (all == doc.MemberEnd() || !all->value.IsObject()) {
    if (all != doc.MemberEnd()) doc.RemoveMember(all);
    doc.AddMember(rapidjson::Value(kMapSettingsConfigKey, allocator), rapidjson::Value(rapidjson::kObjectType),
                  allocator);
    all = doc.FindMember(kMapSettingsConfigKey);
  }
  auto map = all->value.FindMember(mapKey.c_str());
  if (map == all->value.MemberEnd() || !map->value.IsObject()) {
    if (map != all->value.MemberEnd()) all->value.RemoveMember(map);
    all->value.AddMember(rapidjson::Value(mapKey.c_str(), allocator), rapidjson::Value(rapidjson::kObjectType),
                         allocator);
    map = all->value.FindMember(mapKey.c_str());
  }
  std::string const name(key);
  map->value.RemoveMember(name.c_str());
  if (value.has_value()) {
    std::string const shown = value->IsBool() ? (value->GetBool() ? "true" : "false")
                                              : std::to_string(value->IsInt() ? value->GetInt() : 0);
    map->value.AddMember(rapidjson::Value(name.c_str(), allocator), std::move(*value), allocator);
    PaperLogger.info("Vivify settings: '{}' for map '{}' is now {}", name, mapKey, shown);
  } else {
    PaperLogger.info("Vivify settings: '{}' for map '{}' now follows the global setting", name, mapKey);
  }
  if (map->value.ObjectEmpty()) all->value.RemoveMember(mapKey.c_str());
  config.Write();
  {
    std::lock_guard lock(gMapOverridesMutex);
    LoadMapOverridesLocked(mapKey);
  }
}

void SetMapSetting(std::string const& levelPath, std::string_view key, std::optional<bool> value) {
  SetMapSettingValue(levelPath, key, value.has_value() ? std::optional<rapidjson::Value>(rapidjson::Value(*value))
                                                       : std::nullopt);
}

void SetMapIntSetting(std::string const& levelPath, std::string_view key, std::optional<int> value) {
  SetMapSettingValue(levelPath, key, value.has_value() ? std::optional<rapidjson::Value>(rapidjson::Value(*value))
                                                       : std::nullopt);
}

void SetIntConfigValue(std::string_view key, int newValue, int& value) {
  if (gSettingsMenuBuilding) {
    PaperLogger.info("Vivify settings: ignoring a '{}' change to {} that arrived while the menu was "
                     "still being built",
                     key, newValue);
    return;
  }
  auto& config = getConfig();
  auto& doc = config.config;
  EnsureConfigObject();
  auto& allocator = doc.GetAllocator();
  auto it = doc.FindMember(key.data());
  if (it == doc.MemberEnd()) {
    doc.AddMember(rapidjson::Value(key.data(), allocator), rapidjson::Value(newValue), allocator);
  } else {
    it->value.SetInt(newValue);
  }
  value = newValue;
  config.Write();
}

// Label under the bulk-convert button. The settings view controller is
// destroyed and rebuilt as the player navigates and conversion progress
// arrives asynchronously, so SafePtrUnity is used for its destroyed-object
// aware liveness check -- a plain SafePtr is not even permitted for Unity
// types.
SafePtrUnity<HMUI::CurvedTextMeshPro> gConvertStatusText;

// Settings layout (0.15.1, corrected in 0.15.3 build 2). Two things overlapped
// in the Vivify tab:
//  - a setting's label is laid out from the left edge with no width limit,
//    so a long one ran under its toggle or increment buttons. Each label now
//    shrinks to fit the room it has (TMP auto-size, down to 60%);
//  - a text whose content changes after the menu is built (conversion
//    status, the This Map row) kept the height of its first content, and a
//    longer message then drew over the widgets below it.
//
// BSML's settings list does not control its children's heights
// (childControlHeight is off), so a LayoutElement height is ignored there and
// a BSML text keeps the 0 x 0 rect it is created with. 0.15.1 gave those texts
// word wrap and an ellipsis on top of that zero-height rect, and TMP then cut
// every line away: the conversion progress, the This Map hint and the logs
// line showed nothing at all. The rect itself now gets the height, and text
// that still does not fit is drawn rather than hidden.
// One or two sentences per setting, shown when the pointer rests on it
// (0.15.4). Keyed by the control's label; nullptr when there is none.
char const* SettingHint(std::u16string_view label) {
  static std::pair<std::u16string_view, char const*> const kHints[] = {
      {u"Separate-Eye Renderer (prototype)",
       "Experimental: renders depth and screen effects per eye, with separate shaders for map texture cameras. "
       "Off by default; visual and performance validation required. Reuses native multiview when compatible, otherwise uses two replacement views. Effects stay at 100%."},
      {u"Use Windows Bundle For All Maps",
       "Plays every map from its Windows (PC) bundle, converted on the headset, even when it ships a Quest one. "
       "Each map's own Use Windows Bundle choice is kept and applies again when this is off."},
      {u"Record Replays",
       "Records every single-player level to Mods/bl/replays, where the Replay mod (needed) finds it to watch "
       "or render. Vivify uploads nothing and BeatLeader is not needed; with BeatLeader installed its replays "
       "(and uploads) are used where it saves one. Keeps the last 10 tries per map."},
      {u"Record With BeatLeader",
       "Keep Vivify's replay even when BeatLeader saved (and uploaded) its own of the same play. Off: with "
       "BeatLeader installed Vivify still records, and keeps its copy only when BeatLeader saved none."},
      {u"Estimated Look",
       "For a material whose shader cannot run here (or that a map shipped empty), uses a stand-in that draws "
       "the way it was meant to -- see-through, cut-out or glowing -- judged from what the material still "
       "carries. Off: one plain opaque stand-in for all of them."},
      {u"Use Windows Bundle",
       "For the selected map only: use its PC (Windows) bundle, converted on the headset, instead of its Quest "
       "bundle. Try it when a map's Quest version looks wrong or is missing things."},
      {u"Effect Resolution %",
       "Draws full-screen map effects at this share of the eye resolution, then scales them up. Lower is "
       "faster and blurrier; 50% is a quarter of the work. The Separate-Eye Renderer draws effects at 100%, and "
       "uses this for its eye images only with Separate Eyes Follow Effect Resolution on."},
      {u"Game Bloom",
       "Turns the game's bloom on while a Vivify map plays, even when the game's graphics settings have it "
       "off. Some maps show parts drawn as glow only with it (Lifelike's runway text). Costs some frame rate. "
       "Also under This Map, per map."},
      {u"Auto Effect Resolution",
       "Lowers the effect resolution by itself while a map runs slowly, and raises it again when there is "
       "room. The separate-eye prototype keeps effects at 100% and ignores automatic scaling."},
      {u"Replace Replay With Replay4Vivify",
       "On: Metalit's Replay is switched off and Replay4Vivify, its fork for Vivify maps, is used instead "
       "(downloaded if it is not installed). With both loaded, replays render wrong. Replay is kept, and turning "
       "this off brings it back. Takes effect after a restart."},
      {u"Bundle Corruption Checks",
       "On (default): every asset bundle (a map's own, a download, a conversion) has a SHA-256 hash kept beside it "
       "and is checked against it before it loads, once per launch. A damaged conversion is redone, a damaged "
       "download fetched again, and a damaged map bundle is not loaded."},
      {u"Auto Off CustomModels",
       "On (default): on a map with its own saber, CustomModels' (and Qosmetics') saber and trail are switched off "
       "for the level, so the map's saber is what you see. Off: your CustomModels saber stays."},
      {u"Auto Off ReeSabers",
       "On (default): on a map with its own saber, ReeSabers' blades and trails are switched off for the level, so "
       "the map's saber is what you see. Off: your ReeSabers saber stays."},
      {u"Show Epilepsy Warning",
       "On (default): before a map with many screen effects (Blits), especially many in quick succession, a "
       "window warns about flashing and offers: Don't Play, Turn Off Blits For This Map, or Proceed. The answer "
       "is kept per map."},
      {u"Vertigo: Keep Native Runway",
       "Keeps the game's own platform and track under you on Vivify maps, even where the map hides the "
       "environment, so there is always a fixed floor to look at."},
      {u"Vertigo: 96-120 Hz Refresh Rate",
       "During Vivify maps, runs the headset at the highest refresh rate it offers between 96 and 120 Hz (back "
       "afterwards), and keeps Auto Effect Resolution on so frames keep up. Smoother motion eases vertigo; "
       "heavy maps may run slower."},
      {u"Export Settings (JSON)",
       "Writes every Vivify setting, each map's own included, to Mods/Vivify/VivifySettings.json, to keep, share "
       "or copy to another headset."},
      {u"Import Settings (JSON)",
       "Reads Mods/Vivify/VivifySettings.json (from Export Settings, or the settings file itself) and uses its "
       "settings. Press twice within 5 s."},
      {u"ReeSabers Tricks On Map Sabers",
       "On (default): on a map with its own saber, ReeSabers' tricks (spin, throw) move the map's saber. ReeSabers' "
       "own saber keeps running unseen and the map's follows it. The map's trail stays with your hand. Off: "
       "ReeSabers' saber is switched off with the other saber mods. Needs Auto Off ReeSabers; not used in replays."},
      {u"Auto Tessellation Maps",
       "On (default): a map whose shaders tessellate (Lifelike's grass) turns on the Separate-Eye Renderer and "
       "Triangle Tessellation for itself, which draw that grass; other maps are unchanged. Slower on that map. "
       "Its own map settings still win. Off: only the two settings decide."},
      {u"Separate Eyes Keep Scene Depth (slow)",
       "Separate-Eye Renderer on Beat Saber 1.45.3 only. Off (default): the two eye images replace the main camera's scene, so map "
       "effects that read scene depth (fog, outlines, raymarching) get none. On: the main camera still draws the "
       "scene for its depth, a third scene draw each frame -- much slower."},
      {u"Separate Eyes Follow Effect Resolution",
       "Separate-Eye Renderer only. Off (default): while a map is drawn once per eye and runs slowly, the eye "
       "images get smaller by themselves (down to 50%) and grow back when there is room, so moving things do "
       "not ghost. On: the eye images use the Effect Resolution % above, and still get smaller when slow if Auto "
       "Effect Resolution is on."},
      {u"Offscreen Culling (can hide objects)",
       "Stops animating map objects you are not looking at, to save time. Can leave some objects hidden, so "
       "turn it off if things go missing."},
      {u"Note Draw Distance (m, 0 = off)",
       "Notes only: a map's own note models farther than this from you are not drawn until they come closer. "
       "Helps maps whose notes are expensive to draw (Aether's wireframe notes). 0 draws them all."},
      {u"Far Culling (m, 0 = off)",
       "Does not draw anything farther away than this many metres. 0 draws everything."},
      {u"Field Of View %",
       "During Vivify maps, shows more of the scene at once (smaller), so effects at the edge of the view come "
       "into it. Above 100 the world no longer moves exactly with your head, which can feel uncomfortable."},
      {u"Foveated Rendering (0 = game's)",
       "During Vivify maps, renders the edges of your view at lower detail to save performance, using the "
       "headset's own foveation: 1 is mild, 4 is strongest. Uses eye tracking where the headset has it. 0 leaves "
       "the game's setting alone."},
      {u"Disable All Blits",
       "Turns off every full-screen effect a map adds (colour grading, distortion, flashes). Use it when an "
       "effect covers the screen or makes a map lag."},
      {u"Flat-Screen Effect Guard",
       "Every 2 seconds while a map's screen effect is on, checks 16 spots of the view. If they are all one or two "
       "colours (and the scene itself is not), turns every screen effect off for the rest of the level. "
       "Inactive with the Separate-Eye Renderer."},
      {u"Submit Scores On Vivify Maps",
       "Lets scores from Vivify maps go to leaderboards, and lets replays be recorded. Off stops both."},
      {u"Disable Custom Note Visuals",
       "Keeps the game's normal notes, bombs and debris instead of the ones a map brings."},
      {u"Use Map Sabers",
       "On: sabers a map brings replace yours, including custom sabers from another mod; they stay attached "
       "to the saber, so trick mods still move them. Off: you always keep your own sabers."},
      {u"Saber Lights On Map Objects",
       "Some saber mods put a light on each saber. Off (default): those lights are switched off during Vivify "
       "maps, where they light the map's objects, flicker, and cost a lot of performance. On keeps them."},
      {u"No Vivify Visuals In Multiplayer",
       "In multiplayer, plays Vivify maps without their custom notes and sabers."},
      {u"AudioLink",
       "Feeds the song's sound to map shaders that react to music. Off saves a little time; those effects "
       "then stay still."},
      {u"Convert All PC Bundles",
       "Converts every installed PC-only Vivify map now, so they are ready to play. Progress shows above."},
      {u"Send Logs",
       "With Debug Logging also on: when the game starts, what Vivify logged since the last time is sent to the "
       "public LOGS branch of the Vivify Quest repository, for the developers. Map names, your mods and headset "
       "model are in it. Off sends nothing."},
      {u"Debug Logging",
       "Writes much more detail to the Vivify log files. Turn it on before reproducing a problem you want to "
       "report; it costs some performance."},
      {u"Convert PC Bundles On Device",
       "Lets the mod convert maps made only for PC so they can load on the headset. Off: only maps with a "
       "Quest bundle work."},
      {u"Translate Shaders",
       "Converts a PC map's shaders so its materials look as intended. Off: converted maps use plain stand-in "
       "shading instead."},
      {u"Stand-In Shading",
       "Draws objects whose shader could not be used with a simple substitute, so they are at least visible. "
       "Off hides them."},
      {u"Scene Depth For Map Shaders",
       "Gives map shaders the scene's depth, which fog, soft edges and some screen effects need. Costs an "
       "extra render of the scene on maps that use it."},
      {u"Map Realtime Shadows", "Allows shadows from a map's own lights. They are expensive on a Quest."},
      {u"Map Reflection Probes",
       "Allows a map's live reflections, at reduced quality. Off removes them and saves time and memory."},
      {u"Full-Res Reflections",
       "Runs a map's live reflections (water, glass) at the resolution and rate the map asked for, instead of "
       "128 px refreshed once a second. Heavy; can crash on big maps. Also under This Map, per map."},
      {u"Single-View Map Cameras",
       "Fixes a map's in-world screens, portals and mirrors (its own cameras drawing into textures) on "
       "converted maps."},
      {u"Crash Recovery Mode",
       "After a map crashes or freezes, plays it next time with less memory use and without the effect that "
       "was starting when it went down."},
      {u"Forget Crash Recovery", "Clears the list of maps that crashed, so they play normally again."},
      {u"Geometry Effects In Right Eye",
       "Grass, sparkles and wireframes of PC maps are drawn by a shader stage the Quest only runs for the left "
       "eye. On: each is drawn again for the right eye. Turn off if those effects look doubled. Changing it "
       "reconverts the map."},
      {u"CPU Geometry Shader Patch (exp.)",
       "Draws geometry-shader effects in both eyes by doing their work on a prepared copy of the mesh, or, where "
       "that is not possible, without the geometry stage. Mesh copies use extra memory; the geometry low-FPS "
       "watchdog remains active. Changing this reconverts the map."},
      {u"Geometry Patch V4 (exp.)",
       "Off: the V3 patch, which handles triangle wireframe stages and flattens the rest. On: V4, which also "
       "handles points, lines, several primitives and conditional emission, and keeps a translated stage it "
       "cannot handle for the native or Separate-Eye route. If V4 trips the low-FPS watchdog, it falls back to "
       "V3. Changing this reconverts the map."},
      {u"Triangle Tessellation (heavy, exp.)",
       "Turns the Separate-Eye Renderer on too: it only works inside it. "
       "Optional dense geometry for supported uniform triangle patterns, using the Separate-Eye Renderer. "
       "Very heavy: it can sharply reduce frame rate. Unsupported maps keep the usual renderer. "
       "Only the main view is covered; effects on map screens and reflections may still be missing. "
       "Changing this reselects the song."},
      {u"Geometry-Shader Effects (exp.)",
       "Experimental. Draws effects that need a geometry shader (wireframes, exploding triangles) as plain "
       "meshes when they cannot be converted. Changing it reconverts affected maps."},
      {u"PC Bundle For Missing Shaders",
       "When a map's Quest bundle is missing shaders, uses the converted PC bundle instead."},
      {u"Prepare Shaders Before Playing",
       "Compiles a map's shaders when you select it rather than during play. Fewer hitches in the song, "
       "but a longer wait in the menu; has frozen the menu on some maps."},
      {u"Blit Fix For Screen Textures (exp.)",
       "Experimental. Converts a second, one-eye version of a map's full-screen effects, for effects that "
       "come out black or doubled."},
      {u"Crash Guard",
       "If a converted map fails to load twice, converts it again without shader translation so it at least "
       "loads, with plain shading."},
      {u"Skip Beat-0 Film Grain Blit",
       "Skips a full-screen effect that starts at the very beginning of a map, usually film grain or a "
       "vignette."},
      {u"No Depth On Map Cameras",
       "Stops cameras a map creates from rendering depth. Saves time; effects that need depth can look wrong."},
      {u"Ignore VR Center Adjust",
       "Ignores your room offset and rotation setting during Vivify maps, for maps that look misplaced with "
       "it."},
      {u"Replay Render Mode",
       "Prepares a version of each map that the Replay mod can render to video. Only matters while rendering "
       "a replay."},
      {u"Update Vivify",
       "Downloads the newest release of Vivify from GitHub and installs it for the next time you start the game."},
      {u"Install Nightly",
       "Installs the latest nightly build: the newest changes, untested. Takes effect after restarting the game."},
      {u"Install Dev Build",
       "Installs the most recent build of the development branch, newer than the nightly and less tested."},
      {u"Converter Version",
       "Picks a Vivify release, 0.13.5 or later, with the converter it shipped with. The converter is part of the "
       "mod, so this installs that whole version."},
      {u"Install Chosen Version", "Installs the version picked above. Takes effect after restarting the game."},
      {u"Force Reconvert All",
       "Throws away every converted map and converts them all again. Use after a mod update if maps still "
       "look wrong."},
      {u"Reset Vivify (clean slate)",
       "Deletes converted maps and downloaded PC bundles and resets these settings. Your maps stay. Press "
       "twice to confirm."},
      {u"Redownload All Vivify Maps",
       "Replaces every Vivify map with a fresh download from BeatSaver. Press twice to confirm."},
  };
  for (auto const& [name, hint] : kHints) {
    if (name == label) return hint;
  }
  return nullptr;
}

void FitSettingLabels(UnityEngine::Component* widget) {
  if (widget == nullptr) return;
  auto gameObject = widget->get_gameObject();
  if (!gameObject) return;
  auto texts = gameObject->GetComponentsInChildren<TMPro::TextMeshProUGUI*>(true);
  for (auto* text : texts) {
    if (text == nullptr) continue;
    float const size = text->get_fontSize();
    text->set_enableWordWrapping(false);
    text->set_fontSizeMax(size);
    text->set_fontSizeMin(size * 0.6f);
    text->set_enableAutoSizing(true);
  }
}

void FixTextHeight(HMUI::CurvedTextMeshPro* text, int lines, float lineHeight = 4.5f) {
  if (text == nullptr) return;
  float const height = static_cast<float>(lines) * lineHeight;
  text->set_enableWordWrapping(true);
  text->set_overflowMode(TMPro::TextOverflowModes::Overflow);
  auto* rect = reinterpret_cast<UnityEngine::RectTransform*>(text->get_transform().unsafePtr());
  auto size = rect->get_sizeDelta();
  size.y = height;
  rect->set_sizeDelta(size);
  auto* layout = text->get_gameObject()->GetComponent<UnityEngine::UI::LayoutElement*>();
  if (layout == nullptr) layout = text->get_gameObject()->AddComponent<UnityEngine::UI::LayoutElement*>();
  layout->set_minHeight(height);
  layout->set_preferredHeight(height);
}

// The latest conversion status, kept so the label shows it again whenever the
// menu is opened, not only while it was open when the progress arrived.
std::string gConvertStatus = "Idle";

void SetConvertStatusText(std::string const& text) {
  gConvertStatus = text;
  if (!gConvertStatusText) return;
  gConvertStatusText->set_text(StringW(text));
}

// Updater status for the label; once an install finishes, remembers whether
// the build now installed is a pre-release (dev or nightly) or a release.
std::function<void(std::string const&)> UpdaterStatus(bool prerelease) {
  return [prerelease](std::string const& text) {
    SetConvertStatusText(text);
    if (text.rfind("Installed Vivify", 0) == 0)
      SetBoolConfigValue(kInstalledPrereleaseConfigKey, prerelease, gInstalledPrereleaseBuild);
  };
}

// A bar of 30 ticks, filled to done/total, in plain ASCII so the menu font has it.
std::string ProgressBarText(int done, int total) {
  constexpr int kTicks = 30;
  int filled = total > 0 ? std::clamp(done * kTicks / total, 0, kTicks) : 0;
  int const percent = total > 0 ? std::clamp(done * 100 / total, 0, 100) : 0;
  return "<color=#5fd35f>" + std::string(static_cast<size_t>(filled), '|') + "</color><color=#555555>" +
         std::string(static_cast<size_t>(kTicks - filled), '|') + "</color> " + std::to_string(percent) + "%";
}

// Settings menu state (0.14.29): the advanced widgets the "Show Advanced
// Settings" button hides and shows, and the This Map row.
// Each advanced widget belongs to a category (0.15.19): once "Show Advanced
// Settings" is pressed, every category is a closed button of its own, and its
// widgets show only while it is open. category -1: a category's own button.
struct AdvancedEntry {
  SafePtrUnity<UnityEngine::GameObject> object;
  int category = -1;
};
std::vector<AdvancedEntry> gAdvancedWidgets;
std::vector<bool> gAdvancedCategoryOpen;
std::vector<std::pair<SafePtrUnity<UnityEngine::UI::Button>, std::string>> gAdvancedCategoryButtons;
int gCurrentAdvancedCategory = -1;
bool gShowAdvanced = false;

void ApplyAdvancedVisibility() {
  for (auto& entry : gAdvancedWidgets) {
    if (!entry.object) continue;
    bool const open = entry.category < 0 ||
                      (entry.category < static_cast<int>(gAdvancedCategoryOpen.size()) &&
                       gAdvancedCategoryOpen[entry.category]);
    entry.object->SetActive(gShowAdvanced && open);
  }
  for (size_t i = 0; i < gAdvancedCategoryButtons.size(); i++) {
    auto& [button, name] = gAdvancedCategoryButtons[i];
    if (!button) continue;
    bool const open = i < gAdvancedCategoryOpen.size() && gAdvancedCategoryOpen[i];
    // How many settings the category holds (0.17.0).
    int count = 0;
    for (auto const& entry : gAdvancedWidgets) count += entry.category == static_cast<int>(i) ? 1 : 0;
    BSML::Lite::SetButtonText(button.ptr(),
                              StringW(std::string(open ? "[-] " : "[+] ") + name + " (" + std::to_string(count) + ")"));
  }
}
SafePtrUnity<UnityEngine::UI::Button> gAdvancedButton;
SafePtrUnity<HMUI::CurvedTextMeshPro> gThisMapText;
SafePtrUnity<UnityEngine::UI::Button> gThisMapButton;

// The per-map settings offered under This Map (0.15.18). `inverted` when the
// setting is stored as "disable ..." but shown as the thing being on.
struct MapSettingRow {
  char const* label;
  std::string_view key;
  bool inverted;
  bool (*global)();
};
bool GlobalDisableAllBlits() { return gDisableAllBlits; }
bool GlobalForceNativeRunway() { return !kLiteBuild && gForceNativeRunway; }
bool GlobalHighRefreshRate() { return gHighRefreshRate; }
bool GlobalFlatScreenGuard() { return gFlatScreenGuard; }
bool GlobalMapSabers() { return gMapSabers; }
bool GlobalTriangleTessellation() { return !kLiteBuild && gUniformTriangleTessellation; }
bool GlobalDisableCustomNoteVisuals() { return gDisableCustomNoteVisuals; }
bool GlobalMapReflectionProbes() { return gMapReflectionProbes; }
bool GlobalMapRealtimeShadows() { return gMapRealtimeShadows; }
bool GlobalSceneDepth() { return gSceneDepth; }
bool GlobalAudioLink() { return gAudioLink; }
bool GlobalGameMirrors() { return gGameMirrors; }
bool GlobalMeasuredMirrorLayout() { return gMeasuredMirrorLayout; }
bool GlobalFullReflectionProbes() { return gFullReflectionProbes; }
bool GlobalForceBloom() { return gForceBloom; }
bool GlobalSeparateEye() { return !kLiteBuild && gExperimentalSeparateEye; }
bool GlobalAutoEffectResolution() { return gAutoEffectResolution; }
bool GlobalSeparateEyeFollows() { return gSeparateEyeFollowsEffectResolution; }
bool GlobalSeparateEyeKeepSceneDepth() { return gSeparateEyeKeepSceneDepth; }
bool GlobalOffscreenCulling() { return gOffscreenCulling; }
MapSettingRow const kMapSettingRows[] = {
    {"Screen Effects", kDisableAllBlitsConfigKey, true, GlobalDisableAllBlits},
    {"Game Bloom", kForceBloomConfigKey, false, GlobalForceBloom},
    {"Flat-Screen Effect Guard", kFlatScreenGuardConfigKey, false, GlobalFlatScreenGuard},
    {"Map Sabers", kMapSabersConfigKey, false, GlobalMapSabers},
    {"Custom Note Visuals", kDisableCustomNoteVisualsConfigKey, true, GlobalDisableCustomNoteVisuals},
    {"Game Mirrors", kGameMirrorsConfigKey, false, GlobalGameMirrors},
    {"Measured Mirror Layout", kMeasuredMirrorLayoutConfigKey, false, GlobalMeasuredMirrorLayout},
    {"Reflection Probes", kMapReflectionProbesConfigKey, false, GlobalMapReflectionProbes},
    {"Full-Res Reflections", kFullReflectionProbesConfigKey, false, GlobalFullReflectionProbes},
    {"Realtime Shadows", kMapRealtimeShadowsConfigKey, false, GlobalMapRealtimeShadows},
    {"Scene Depth", kSceneDepthConfigKey, false, GlobalSceneDepth},
    {"AudioLink", kAudioLinkConfigKey, false, GlobalAudioLink},
    {"Triangle Tessellation", kUniformTriangleTessellationKey, false, GlobalTriangleTessellation},
    {"Separate-Eye Renderer", kExperimentalSeparateEyeKey, false, GlobalSeparateEye},
    // The rest of Performance (0.16.3).
    {"Auto Effect Resolution", kAutoEffectResolutionConfigKey, false, GlobalAutoEffectResolution},
    {"Separate Eyes Follow Effect Res.", kSeparateEyeFollowsEffectResolutionConfigKey, false, GlobalSeparateEyeFollows},
    {"Separate Eyes Keep Scene Depth", kSeparateEyeKeepSceneDepthConfigKey, false, GlobalSeparateEyeKeepSceneDepth},
    {"Offscreen Culling", kOffscreenCullingConfigKey, false, GlobalOffscreenCulling},
    // Vertigo aids, per map too (0.17.0).
    {"Keep Native Runway", kForceNativeRunwayConfigKey, false, GlobalForceNativeRunway},
    {"96-120 Hz Refresh Rate", kHighRefreshRateConfigKey, false, GlobalHighRefreshRate},
};

// Performance's number settings for this map (0.16.3). The increment's
// lowest step, one below the setting's own minimum, is "default": the map
// follows the main setting.
struct MapIntRow {
  char const* label;
  std::string_view key;
  int min, max, step;
  int const* global;
};
MapIntRow const kMapIntRows[] = {
    {"Effect Resolution %", kEffectResolutionConfigKey, 25, 100, 5, &gEffectResolution},
    {"Field Of View %", kFieldOfViewConfigKey, 100, 150, 5, &gFieldOfView},
    {"Foveated Rendering", kFoveationConfigKey, 0, 4, 1, &gFoveationLevel},
    {"Far Culling (m)", kFarCullingConfigKey, 0, 1000, 10, &gFarCullingDistance},
    {"Note Draw Distance (m)", kNoteDrawDistanceConfigKey, 0, 200, 5, &gNoteDrawDistance},
};
std::vector<SafePtrUnity<BSML::IncrementSetting>> gMapIntSettings;

float MapIntRowValue(MapIntRow const& row, std::string const& path) {
  auto const stored = path.empty() ? std::nullopt : GetMapIntSetting(path, row.key);
  return static_cast<float>(stored.has_value() ? std::clamp(*stored, row.min, row.max) : row.min - row.step);
}

std::string MapIntRowText(MapIntRow const& row, float value) {
  int const v = static_cast<int>(value + (value < 0 ? -0.5f : 0.5f));
  if (v < row.min) return "default (" + std::to_string(*row.global) + ")";
  return "<color=#5fd35f>" + std::to_string(v) + "</color>";
}
std::vector<SafePtrUnity<UnityEngine::UI::Button>> gMapSettingButtons;

std::string MapSettingButtonText(MapSettingRow const& row, std::string const& path) {
  if (path.empty()) return std::string(row.label) + ": -";
  auto const stored = GetMapSetting(path, row.key);
  auto shown = [&row](bool value) { return row.inverted ? !value : value; };
  if (!stored.has_value()) {
    return std::string(row.label) + ": default (" + (shown(row.global()) ? "on" : "off") + ")";
  }
  return std::string(row.label) + ": <color=#5fd35f>" + (shown(*stored) ? "ON" : "OFF") + "</color> for this map";
}

// default -> on -> off -> default
void CycleMapSetting(size_t index) {
  std::string const path = Vivify::SelectedVivifyMapPath();
  if (path.empty() || index >= std::size(kMapSettingRows)) return;
  auto const& row = kMapSettingRows[index];
  auto const stored = GetMapSetting(path, row.key);
  auto store = [&row](bool shownValue) { return row.inverted ? !shownValue : shownValue; };
  std::optional<bool> next;
  if (!stored.has_value()) next = store(true);
  else if ((row.inverted ? !*stored : *stored)) next = store(false);
  else next = std::nullopt;
  SetMapSetting(path, row.key, next);
  // The renderer's eye shaders are prepared when the map is selected.
  if (row.key == kExperimentalSeparateEyeKey) {
    Vivify::SeparateEye::Reset(true);
    Vivify::ReselectSelectedMap();
  }
}

void RefreshThisMapRow() {
  std::string const path = Vivify::SelectedVivifyMapPath();
  std::string name = path;
  while (!name.empty() && (name.back() == '/' || name.back() == '\\')) name.pop_back();
  name = std::filesystem::path(name).filename().string();
  bool const enabled = !path.empty() && GetWindowsBundleForMap(path);
  if (gThisMapText) {
    std::string line;
    if (path.empty()) {
      line = "<size=80%><color=#ffcc66>No Vivify map selected: pick one in the song list (and a difficulty "
             "that needs Vivify), then come back here</color></size>";
    } else {
      line = "<size=80%>" + name + "\n" +
             (enabled ? "<color=#5fd35f>Using its Windows (PC) bundle, converted on the headset</color>"
                      : "Using its Quest bundle when it has one") +
             "</size>";
    }
    gThisMapText->set_text(StringW(line));
  }
  for (size_t i = 0; i < gMapSettingButtons.size() && i < std::size(kMapSettingRows); i++) {
    if (gMapSettingButtons[i]) {
      BSML::Lite::SetButtonText(gMapSettingButtons[i].ptr(), StringW(MapSettingButtonText(kMapSettingRows[i], path)));
    }
  }
  for (size_t i = 0; i < gMapIntSettings.size() && i < std::size(kMapIntRows); i++) {
    if (auto& setting = gMapIntSettings[i]) {
      setting->currentValue = MapIntRowValue(kMapIntRows[i], path);
      setting->UpdateState();
    }
  }
  if (gThisMapButton) {
    bool const own = !path.empty() && GetWindowsBundleSetForMap(path);
    std::string text = "Use Windows Bundle: -";
    if (!path.empty()) {
      text = std::string("Use Windows Bundle: ") + (own ? "on" : "off");
      if (gWindowsBundleAllMaps) text += " <size=80%>(on for all maps)</size>";
    }
    BSML::Lite::SetButtonText(gThisMapButton.ptr(), StringW(text));
  }
}

// The level-setup tab (beside the modifiers): this map's performance rows from
// "Map Settings...", where the map is picked, so a heavy map can be eased off
// for itself without a trip to the mod settings. Same per-map storage and the
// same rows as that window; only these four, the ones that trade looks for
// frame time.
constexpr std::string_view kTabBoolKeys[] = {kAutoEffectResolutionConfigKey, kOffscreenCullingConfigKey};
constexpr std::string_view kTabIntKeys[] = {kEffectResolutionConfigKey, kFoveationConfigKey};
SafePtrUnity<HMUI::CurvedTextMeshPro> gTabMapText;
std::vector<std::pair<size_t, SafePtrUnity<UnityEngine::UI::Button>>> gTabBoolButtons;
std::vector<std::pair<size_t, SafePtrUnity<BSML::IncrementSetting>>> gTabIntSettings;

template <typename Row, size_t N>
std::optional<size_t> MapRowIndex(Row const (&rows)[N], std::string_view key) {
  for (size_t i = 0; i < N; i++) {
    if (rows[i].key == key) return i;
  }
  return std::nullopt;
}

void RefreshLevelSetupTab() {
  std::string const path = Vivify::SelectedVivifyMapPath();
  if (gTabMapText) {
    std::string name = path;
    while (!name.empty() && (name.back() == '/' || name.back() == '\\')) name.pop_back();
    name = std::filesystem::path(name).filename().string();
    gTabMapText->set_text(StringW(path.empty() ? "<size=80%>Not a Vivify map</size>"
                                               : "<size=80%>For this map: " + name + "</size>"));
  }
  for (auto& [index, button] : gTabBoolButtons) {
    if (button) BSML::Lite::SetButtonText(button.ptr(), StringW(MapSettingButtonText(kMapSettingRows[index], path)));
    if (button) button->set_interactable(!path.empty());
  }
  for (auto& [index, setting] : gTabIntSettings) {
    if (!setting) continue;
    setting->currentValue = MapIntRowValue(kMapIntRows[index], path);
    setting->UpdateState();
    setting->set_interactable(!path.empty());
  }
}

void RegisterLevelSetupTab() {
  if constexpr (kLiteBuild) return;
  BSML::Register::RegisterGameplaySetupTab(
      "Vivify",
      [](UnityEngine::GameObject* host, bool firstActivation) {
        try {
          if (!firstActivation || host == nullptr) {
            RefreshLevelSetupTab();
            return;
          }
          auto* layout = BSML::Lite::CreateVerticalLayoutGroup(host->get_transform());
          if (layout == nullptr) return;
          UnityEngine::Transform* const parent = layout->get_transform().unsafePtr();
          gTabMapText = BSML::Lite::CreateText(parent, u"");
          gTabBoolButtons.clear();
          gTabIntSettings.clear();
          for (auto key : kTabIntKeys) {
            auto const index = MapRowIndex(kMapIntRows, key);
            if (!index.has_value()) continue;
            size_t const i = *index;
            auto const& row = kMapIntRows[i];
            auto* created = BSML::Lite::CreateIncrementSetting(
                parent, StringW(std::string(row.label)), 0, static_cast<float>(row.step),
                MapIntRowValue(row, Vivify::SelectedVivifyMapPath()), true, true,
                static_cast<float>(row.min - row.step), static_cast<float>(row.max), [i](float value) {
                  std::string const path = Vivify::SelectedVivifyMapPath();
                  if (path.empty()) return;
                  auto const& row = kMapIntRows[i];
                  int const v = static_cast<int>(value + (value < 0 ? -0.5f : 0.5f));
                  SetMapIntSetting(path, row.key,
                                   v < row.min ? std::nullopt : std::optional<int>(std::clamp(v, row.min, row.max)));
                });
            if (created == nullptr) continue;
            created->formatter = [i](float value) { return StringW(MapIntRowText(kMapIntRows[i], value)); };
            created->UpdateState();
            BSML::Lite::AddHoverHint(created->get_gameObject().unsafePtr(),
                                     StringW("This map only: the lowest step is default, which follows the "
                                             "Performance setting"));
            gTabIntSettings.emplace_back(i, created);
          }
          for (auto key : kTabBoolKeys) {
            auto const index = MapRowIndex(kMapSettingRows, key);
            if (!index.has_value()) continue;
            size_t const i = *index;
            auto* created = BSML::Lite::CreateUIButton(parent, StringW(std::string(kMapSettingRows[i].label)), [i]() {
              CycleMapSetting(i);
              RefreshLevelSetupTab();
              RefreshThisMapRow();
            });
            if (created == nullptr) continue;
            BSML::Lite::AddHoverHint(created->get_gameObject().unsafePtr(),
                                     StringW("This map only: default follows the main setting, then on, then off."));
            gTabBoolButtons.emplace_back(i, created);
          }
          RefreshLevelSetupTab();
        } catch (std::exception const& ex) {
          PaperLogger.error("Vivify level-setup tab failed: {}", ex.what());
        } catch (...) {
          PaperLogger.error("Vivify level-setup tab failed: non-std exception");
        }
      },
      BSML::MenuType::Solo);
  // Picking another song while the tab is open: shown once Vivify has taken
  // the selection (its own handler runs first, being registered first; the
  // next frame makes that certain).
  SongCore::API::LevelSelect::GetLevelWasSelectedEvent() +=
      [](SongCore::API::LevelSelect::LevelWasSelectedEventArgs const&) {
        BSML::MainThreadScheduler::ScheduleNextFrame([]() { RefreshLevelSetupTab(); });
      };
}

void RegisterModSettings() {
  BSML::BSMLSettings::get_instance()->TryAddSettingsMenu(
      [](HMUI::ViewController* viewController, bool firstActivation, bool, bool) {
        if (viewController == nullptr) return;
        // The selected map can change between visits, so its row is refreshed
        // on every activation, not only when the menu is built.
        if (!firstActivation) {
          RefreshThisMapRow();
          SetConvertStatusText(gConvertStatus);
          return;
        }
        gSettingsMenuBuilding = true;
        // Cleared however this scope is left, including through the catch below.
        struct BuildGuard {
          ~BuildGuard() { gSettingsMenuBuilding = false; }
        } buildGuard;

        // The whole menu is built inside a try/catch because it is built inside
        // a callback the game invokes: anything that throws here abandons the
        // rest of the construction and leaves the settings tab wedged, with the
        // game still running around it. That is exactly what the version label
        // added in 0.9.2 did -- it was the first widget in the list, so when it
        // threw, every control after it simply never existed and the menu could
        // not be used at all.
        //
        // A failure now costs the widgets after it and says so in the log,
        // instead of costing the menu.
        try {
        auto* container = BSML::Lite::CreateScrollableSettingsContainer(viewController->get_transform());
        if (container == nullptr) return;
        UnityEngine::Transform* parent = container->get_transform().unsafePtr();
        gAdvancedWidgets.clear();
        gAdvancedCategoryOpen.clear();
        gAdvancedCategoryButtons.clear();
        gCurrentAdvancedCategory = -1;
        // The list sat off the left edge of the panel and ran its full width:
        // room on both sides makes it narrower and keeps it inside (0.15.10).
        // Moved a further tab's width to the right (0.15.16).
        if (auto* layout = container->GetComponent<UnityEngine::UI::VerticalLayoutGroup*>(); layout != nullptr) {
          layout->set_padding(UnityEngine::RectOffset::New_ctor(15, 3, 0, 0));
        }

        // Which build is actually running, in the headset, without a file.
        // "the new features do not work" and "the new build did not install"
        // look identical from the outside, and a version number here separates
        // them in one glance.
        //
        // Built as a StringW from a std::string, the way every other text in
        // this menu is: the std::u16string this used to assemble by hand is
        // what took the menu down.
        FixTextHeight(
            BSML::Lite::CreateText(parent, StringW(std::string("Vivify ") + VERSION + kBuildLabel + (kLiteBuild ? " (lite)" : ""))),
            1);

        // Conversion progress and updater messages, at the top (0.15.21) so
        // they are in view whichever button started them.
        gConvertStatusText = BSML::Lite::CreateText(parent, u"Idle");
        FixTextHeight(gConvertStatusText.ptr(), 3);
        // Never wider than the list (0.15.16): a long word with nowhere to
        // break -- a URL in an updater message -- otherwise widened the whole
        // list and pushed the settings off to the right.
        if (auto* layout = gConvertStatusText->get_gameObject()->GetComponent<UnityEngine::UI::LayoutElement*>()) {
          layout->set_preferredWidth(1.0f);
          layout->set_flexibleWidth(1.0f);
        }
        SetConvertStatusText(Vivify::IsBulkPcBundleConversionRunning() && gConvertStatus == "Idle" ? "Converting..."
                                                                                                    : gConvertStatus);

        // 0.14.29: the everyday settings come first and everything else sits
        // behind "Show Advanced Settings", which hides or shows those widgets
        // in place (an inactive child drops out of the list's layout). Labels
        // are short enough to fit beside their control. Controls that exist
        // only in the full build are skipped in lite, not shown disabled.
        auto header = [&](std::string const& title) {
          auto* text = BSML::Lite::CreateText(parent, StringW("<size=110%><b>" + title + "</b></size>"));
          FixTextHeight(text, 1, 6.0f);
          return text;
        };
        // Registers a widget as advanced: hidden until the button below shows it.
        auto advanced = [](auto* widget) {
          if (widget == nullptr) return;
          auto gameObject = widget->get_gameObject();
          if (!gameObject) return;
          gAdvancedWidgets.push_back(AdvancedEntry{gameObject.unsafePtr(), gCurrentAdvancedCategory});
          gameObject->SetActive(false);
        };
        // A collapsible advanced category: a button that opens or closes the
        // widgets registered after it, until the next category.
        auto advancedCategory = [&](std::string const& name) {
          int const index = static_cast<int>(gAdvancedCategoryOpen.size());
          gAdvancedCategoryOpen.push_back(false);
          auto* created = BSML::Lite::CreateUIButton(parent, StringW("[+] " + name), [index]() {
            if (index < static_cast<int>(gAdvancedCategoryOpen.size())) {
              bool const opening = !gAdvancedCategoryOpen[index];
              // One category open at a time (0.17.0): the list stays short
              // enough to find things in without long scrolling in VR.
              std::fill(gAdvancedCategoryOpen.begin(), gAdvancedCategoryOpen.end(), false);
              gAdvancedCategoryOpen[index] = opening;
            }
            ApplyAdvancedVisibility();
          });
          gAdvancedCategoryButtons.emplace_back(created, name);
          if (created) {
            auto gameObject = created->get_gameObject();
            gAdvancedWidgets.push_back(AdvancedEntry{gameObject.unsafePtr(), -1});
            gameObject->SetActive(false);
          }
          gCurrentAdvancedCategory = index;
        };
        // Hover hints (0.15.4): point at a setting or button and a line or
        // two says what it does. The text is looked up by the control's label
        // (SettingHint), so a control without an entry simply has no hint.
        auto hinted = [](auto* widget, std::u16string_view label) {
          if (widget == nullptr) return widget;
          char const* hint = SettingHint(label);
          if (hint == nullptr) return widget;
          auto gameObject = widget->get_gameObject();
          if (gameObject) BSML::Lite::AddHoverHint(gameObject.unsafePtr(), StringW(std::string(hint)));
          return widget;
        };
        auto toggle = [&](std::u16string_view label, bool value, std::function<void(bool)> onChange) {
          auto* created = BSML::Lite::CreateToggle(parent, StringW(label), value, std::move(onChange));
          FitSettingLabels(reinterpret_cast<UnityEngine::Component*>(created));
          return hinted(created, label);
        };
        auto increment = [&](std::u16string_view label, float step, float value, float min, float max,
                             std::function<void(float)> onChange) {
          auto* created = BSML::Lite::CreateIncrementSetting(parent, StringW(label), 0, step, value, true, true, min,
                                                             max, std::move(onChange));
          FitSettingLabels(reinterpret_cast<UnityEngine::Component*>(created));
          return hinted(created, label);
        };
        auto button = [&](std::u16string_view label, std::function<void()> onClick) {
          return hinted(BSML::Lite::CreateUIButton(parent, StringW(label), std::move(onClick)), label);
        };

        if constexpr (!kLiteBuild) {
          header("This Map");
          gThisMapText = BSML::Lite::CreateText(parent, u"");
          FixTextHeight(gThisMapText.ptr(), 2);
          gThisMapButton = BSML::Lite::CreateUIButton(parent, u"Use Windows Bundle: -", []() {
            std::string const path = Vivify::SelectedVivifyMapPath();
            if (path.empty()) {
              RefreshThisMapRow();
              return;
            }
            bool const enabled = !GetWindowsBundleSetForMap(path);
            SetWindowsBundleForMap(path, enabled);
            PaperLogger.info("Vivify settings: Windows bundle for '{}' turned {}", path, enabled ? "on" : "off");
            Vivify::ReselectSelectedMap();
            RefreshThisMapRow();
          });
          hinted(gThisMapButton.ptr(), u"Use Windows Bundle");
          // Per-map settings (0.15.18), in a window of their own (0.15.19):
          // each press goes default, on, off.
          gMapSettingButtons.clear();
          auto* mapModal = BSML::Lite::CreateModal(viewController->get_transform(), UnityEngine::Vector2(85.0f, 75.0f),
                                                   nullptr, true);
          SafePtrUnity<BSML::ModalView> mapModalPtr(mapModal);
          auto* mapModalList = mapModal ? BSML::Lite::CreateScrollableModalContainer(mapModal) : nullptr;
          UnityEngine::Transform* mapParent = mapModalList ? mapModalList->get_transform().unsafePtr() : parent;
          if (mapModalList) {
            FixTextHeight(BSML::Lite::CreateText(mapParent, u"<b>Settings for this map</b>"), 1, 6.0f);
            FixTextHeight(BSML::Lite::CreateText(mapParent, u"<size=75%>Each press: default, ON, OFF. Default "
                                                            u"follows the main setting.</size>"),
                          1, 4.0f);
          }
          auto* openMapSettings = BSML::Lite::CreateUIButton(parent, u"Map Settings...", [mapModalPtr]() {
            RefreshThisMapRow();
            if (mapModalPtr) mapModalPtr->Show();
          });
          if (openMapSettings) {
            BSML::Lite::AddHoverHint(openMapSettings->get_gameObject().unsafePtr(),
                                     StringW("Opens this map's own settings in a window"));
          }
          for (size_t i = 0; i < std::size(kMapSettingRows); i++) {
            auto* created = BSML::Lite::CreateUIButton(mapParent, StringW(std::string(kMapSettingRows[i].label)), [i]() {
              CycleMapSetting(i);
              RefreshThisMapRow();
            });
            if (auto gameObject = created ? created->get_gameObject() : nullptr) {
              BSML::Lite::AddHoverHint(gameObject.unsafePtr(),
                                       StringW(std::string("This map only: default follows the setting below, then "
                                                           "on, then off. ") +
                                               (kMapSettingRows[i].key == kGameMirrorsConfigKey
                                                    ? "Off draws the game's mirrors (the runway, mirror water) "
                                                      "without their reflection in this map."
                                                    : kMapSettingRows[i].key == kMeasuredMirrorLayoutConfigKey
                                                    ? "Off draws the game's mirror reflections exactly as the "
                                                      "game does, without Vivify's measured changes, in this map."
                                                    : "")));
            }
            gMapSettingButtons.emplace_back(created);
          }
          gMapIntSettings.clear();
          for (size_t i = 0; i < std::size(kMapIntRows); i++) {
            auto const& row = kMapIntRows[i];
            auto* created = BSML::Lite::CreateIncrementSetting(
                mapParent, StringW(std::string(row.label)), 0, static_cast<float>(row.step),
                MapIntRowValue(row, Vivify::SelectedVivifyMapPath()), true, true,
                static_cast<float>(row.min - row.step), static_cast<float>(row.max), [i](float value) {
                  std::string const path = Vivify::SelectedVivifyMapPath();
                  if (path.empty() || i >= std::size(kMapIntRows)) return;
                  auto const& row = kMapIntRows[i];
                  int const v = static_cast<int>(value + (value < 0 ? -0.5f : 0.5f));
                  SetMapIntSetting(path, row.key,
                                   v < row.min ? std::nullopt : std::optional<int>(std::clamp(v, row.min, row.max)));
                });
            if (created) {
              created->formatter = [i](float value) { return StringW(MapIntRowText(kMapIntRows[i], value)); };
              created->UpdateState();
              FitSettingLabels(reinterpret_cast<UnityEngine::Component*>(created));
              BSML::Lite::AddHoverHint(created->get_gameObject().unsafePtr(),
                                       StringW("This map only: the lowest step is default, which follows the "
                                               "Performance setting"));
            }
            gMapIntSettings.emplace_back(created);
          }
          if (mapModalList) {
            BSML::Lite::CreateUIButton(mapParent, u"Close", [mapModalPtr]() {
              if (mapModalPtr) mapModalPtr->Hide();
            });
          }
          RefreshThisMapRow();
        }

        header("Performance");
        if constexpr (!kLiteBuild) {
          // Renders map post-process effects below eye resolution and scales
          // them up. Full-screen raymarchers cost per pixel: 50% is a quarter of
          // the work. Steps of 5% (0.14.26).
          increment(u"Effect Resolution %", 5.0f, static_cast<float>(gEffectResolution), 25.0f, 100.0f,
              [](float value) {
                int const percent = std::clamp(static_cast<int>(value + 0.5f), 25, 100);
                SetIntConfigValue(kEffectResolutionConfigKey, percent, gEffectResolution);
              });
          // Steps map effects down while a map runs slow, back up when there
          // is room (0.15.3).
          toggle(u"Game Bloom", gForceBloom, [](bool value) {
            SetBoolConfigValue(kForceBloomConfigKey, value, gForceBloom);
          });
          toggle(u"Auto Effect Resolution", gAutoEffectResolution, [](bool value) {
            SetBoolConfigValue(kAutoEffectResolutionConfigKey, value, gAutoEffectResolution);
          });
          // Separate-Eye Renderer image size: automatic, or this (0.15.38).
          toggle(u"Separate Eyes Follow Effect Resolution", gSeparateEyeFollowsEffectResolution, [](bool value) {
            SetBoolConfigValue(kSeparateEyeFollowsEffectResolutionConfigKey, value,
                               gSeparateEyeFollowsEffectResolution);
          });
          toggle(u"Separate Eyes Keep Scene Depth (slow)", gSeparateEyeKeepSceneDepth, [](bool value) {
            SetBoolConfigValue(kSeparateEyeKeepSceneDepthConfigKey, value, gSeparateEyeKeepSceneDepth);
          });
          toggle(u"Offscreen Culling (can hide objects)", gOffscreenCulling,
                 [](bool value) { SetBoolConfigValue(kOffscreenCullingConfigKey, value, gOffscreenCulling); });
          toggle(u"Reuse Note And Debris Copies", gPoolReplacements,
                 [](bool value) { SetBoolConfigValue(kPoolReplacementsConfigKey, value, gPoolReplacements); });
          // Draws nothing farther than this from the player; 0 is off. Steps of
          // 10 m (0.14.26).
          increment(u"Far Culling (m, 0 = off)", 10.0f, static_cast<float>(gFarCullingDistance), 0.0f, 1000.0f,
              [](float value) {
                int const metres = std::clamp(static_cast<int>(value + 0.5f), 0, 1000);
                SetIntConfigValue(kFarCullingConfigKey, metres, gFarCullingDistance);
              });
          increment(u"Note Draw Distance (m, 0 = off)", 5.0f, static_cast<float>(gNoteDrawDistance), 0.0f, 200.0f,
              [](float value) {
                int const metres = std::clamp(static_cast<int>(value + 0.5f), 0, 200);
                SetIntConfigValue(kNoteDrawDistanceConfigKey, metres, gNoteDrawDistance);
              });
        }
        increment(u"Field Of View %", 5.0f, static_cast<float>(gFieldOfView), 100.0f, 150.0f, [](float value) {
          int const percent = std::clamp(static_cast<int>(value + 0.5f), 100, 150);
          SetIntConfigValue(kFieldOfViewConfigKey, percent, gFieldOfView);
        });
        increment(u"Foveated Rendering (0 = game's)", 1.0f, static_cast<float>(gFoveationLevel), 0.0f, 4.0f,
                  [](float value) {
                    int const level = std::clamp(static_cast<int>(value + 0.5f), 0, 4);
                    SetIntConfigValue(kFoveationConfigKey, level, gFoveationLevel);
                  });
        toggle(u"Disable All Blits", GetDisableAllBlits(),
               [](bool value) { SetBoolConfigValue(kDisableAllBlitsConfigKey, value, gDisableAllBlits); });

        toggle(u"Flat-Screen Effect Guard", gFlatScreenGuard,
               [](bool value) { SetBoolConfigValue(kFlatScreenGuardConfigKey, value, gFlatScreenGuard); });

        header("Gameplay");
        toggle(u"Submit Scores On Vivify Maps", GetSubmitScoresOnVivifyMaps(),
               [](bool value) { SetBoolConfigValue(kSubmitScoresConfigKey, value, gSubmitScores); });
        toggle(u"Disable Custom Note Visuals", GetDisableCustomNoteVisuals(), [](bool value) {
          SetBoolConfigValue(kDisableCustomNoteVisualsConfigKey, value, gDisableCustomNoteVisuals);
        });
        toggle(u"Use Map Sabers", gMapSabers,
               [](bool value) { SetBoolConfigValue(kMapSabersConfigKey, value, gMapSabers); });
        toggle(u"Saber Lights On Map Objects", gSaberLights,
               [](bool value) { SetBoolConfigValue(kSaberLightsConfigKey, value, gSaberLights); });
        toggle(u"Auto Off CustomModels", gAutoOffCustomModels,
               [](bool value) { SetBoolConfigValue(kAutoOffCustomModelsConfigKey, value, gAutoOffCustomModels); });
        toggle(u"Auto Off ReeSabers", gAutoOffReeSabers,
               [](bool value) { SetBoolConfigValue(kAutoOffReeSabersConfigKey, value, gAutoOffReeSabers); });
        toggle(u"ReeSabers Tricks On Map Sabers", gReeSabersTricks,
               [](bool value) { SetBoolConfigValue(kReeSabersTricksConfigKey, value, gReeSabersTricks); });
        toggle(u"No Vivify Visuals In Multiplayer", GetDisableVisualsInMultiplayer(), [](bool value) {
          SetBoolConfigValue(kDisableVisualsInMultiplayerConfigKey, value, gDisableVisualsInMultiplayer);
        });
        toggle(u"AudioLink", GetAudioLinkEnabled(),
               [](bool value) { SetBoolConfigValue(kAudioLinkConfigKey, value, gAudioLink); });

        header("PC Maps");
        // A map whose only asset bundle is a PC build has its play button
        // disabled, so it can never be selected into. These convert every
        // installed map in one pass instead.
        // One progress callback for both buttons; they differ only in whether an
        // already-cached conversion is reused or thrown away first.
        static auto const startConversion = [](bool force) {
          if (Vivify::IsBulkPcBundleConversionRunning()) return;
          SetConvertStatusText(force ? "Reconverting..." : "Scanning...");
          Vivify::StartBulkPcBundleConversion(
              [](Vivify::BulkConversionProgress const& progress) {
                if (progress.finished) {
                  SetConvertStatusText(progress.status);
                  Vivify::PrepProgress::FinishBulk(progress.status);
                  return;
                }
                // Maps done, plus how far the one converting now has got
                // (0.17.0), in thousandths.
                int const total = std::max(progress.levelsTotal, 1) * 1000;
                int done = progress.levelsScanned * 1000;
                if (progress.inMap) {
                  done -= 1000;
                  if (progress.shadersTotal > 0) done += progress.shadersDone * 1000 / progress.shadersTotal;
                }
                std::string shaders = progress.shadersTotal > 0 ? "  " + std::to_string(progress.shadersDone) + "/" +
                                                                      std::to_string(progress.shadersTotal) + " shaders"
                                                                : "";
                SetConvertStatusText(ProgressBarText(done, total) + "\n" + std::to_string(progress.levelsScanned) +
                                     "/" + std::to_string(progress.levelsTotal) + " maps" + shaders +
                                     "  <size=80%>" + progress.status + "</size>");
                // And on the floor, where SongCore shows its loading bar (0.17.1).
                Vivify::PrepProgress::ShowBulk(static_cast<float>(done) / static_cast<float>(total),
                                               "converting PC maps <size=60%>" +
                                                   std::to_string(progress.levelsScanned) + " of " +
                                                   std::to_string(progress.levelsTotal) + "</size>",
                                               progress.status + shaders);
              },
              force);
        };
        button(u"Convert All PC Bundles", []() { startConversion(false); });
        if constexpr (!kLiteBuild) {
          // Every map's Windows bundle at once (0.16.3). Each map's own choice
          // is kept as it is and applies again when this is turned off.
          toggle(u"Use Windows Bundle For All Maps", gWindowsBundleAllMaps, [](bool value) {
            SetBoolConfigValue(kWindowsBundleAllMapsConfigKey, value, gWindowsBundleAllMaps);
            PaperLogger.info("Vivify settings: Windows bundle for all maps turned {}", value ? "on" : "off");
            if (!gSettingsMenuBuilding) Vivify::ReselectSelectedMap();
            RefreshThisMapRow();
          });
        }

        header("Updates");
        // Installs the newest numbered release in place of this build, for the
        // next start of the game (0.15.12, VivifyUpdater.cpp).
        button(u"Update Vivify", []() {
          // After a dev or nightly build was installed in game, the newest
          // release can be older than what runs now: ask for a second press.
          static std::chrono::steady_clock::time_point armedUntil{};
          auto const now = std::chrono::steady_clock::now();
          if (gInstalledPrereleaseBuild && now > armedUntil) {
            armedUntil = now + std::chrono::seconds(5);
            SetConvertStatusText("A dev or nightly build was installed in game. Press Update Vivify again "
                                 "within 5 s to install the stable release instead");
            return;
          }
          armedUntil = {};
          SetConvertStatusText("Checking for an update...");
          Vivify::Updater::Install(Vivify::Updater::Channel::Stable, "", UpdaterStatus(false));
        });

        header("Diagnostics");
        toggle(u"Debug Logging", GetVivifyDebugLogging(),
               [](bool value) { SetBoolConfigValue(kVivifyDebugLoggingConfigKey, value, gVivifyDebugLogging); });
        toggle(u"Send Logs", gSendLogs,
               [](bool value) { SetBoolConfigValue(kSendLogsConfigKey, value, gSendLogs); });
        // paperlog output is not reachable without adb, so Vivify writes its own
        // plain-text files next to its data, all in this one folder.
        FixTextHeight(BSML::Lite::CreateText(parent, StringW("<size=70%>Logs in " + std::string(kVivifyLogDir) +
                                                             ":\nVivifySession.txt, VivifyReport.txt" +
                                                             (kLiteBuild ? "" : ", vivify_global.txt") + "</size>")),
                      2, 3.5f);

        gAdvancedButton = BSML::Lite::CreateUIButton(parent, u"Show Advanced Settings", []() {
          gShowAdvanced = !gShowAdvanced;
          ApplyAdvancedVisibility();
          if (gAdvancedButton) {
            BSML::Lite::SetButtonText(gAdvancedButton.ptr(),
                                      gShowAdvanced ? u"Hide Advanced Settings" : u"Show Advanced Settings");
          }
        });

        advancedCategory("Shaders");
        if constexpr (!kLiteBuild) {
          auto* separateEyeToggle =
              toggle(u"Separate-Eye Renderer (prototype)", gExperimentalSeparateEye, [](bool value) {
                SetBoolConfigValue(kExperimentalSeparateEyeKey, value, gExperimentalSeparateEye);
                Vivify::SeparateEye::Reset(true);
                Vivify::ReselectSelectedMap();
              });
          advanced(separateEyeToggle);
          // Triangle Tessellation runs only inside the Separate-Eye Renderer,
          // so on its own it did nothing: Lifelike's grass stayed missing with
          // it on (0.15.19). Turning it on turns the renderer on as well.
          SafePtrUnity<BSML::ToggleSetting> separateEyePtr(separateEyeToggle);
          advanced(toggle(u"Triangle Tessellation (heavy, exp.)", gUniformTriangleTessellation, [separateEyePtr](bool value) {
            SetBoolConfigValue(kUniformTriangleTessellationKey, value, gUniformTriangleTessellation);
            if (value && !gExperimentalSeparateEye) {
              SetBoolConfigValue(kExperimentalSeparateEyeKey, true, gExperimentalSeparateEye);
              if (separateEyePtr) separateEyePtr->set_Value(true);
              PaperLogger.info("Vivify settings: Triangle Tessellation needs the Separate-Eye Renderer; turned it on");
            }
            Vivify::SeparateEye::Reset(true);
            Vivify::ReselectSelectedMap();
          }));
          advanced(toggle(u"Auto Tessellation Maps", gAutoTessellationMaps, [](bool value) {
            SetBoolConfigValue(kAutoTessellationMapsConfigKey, value, gAutoTessellationMaps);
            Vivify::SeparateEye::Reset(true);
            Vivify::ReselectSelectedMap();
          }));
        }
        advanced(toggle(u"Convert PC Bundles On Device", GetConvertPcBundlesOnDevice(), [](bool value) {
          SetBoolConfigValue(kConvertPcBundlesOnDeviceConfigKey, value, gConvertPcBundlesOnDevice);
        }));
        advanced(toggle(u"Translate Shaders", GetTranslateShadersOnConversion(),
                        [](bool value) { SetBoolConfigValue(kTranslateShadersConfigKey, value, gTranslateShaders); }));
        advanced(toggle(u"Stand-In Shading", GetStandInShading(),
                        [](bool value) { SetBoolConfigValue(kStandInShadingConfigKey, value, gStandInShading); }));
        advanced(toggle(u"Estimated Look", GetEstimatedLook(),
                        [](bool value) { SetBoolConfigValue(kEstimatedLookConfigKey, value, gEstimatedLook); }));
        advanced(toggle(u"Scene Depth For Map Shaders", GetSceneDepthTexture(),
                        [](bool value) { SetBoolConfigValue(kSceneDepthConfigKey, value, gSceneDepth); }));
        advanced(toggle(u"Map Realtime Shadows", GetMapRealtimeShadows(), [](bool value) {
          SetBoolConfigValue(kMapRealtimeShadowsConfigKey, value, gMapRealtimeShadows);
        }));
        // Realtime probes re-render the scene into a cubemap; on by default
        // in a reduced form (128 px, one face a frame, no HDR), full quality
        // only on request. A map that went down plays without them.
        advanced(toggle(u"Map Reflection Probes", GetMapReflectionProbes(), [](bool value) {
          SetBoolConfigValue(kMapReflectionProbesConfigKey, value, gMapReflectionProbes);
        }));
        // Not under Advanced since 0.15.45, and per map too (This Map).
        toggle(u"Full-Res Reflections", gFullReflectionProbes, [](bool value) {
          SetBoolConfigValue(kFullReflectionProbesConfigKey, value, gFullReflectionProbes);
        });
        if constexpr (!kLiteBuild) {
          // A map's own cameras that render into textures (TV screens,
          // portals, light meshes) draw with single-view shaders (0.15.3).
          advanced(toggle(u"Single-View Map Cameras", gSingleViewMapCameras, [](bool value) {
            SetBoolConfigValue(kSingleViewMapCamerasConfigKey, value, gSingleViewMapCameras);
          }));
        }
        if constexpr (!kLiteBuild) {
          // A map that crashed or froze last time plays in recovery mode
          // next time: less memory, and without the effect that was
          // starting when it went down (0.15.2).
          advanced(toggle(u"Crash Recovery Mode", gCrashRecovery, [](bool value) {
            SetBoolConfigValue(kCrashRecoveryConfigKey, value, gCrashRecovery);
          }));
          advanced(button(u"Forget Crash Recovery", []() {
            size_t const count = Vivify::Recovery::Entries().size();
            Vivify::Recovery::ForgetAll();
            PaperLogger.info("Vivify settings: crash recovery list cleared ({} entr{})", count,
                             count == 1 ? "y" : "ies");
            SetConvertStatusText("Crash recovery cleared (" + std::to_string(count) + " entr" +
                                 (count == 1 ? "y" : "ies") + ")");
          }));
        }
        // Experimental: geometry-stage effects are drawn without that stage
        // instead of as grey stand-ins. Changing it reconverts affected maps.
        advanced(toggle(u"Geometry Effects In Right Eye", gGeometryEyeCopy, [](bool value) {
          SetBoolConfigValue(kGeometryEyeCopyConfigKey, value, gGeometryEyeCopy);
        }));
        advanced(toggle(u"CPU Geometry Shader Patch (exp.)", gGeometryBothEyes, [](bool value) {
          SetBoolConfigValue(kGeometryBothEyesConfigKey, value, gGeometryBothEyes);
          if (!gSettingsMenuBuilding) Vivify::ReselectSelectedMap();
        }));
        advanced(toggle(u"Geometry Patch V4 (exp.)", gGeometryPatchVersion >= 4, [](bool value) {
          if (gSettingsMenuBuilding) return;
          SetGeometryPatchVersion(value ? 4 : 3, Vivify::GeometryRouting::kVersionSourceUser);
          Vivify::ReselectSelectedMap();
        }));
        advanced(toggle(u"Geometry-Shader Effects (exp.)", GetDrawGeometryShaderEffects(),
                        [](bool value) { SetBoolConfigValue(kGeometryEffectsConfigKey, value, gGeometryEffects); }));
        if constexpr (!kLiteBuild) {
          advanced(toggle(u"PC Bundle For Missing Shaders", gPcBundleForMissingShaders, [](bool value) {
            SetBoolConfigValue(kPcBundleForMissingShadersConfigKey, value, gPcBundleForMissingShaders);
          }));
          advanced(toggle(u"Prepare Shaders Before Playing", GetPrepareShadersBeforePlaying(),
                          [](bool value) { SetBoolConfigValue(kPrepareShadersConfigKey, value, gPrepareShaders); }));
          advanced(toggle(u"Blit Fix For Screen Textures (exp.)", GetBlitScreenTextureFix(),
                          [](bool value) { SetBoolConfigValue(kBlitFixConfigKey, value, gBlitFix); }));
          // After two loads of a converted map that never finish, it is
          // reconverted without shader translation (grey stand-ins).
          advanced(toggle(u"Crash Guard", gCrashGuard,
                          [](bool value) { SetBoolConfigValue(kCrashGuardConfigKey, value, gCrashGuard); }));
        }

        advancedCategory("Effects");
        advanced(toggle(u"Skip Beat-0 Film Grain Blit", GetDisableBeat0FilmgrainBlit(), [](bool value) {
          SetBoolConfigValue(kDisableBeat0FilmgrainBlitConfigKey, value, gDisableBeat0FilmgrainBlit);
        }));
        advanced(toggle(u"No Depth On Map Cameras", GetDisableCreateCameraDepth(), [](bool value) {
          SetBoolConfigValue(kDisableCreateCameraDepthConfigKey, value, gDisableCreateCameraDepth);
        }));
        advanced(toggle(u"Ignore VR Center Adjust", GetDisableVRCenterAdjust(), [](bool value) {
          SetBoolConfigValue(kDisableVRCenterAdjustConfigKey, value, gDisableVRCenterAdjust);
        }));

        if constexpr (!kLiteBuild) {
          advancedCategory("Replays");
          // Only applies while the Replay mod renders; with it on, maps get a
          // single-view build prepared at selection for that (0.14.29).
          advanced(toggle(u"Replay Render Mode", gReplayRenderMode, [](bool value) {
            SetBoolConfigValue(kReplayRenderModeConfigKey, value, gReplayRenderMode);
          }));
          // Vivify's own recorder (0.15.22): BSOR files in Mods/bl/replays/,
          // which the Replay mod watches and renders without BeatLeader.
          advanced(toggle(u"Record Replays", gRecordReplays, [](bool value) {
            SetBoolConfigValue(kRecordReplaysConfigKey, value, gRecordReplays);
          }));
          advanced(toggle(u"Record With BeatLeader", gRecordReplaysWithBeatLeader, [](bool value) {
            SetBoolConfigValue(kRecordReplaysWithBeatLeaderConfigKey, value, gRecordReplaysWithBeatLeader);
          }));
        }

        // Accessibility (0.17.0): photosensitivity and vertigo.
        advancedCategory("Accessibility");
        advanced(toggle(u"Show Epilepsy Warning", gShowEpilepsyWarning, [](bool value) {
          SetBoolConfigValue(kEpilepsyWarningConfigKey, value, gShowEpilepsyWarning);
        }));
        if constexpr (!kLiteBuild) {
          advanced(toggle(u"Vertigo: Keep Native Runway", gForceNativeRunway, [](bool value) {
            SetBoolConfigValue(kForceNativeRunwayConfigKey, value, gForceNativeRunway);
          }));
        }
        advanced(toggle(u"Vertigo: 96-120 Hz Refresh Rate", gHighRefreshRate, [](bool value) {
          SetBoolConfigValue(kHighRefreshRateConfigKey, value, gHighRefreshRate);
        }));

        advancedCategory("Maintenance");
        advanced(toggle(u"Bundle Corruption Checks", gBundleIntegrity, [](bool value) {
          SetBoolConfigValue(kBundleIntegrityConfigKey, value, gBundleIntegrity);
          Vivify::BundleIntegrity::SetEnabled(gBundleIntegrity);
        }));
        if (Vivify::Updater::Replay4VivifyAvailable()) {
          advanced(toggle(u"Replace Replay With Replay4Vivify", gReplaceReplay, [](bool value) {
            if (Vivify::Updater::Busy()) {
              SetConvertStatusText("An update is being installed; try again when it is done");
              return;
            }
            bool const was = gReplaceReplay;
            SetBoolConfigValue(kReplaceReplayConfigKey, value, gReplaceReplay);
            if (gReplaceReplay == was) return;  // the menu being built, or no change
            SetConvertStatusText(value ? "Switching Replay off for Replay4Vivify..." : "Switching Replay back on...");
            Vivify::Updater::SetReplayReplaced(value, [](std::string const& text) { SetConvertStatusText(text); });
          }));
        }
        // A cached conversion is keyed on the source bundle, so it is reused even
        // after the converter itself has been fixed. This picks fixes up.
        advanced(button(u"Force Reconvert All", []() { startConversion(true); }));
        advanced(button(u"Install Nightly", []() {
          SetConvertStatusText("Checking the nightly build...");
          Vivify::Updater::Install(Vivify::Updater::Channel::Nightly, "", UpdaterStatus(true));
        }));
        advanced(button(u"Install Dev Build", []() {
          SetConvertStatusText("Checking the latest build of main...");
          Vivify::Updater::Install(Vivify::Updater::Channel::Dev, "", UpdaterStatus(true));
        }));
        // The converter is part of the mod, so an older converter means an older
        // build of Vivify: this lists the releases from 0.13.5 on, filled in
        // once GitHub answers.
        {
          static std::string chosenVersion = "Latest";
          std::vector<std::string_view> initial = {"Latest"};
          auto* versions = BSML::Lite::CreateDropdown(parent, u"Converter Version", StringW("Latest"),
                                                      std::span<std::string_view>(initial),
                                                      [](StringW value) { chosenVersion = std::string(value); });
          hinted(versions, u"Converter Version");
          advanced(versions);
          SafePtrUnity<BSML::DropdownListSetting> versionsPtr(versions);
          Vivify::Updater::ListVersions([versionsPtr](std::vector<std::string> const& tags, std::string const& error) {
            if (!versionsPtr) return;
            if (!error.empty()) PaperLogger.warn("Vivify updater: release list: {}", error);
            auto list = versionsPtr->values;
            if (!list) return;
            list->Clear();
            list->Add(reinterpret_cast<System::Object*>(StringW("Latest").convert()));
            for (auto const& tag : tags) list->Add(reinterpret_cast<System::Object*>(StringW(tag).convert()));
            versionsPtr->UpdateChoices();
          });
          advanced(button(u"Install Chosen Version", []() {
            bool const latest = chosenVersion == "Latest";
            SetConvertStatusText("Installing " + chosenVersion + "...");
            Vivify::Updater::Install(latest ? Vivify::Updater::Channel::Stable : Vivify::Updater::Channel::Version,
                                     latest ? std::string() : chosenVersion, UpdaterStatus(false));
          }));
        }
        if constexpr (!kLiteBuild) {
          // Puts Vivify back to a fresh install's state, without touching the
          // maps. Two presses within five seconds, since it cannot be undone.
          advanced(button(u"Reset Vivify (clean slate)", []() {
            static std::chrono::steady_clock::time_point armedUntil{};
            auto const now = std::chrono::steady_clock::now();
            if (now > armedUntil) {
              armedUntil = now + std::chrono::seconds(5);
              SetConvertStatusText("Press Reset again within 5 s: deletes converted maps and downloaded PC "
                                   "bundles, resets settings");
              return;
            }
            armedUntil = {};
            if (Vivify::IsBulkPcBundleConversionRunning()) {
              SetConvertStatusText("A conversion pass is running; reset after it finishes");
              return;
            }
            EnsureConfigObject();
            getConfig().config.RemoveAllMembers();
            EnsureConfigDefaults();
            SetConvertStatusText("Resetting...");
            Vivify::ResetToCleanSlate([](std::string const& summary) {
              SetConvertStatusText(summary + ". Reopen this menu to see the settings.");
            });
          }));
          // Every setting, each map's own included, to and from one JSON file
          // (0.17.0). Import asks for a second press, as it replaces settings.
          advanced(button(u"Export Settings (JSON)", []() { SetConvertStatusText(ExportSettingsJson()); }));
          advanced(button(u"Import Settings (JSON)", []() {
            static std::chrono::steady_clock::time_point armedUntil{};
            auto const now = std::chrono::steady_clock::now();
            if (now > armedUntil) {
              armedUntil = now + std::chrono::seconds(5);
              SetConvertStatusText("Press Import again within 5 s: replaces your settings with those in "
                                   "Mods/Vivify/VivifySettings.json");
              return;
            }
            armedUntil = {};
            SetConvertStatusText(ImportSettingsJson());
            Vivify::ReselectSelectedMap();
          }));
          // Lists every Vivify map in VivifyMaps.txt, then replaces each with a
          // fresh BeatSaver download. Two presses within five seconds.
          advanced(button(u"Redownload All Vivify Maps", []() {
            static std::chrono::steady_clock::time_point armedUntil{};
            auto const now = std::chrono::steady_clock::now();
            if (now > armedUntil) {
              armedUntil = now + std::chrono::seconds(5);
              SetConvertStatusText("Press Redownload again within 5 s: lists Vivify maps in VivifyMaps.txt, "
                                   "then replaces each with a fresh BeatSaver download");
              return;
            }
            armedUntil = {};
            SetConvertStatusText("Finding Vivify maps...");
            Vivify::RedownloadVivifyMaps([](std::string const& text) { SetConvertStatusText(text); });
          }));
        }
        // Spacers, so the last line of the menu is not clipped by the scroll view.
        // The scroll view clips its last rows, which cut off the bottom of the
        // menu (#81); three empty lines keep the real rows clear of that.
        FixTextHeight(BSML::Lite::CreateText(parent, u" "), 3);
        } catch (std::exception const& e) {
          PaperLogger.error("Vivify settings menu: construction threw ({}); the controls after the "
                            "failure are missing", e.what());
        } catch (...) {
          PaperLogger.error("Vivify settings menu: construction threw; the controls after the "
                            "failure are missing");
        }
      },
      "Vivify", false);
}
}

Configuration &getConfig() {
  static Configuration config(modInfo);
  return config;
}

bool GetMultipassRenderingEnabled() {
  // Hard-disabled regardless of gMultipassRenderingEnabled / the stored config
  // value. When enabled, MultipassKeywordController::OnPreRender() (see
  // VivifyComponents.cpp) calls Shader::SetGlobalInt("_StereoActiveEye", eye)
  // every frame a level is active, using Camera::get_stereoActiveEye(). That
  // value is only meaningful under legacy multi-pass XR rendering; Quest
  // renders single-pass-instanced, so this writes a near-arbitrary value into
  // a GLOBAL shader property that isn't scoped to Vivify's own materials --
  // any other shader reading it (note materials, UI/menu shaders, saber and
  // arc effects) gets corrupted for as long as a level is active, including
  // while paused. That's what was causing notes to go invisible after
  // entering a level and arcs/saber effects/menus to go invisible in some
  // levels. Confirmed by removing the initializer/EnsureConfigDefaults default
  // mismatch that let a stale or manually-enabled config value take effect;
  // the previous ref1 base avoided this entirely by hardcoding it off. Leave
  // this hardcoded false until MultipassKeywordController is actually fixed
  // for single-pass-instanced rendering and verified on-device.
  return false;
}

// Per map too (0.15.45): Aether turns it on for its geometry-shader effects,
// at several times the frame time; a map can have it off on its own.
// Maps whose shaders read a named screen grab (Aether's glass rocks and
// shockwaves: "_GrabTexture1"). Unity takes a named grab once a frame, so with
// the eyes drawn one after the other the second eye refracted the first eye's
// image (0.15.48 turned the renderer off for such maps, which broke their
// geometry-shader effects again). The Separate-Eye Renderer now gives each eye
// its own copy under those names (0.15.49) on the selected map flagged here.
void NoteMapGrabsScreen(std::string const& levelPath) {
  if (kLiteBuild || levelPath.empty()) return;
  std::string const key = MapKeyOf(levelPath);
  std::lock_guard lock(gMapOverridesMutex);
  if (key == gGrabMapKey) return;
  gGrabMapKey = key;
  PaperLogger.info("Vivify: '{}' reads a screen grab; the Separate-Eye Renderer gives each eye its own copy", key);
}

// The player's answer to a map's photosensitivity warning (0.17.0), kept with
// the map's own settings: 0 none yet, 1 proceed, 2 blits off for the map.
int GetMapEpilepsyChoice(std::string const& levelPath) {
  return GetMapIntSetting(levelPath, kEpilepsyChoiceKey).value_or(0);
}
void SetMapEpilepsyChoice(std::string const& levelPath, int choice) {
  SetMapIntSetting(levelPath, kEpilepsyChoiceKey, choice);
  if (choice == 2) SetMapSetting(levelPath, kDisableAllBlitsConfigKey, true);
}

bool SelectedMapGrabsScreen() {
  std::lock_guard lock(gMapOverridesMutex);
  return !gGrabMapKey.empty() && gGrabMapKey == gMapOverridesFor;
}

bool SelectedMapNeedsTessellation() {
  std::lock_guard lock(gMapOverridesMutex);
  return !gTessMapKey.empty() && gTessMapKey == gMapOverridesFor;
}

namespace {
// The selected map tessellates, Auto Tessellation Maps is on, the device
// supports tessellation shaders, and the player did not turn Triangle
// Tessellation off for this map.
std::atomic<int> gTessellationDeviceSupported{-1};  // -1 unknown, 0 unsupported, 1 supported

bool QueryDeviceSupportsTessellationShaders() {
  int const cached = gTessellationDeviceSupported.load();
  if (cached >= 0) return cached == 1;
  bool supported = false;
  try {
    using Supports = bool (*)();
    static auto supports = reinterpret_cast<Supports>(
        il2cpp_functions::resolve_icall("UnityEngine.SystemInfo::SupportsTessellationShaders"));
    supported = supports && supports();
  } catch (...) {
  }
  gTessellationDeviceSupported.store(supported ? 1 : 0);
  return supported;
}

bool AutoTessellation() {
  if (kLiteBuild || !gAutoTessellationMaps || !SelectedMapNeedsTessellation()) return false;
  if (gTessellationDeviceSupported.load() != 1) return false;
  auto const own = MapOverride(kUniformTriangleTessellationKey);
  return !own.has_value() || *own;
}
}  // namespace

bool NoteMapNeedsTessellation(std::string const& levelPath, std::string const& shaders) {
  if (kLiteBuild || levelPath.empty()) return false;
  std::string const key = MapKeyOf(levelPath);
  bool const deviceSupported = QueryDeviceSupportsTessellationShaders();
  {
    std::lock_guard lock(gMapOverridesMutex);
    if (key == gTessMapKey) return false;
    gTessMapKey = key;
  }
  if (!deviceSupported) {
    PaperLogger.info("Vivify: '{}' tessellates ({}); Unity reports tessellation shaders are unavailable on this "
                     "device, so Auto Tessellation Maps will not enable Separate-Eye or re-convert",
                     key, shaders);
    return false;
  }
  bool const separateBefore = MapOverride(kExperimentalSeparateEyeKey).value_or(GlobalSeparateEye());
  bool const tessBefore = MapBool(kUniformTriangleTessellationKey, gUniformTriangleTessellation);
  bool const now = AutoTessellation();
  PaperLogger.info("Vivify: '{}' tessellates ({}); {}", key, shaders,
                   now ? "the Separate-Eye Renderer and Triangle Tessellation are on for it (Auto Tessellation Maps)"
                       : "Auto Tessellation Maps is off or Triangle Tessellation is off for this map");
  // Already drawn that way: nothing to prepare again.
  if (!now || (separateBefore && tessBefore)) return false;
  if (MapOverride(kExperimentalSeparateEyeKey).value_or(true) == false) {
    PaperLogger.info("Vivify: the Separate-Eye Renderer is off for this map, so its tessellation is not drawn");
    return false;
  }
  return true;
}

bool GetExperimentalSeparateEye() {
  if (kLiteBuild) return false;
  if (auto const value = MapOverride(kExperimentalSeparateEyeKey)) return *value;
  return GlobalSeparateEye() || AutoTessellation() ||
         (!gGeometrySeparateEyeLevel.empty() && gGeometrySeparateEyeLevel == Vivify::Runtime::Instance().SelectedLevelPath());
}
bool NoteMapNeedsGeometrySeparateEye(std::string const& levelPath) {
  if (levelPath.empty()) return false;
  if (auto const value = MapOverride(kExperimentalSeparateEyeKey); value && !*value) return false;
  if (gGeometrySeparateEyeLevel == levelPath) return false;
  gGeometrySeparateEyeLevel = levelPath;
  return true;
}
bool GetSeparateEyeKeepSceneDepth() {
  return !kLiteBuild && MapBool(kSeparateEyeKeepSceneDepthConfigKey, gSeparateEyeKeepSceneDepth);
}
// Per map too (0.15.24): it swapped Yoi Okashi's grass shader for its
// tessellated build when turned on for Lifelike's grass.
bool GetUniformTriangleTessellation() {
  return !kLiteBuild && (MapBool(kUniformTriangleTessellationKey, gUniformTriangleTessellation) || AutoTessellation());
}

bool GetSendLogs() {
  return gSendLogs;
}
bool GetVivifyDebugLogging() {
  return gVivifyDebugLogging;
}

bool GetDisableBeat0FilmgrainBlit() {
  return gDisableBeat0FilmgrainBlit;
}

bool GetDisableAllBlits() {
  return MapBool(kDisableAllBlitsConfigKey, gDisableAllBlits);
}

bool GetDisableCreateCameraDepth() {
  return gDisableCreateCameraDepth;
}

bool GetFlatScreenGuard() {
  return MapBool(kFlatScreenGuardConfigKey, gFlatScreenGuard);
}

bool GetSaberLightsOnMapObjects() {
  return gSaberLights;
}

bool GetTurnOffSaberModsForMapSabers() {
  return gAutoOffCustomModels || gAutoOffReeSabers;
}

bool GetAutoOffCustomModelsForMapSabers() {
  return gAutoOffCustomModels;
}

bool GetAutoOffReeSabersForMapSabers() {
  return gAutoOffReeSabers;
}

bool GetReplaceReplayWithReplay4Vivify() {
  return gReplaceReplay;
}

bool GetReeSabersTricksOnMapSabers() {
  return gReeSabersTricks;
}

bool GetShowEpilepsyWarning() { return gShowEpilepsyWarning; }
bool GetForceNativeRunway() { return !kLiteBuild && MapBool(kForceNativeRunwayConfigKey, gForceNativeRunway); }
bool GetHighRefreshRate() { return MapBool(kHighRefreshRateConfigKey, gHighRefreshRate); }

bool GetGeometryEffectsBothEyes() {
  return gGeometryBothEyes;
}

int GetGeometryPatchVersion() {
  return gGeometryPatchVersion >= 4 ? 4 : 3;
}

void SetGeometryPatchVersion(int version, std::string_view source) {
  version = version >= 4 ? 4 : 3;
  try {
    auto& config = getConfig();
    auto& doc = config.config;
    EnsureConfigObject();
    auto& allocator = doc.GetAllocator();
    auto setInt = [&](std::string_view key, int value) {
      auto it = doc.FindMember(key.data());
      if (it == doc.MemberEnd()) doc.AddMember(rapidjson::Value(key.data(), allocator), rapidjson::Value(value), allocator);
      else it->value.SetInt(value);
    };
    auto setString = [&](std::string_view key, std::string_view value) {
      rapidjson::Value stored(value.data(), static_cast<rapidjson::SizeType>(value.size()), allocator);
      auto it = doc.FindMember(key.data());
      if (it == doc.MemberEnd()) doc.AddMember(rapidjson::Value(key.data(), allocator), stored, allocator);
      else it->value = stored;
    };
    setInt(kGeometryPatchVersionConfigKey, version);
    setString(kGeometryPatchVersionSourceConfigKey, source);
    config.Write();
  } catch (std::exception const& ex) {
    PaperLogger.error("Vivify settings: saving the geometry patch version failed: {}", ex.what());
  } catch (...) {
    PaperLogger.error("Vivify settings: saving the geometry patch version failed");
  }
  if (version != gGeometryPatchVersion || gGeometryPatchVersionSource != source)
    PaperLogger.info("Vivify settings: CPU Geometry Shader Patch V{} ({})", version, source);
  gGeometryPatchVersion = version;
  gGeometryPatchVersionSource = std::string(source);
}

bool GetGeometryRightEyeCopy() {
  return gGeometryEyeCopy;
}

bool GetMapSabers() {
  return MapBool(kMapSabersConfigKey, gMapSabers);
}

bool GetDisableCustomNoteVisuals() {
  return MapBool(kDisableCustomNoteVisualsConfigKey, gDisableCustomNoteVisuals);
}

bool GetDisableVisualsInMultiplayer() {
  return gDisableVisualsInMultiplayer;
}

bool GetDisableVRCenterAdjust() {
  return gDisableVRCenterAdjust;
}

bool GetConvertPcBundlesOnDevice() {
  return gConvertPcBundlesOnDevice;
}

bool GetStandInShading() {
  return gStandInShading;
}
bool GetEstimatedLook() { return gEstimatedLook; }

bool GetSceneDepthTexture() {
  return MapBool(kSceneDepthConfigKey, gSceneDepth);
}

bool GetSubmitScoresOnVivifyMaps() {
  return gSubmitScores;
}

bool GetTranslateShadersOnConversion() {
  return gTranslateShaders;
}

bool GetAudioLinkEnabled() {
  return MapBool(kAudioLinkConfigKey, gAudioLink);
}

bool GetMapReflectionProbes() {
  return MapBool(kMapReflectionProbesConfigKey, gMapReflectionProbes);
}

bool GetFullReflectionProbes() {
  return MapBool(kFullReflectionProbesConfigKey, gFullReflectionProbes);
}

bool GetSingleViewMapCameras() {
  return !kLiteBuild && gSingleViewMapCameras;
}

bool GetCrashRecovery() {
  return !kLiteBuild && gCrashRecovery;
}

bool GetRecoveryModeActive() {
  return gRecoveryModeActive.load();
}

void SetRecoveryModeActive(bool active) {
  gRecoveryModeActive.store(active);
}

void SelectSettingsMap(std::string const& levelPath) {
  LoadMapOverridesFor(levelPath);
}
bool GetForceBloom() { return MapBool(kForceBloomConfigKey, gForceBloom); }

bool GetGameMirrors() {
  return MapBool(kGameMirrorsConfigKey, gGameMirrors);
}
bool GetMeasuredMirrorLayout() {
  return MapBool(kMeasuredMirrorLayoutConfigKey, gMeasuredMirrorLayout);
}
bool GetMapRealtimeShadows() {
  return MapBool(kMapRealtimeShadowsConfigKey, gMapRealtimeShadows);
}

// A loaded mod's handle by id, ignoring case (0.15.24): the Replay mod
// registers as "Replay" while every lookup asked for "replay", so Vivify's
// Replay support and its replay recorder never found it.
void* LoadedModHandle(std::string_view id) {
  CModResults results = modloader_get_loaded();
  void* handle = nullptr;
  for (size_t i = 0; i < results.size && handle == nullptr; i++) {
    char const* loadedId = results.array[i].info.id;
    if (loadedId == nullptr) continue;
    std::string_view const loaded(loadedId);
    if (loaded.size() == id.size() &&
        std::equal(loaded.begin(), loaded.end(), id.begin(), [](char a, char b) {
          return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
        }))
      handle = results.array[i].handle;
  }
  modloader_free_results(&results);
  return handle;
}

// Every Vivify map also needs Noodle Extensions, and Vivify itself needs
// CustomJSONData and Tracks. On 1.45.3 no mod manager has them; they come
// from this repository's release (issue #166: "no Vivify maps work"). Run
// when a level is first selected: Noodle loads after Vivify.
void WarnMissingMapMods() {
  static bool checked = false;
  if (checked) return;
  checked = true;
  std::string missing;
  // The loader knows a mod by the id its own code registers, which is not
  // always its QMOD id: CustomJSONData registers as "CustomJSONData" while its
  // QMOD is "custom-json-data", and every 1.40.8 log warned about it (0.17.1).
  struct Wanted {
    char const* shown;
    std::initializer_list<char const*> ids;
  };
  for (Wanted const& wanted : {Wanted{"NoodleExtensions", {"NoodleExtensions"}},
                               Wanted{"custom-json-data", {"custom-json-data", "CustomJSONData"}},
                               Wanted{"tracks", {"tracks"}}}) {
    bool found = false;
    for (char const* id : wanted.ids) found = found || LoadedModHandle(id) != nullptr;
    if (found) continue;
    if (!missing.empty()) missing += ", ";
    missing += wanted.shown;
  }
  if (missing.empty()) return;
  PaperLogger.warn("Vivify: not loaded: {}. Vivify maps need them; {}", missing,
#ifdef VIVIFY_GAME_1_45_3
                   "for Beat Saber 1.45.3 install the ports from the Vivify Quest release (custom-json-data.qmod, "
                   "Tracks.qmod, NoodleExtensions.qmod)");
#else
                   "install them from your mod manager");
#endif
}

namespace {
// What conditional-dependencies' EXPOSE_API returns, laid out as in its
// utils.hpp (0.3.0). Its headers are not used: they include the old
// QuestLoader modloader header, which this scotland2 build does not have.
struct ExposedTypeInfo {
  std::string name;
  size_t size;
};
struct ExposedApi {
  ExposedTypeInfo ret;
  std::vector<ExposedTypeInfo> params;
  void* func;
};

using IsInRenderFunction = bool (*)();

// The Replay mods as loaded: Replay4Vivify (its fork for Vivify, built from
// this repository's replay4vivify/ folder, id "replay4vivify") and Metalit's
// Replay ("replay"). Both export the same IsInRender/IsInReplay. With both
// installed, 0.16.11 asked Replay4Vivify alone: a replay watched or rendered
// with Replay's own button looked like none to Vivify, which then drew it for
// the headset (no single-view programs, the headset's camera), and the render
// came out blank or wrong. Both are asked now (0.16.12).
constexpr char const* kReplayModIds[] = {"replay4vivify", "replay"};

void* ReplayModHandle() {
  for (char const* id : kReplayModIds)
    if (void* handle = LoadedModHandle(id)) return handle;
  return nullptr;
}

// One of Replay's exported flags, found through the loader rather than by file
// path, and type checked the way conditional-dependencies does before using it.
IsInRenderFunction FindReplayFlag(void* handle, char const* symbol) {
  if (handle == nullptr) return nullptr;
  auto* exported = reinterpret_cast<ExposedApi (*)()>(dlsym(handle, symbol));
  if (exported == nullptr) return nullptr;
  ExposedApi const api = exported();
  if (api.ret.name != "bool" || api.ret.size != sizeof(bool) || !api.params.empty()) return nullptr;
  return reinterpret_cast<IsInRenderFunction>(api.func);
}

// Whether any loaded Replay mod says so. The lookups are retried until they
// succeed, since one made before Replay has loaded would otherwise stay empty
// for the session.
struct ReplayFlag {
  char const* symbol;
  std::atomic<IsInRenderFunction> functions[std::size(kReplayModIds)] = {};
  // A mod that is not installed is looked for again every 300th call, not on
  // every call: this is asked many times a frame.
  std::atomic<unsigned> misses[std::size(kReplayModIds)] = {};
  bool Any() {
    for (size_t i = 0; i < std::size(kReplayModIds); ++i) {
      auto function = functions[i].load();
      if (function == nullptr) {
        if (misses[i].fetch_add(1) % 300 != 0) continue;
        function = FindReplayFlag(LoadedModHandle(kReplayModIds[i]), symbol);
        if (function == nullptr) continue;
        functions[i].store(function);
      }
      if (function()) return true;
    }
    return false;
  }
};

// Replay's IsInReplay: a replay is being watched or rendered (0.15.19).
bool ReplayModIsReplaying() {
  static ReplayFlag flag{"__IsInReplay"};
  return flag.Any();
}

bool ReplayModInstalled() {
  return ReplayModHandle() != nullptr;
}

// Whether a Replay mod is rendering a replay right now.
bool ReplayModIsRendering() {
  static ReplayFlag flag{"__IsInRender"};
  return flag.Any();
}
}

// Single-view programs are what replay renderers draw, but the headset draws
// none of them: a player who left this on got black maps (#92, #93). So it
// only applies while the Replay mod is actually rendering (0.14.28).
bool GetReplayPlaying() {
  return ReplayModIsReplaying();
}
bool GetReplayRendering() {
  return ReplayModIsRendering();
}
bool GetRecordReplays() { return !kLiteBuild && gRecordReplays; }
bool GetRecordReplaysWithBeatLeader() { return gRecordReplaysWithBeatLeader; }

bool GetReplayRenderMode() {
  return !kLiteBuild && gReplayRenderMode && ReplayModIsRendering();
}

// The setting itself, rendering or not: while it is on and Replay is
// installed, maps get their single-view conversion prepared ahead of a render.
bool GetWindowsBundleForMap(std::string const& levelPath) {
  if (kLiteBuild || levelPath.empty()) return false;
  return gWindowsBundleAllMaps || GetWindowsBundleSetForMap(levelPath);
}

// The map's own choice, whatever Use Windows Bundle For All Maps says.
bool GetWindowsBundleSetForMap(std::string const& levelPath) {
  if (kLiteBuild || levelPath.empty()) return false;
  auto const& doc = getConfig().config;
  if (!doc.IsObject()) return false;
  auto it = doc.FindMember(kWindowsBundleMapsConfigKey);
  if (it == doc.MemberEnd() || !it->value.IsArray()) return false;
  std::string const key = MapKeyOf(levelPath);
  for (auto const& entry : it->value.GetArray()) {
    if (entry.IsString() && key == entry.GetString()) return true;
  }
  return false;
}

void SetWindowsBundleForMap(std::string const& levelPath, bool enabled) {
  if (kLiteBuild || levelPath.empty()) return;
  auto& config = getConfig();
  auto& doc = config.config;
  EnsureConfigObject();
  auto& allocator = doc.GetAllocator();
  auto it = doc.FindMember(kWindowsBundleMapsConfigKey);
  if (it == doc.MemberEnd() || !it->value.IsArray()) {
    if (it != doc.MemberEnd()) doc.RemoveMember(it);
    doc.AddMember(rapidjson::Value(kWindowsBundleMapsConfigKey, allocator), rapidjson::Value(rapidjson::kArrayType),
                  allocator);
    it = doc.FindMember(kWindowsBundleMapsConfigKey);
  }
  auto& list = it->value;
  std::string const key = MapKeyOf(levelPath);
  for (auto entry = list.Begin(); entry != list.End();) {
    entry = entry->IsString() && key == entry->GetString() ? list.Erase(entry) : entry + 1;
  }
  if (enabled) list.PushBack(rapidjson::Value(key.c_str(), allocator), allocator);
  config.Write();
}

bool GetReplayRenderModeSetting() {
  return !kLiteBuild && gReplayRenderMode;
}

bool GetReplayModInstalled() {
  return ReplayModInstalled();
}

bool GetBlitScreenTextureFix() {
  return !kLiteBuild && gBlitFix;
}

bool GetPrepareShadersBeforePlaying() {
  return !kLiteBuild && gPrepareShaders;
}

bool GetDrawGeometryShaderEffects() {
  return gGeometryEffects;
}

void DisableGeometryShaderSettingsForWatchdog() {
  // V4 tripped the watchdog: fall back to V3, the compatibility path, rather
  // than turning geometry effects off. A trip under V3 turns them off.
  if (gGeometryPatchVersion >= 4 && gGeometryBothEyes) {
    PaperLogger.warn("Vivify geometry watchdog: falling back from Geometry CPU Patch V4 to V3 for the next map");
    SetGeometryPatchVersion(3, Vivify::GeometryRouting::kVersionSourceWatchdog);
    return;
  }
  try {
    auto& config = getConfig();
    auto& doc = config.config;
    EnsureConfigObject();
    auto disable = [&](std::string_view key, bool& value) {
      auto member = doc.FindMember(key.data());
      if (member == doc.MemberEnd())
        doc.AddMember(rapidjson::Value(key.data(), doc.GetAllocator()), rapidjson::Value(false), doc.GetAllocator());
      else
        member->value.SetBool(false);
      value = false;
    };
    disable(kGeometryEffectsConfigKey, gGeometryEffects);
    disable(kGeometryBothEyesConfigKey, gGeometryBothEyes);
    disable(kGeometryEyeCopyConfigKey, gGeometryEyeCopy);
    config.Write();
  } catch (std::exception const& ex) {
    PaperLogger.error("Vivify geometry watchdog: geometry settings were disabled in memory, but saving them failed: {}",
                      ex.what());
  } catch (...) {
    PaperLogger.error("Vivify geometry watchdog: geometry settings were disabled in memory, but saving them failed");
  }
}

bool GetUsePcShadersForEmptyShaders() {
  return gPcShadersForEmpty;
}

bool GetCrashGuard() {
  return gCrashGuard;
}

bool GetUsePcBundleForMissingShaders() {
  return !kLiteBuild && gPcBundleForMissingShaders;
}

// Behind each post-0.14.7 getter below, the lite build answers with 0.14.7's
// behaviour whatever the saved value says, so a lite install never reads a
// setting it does not show.
bool GetOffscreenCulling() {
  // Off while the field of view is widened: it would freeze what the wider
  // view now shows (0.15.12).
  return !kLiteBuild && MapBool(kOffscreenCullingConfigKey, gOffscreenCulling) &&
         GetFieldOfViewPercent() <= 100;
}

bool GetPoolNoteReplacements() {
  return gPoolReplacements;
}

int GetVivifyFoveationLevel() {
  return std::clamp(MapInt(kFoveationConfigKey, gFoveationLevel), 0, 4);
}

int GetFieldOfViewPercent() {
  return std::clamp(MapInt(kFieldOfViewConfigKey, gFieldOfView), 100, 150);
}

int GetFarCullingDistance() {
  return kLiteBuild ? 0 : std::clamp(MapInt(kFarCullingConfigKey, gFarCullingDistance), 0, 1000);
}

int GetNoteDrawDistance() {
  return kLiteBuild ? 0 : std::clamp(MapInt(kNoteDrawDistanceConfigKey, gNoteDrawDistance), 0, 200);
}

void ResetAutoEffectResolution() {
  gAutoEffect = AutoEffectState{};
  gAutoEffectPercent.store(100);
  gSeparateEyeAuto = SeparateEyeAutoState{};
  gSeparateEyePercent.store(100);
}

void ReportSeparateEyeFrame(float seconds) {
  // With Separate Eyes Follow Effect Resolution on, the automatic steps
  // still apply below that percentage while Auto Effect Resolution is on
  // (0.15.40): in 0.15.39 the follow setting turned them off entirely, and
  // Aether's rift held 25 fps at 100%.
  if (kLiteBuild || !GetExperimentalSeparateEye() ||
      (MapBool(kSeparateEyeFollowsEffectResolutionConfigKey, gSeparateEyeFollowsEffectResolution) && !(MapBool(kAutoEffectResolutionConfigKey, gAutoEffectResolution) || GetHighRefreshRate()))) return;
  if (!(seconds > 0.0f) || seconds > 0.5f) return;  // a pause or a stall, not pacing
  auto& s = gSeparateEyeAuto;
  s.elapsed += seconds;
  s.sinceRaise += seconds;
  s.average = s.average == 0.0 ? seconds : s.average * 0.95 + seconds * 0.05;
  if (s.elapsed < 2.0) return;  // let the average settle after the level starts
  // The best includes frames drawn the normal way: that is the speed to keep.
  if (s.best == 0.0 || s.average < s.best) s.best = s.average;
  if (!Vivify::SeparateEye::RenderingSeparately()) {
    s.slowFor = s.fastFor = 0.0;
    return;
  }
  int percent = gSeparateEyePercent.load();
  if (s.average > s.best * 1.3) {
    s.slowFor += seconds;
    s.fastFor = 0.0;
    if (s.slowFor >= 1.0 && percent > 50) {
      // Far behind (twice the best frame time or worse): two steps at once.
      int const step = s.average > s.best * 1.8 ? 20 : 10;
      if (s.sinceRaise < 3.0) s.ceiling = std::max(50, percent - step);
      percent = std::max(50, percent - step);
      gSeparateEyePercent.store(percent);
      s.slowFor = 0.0;
      PaperLogger.info("Vivify separate-eye resolution: frames at {:.1f} ms against a best of {:.1f} ms; eye "
                       "images down to {}%", s.average * 1000.0, s.best * 1000.0, percent);
    }
  } else if (s.average < s.best * 1.1) {
    s.fastFor += seconds;
    s.slowFor = 0.0;
    if (s.fastFor >= 5.0 && percent < std::min(100, s.ceiling)) {
      percent = std::min(std::min(100, s.ceiling), percent + 10);
      gSeparateEyePercent.store(percent);
      s.fastFor = 0.0;
      s.sinceRaise = 0.0;
      PaperLogger.info("Vivify separate-eye resolution: frames back to {:.1f} ms; eye images up to {}%",
                       s.average * 1000.0, percent);
    }
  } else {
    s.slowFor = s.fastFor = 0.0;
  }
}

int GetSeparateEyeResolutionPercent() {
  if (kLiteBuild) return 100;
  int const automatic = std::clamp(gSeparateEyePercent.load(), 50, 100);
  int percent = automatic;
  if (MapBool(kSeparateEyeFollowsEffectResolutionConfigKey, gSeparateEyeFollowsEffectResolution)) {
    percent = std::clamp(MapInt(kEffectResolutionConfigKey, gEffectResolution), 25, 100);
    if ((MapBool(kAutoEffectResolutionConfigKey, gAutoEffectResolution) || GetHighRefreshRate())) percent = std::min(percent, automatic);
  }
  return GetRecoveryModeActive() ? std::min(percent, 50) : percent;
}

void ReportGameplayFrame(float seconds) {
  if (kLiteBuild || !(MapBool(kAutoEffectResolutionConfigKey, gAutoEffectResolution) || GetHighRefreshRate()) || GetExperimentalSeparateEye()) return;
  if (!(seconds > 0.0f) || seconds > 0.5f) return;  // a pause or a stall, not pacing
  auto& s = gAutoEffect;
  s.elapsed += seconds;
  s.average = s.average == 0.0 ? seconds : s.average * 0.95 + seconds * 0.05;
  if (s.elapsed < 2.0) return;  // let the average settle after the level starts
  if (s.best == 0.0 || s.average < s.best) s.best = s.average;
  int percent = gAutoEffectPercent.load();
#ifdef VIVIFY_GAME_1_45_3
  if (s.average > s.best * 1.45) {
    s.slowFor += seconds;
    s.fastFor = 0.0;
    if (s.slowFor >= 3.0 && percent > 75) {
      percent = std::max(75, percent - 10);
#else
  if (s.average > s.best * 1.35) {
    s.slowFor += seconds;
    s.fastFor = 0.0;
    if (s.slowFor >= 1.5 && percent > 40) {
      percent = std::max(40, percent - 10);
#endif
      gAutoEffectPercent.store(percent);
      s.slowFor = 0.0;
      PaperLogger.info("Vivify Auto Effect Resolution: frames at {:.1f} ms against a best of {:.1f} ms; map "
                       "effects down to {}%", s.average * 1000.0, s.best * 1000.0, percent);
    }
  } else if (s.average < s.best * 1.15) {
    s.fastFor += seconds;
    s.slowFor = 0.0;
    if (s.fastFor >= 6.0 && percent < 100) {
      percent = std::min(100, percent + 10);
      gAutoEffectPercent.store(percent);
      s.fastFor = 0.0;
      PaperLogger.info("Vivify Auto Effect Resolution: frames back to {:.1f} ms; map effects up to {}%",
                       s.average * 1000.0, percent);
    }
  } else {
    s.slowFor = 0.0;
    s.fastFor = 0.0;
  }
}

int GetEffectResolutionPercent() {
  if (kLiteBuild) return 100;
  // This experiment targets original effects, including their full resolution.
  // Keep the saved user controls intact for the ordinary renderer/recovery.
  if (GetExperimentalSeparateEye() && !GetRecoveryModeActive()) return 100;
  int percent = std::clamp(MapInt(kEffectResolutionConfigKey, gEffectResolution), 25, 100);
  if ((MapBool(kAutoEffectResolutionConfigKey, gAutoEffectResolution) || GetHighRefreshRate())) percent = std::min(percent, gAutoEffectPercent.load());
  // Crash recovery mode: half resolution or less (0.15.2).
  return GetRecoveryModeActive() ? std::min(percent, 50) : percent;
}

float GetEffectResolutionScale() {
  return static_cast<float>(GetEffectResolutionPercent()) / 100.0f;
}

std::string GetStandInShaderName() {
  return gStandInShaderName;
}

void EnsureConfigDefaults() {
  auto& config = getConfig();
  auto& doc = config.config;
  EnsureConfigObject();
  bool needsWrite = false;

  needsWrite |= EnsureBoolConfigValue(kMultipassRenderingConfigKey, false, gMultipassRenderingEnabled);
  needsWrite |= EnsureBoolConfigValue(kExperimentalSeparateEyeKey, false, gExperimentalSeparateEye);
  needsWrite |= EnsureBoolConfigValue(kUniformTriangleTessellationKey, false, gUniformTriangleTessellation);

  needsWrite |= EnsureBoolConfigValue(kVivifyDebugLoggingConfigKey, false, gVivifyDebugLogging);
  needsWrite |= EnsureBoolConfigValue(kSendLogsConfigKey, true, gSendLogs);
  needsWrite |= EnsureBoolConfigValue(kEstimatedLookConfigKey, true, gEstimatedLook);
  needsWrite |= EnsureBoolConfigValue(kInstalledPrereleaseConfigKey, false, gInstalledPrereleaseBuild);
  needsWrite |= EnsureBoolConfigValue(kRecordReplaysConfigKey, true, gRecordReplays);
  needsWrite |= EnsureBoolConfigValue(kRecordReplaysWithBeatLeaderConfigKey, false, gRecordReplaysWithBeatLeader);
  needsWrite |= EnsureStringConfigValue(kLogRelayUrlConfigKey, std::string(), gLogRelayUrl);
  needsWrite |= EnsureBoolConfigValue(kDisableBeat0FilmgrainBlitConfigKey, false, gDisableBeat0FilmgrainBlit);
  needsWrite |= EnsureBoolConfigValue(kDisableAllBlitsConfigKey, false, gDisableAllBlits);
  needsWrite |= EnsureBoolConfigValue(kDisableCreateCameraDepthConfigKey, false, gDisableCreateCameraDepth);
  needsWrite |= EnsureBoolConfigValue(kDisableCustomNoteVisualsConfigKey, false, gDisableCustomNoteVisuals);
  needsWrite |= EnsureBoolConfigValue(kDisableVisualsInMultiplayerConfigKey, true, gDisableVisualsInMultiplayer);
  needsWrite |= EnsureBoolConfigValue(kDisableVRCenterAdjustConfigKey, false, gDisableVRCenterAdjust);
  needsWrite |= EnsureBoolConfigValue(kConvertPcBundlesOnDeviceConfigKey, true, gConvertPcBundlesOnDevice);
  needsWrite |= EnsureBoolConfigValue(kStandInShadingConfigKey, true, gStandInShading);
  needsWrite |= EnsureBoolConfigValue(kSceneDepthConfigKey, true, gSceneDepth);
  needsWrite |= EnsureBoolConfigValue(kSubmitScoresConfigKey, true, gSubmitScores);
  needsWrite |= EnsureBoolConfigValue(kTranslateShadersConfigKey, true, gTranslateShaders);
  needsWrite |= EnsureBoolConfigValue(kAudioLinkConfigKey, true, gAudioLink);
  needsWrite |= EnsureBoolConfigValue(kMapRealtimeShadowsConfigKey, false, gMapRealtimeShadows);
  needsWrite |= EnsureBoolConfigValue(kMapReflectionProbesConfigKey, true, gMapReflectionProbes);
  needsWrite |= EnsureBoolConfigValue(kMapSabersConfigKey, true, gMapSabers);
  needsWrite |= EnsureBoolConfigValue(kSaberLightsConfigKey, false, gSaberLights);
  needsWrite |= EnsureBoolConfigValue(kTurnOffSaberModsConfigKey, true, gTurnOffSaberMods);
  needsWrite |= EnsureBoolConfigValue(kAutoOffCustomModelsConfigKey, gTurnOffSaberMods, gAutoOffCustomModels);
  needsWrite |= EnsureBoolConfigValue(kAutoOffReeSabersConfigKey, gTurnOffSaberMods, gAutoOffReeSabers);
  needsWrite |= EnsureBoolConfigValue(kBundleIntegrityConfigKey, true, gBundleIntegrity);
  needsWrite |= EnsureBoolConfigValue(kReplaceReplayConfigKey, false, gReplaceReplay);
  Vivify::BundleIntegrity::SetEnabled(gBundleIntegrity);
  needsWrite |= EnsureBoolConfigValue(kReeSabersTricksConfigKey, true, gReeSabersTricks);
  needsWrite |= EnsureBoolConfigValue(kEpilepsyWarningConfigKey, true, gShowEpilepsyWarning);
  needsWrite |= EnsureBoolConfigValue(kForceNativeRunwayConfigKey, false, gForceNativeRunway);
  needsWrite |= EnsureBoolConfigValue(kHighRefreshRateConfigKey, false, gHighRefreshRate);
  needsWrite |= EnsureBoolConfigValue(kFlatScreenGuardConfigKey, true, gFlatScreenGuard);
  needsWrite |= EnsureBoolConfigValue(kFullReflectionProbesConfigKey, false, gFullReflectionProbes);
  needsWrite |= EnsureBoolConfigValue(kSingleViewMapCamerasConfigKey, true, gSingleViewMapCameras);
  needsWrite |= EnsureBoolConfigValue(kAutoEffectResolutionConfigKey, true, gAutoEffectResolution);
  needsWrite |= EnsureBoolConfigValue(kSeparateEyeFollowsEffectResolutionConfigKey, false,
                                      gSeparateEyeFollowsEffectResolution);
  needsWrite |= EnsureBoolConfigValue(kSeparateEyeKeepSceneDepthConfigKey, false, gSeparateEyeKeepSceneDepth);
  needsWrite |= EnsureBoolConfigValue(kAutoTessellationMapsConfigKey, true, gAutoTessellationMaps);
  needsWrite |= EnsureBoolConfigValue(kCrashRecoveryConfigKey, true, gCrashRecovery);
  needsWrite |= EnsureBoolConfigValue(kForceBloomConfigKey, false, gForceBloom);
  needsWrite |= EnsureBoolConfigValue(kReplayRenderModeConfigKey, true, gReplayRenderMode);
  needsWrite |= EnsureBoolConfigValue(kBlitFixConfigKey, false, gBlitFix);
  needsWrite |= EnsureBoolConfigValue(kPrepareShadersConfigKey, false, gPrepareShaders);
  needsWrite |= EnsureBoolConfigValue(kGeometryEffectsConfigKey, false, gGeometryEffects);
  needsWrite |= EnsureBoolConfigValue(kGeometryBothEyesConfigKey, true, gGeometryBothEyes);
  {
    // Default migration (docs/GEOMETRY_CPU_PATCH_V4.md): a version the player
    // chose stays; one the watchdog chose stays on V3; anything else follows
    // the build default.
    auto const& doc = config.config;
    std::optional<int> storedVersion;
    std::optional<std::string> storedSource;
    if (auto it = doc.FindMember(kGeometryPatchVersionConfigKey.data()); it != doc.MemberEnd() && it->value.IsInt())
      storedVersion = it->value.GetInt();
    if (auto it = doc.FindMember(kGeometryPatchVersionSourceConfigKey.data());
        it != doc.MemberEnd() && it->value.IsString())
      storedSource = std::string(it->value.GetString(), it->value.GetStringLength());
    auto const resolved =
        Vivify::GeometryRouting::ResolvePatchVersion(storedVersion, storedSource, kGeometryPatchBuildDefault);
    gGeometryPatchVersion = resolved.version;
    gGeometryPatchVersionSource = resolved.source;
    if (resolved.rewrite) {
      auto& allocator = config.config.GetAllocator();
      auto setMember = [&](std::string_view key, rapidjson::Value value) {
        auto it = config.config.FindMember(key.data());
        if (it == config.config.MemberEnd()) config.config.AddMember(rapidjson::Value(key.data(), allocator), value, allocator);
        else it->value = value;
      };
      setMember(kGeometryPatchVersionConfigKey, rapidjson::Value(resolved.version));
      setMember(kGeometryPatchVersionSourceConfigKey,
                rapidjson::Value(resolved.source.c_str(), static_cast<rapidjson::SizeType>(resolved.source.size()),
                                 allocator));
      needsWrite = true;
    }
  }
  needsWrite |= EnsureBoolConfigValue(kGeometryEyeCopyConfigKey, true, gGeometryEyeCopy);
  needsWrite |= EnsureBoolConfigValue(kPcShadersForEmptyConfigKey, true, gPcShadersForEmpty);
  needsWrite |= EnsureStringConfigValue(kStandInShaderNameConfigKey, std::string(),
                                        gStandInShaderName);
  needsWrite |= EnsureIntConfigValue(kEffectResolutionConfigKey, 100, 25, 100, gEffectResolution);
  needsWrite |= EnsureBoolConfigValue(kOffscreenCullingConfigKey, false, gOffscreenCulling);
  needsWrite |= EnsureBoolConfigValue(kPoolReplacementsConfigKey, true, gPoolReplacements);
  needsWrite |= EnsureBoolConfigValue(kWindowsBundleAllMapsConfigKey, false, gWindowsBundleAllMaps);
  needsWrite |= EnsureBoolConfigValue(kCrashGuardConfigKey, true, gCrashGuard);
  needsWrite |= EnsureBoolConfigValue(kPcBundleForMissingShadersConfigKey, false, gPcBundleForMissingShaders);
  needsWrite |= EnsureIntConfigValue(kFarCullingConfigKey, 0, 0, 1000, gFarCullingDistance);
  needsWrite |= EnsureIntConfigValue(kNoteDrawDistanceConfigKey, 0, 0, 200, gNoteDrawDistance);
  needsWrite |= EnsureIntConfigValue(kFoveationConfigKey, 0, 0, 4, gFoveationLevel);
  needsWrite |= EnsureIntConfigValue(kFieldOfViewConfigKey, 100, 100, 150, gFieldOfView);
  if (needsWrite) {
    config.Write();
  }
}

MOD_EXTERN_FUNC void setup(CModInfo *info) noexcept {
  *info = modInfo.to_c();
#ifndef VIVIFY_GAME_1_45_3
  // The 1.40.8 custom-types debug liveness hook reads filterClass at +0x10
  // (Unity 2019 layout); this game's matching native traversal uses +0x8.
  // Its supported process-only bypass skips those debug checks and calls
  // original Unity traversal. Registration and garbage collection stay active.
  // Set before late_load/AutoRegister; never alter another mod or device file.
  bool const livenessBypass = ::setenv("CT_DISABLE_LIVENESS_CHECKS", "1", 0) == 0;
#endif
  try {
    InstallVivifyFileLogSink();
#ifndef VIVIFY_GAME_1_45_3
    if (livenessBypass)
      PaperLogger.info("Vivify startup compatibility: custom-types legacy liveness debug checks bypassed for 1.40.8; original Unity traversal remains active");
    else
      PaperLogger.warn("Vivify startup compatibility: could not set the process-only liveness debug bypass");
#endif
  } catch (...) {
  }
  // What the previous run left behind: a Vivify map that crashed, or froze and
  // was backed out of, goes on the crash recovery list (0.15.2).
  try {
    Vivify::Recovery::SetDirectory(std::string(kVivifyLogDir));
    std::string const recovery = Vivify::Recovery::ProcessPreviousRun(static_cast<int64_t>(std::time(nullptr)));
    if (!recovery.empty()) PaperLogger.warn("{}", recovery);
  } catch (...) {
  }
  // A native crash in the previous run (0.15.15): its report goes into this
  // run's log, and the recorder is set up for this one.
  try {
    Vivify::CrashReport::Install(std::string(kVivifyLogDir), std::string(VERSION));
    std::string const crash = Vivify::CrashReport::TakePendingReport();
    if (!crash.empty()) {
      PaperLogger.warn("Vivify: the game crashed last time; the report (also in VivifyCrash.txt) follows");
      std::istringstream lines(crash);
      std::string line;
      while (std::getline(lines, line)) PaperLogger.warn("Vivify crash report: {}", line);
    }
  } catch (...) {
  }
  // A config file another tool or a crash left unreadable must not take the
  // game down at launch (setup is noexcept): Vivify starts from its defaults.
  try {
    getConfig().Load();
  } catch (std::exception const& ex) {
    PaperLogger.warn("Vivify: config could not be read ({}); using defaults", ex.what());
    getConfig().config.SetObject();
  } catch (...) {
    getConfig().config.SetObject();
  }
  try {
    EnsureConfigDefaults();
  } catch (std::exception const& ex) {
    PaperLogger.warn("Vivify: config defaults could not be written ({})", ex.what());
  } catch (...) {
  }
  // Note: gMultipassRenderingEnabled / gVivifyDebugLogging are intentionally NOT
  // reset here. EnsureConfigDefaults() above already loaded the saved values (or
  // wrote the defaults on first run); hardcoding them back to a fixed value here
  // would silently discard the player's saved settings-menu choice on every launch.
  PaperLogger.info("Vivify file logging active -> {}", kVivifyLogPath);
}
namespace {
// Every other mod the loader started, in one line of the session log: the
// first thing to know when Vivify misbehaves alongside something else (a
// freeze in 0.14.22 turned out to be Adaptive Audio Latency and Custom
// Models, found by turning mods off one at a time).
void LogLoadedMods() {
  CModResults results = modloader_get_loaded();
  std::string list;
  for (size_t i = 0; i < results.size; i++) {
    auto const& info = results.array[i].info;
    if (info.id == nullptr) continue;
    if (!list.empty()) list += ", ";
    list += info.id;
    if (info.version != nullptr) list += std::string(" ") + info.version;
  }
  PaperLogger.info("Vivify: loaded mods ({}): {}", results.size, list.empty() ? "none reported" : list);
  modloader_free_results(&results);
}
}

MOD_EXTERN_FUNC void late_load() noexcept {
  // noexcept: anything escaping from here terminates the game at launch. A
  // failure in Vivify's own start-up costs Vivify, not the game and every
  // other mod with it.
  try {
    il2cpp_functions::Init();
    custom_types::Register::AutoRegister();
    RegisterModSettings();
    Vivify::LateLoad();
    // After LateLoad, so Vivify's level-selected handler runs before the tab's.
    RegisterLevelSetupTab();
    // Full build only; whether a level is recorded is decided at its start.
    if constexpr (!kLiteBuild) Vivify::ReplayRecorder::InstallHooks();
  } catch (std::exception const& ex) {
    PaperLogger.error("Vivify late_load failed ({}); Vivify is not active this session", ex.what());
  } catch (...) {
    PaperLogger.error("Vivify late_load failed with a non-std exception; Vivify is not active this session");
  }
  try {
    LogLoadedMods();
  } catch (...) {
  }
  // Only one Replay mod loads (0.16.12).
  try {
    Vivify::Updater::KeepReplayChoice(gReplaceReplay);
  } catch (...) {
  }
  // Send Logs (0.15.20): with Debug Logging on too, what was logged since the
  // last upload goes to the log relay, in the background.
  try {
    std::string const relay = gLogRelayUrl.empty() ? std::string(VIVIFY_LOG_RELAY_URL) : gLogRelayUrl;
    Vivify::LogUpload::StartIfEnabled(std::string(kVivifyLogDir), relay, std::string(VERSION), kLiteBuild);
    // BSML places this alongside other mod actions on the main menu's left rail,
    // not inside Mod Settings.
    BSML::Register::RegisterMenuButton("Send Logs", "Manually upload Vivify logs (up to 8 MB)",
                                       [] { Vivify::LogUpload::UploadManual(); });
  } catch (...) {
  }
}
