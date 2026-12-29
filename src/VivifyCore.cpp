#include "VivifyPrepProgress.hpp"
#include "VivifyAccessibility.hpp"
#include "VivifyTextureCameraBudget.hpp"
#include "VivifyRuntimeInternal.hpp"
#include "VivifySeparateEye.hpp"
#include "VivifyThermal.hpp"
#include "VivifyRecovery.hpp"
#include "VivifyLoweredGeometry.hpp"
#include "VivifyLogUpload.hpp"
#include "GlobalNamespace/StandardLevelDetailView.hpp"
#include "HMUI/HoverHint.hpp"
#include "UnityEngine/UI/Button.hpp"
#include "UnityEngine/Transform.hpp"
#include <ctime>
#include <chrono>
#include <algorithm>
#include "VivifyComponents.hpp"
#include "UnityEngine/ParticleSystem.hpp"
#include "GlobalNamespace/PlayerDataModel.hpp"
#include "GlobalNamespace/PlayerData.hpp"
#include "GlobalNamespace/PlayerSpecificSettings.hpp"
#include "GlobalNamespace/MultiplayerController.hpp"

namespace Vivify {

void ReleaseUrpProbeCubeTextures();

namespace {
// Camera names in _secondaryCameras that were enabled before pause opened.
// Cleared on unpause, isolation clear, and ResetRuntime().
std::unordered_set<std::string> gPausedEnabledSecondaryCameras;
}  // namespace

Runtime& Runtime::Instance() {
  static Runtime runtime;
  return runtime;
}

bool Runtime::IsAlive(UnityEngine::Object* object) const {
  return IsManagedAlive(object);
}

// Return true if a well-known multiplayer mod is loaded (MultiplayerCore).
// Kept only for diagnostics -- see IsInMultiplayerGameplay() for why this must
// NOT be used to decide whether to draw Vivify's visuals.
bool Runtime::IsMultiplayerModLoaded() const {
  CModInfo info{"MultiplayerCore", nullptr, 0};
  auto res = modloader_get_mod(&info, MatchType_IdOnly);
  return res.handle != nullptr;
}

// True only while an actual multiplayer game is running.
//
// The rbatteries1-design/Lars27110 base gated the "Disable Vivify Visuals In
// Multiplayer" setting on IsMultiplayerModLoaded(), i.e. on whether the
// MultiplayerCore *mod is installed*, not on whether the player is actually in
// a multiplayer lobby. Since that setting defaults to on and MultiplayerCore is
// installed on most Quest setups, the old check disabled custom sabers (and
// custom debris) in solo play for basically everyone -- notes still worked,
// because ReplaceNoteVisuals never consulted this. That's the "custom sabers
// don't work" bug.
//
// MultiplayerController only exists in the multiplayer gameplay scene, in both
// vanilla and MultiplayerCore-modded lobbies, so its presence is the actual
// signal. The lookup is cached for the lifetime of a beatmap (ResetRuntime
// clears it) so this stays off the per-note/per-frame path.
bool Runtime::IsInMultiplayerGameplay() {
  if (!_inMultiplayerGameplayCached) {
    _inMultiplayerGameplayCached = true;
    auto* controller = UnityEngine::Object::FindObjectOfType<GlobalNamespace::MultiplayerController*>();
    _inMultiplayerGameplay = IsManagedAlive(controller);
    VIVIFY_DEBUG("Vivify multiplayer check: inMultiplayerGameplay={} multiplayerModLoaded={}",
                 BoolText(_inMultiplayerGameplay), BoolText(IsMultiplayerModLoaded()));
  }
  return _inMultiplayerGameplay;
}

bool Runtime::ShouldDisableVisualsForMultiplayer() {
  return GetDisableVisualsInMultiplayer() && IsInMultiplayerGameplay();
}

namespace {
// The Replay mod's "watch replay" button (ReplayButtonCanvas, beside the level's
// Practice button). Replay makes it clickable only if Play or Practice is,
// and checks that a single frame after a map is selected: while Vivify was
// still checking, converting or preparing the map's shaders, Play was off at
// that moment, so the button stayed greyed out and a Vivify map's replays
// could not be watched or rendered from it. The same rule is applied again
// once nothing blocks Play. A button Replay disabled itself on purpose (with
// its "recording" hover hint) is left alone.
void RefreshReplayModButton() {
  if (!GetReplayModInstalled()) return;
  auto* levelView = UnityEngine::Object::FindObjectOfType<GlobalNamespace::StandardLevelDetailView*>(true);
  if (!IsManagedAlive(levelView)) return;
  auto action = levelView->get_actionButton();
  auto practice = levelView->get_practiceButton();
  bool const playable = (IsManagedAlive(action.unsafePtr()) && action->get_interactable()) ||
                        (IsManagedAlive(practice.unsafePtr()) && practice->get_interactable());
  if (!playable || !IsManagedAlive(practice.unsafePtr())) return;
  auto parent = practice->get_transform()->get_parent();
  if (!IsManagedAlive(parent.unsafePtr())) return;
  auto canvas = parent->Find(StringW("ReplayButtonCanvas"));
  if (!IsManagedAlive(canvas.unsafePtr())) return;
  auto* button = canvas->GetComponentInChildren<UnityEngine::UI::Button*>(true);
  if (!IsManagedAlive(button) || button->get_interactable()) return;
  if (auto* hint = button->GetComponent<HMUI::HoverHint*>(); IsManagedAlive(hint)) {
    auto text = hint->get_text();
    if (text && !ToStdString(text).empty()) return;
  }
  button->set_interactable(true);
  PaperLogger.info("Vivify: the Replay mod's button is clickable again now that the map is ready");
}
}  // namespace

void Runtime::LateLoad() {
  auto cjdModInfo = CustomJSONData::modInfo.to_c();
  auto tracksModInfo = CModInfo{.id = "Tracks"};
  modloader_require_mod(&cjdModInfo, CMatchType::MatchType_IdOnly);
  modloader_require_mod(&tracksModInfo, CMatchType::MatchType_IdOnly);
  EnsureBehaviour();
  SongCore::API::Capabilities::RegisterCapability(kCapability);
  // What BSAudioLink registers, so maps that require AudioLink are playable.
  if (GetAudioLinkEnabled()) SongCore::API::Capabilities::RegisterCapability("AudioLink");
  CustomJSONData::CustomEventCallbacks::AddCustomEventCallback(&Runtime::OnCustomEventStatic);
  SongCore::API::LevelSelect::GetLevelWasSelectedEvent() += [](SongCore::API::LevelSelect::LevelWasSelectedEventArgs const& event) {
    Runtime::Instance().HandleLevelSelected(event);
  };

  // A greyed-out play button says nothing about which mod greyed it out, and
  // SongCore aggregates the decision across every installed mod -- so a map
  // blocked by an unrelated requirement looks exactly like one Vivify blocked.
  // Log the full picture whenever it changes; this is usually the fastest way
  // to tell "Vivify has not loaded assets yet" apart from "some other mod is
  // holding this level".
  SongCore::API::PlayButton::GetPlayButtonDisablingModsChangedEvent() +=
      [](std::span<SongCore::API::PlayButton::PlayButtonDisablingModInfo const> disablingMods) {
        if (disablingMods.empty()) {
          PaperLogger.info("Vivify: play button is enabled (no mod is blocking it)");
          // The Replay mod's button follows Play only once, a frame after the
          // map is selected, when Vivify is usually still preparing it, and
          // then stays greyed out (0.15.19). Checked again now.
          BSML::MainThreadScheduler::ScheduleNextFrame([]() { RefreshReplayModButton(); });
          return;
        }
        std::string blockers;
        for (auto const& info : disablingMods) {
          if (!blockers.empty()) blockers += ", ";
          blockers += info.modID;
          if (!info.reason.empty()) blockers += " (\"" + info.reason + "\")";
        }
        PaperLogger.info("Vivify: play button blocked by {}", blockers);
      };
}

void Runtime::EnsureBehaviour() {
  if (_behaviour != nullptr) {
    return;
  }
  auto* gameObject = UnityEngine::GameObject::New_ctor(u"VivifyRuntime");
  UnityEngine::Object::DontDestroyOnLoad(gameObject);
  _behaviour = gameObject->AddComponent<RuntimeBehaviour*>();
  RefreshCameraComponents(false);
}

void Runtime::OnBehaviourDestroyed(RuntimeBehaviour* behaviour) {
  if (_behaviour == behaviour) _behaviour = nullptr;
}

#ifdef VIVIFY_GAME_1_45_3
// Tracks for 1.45.3 lends its BpmController only for the length of a beatmap
// callback, so durations in beats are resolved while one runs.
static thread_local GlobalNamespace::BeatmapCallbacksController* gCallbackController = nullptr;
#endif

void Runtime::OnCustomEventStatic(GlobalNamespace::BeatmapCallbacksController* callbackController,
                                  CustomJSONData::CustomEventData* customEventData) {
#ifdef VIVIFY_GAME_1_45_3
  struct Scope {
    GlobalNamespace::BeatmapCallbacksController* previous = gCallbackController;
    explicit Scope(GlobalNamespace::BeatmapCallbacksController* now) { gCallbackController = now; }
    ~Scope() { gCallbackController = previous; }
  } const scope(callbackController);
#endif
  Runtime::Instance().HandleCustomEvent(callbackController, customEventData);
}

void Runtime::Update() {
  // Once the watchdog has stood down, the only per-frame work left is the one
  // check that can bring us back: a new beatmap clears the flag in ResetRuntime.
  if (_selfDisabledThisLevel) return;

  // Budget for one frame of Vivify work. Beat Saber renders at 72-90Hz, so a
  // frame is 11-14ms in total; anything from this mod taking longer than
  // kSlowFrameMs is already visible as a stutter, and a sustained run of them
  // is what a player experiences as a freeze.
  constexpr double kSlowFrameMs = 50.0;
  constexpr int kSlowFrameStreakLimit = 30;
  auto const frameStart = std::chrono::steady_clock::now();

  try {
    // Runs in the menu too, so a stalled download is not left pending.
    CheckDownloadTimeout();
    PrepProgress::Tick();
    UpdateSyncedObjects();
    if (_audioTimeSyncController != nullptr && !UnityEngine::Object::op_Implicit_bool(_audioTimeSyncController)) {
      ResetRuntime("level ended (quit or finished)");

      _activeSabers.clear();
      return;
    }
    if (_currentBeatmapData == nullptr) {
      RefreshCameraComponents(false);
      _lastGameplayFrame = {};
      return;
    }
    LoweredGeometry::UpdateLowFpsWatchdog(UnityEngine::Time::get_unscaledDeltaTime(), _pauseMenuActive,
                                           _currentBeatmapData != nullptr, CurrentSongTime());
    // Map texture cameras over the budget sit this frame out (0.17.0).
    TextureCameraBudget::Tick();
    Accessibility::LevelFrame();
    // Whether BeatLeader (and ScoreSaber) can upload this play, and if not,
    // which mod turned submission off (0.17.1). BeatLeader's Quest mod uploads
    // unless a mod registers a MetaCore disabler, and its server takes Quest
    // replays of Vivify maps as it takes PC ones; a player could not see what
    // stopped theirs. Half a second in, once other mods have set theirs.
    if (!_scoreSubmissionChecked && _selectedMapHasVivifyRequirement && CurrentSongTime() > 0.5f) {
      _scoreSubmissionChecked = true;
      std::string blockers;
      for (auto const& mod : MetaCore::Game::GetScoreSubmissionDisablers()) {
        if (!blockers.empty()) blockers += ", ";
        blockers += mod;
      }
      if (blockers.empty())
        PaperLogger.info("Vivify score submission: on for this play; no mod disables it, so BeatLeader uploads it");
      else
        PaperLogger.warn("Vivify score submission: off for this play, disabled by {}; BeatLeader will not upload "
                         "it", blockers);
    }
    // Only while a screen effect is on: lowering effect resolution cannot
    // help a slow scene that has none (Heartbeat stepped down to 40% with no
    // effect running, 0.15.9).
    if (!_pauseMenuActive && !(_preEffects.empty() && _postEffects.empty())) {
      ReportGameplayFrame(UnityEngine::Time::get_unscaledDeltaTime());
    }
    if (!_pauseMenuActive) ReportSeparateEyeFrame(UnityEngine::Time::get_unscaledDeltaTime());
    if (!_pauseMenuActive) Thermal::Sample();
    // Crash recovery's sign of life, every 5 s of play (0.15.2).
    if (frameStart - _lastRecoveryHeartbeat > std::chrono::seconds(5)) {
      _lastRecoveryHeartbeat = frameStart;
      Recovery::Heartbeat(CurrentSongTime(), static_cast<int64_t>(std::time(nullptr)));
    }
    // A frame that took far longer than the game's own pacing is a stall
    // somewhere outside this function -- on a converted map's first frames,
    // the GPU driver compiling its translated shaders. Logged with where in
    // the song it happened, since nothing else marks it in the log.
    if (_lastGameplayFrame != std::chrono::steady_clock::time_point{} && _stallsLogged < 10) {
      double const gap = std::chrono::duration<double>(frameStart - _lastGameplayFrame).count();
      if (gap >= 0.5 && !_pauseMenuActive) {
        _stallsLogged++;
        PaperLogger.warn("Vivify frame stall: the game did not draw for {:.1f}s (songTime {:.2f}, bundle '{}')",
                         gap, CurrentSongTime(), _preloadedBundlePath);
      }
    }
    // Stalls after the first seconds while geometry-shader effects were drawn
    // once per eye: Aether's ending went from 0.8 s to 3.3 s a frame and
    // Android killed the game (0.15.47). Those effects are turned off for the
    // rest of the map instead. One stall alone no longer does it (0.17.1): a
    // program compiled the first time it is drawn mid-song holds one frame,
    // and that turned Aether's geometry effects off for its whole second half.
    // A second stall within five seconds of the first is the pattern above.
    static std::chrono::steady_clock::time_point lastStall{};
    bool const stalledNow = _lastGameplayFrame != std::chrono::steady_clock::time_point{} && !_pauseMenuActive &&
                            CurrentSongTime() > 10.0f &&
                            std::chrono::duration<double>(frameStart - _lastGameplayFrame).count() >= 0.5;
    bool const stalledAgain = stalledNow && lastStall != std::chrono::steady_clock::time_point{} &&
                              frameStart - lastStall <= std::chrono::seconds(5);
    if (stalledNow) lastStall = frameStart;
    if (stalledAgain) {
      for (auto const& shader : SeparateEye::SuspendStalledGeometryEffects()) {
        PaperLogger.warn("Vivify: the game stalled while geometry-shader effect '{}' was drawn for each eye; it is "
                         "turned off for the rest of this map so the game keeps running",
                         shader);
      }
    }
    _lastGameplayFrame = frameStart;
    // Ten seconds into the song the converted bundle has loaded and drawn;
    // whatever happens after that is not what the crash guard is for.
    if (!_loadGuardPath.empty() && CurrentSongTime() > 10.0f) DisarmLoadGuard();
    RunScheduledVisualChecks();
    UpdateMaterialAnimations();
    UpdateGlobalAnimations();
    UpdateAnimatorAnimations();
    UpdatePrefabAnimationSpeed();
    UpdateBlitEffects();
    UpdateRenderSettingAnimations();
    RefreshCameraComponents(true);
    DetectSongRestart();
    UpdateSaberReplacementColors();
    RefreshSlowProbes();
    HideForeignSaberLights();
    HideGameMirrors();
    UpdateNoteDrawDistance();
    ApplyForcedBloom();
    SyncReplacementTintColors();
  } catch (std::exception const& ex) {
    LogThrottledUpdateError(ex.what());
  } catch (...) {
    LogThrottledUpdateError("non-std exception");
  }

  double const frameMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - frameStart).count();
  _worstFrameMs = std::max(_worstFrameMs, frameMs);
  if (frameMs > kSlowFrameMs) {
    _slowFrameStreak++;
    if (_slowFrameStreak == 1) {
      PaperLogger.warn("Vivify frame took {:.1f}ms, over the {:.0f}ms budget", frameMs, kSlowFrameMs);
    }
    if (_slowFrameStreak >= kSlowFrameStreakLimit) {
      _selfDisabledThisLevel = true;
      PaperLogger.error(
          "Vivify has stood down for this level: {} consecutive frames over {:.0f}ms (worst {:.1f}ms). "
          "The map loses its Vivify visuals, but the game keeps running instead of freezing. "
          "Please report this log line with the map name.",
          _slowFrameStreak, kSlowFrameMs, _worstFrameMs);
    }
  } else {
    _slowFrameStreak = 0;
  }
}

