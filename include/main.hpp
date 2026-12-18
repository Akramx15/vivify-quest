#pragma once

#include <string>
#include <string_view>

// The lite build (CMake: VIVIFY_LITE=1, see .github/workflows/build.yml) keeps
// the feature set of 0.14.7: every setting and behaviour added after it is
// switched off and hidden. The full build keeps all of them.
#ifdef VIVIFY_LITE
inline constexpr bool kLiteBuild = true;
#else
inline constexpr bool kLiteBuild = false;
#endif
// paper2_scotland2 4.7.0's shared/backtrace.hpp calls std::ifstream but includes
// only <sstream>, and beatsaber-hook pulls that header in from
// config-utils.hpp -> utils-functions.h. libc++ used to leak <fstream> through
// <sstream>; under NDK 27 it no longer does, so the template is incomplete at
// the point of use and every translation unit that reaches beatsaber-hook fails
// to compile. Including it here, ahead of that chain, fixes all of them without
// editing a vendored header that restore-deps.py regenerates.
#include <fstream>
#include "scotland2/shared/modloader.h"
#include "VivifyCompat.hpp"
#include "paper2_scotland2/shared/logger.hpp"
#include "_config.hpp"
Configuration &getConfig();
bool GetMultipassRenderingEnabled();
bool GetExperimentalSeparateEye();
// Enables the separate-eye geometry fallback automatically for the selected
// map when its Android bundle contains geometry programs and a PC donor exists.
bool NoteMapNeedsGeometrySeparateEye(std::string const& levelPath);
// The selected map's shaders read a named screen grab (bundle scan).
void NoteMapGrabsScreen(std::string const& levelPath);
bool SelectedMapGrabsScreen();
bool GetUniformTriangleTessellation();
// The selected map's shaders tessellate (found by the bundle scan). Returns
// true when that newly turns the Separate-Eye Renderer and Triangle
// Tessellation on for it, so the map should be selected again.
bool NoteMapNeedsTessellation(std::string const& levelPath, std::string const& shaders);
bool SelectedMapNeedsTessellation();
bool GetVivifyDebugLogging();
// Send Logs (0.15.20); only acts with Debug Logging on too.
bool GetSendLogs();
bool GetDisableBeat0FilmgrainBlit();
bool GetDisableAllBlits();
bool GetDisableCreateCameraDepth();
bool GetDisableCustomNoteVisuals();
bool GetMapSabers();
int GetFieldOfViewPercent();
bool GetGeometryRightEyeCopy();
int GetVivifyFoveationLevel();
bool GetGeometryEffectsBothEyes();
// Which CPU Geometry Shader Patch runs: 3 (default, compatibility) or 4.
int GetGeometryPatchVersion();
// Saves the patch version and who chose it (GeometryRouting::kVersionSource*).
void SetGeometryPatchVersion(int version, std::string_view source);
bool GetSaberLightsOnMapObjects();
// Either per-mod auto-off below is on (0.16.12).
bool GetTurnOffSaberModsForMapSabers();
bool GetAutoOffCustomModelsForMapSabers();
bool GetAutoOffReeSabersForMapSabers();
// "Replace Replay With Replay4Vivify" (0.16.12).
bool GetReplaceReplayWithReplay4Vivify();
bool GetReeSabersTricksOnMapSabers();
// "TFVVRH 1 (Meta Quest 2)" etc.: Vivify's display label for the headset (0.17.1).
std::string DeviceLabel();
// Accessibility (0.17.0).
bool GetShowEpilepsyWarning();
bool GetForceNativeRunway();
bool GetHighRefreshRate();
int GetMapEpilepsyChoice(std::string const& levelPath);
void SetMapEpilepsyChoice(std::string const& levelPath, int choice);
bool GetFlatScreenGuard();
bool GetDisableVisualsInMultiplayer();
bool GetDisableVRCenterAdjust();
bool GetConvertPcBundlesOnDevice();
bool GetStandInShading();
// Whether the main camera renders _CameraDepthTexture while a Vivify map plays.
bool GetSceneDepthTexture();
bool GetTranslateShadersOnConversion();
// Whether the built-in AudioLink port (VivifyAudioLink) runs and publishes
// _AudioTexture.
bool GetAudioLinkEnabled();
// Whether SetRenderingSettings may turn on realtime shadows (off: the
// shadow* quality settings in it are ignored).
bool GetMapRealtimeShadows();
// The game's own mirrors during a Vivify map; a per-map setting (0.15.18).
bool GetGameMirrors();
// Whether the game's mirrors are drawn the way Vivify's mirror test measured
// (on) or exactly as the game draws them (off); per map (0.17.0).
bool GetMeasuredMirrorLayout();
// Per-map settings (0.15.18): the settings above read the selected map's
// own value first. Called when a map is selected.
void SelectSettingsMap(std::string const& levelPath);
bool GetMapReflectionProbes();
bool GetFullReflectionProbes();
bool GetSingleViewMapCameras();
// Auto Effect Resolution (0.15.3): fed every gameplay frame's duration, reset
// when a level starts.
void ReportGameplayFrame(float seconds);
// Every unpaused gameplay frame, effect or not: the Separate-Eye Renderer's
// automatic eye-image size (0.15.38).
void ReportSeparateEyeFrame(float seconds);
void ResetAutoEffectResolution();
// Crash recovery (0.15.2): the setting, and whether the level now playing is
// in recovery mode (caps the effect resolution at 50%).
bool GetCrashRecovery();
bool GetRecoveryModeActive();
void SetRecoveryModeActive(bool active);
// Flushes the Vivify logs after every line until `seconds` from now, so a
// native crash in that window leaves its last step in the files (0.15.1).
void FlushVivifyLogsEveryLineFor(int seconds);
// Replay render mode (0.14.9): converted maps get single-screen programs only,
// for replay and recording renderers. The headset draws none of them.
bool GetReplayRenderMode();
// The Replay mod is playing back a replay (watching or rendering), and
// rendering one to video (0.15.19).
bool GetReplayPlaying();
bool GetReplayRendering();
// Vivify's replay recorder (0.15.22, full build only).
bool GetRecordReplays();
bool GetEstimatedLook();
// A loaded mod's handle by id, ignoring case; nullptr when not loaded.
void* LoadedModHandle(std::string_view id);
// Logs, once, which of Noodle Extensions, CustomJSONData and Tracks is not loaded.
void WarnMissingMapMods();
bool GetRecordReplaysWithBeatLeader();
// Flushes the session and global logs to disk now.
void FlushVivifyLogs();
bool GetReplayRenderModeSetting();
bool GetReplayModInstalled();
// "Use Windows Bundle For This Map", by song folder.
bool GetWindowsBundleForMap(std::string const& levelPath);
bool GetWindowsBundleSetForMap(std::string const& levelPath);
void SetWindowsBundleForMap(std::string const& levelPath, bool enabled);
// Experimental blit companion (0.14.10, opt-in from 0.14.11).
bool GetBlitScreenTextureFix();
// Compile converted maps' shaders in the menu before play (0.14.15).
bool GetPrepareShadersBeforePlaying();
// Draw geometry-shader effects without their geometry stage (opt-in, 0.14.17).
bool GetDrawGeometryShaderEffects();
void DisableGeometryShaderSettingsForWatchdog();
// Conservative chart proof, shared by every main/helper/donor conversion.
namespace Vivify { bool MapAllowsImmutableMaterialFeatures(std::string const& sourceBundlePath); }
// Whether a shader a map's Quest bundle shipped empty is replaced by the PC
// build of it, converted (VivifyAssets.cpp).
bool GetUsePcShadersForEmptyShaders();
// Fraction (0.25-1) of the eye resolution that map post-process effects render
// at (0.14.20); 1 renders them at full resolution, as before.
float GetEffectResolutionScale();
// The Separate-Eye Renderer's eye images, as a percentage of the eye
// resolution: automatic, or the Effect Resolution % (0.15.38).
int GetSeparateEyeResolutionPercent();
// Separate-Eye Renderer: keep the main camera's scene draw for depth (0.15.45).
bool GetSeparateEyeKeepSceneDepth();
int GetEffectResolutionPercent();
// Culling (0.14.23): offscreen animators in a map's prefabs skip their update;
// the main camera draws nothing beyond GetFarCullingDistance() metres (0: off).
bool GetOffscreenCulling();
// Crash guard (0.14.24): whether interrupted loads of a converted bundle count
// toward its untranslated fallback.
bool GetCrashGuard();
// Whether a Quest bundle missing shaders is replaced by its converted PC build.
bool GetUsePcBundleForMissingShaders();
int GetFarCullingDistance();
// Note Draw Distance (0.15.45): a map's note models farther than this many
// metres from the player are not drawn; 0 is off.
int GetNoteDrawDistance();
// Game Bloom (0.15.45): force the game's bloom on during a Vivify map (per map).
bool GetForceBloom();
// Empty when the stand-in shader should be chosen automatically.
std::string GetStandInShaderName();
// Whether a map carrying the Vivify requirement still submits its score.
// Submission gates replay recording, so turning it off leaves no replay behind.
bool GetSubmitScoresOnVivifyMaps();
void EnsureConfigDefaults();
constexpr auto PaperLogger = Paper::ConstLoggerContext("Vivify");

#define VIVIFY_DEBUG(...)                                          \
  do {                                                             \
    if (GetVivifyDebugLogging()) PaperLogger.info(__VA_ARGS__);    \
  } while (false)