void Runtime::LogThrottledUpdateError(std::string_view what) {

  int const frame = static_cast<int>(UnityEngine::Time::get_frameCount());
  if (frame - _lastUpdateErrorFrame < 60) return;
  _lastUpdateErrorFrame = frame;
  PaperLogger.error("Vivify Update threw (frame {}, songTime {}): {} — repeats suppressed ~1s",
                    frame, CurrentSongTime(), std::string(what));
}

float Runtime::CurrentSongTime() {

  int const frame = static_cast<int>(UnityEngine::Time::get_frameCount());
  if (frame == _songTimeCacheFrame) return _songTimeCache;
  _songTimeCacheFrame = frame;
  if (!IsAlive(_audioTimeSyncController)) {
    _audioTimeSyncController = UnityEngine::Object::FindObjectOfType<GlobalNamespace::AudioTimeSyncController*>();
  }
  if (IsAlive(_audioTimeSyncController)) {
    float songTime = _audioTimeSyncController->get_songTime();
    // IAudioTimeSource_State::Stopped == 2: clamp to startSongTime during pre-start replay.
    if (_audioTimeSyncController->get_state().value__ == 2) {
      songTime = std::max(songTime, _audioTimeSyncController->____startSongTime);
    }
    _songTimeCache = songTime;
  } else {
    _songTimeCache = 0.0f;
  }
  return _songTimeCache;
}

UnityEngine::Camera* VivifyMainCamera() {
  auto main = UnityEngine::Camera::get_main();
  auto* mainCam = main.unsafePtr();
  if (!GetReplayRendering() || !IsManagedAlive(mainCam)) return mainCam;
  // Replay renders through UnityEngine.Object.Instantiate(mainCamera), so its
  // camera is named "<main>(Clone)", draws one view, and draws just before
  // the main camera. Found by those traits rather than by Replay's types.
  static UnityEngine::Camera* cached = nullptr;
  if (IsManagedAlive(cached) && cached->get_enabled()) return cached;
  cached = nullptr;
  auto mainObject = mainCam->get_gameObject();
  if (!IsManagedAlive(mainObject.unsafePtr())) return mainCam;
  std::string const cloneName = ToStdString(mainObject->get_name()) + "(Clone)";
  auto cameras = UnityEngine::Camera::get_allCameras();
  for (int i = 0; cameras && i < cameras.size(); i++) {
    auto* camera = cameras[i].unsafePtr();
    if (!IsManagedAlive(camera) || camera == mainCam || !camera->get_enabled()) continue;
    if (camera->get_stereoTargetEye().value__ != 0) continue;  // StereoTargetEyeMask.None
    auto object = camera->get_gameObject();
    if (!IsManagedAlive(object.unsafePtr()) || ToStdString(object->get_name()) != cloneName) continue;
    cached = camera;
    PaperLogger.info("Vivify replay render: using Replay's render camera '{}' for map effects", cloneName);
    return cached;
  }
  return mainCam;
}

void Runtime::DetectSongRestart() {
  if (_currentBeatmapData == nullptr || _isResetting) return;
  float songTime = CurrentSongTime();
  // Seeking in a replay (0.15.19). The Replay mod moves the song clock and
  // sets the game's event cursor just before the new time, so the map's
  // events in between are never sent: seeking forward skipped every prefab,
  // effect and property the map set over that stretch, and seeking back left
  // what came later in place. The map is set up again at the new time, with
  // every event up to it applied in order (the same catch-up as a level that
  // starts part way in). A render steps the clock by one video frame, far
  // below the 1.5 s forward threshold.
  if (_lastSongTime >= 0.0f && GetReplayPlaying() &&
      (songTime + 0.25f < _lastSongTime || songTime > _lastSongTime + 1.5f)) {
    PaperLogger.info("Vivify replay: the replay moved from {:.2f} s to {:.2f} s; setting the map up again there",
                     _lastSongTime, songTime);
    auto* beatmapData = _currentBeatmapData;
    PrepareBeatmap(beatmapData, songTime);
    _lastSongTime = songTime;
    return;
  }
  if (_lastSongTime >= 0.0f && songTime + 0.25f < _lastSongTime) {
    ResetRuntime("song restarted");
    return;
  }
  _lastSongTime = songTime;
  if (IsManagedAlive(_audioTimeSyncController)) {
    _lastKnownSongLength = _audioTimeSyncController->get_songLength();
  }
}

float Runtime::CurrentBpm() const {
#ifdef VIVIFY_GAME_1_45_3
  if (!gCallbackController) return 0.0f;
  auto* bpmController = TracksStatic::GetBpmController(gCallbackController);
  return bpmController ? bpmController->get_currentBpm() : 0.0f;
#else
  if (TracksStatic::bpmController) {
    return TracksStatic::bpmController->get_currentBpm();
  }
  return 0.0f;
#endif
}

float Runtime::DurationBeatsToSeconds(float durationBeats) const {
  float bpm = CurrentBpm();
  if (bpm <= 0.0f) {
    return 0.0f;
  }
  return (60.0f * durationBeats) / bpm;
}

void Runtime::RegisterSyncedObject(UnityEngine::GameObject* root, float startTime) {
  if (!IsAlive(root)) return;
  UnregisterSyncedObject(root);

  SyncedObject synced;
  synced.root = root;
  synced.startTime = startTime;

  auto videoPlayers = root->GetComponentsInChildren<UnityEngine::Video::VideoPlayer*>(true);
  for (int i = 0; i < videoPlayers.size(); i++) {
    auto* vp = videoPlayers[i];
    if (IsAlive(vp)) {

      synced.videoPlayers.emplace_back(vp);
    }
  }

  auto animators = root->GetComponentsInChildren<UnityEngine::Animator*>(true);
  for (int i = 0; i < animators.size(); i++) {
    if (IsAlive(animators[i])) synced.animators.emplace_back(animators[i]);
  }
  auto particleSystems = root->GetComponentsInChildren<UnityEngine::ParticleSystem*>(true);
  for (int i = 0; i < particleSystems.size(); i++) {
    if (IsAlive(particleSystems[i])) synced.particleSystems.emplace_back(particleSystems[i]);
  }

  if (!synced.videoPlayers.empty() || !synced.animators.empty() || !synced.particleSystems.empty()) {
    VIVIFY_DEBUG("Vivify sync: registered '{}' with {} video / {} animator / {} particle component(s), startTime={}",
                 IsAlive(root) ? ToStdString(root->get_name()) : std::string("?"),
                 synced.videoPlayers.size(), synced.animators.size(), synced.particleSystems.size(), startTime);
    _levelPins.Pin(synced.root);
    for (auto* player : synced.videoPlayers) _levelPins.Pin(player);
    for (auto* animator : synced.animators) _levelPins.Pin(animator);
    for (auto* system : synced.particleSystems) _levelPins.Pin(system);
    _syncedObjects.emplace_back(std::move(synced));
  }
}

// The rate of the song clock: Slower or Faster Song, the practice speed, or a
// mod such as BSNightcoreQuest. 1 without a song.
float Runtime::SongSpeed() {
  if (!IsManagedAlive(_audioTimeSyncController)) return 1.0f;
  float const scale = _audioTimeSyncController->_timeScale;
  return std::isfinite(scale) && scale > 0.0f ? std::clamp(scale, 0.05f, 10.0f) : 1.0f;
}

namespace {
// A video plays on its own clock at 1x, so at any other song speed it drifts
// from the music; a synced one was also yanked back each time it drifted
// 0.15 s (#91).
void ApplyVideoSpeed(UnityEngine::Video::VideoPlayer* videoPlayer, float speed) {
  if (!IsManagedAlive(videoPlayer) || !videoPlayer->get_canSetPlaybackSpeed()) return;
  if (std::abs(videoPlayer->get_playbackSpeed() - speed) > 0.005f) videoPlayer->set_playbackSpeed(speed);
}
}

void Runtime::UpdatePrefabAnimationSpeed() {
  if (_syncedObjects.empty() && _livePrefabs.empty()) {

    _lastSyncSongTime = IsManagedAlive(_audioTimeSyncController) ? _audioTimeSyncController->get_songTime() : -1.0f;
    return;
  }

  // The song clock's own rate while it runs, 0 while paused or stopped
  // (0.15.17). This was the song time gained over the frame time, frame by
  // frame. The song clock follows the audio, not the frame clock, so that
  // ratio jitters from frame to frame (0 on a frame where the song time has
  // not moved), and every animator and particle system in a map's prefabs
  // sped up and slowed down with it: a likely cause of the flickering stars
  // on 743 Aether's sabers.
  float speed = 0.0f;
  if (!_pauseMenuActive && IsManagedAlive(_audioTimeSyncController)) {
    float const songTime = _audioTimeSyncController->get_songTime();
    // Counted in frames, not seconds (0.15.19): while the Replay mod renders,
    // one video frame can take longer than a quarter of a second of real
    // time, and the animations froze between frames of the render.
    float const now = static_cast<float>(UnityEngine::Time::get_frameCount());
    if (_lastSyncSongTime < 0.0f || songTime > _lastSyncSongTime) _lastSongAdvanceAt = now;
    bool const running = _lastSongAdvanceAt >= 0.0f && now - _lastSongAdvanceAt < 15.0f;
    speed = running ? SongSpeed() : 0.0f;
    _lastSyncSongTime = songTime;
  }

  auto drive = [speed](std::vector<UnityEngine::Animator*> const& animators,
                       std::vector<UnityEngine::ParticleSystem*> const& particleSystems) {
    for (auto* animator : animators) {
      if (IsManagedAlive(animator)) animator->set_speed(speed);
    }
    for (auto* particleSystem : particleSystems) {
      if (!IsManagedAlive(particleSystem)) continue;
      auto main = particleSystem->get_main();
      main.set_simulationSpeed(speed);
    }
  };
  for (auto& synced : _syncedObjects) drive(synced.animators, synced.particleSystems);
  for (auto& [id, prefab] : _livePrefabs) drive(prefab.animators, prefab.particleSystems);

  float const songSpeed = SongSpeed();
  for (auto& synced : _syncedObjects) {
    for (auto* videoPlayer : synced.videoPlayers) ApplyVideoSpeed(videoPlayer, songSpeed);
  }
  for (auto& [id, prefab] : _livePrefabs) {
    for (auto* videoPlayer : prefab.videoPlayers) ApplyVideoSpeed(videoPlayer, songSpeed);
  }
}

void Runtime::UnregisterSyncedObject(UnityEngine::GameObject* root) {
  _syncedObjects.erase(std::remove_if(_syncedObjects.begin(), _syncedObjects.end(),
                                      [root](SyncedObject const& synced) { return synced.root == root; }),
                       _syncedObjects.end());
}

void Runtime::UpdateSyncedObjects() {
  if (_syncedObjects.empty()) return;
  _syncedObjects.erase(std::remove_if(_syncedObjects.begin(), _syncedObjects.end(),
                                      [](SyncedObject const& synced) { return !IsManagedAlive(synced.root); }),
                       _syncedObjects.end());
  if (_syncedObjects.empty()) return;

  bool const paused = _pauseMenuActive || !IsManagedAlive(_audioTimeSyncController);
  float const songTime = IsManagedAlive(_audioTimeSyncController) ? _audioTimeSyncController->get_songTime() : 0.0f;

  bool const heartbeat = [&]() {
    if (!GetVivifyDebugLogging()) return false;
    int const frame = static_cast<int>(UnityEngine::Time::get_frameCount());
    if (frame - _lastSyncHeartbeatFrame < 120) return false;
    _lastSyncHeartbeatFrame = frame;
    return true;
  }();

  for (auto& synced : _syncedObjects) {
    for (auto* vp : synced.videoPlayers) {
      if (!IsManagedAlive(vp)) continue;
      if (paused) {
        if (vp->get_isPlaying()) {
          VIVIFY_DEBUG("Vivify sync: pausing video (songTime={})", songTime);
          vp->Pause();
        }
        continue;
      }
      if (!vp->get_isPlaying()) {
        VIVIFY_DEBUG("Vivify sync: starting video (prepared={} songTime={})", vp->get_isPrepared(), songTime);
        vp->Play();
      }

      float const drift = static_cast<float>(vp->get_time()) - songTime;
      if (std::abs(drift) > 0.15f) {
        vp->set_time(static_cast<double>(songTime));
      }
      if (heartbeat) {
        PaperLogger.info("Vivify sync heartbeat: videoTime={} songTime={} drift={} prepared={} playing={}",
                         static_cast<float>(vp->get_time()), songTime, drift, vp->get_isPrepared(),
                         vp->get_isPlaying());
      }
    }
  }
}

bool Runtime::IsReduceDebrisEnabled() {

  if (!_reduceDebrisCached) {
    _reduceDebrisCached = true;
    _reduceDebris = false;
    auto* playerDataModel = UnityEngine::Object::FindObjectOfType<GlobalNamespace::PlayerDataModel*>();
    if (IsManagedAlive(playerDataModel)) {
      auto* playerData = playerDataModel->get_playerData();
      if (playerData != nullptr) {
        auto* settings = playerData->get_playerSpecificSettings();
        if (settings != nullptr) {
          _reduceDebris = settings->get_reduceDebris();
        }
      }
    }
    VIVIFY_DEBUG("Vivify: Reduce Debris player option = {} (custom debris {})", _reduceDebris,
                 _reduceDebris ? "disabled" : "enabled");
  }
  return _reduceDebris;
}

void Runtime::SetPauseMenuActive(bool active) {
  if (_currentBeatmapData == nullptr) {
    _pauseMenuActive = false;
    gPausedEnabledSecondaryCameras.clear();
    return;
  }
  if (_pauseMenuActive == active) return;
  _pauseMenuActive = active;
  VIVIFY_DEBUG("Vivify pause menu {}: syncedObjects={} secondaryCameras={}",
               active ? "opened" : "closed", _syncedObjects.size(), _secondaryCameras.size());
  if (active) {

    if (_cameraApplier != nullptr && UnityEngine::Object::op_Implicit_bool(_cameraApplier)) {
      _cameraApplier->set_enabled(false);
    }
    gPausedEnabledSecondaryCameras.clear();
    for (auto& [name, cam] : _secondaryCameras) {
      if (IsAlive(cam.camera)) {
        if (cam.camera->get_enabled()) {
          gPausedEnabledSecondaryCameras.insert(name);
        }
        cam.camera->set_enabled(false);
      }
    }

    RestoreGlobalProperties();
    RestoreRenderSettings();

    _pausedMaterialAnimations = std::move(_materialAnimations);
    _pausedGlobalAnimations = std::move(_globalAnimations);
    _pausedAnimatorAnimations = std::move(_animatorAnimations);
    _pausedRenderSettingAnimations = std::move(_renderSettingAnimations);
    _materialAnimations.clear();
    _globalAnimations.clear();
    _animatorAnimations.clear();
    _renderSettingAnimations.clear();
    RestoreOverlayRenderState();
    UpdateDesktopHud();
    for (auto& synced : _syncedObjects) {
      for (auto* vp : synced.videoPlayers) {
        if (IsManagedAlive(vp) && vp->get_isPlaying()) {
          vp->Pause();
        }
      }
    }
  } else {
    for (auto& [name, cam] : _secondaryCameras) {
      if (IsAlive(cam.camera) && gPausedEnabledSecondaryCameras.contains(name)) {
        cam.camera->set_enabled(true);
      }
    }
    gPausedEnabledSecondaryCameras.clear();

    ReapplyCurrentGlobalProperties();
    ReapplyCurrentRenderSettings();
    _materialAnimations = std::move(_pausedMaterialAnimations);
    _globalAnimations = std::move(_pausedGlobalAnimations);
    _animatorAnimations = std::move(_pausedAnimatorAnimations);
    _renderSettingAnimations = std::move(_pausedRenderSettingAnimations);
    _pausedMaterialAnimations.clear();
    _pausedGlobalAnimations.clear();
    _pausedAnimatorAnimations.clear();
    _pausedRenderSettingAnimations.clear();

    if (!_isResetting) RefreshCameraComponents(true);
  }
}

void Runtime::RefreshMultipassRendering() {
  UnityW<UnityEngine::Camera> mainCam(VivifyMainCamera());
  auto mainCamGO = IsAlive(mainCam.unsafePtr()) ? mainCam->get_gameObject().unsafePtr() : nullptr;
  RefreshMultipassRendering(mainCamGO);
  RefreshLoadedMaterialStereoKeywords();
}

void Runtime::RefreshIsolationSettings() {
  if (GetDisableAllBlits()) {
    if ((!_preEffects.empty() || !_postEffects.empty()) && GetVivifyDebugLogging()) {
      PaperLogger.info("Vivify isolation: clearing active blits pre={} post={}", _preEffects.size(), _postEffects.size());
    }
    _preEffects.clear();
    _postEffects.clear();
    for (auto& bucket : _midEffects) bucket.clear();
    ReleaseMidRenderTextures();
    ReleaseCachedBlitTextures();
    DestroyCameraApplier();
  } else if (GetDisableBeat0FilmgrainBlit()) {
    UpdateBlitEffects();
  }

  if (GetDisableCreateCameraDepth()) {
    if (!_secondaryCameras.empty() && GetVivifyDebugLogging()) {
      PaperLogger.info("Vivify isolation: releasing secondary cameras count={}", _secondaryCameras.size());
    }
    for (auto& [name, camera] : _secondaryCameras) {
      ReleaseSecondaryCameraData(camera);
    }
    _secondaryCameras.clear();
    gPausedEnabledSecondaryCameras.clear();
    for (auto it = _cameraProperties.begin(); it != _cameraProperties.end();) {
      if (it->first != kMainCameraId) {
        it = _cameraProperties.erase(it);
      } else {
        it++;
      }
    }
  }

  RefreshCameraComponents(_currentBeatmapData != nullptr && !_isResetting && !_pauseMenuActive);
}

void Runtime::ResetRuntime(std::string_view reason) {
  bool const restartingSameLevel = reason == "song restarted";
  if (!restartingSameLevel) {
    LoweredGeometry::RestoreSuspendedGeometryRenderers();
    LoweredGeometry::ResetLowFpsWatchdog();
  }
  SeparateEye::Reset();
  if (restartingSameLevel) LoweredGeometry::ReapplySuspensionIfGuarded();
  // Breadcrumbs through a level's teardown, each flushed to disk (0.15.0):
  // "the game crashes after a Vivify level" came with no log, and a native
  // crash here loses whatever was still buffered. The last "level end:" line
  // in vivify_global.txt names the step it died in. Only for a level that was
  // running, since this also runs on every map selection.
  bool const levelWasRunning = _currentBeatmapData != nullptr || _levelReportOpen;
  auto step = [levelWasRunning](char const* what) {
    if (!levelWasRunning) return;
    PaperLogger.info("Vivify level end: {}", what);
    FlushVivifyLogs();
  };
  // The return to the menu is the other crash window: every line for the
  // next 20 s is flushed as written (0.15.1).
  if (levelWasRunning) {
    FlushVivifyLogsEveryLineFor(20);
    // Crash recovery: a song played to its end clears the marker; anything
    // else keeps it, so a restart straight after can be told apart.
    bool const finished = _lastKnownSongLength > 0.0f && _lastSongTime >= _lastKnownSongLength - 2.0f;
    Recovery::LevelEnded(finished, _lastSongTime, static_cast<int64_t>(std::time(nullptr)));
  }
  _recoveryMode = false;
  _recoverySkippedBlits.clear();
  _skipMapTrails = false;
  _skipMapTrailsLogged = false;
  _skipReflectionProbes = false;
  _loggedAssetMisses.clear();
  EndSingleViewCamera();
  _singleViewSwaps.clear();
  _mapHeadsetLayers = 0;
  _hudObjects.clear();
  SetRecoveryModeActive(false);
  step(reason.empty() ? "resetting" : std::string(reason).c_str());
  SetSongPlaying(false);
  // Written before anything is torn down, while the numbers are still valid.
  // The song position is included rather than a guess at "quit" vs "beaten":
  // by the time this runs the AudioTimeSyncController is usually already gone,
  // so the honest thing is to report how far the song got and let that say.
  if (_levelReportOpen) {
    std::string outcome(reason);
    if (_lastSongTime >= 0.0f) {
      outcome += fmt::format("  (reached {:.1f}s", _lastSongTime);
      outcome += _lastKnownSongLength > 0.0f ? fmt::format(" of {:.1f}s)", _lastKnownSongLength)
                                             : std::string(")");
    }
    WriteLevelEndReport(outcome);
    step("report written");
  }

  VIVIFY_DEBUG("Vivify ResetRuntime: livePrefabs={} preloaded={} synced={} secondaryCameras={} declaredTextures={} assets={}",
               _livePrefabs.size(), _instantiatePrefabs.size(), _syncedObjects.size(),
               _secondaryCameras.size(), _declaredTextures.size(), _assets.size());
  _isResetting = true;
  DestroyCameraApplier();
  step("camera effects removed");
  RestoreGlobalProperties();
  RestoreAllVisualReplacements();
  ClearReplacementPool();
  step("note and saber visuals restored");
  RestoreOverlayRenderState();
  RestoreMainCameraOriginals();
  RestoreMainCameraFarClip();
  ResetVisualCheckState();
  step("camera restored");
  std::unordered_set<UnityEngine::GameObject*> destroyed;
  for (auto& [id, prefab] : _livePrefabs) {
    if (prefab.gameObject == nullptr) {
      continue;
    }
    for (auto const& track : prefab.tracks) {
      track.UnregisterGameObject(prefab.gameObject);
    }
    if (destroyed.emplace(prefab.gameObject).second) {
      if (UnityEngine::Object::op_Implicit_bool(prefab.gameObject)) {
        UnityEngine::Object::Destroy(prefab.gameObject);
      }
    }
  }
  for (auto& [eventData, instantiate] : _instantiatePrefabs) {
    if (instantiate.instance != nullptr && destroyed.emplace(instantiate.instance).second) {
      if (UnityEngine::Object::op_Implicit_bool(instantiate.instance)) {
        UnityEngine::Object::Destroy(instantiate.instance);
      }
    }
    instantiate.instance = nullptr;
  }
  _livePrefabs.clear();
  _instantiatePrefabs.clear();
  step("map prefabs destroyed");
  _syncedObjects.clear();
  _blitMaterialValidCache.clear();
  _blitGuardWatches.clear();
  _slowProbes.clear();
  _lastSlowProbeRefresh = 0.0f;
  ReleaseUrpProbeCubeTextures();
  RestoreForeignSaberLights();
  RestoreSaberMods();
  TextureCameraBudget::Reset();
  Accessibility::LevelEnded();
  RestoreGameMirrors();
  RestoreForcedBloom();
  RestoreVivifyFoveation();
  _blitGuardKilled.clear();
  _blitGuardAllOff = false;
  _blitGuardLogged = false;
  _replayCameraLogged = false;
  _blitGuardLastSample = 0.0f;
  _mainBlitAllocation.reset();
  _scratchBlitAllocation.reset();
  _materialAnimations.clear();
  _globalAnimations.clear();
  _animatorAnimations.clear();
  _pausedMaterialAnimations.clear();
  _pausedGlobalAnimations.clear();
  _pausedAnimatorAnimations.clear();
  _pausedRenderSettingAnimations.clear();
  _savedGlobalProperties.clear();
  _savedGlobalKeywords.clear();
  _currentGlobalProperties.clear();
  _currentGlobalKeywords.clear();
  _repairedMaterials.clear();
  _prefabRenderability.clear();
  _fallbackShadedMaterials.clear();
  // A new beatmap gets a fresh chance: the watchdog is per level, not permanent.
  _selfDisabledThisLevel = false;
  _slowFrameStreak = 0;
  _worstFrameMs = 0.0;
  std::unordered_set<UnityEngine::Texture*> destroyedDecodedTextures;
  for (auto& [source, replacement] : _decodedTextures) {
    (void)source;
    if (replacement != nullptr && replacement->m_CachedPtr.m_value != nullptr &&
        destroyedDecodedTextures.emplace(replacement).second &&
        UnityEngine::Object::op_Implicit_bool(replacement)) {
      UnityEngine::Object::Destroy(replacement);
    }
  }
  _decodedTextures.clear();
  ReleaseRetainedBundleAssets();
  _assets.clear();
  _assetsByName.clear();
  _supportedShadersByName.clear();
  _gameShadersByName.clear();
  _gameShaderIndexBuilt = false;
  _catchUpAppliedCustomEvents.clear();
  for (auto& [name, dt] : _declaredTextures) ReleaseDeclaredTextureData(dt);
  _declaredTextures.clear();
  for (auto& [name, cam] : _secondaryCameras) ReleaseSecondaryCameraData(cam);
  _secondaryCameras.clear();
  gPausedEnabledSecondaryCameras.clear();
  _preEffects.clear();
  _postEffects.clear();
  for (auto& bucket : _midEffects) bucket.clear();
  RemoveMidRenderCommandBuffers();
  ReleaseRecordedTemporaries();
  ReleaseMidRenderTextures();
  _hasMainDescriptor = false;
  _sceneDepthSkipLogged = false;
  _sceneDepthEnableLogged = false;
  _scoreSubmissionChecked = false;
  _depthNormalsEnableLogged = false;
  {
    std::lock_guard lock(_depthScanMutex);
    _depthSourcesFor.clear();
    _depthSourceKeys.clear();
    _depthDecision.reset();
    ++_grabScanRevision;
  }
  _cullingMaskChangesLogged = 0;
  _recoverySkipLogged.clear();
  _lastGameplayFrame = {};
  _stallsLogged = 0;
  ReleaseCachedBlitTextures();
  step("render textures released");
  RestoreRenderSettings();
  step("render settings restored");
  _renderSettingAnimations.clear();
  _savedRenderSettings.clear();
  _currentRenderSettings.clear();
  _assignedPrefabs.clear();
  _activeDebrisPrefabStack.clear();
  _lastCutDebrisPrefabs.clear();
  _cameraProperties.clear();
  _mainCameraPropsDirty = false;

  if (_mainBundle != nullptr && !UnityEngine::Object::op_Implicit_bool(_mainBundle)) {
    _mainBundle = nullptr;
    _preloadedBundlePath.clear();
  }
  _currentBeatmapData = nullptr;
  _beatmapAD = nullptr;
  _audioTimeSyncController = nullptr;
  _lastSongTime = -1.0f;
  _lastSyncSongTime = -1.0f;
  _lastSongAdvanceAt = -1.0f;
  _songTimeCacheFrame = -1;
  _songTimeCache = 0.0f;
  _pauseMenuActive = false;
  _reduceDebrisCached = false;
  _reduceDebris = false;
  _inMultiplayerGameplayCached = false;
  _inMultiplayerGameplay = false;
  _isResetting = false;
  ResetAutoEffectResolution();
  // Everything this level kept has been put back or destroyed above.
  _levelPins.ReleaseAll();
  step("done");
  // Upload only after the report and all teardown breadcrumbs have been flushed.
  if (levelWasRunning) LogUpload::UploadAfterLevelEnd();
}

}
