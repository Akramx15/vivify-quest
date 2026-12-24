// Records plays as BSRP files: a BSOR recording with the colors, the ReeSabers presets and the saber tricks beside it.
// From HighSaber's recorder (https://github.com/trail-b1az3r/high-saber), which is ported from BeatLeader's
// beatleader-qmod, src/Core/ReplayRecorder.cpp and src/Enhancers (MIT, Copyright (c) 2022 BeatLeader, see licenses/beatleader-qmod-MIT.txt).
#include "recorder/recorder.hpp"

#include <sys/system_properties.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>
#include <unordered_map>

#include "GlobalNamespace/AudioTimeSyncController.hpp"
#include "GlobalNamespace/BadCutScoringElement.hpp"
#include "GlobalNamespace/BeatmapCharacteristicSO.hpp"
#include "GlobalNamespace/BeatmapDifficulty.hpp"
#include "GlobalNamespace/BeatmapDifficultySerializedMethods.hpp"
#include "GlobalNamespace/BeatmapLevel.hpp"
#include "GlobalNamespace/BeatmapObjectManager.hpp"
#include "GlobalNamespace/BeatmapObjectSpawnController.hpp"
#include "GlobalNamespace/ColorScheme.hpp"
#include "GlobalNamespace/CutScoreBuffer.hpp"
#include "GlobalNamespace/EnvironmentInfoSO.hpp"
#include "GlobalNamespace/GameplayCoreInstaller.hpp"
#include "GlobalNamespace/GameplayCoreSceneSetupData.hpp"
#include "GlobalNamespace/GameplayModifiers.hpp"
#include "GlobalNamespace/GoodCutScoringElement.hpp"
#include "GlobalNamespace/IVRPlatformHelper.hpp"
#include "GlobalNamespace/IVariableMovementDataProvider.hpp"
#include "GlobalNamespace/LevelCompletionResults.hpp"
#include "GlobalNamespace/MissScoringElement.hpp"
#include "GlobalNamespace/MultiplayerLevelCompletionResults.hpp"
#include "GlobalNamespace/MultiplayerLevelScenesTransitionSetupDataSO.hpp"
#include "GlobalNamespace/MultiplayerPlayerResultsData.hpp"
#include "GlobalNamespace/MultiplayerResultsData.hpp"
#include "GlobalNamespace/NoteController.hpp"
#include "GlobalNamespace/NoteCutInfo.hpp"
#include "GlobalNamespace/NoteData.hpp"
#include "GlobalNamespace/OVRPlugin.hpp"
#include "GlobalNamespace/ObstacleController.hpp"
#include "GlobalNamespace/ObstacleData.hpp"
#include "GlobalNamespace/PauseMenuManager.hpp"
#include "GlobalNamespace/PlayerHeadAndObstacleInteraction.hpp"
#include "GlobalNamespace/PlayerHeightDetector.hpp"
#include "GlobalNamespace/PlayerSpecificSettings.hpp"
#include "GlobalNamespace/PlayerTransforms.hpp"
#include "GlobalNamespace/PracticeSettings.hpp"
#include "GlobalNamespace/Saber.hpp"
#include "GlobalNamespace/SaberManager.hpp"
#include "UnityEngine/Renderer.hpp"
#include "UnityEngine/Transform.hpp"
#include "GlobalNamespace/SaberMovementData.hpp"
#include "GlobalNamespace/SaberSwingRating.hpp"
#include "GlobalNamespace/SaberSwingRatingCounter.hpp"
#include "GlobalNamespace/ScoreController.hpp"
#include "GlobalNamespace/ScoringElement.hpp"
#include "GlobalNamespace/StandardLevelScenesTransitionSetupDataSO.hpp"
#include "GlobalNamespace/VRController.hpp"
#include "System/Action_1.hpp"
#include "System/Collections/Generic/HashSet_1.hpp"
#include "System/Collections/Generic/List_1.hpp"
#include "UnityEngine/Application.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Object.hpp"
#include "UnityEngine/Time.hpp"
#include "Zenject/ConcreteIdBinderNonGeneric.hpp"
#include "Zenject/DiContainer.hpp"
#include "Zenject/FromBinderNonGeneric.hpp"
#include "Zenject/ScopeConcreteIdArgConditionCopyNonLazyBinder.hpp"
#include "beatsaber-hook/shared/config/rapidjson-utils.hpp"
#include "beatsaber-hook/shared/utils/hooking.hpp"
#include "config.hpp"
#include "custom-types/shared/delegate.hpp"
#include "scotland2/shared/modloader.h"
#include "main.hpp"
#include "manager.hpp"
#include "metacore/shared/strings.hpp"
#include "recorder/bsrp.hpp"
#include "recorder/replay.hpp"
#include "recorder/sabers.hpp"

DEFINE_TYPE(Recorder, RecorderTicker);

using namespace GlobalNamespace;
using Clock = std::chrono::steady_clock;

namespace Recorder {
    // ---- a little maths ----

    static Vec3 V(UnityEngine::Vector3 v) { return {v.x, v.y, v.z}; }
    static Quat Q(UnityEngine::Quaternion q) { return {q.x, q.y, q.z, q.w}; }
    static Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    static Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    static float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    static Quat operator*(Quat a, Quat b) {
        return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y + a.y * b.w + a.z * b.x - a.x * b.z,
                a.w * b.z + a.z * b.w + a.x * b.y - a.y * b.x, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    }
    static Quat Inverse(Quat q) {
        float length = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
        if (length == 0) return q;
        return {-q.x / length, -q.y / length, -q.z / length, q.w / length};
    }
    static Vec3 Rotate(Quat q, Vec3 v) {
        auto r = q * Quat{v.x, v.y, v.z, 0} * Inverse(q);
        return {r.x, r.y, r.z};
    }
    static float Swing(float real, float unclamped) { return real < 1 ? real : std::max(real, unclamped); }

    // ---- the run being played ----

    struct SeenNote {
        NoteEvent event;
        std::optional<CutInfo> cut;
        int index = -1;
    };

    /// Where a saber was while it wasn't where the hand is: thrown or spun by a trick mod
    struct Trick {
        std::vector<float> times;
        std::vector<Pose> poses;
    };

    /// What draws a saber: ReeSabers' saber, another mod's, or the game's own. Kept by its transform, so it is found again when a trick mod takes it out of the hand
    struct Visual {
        UnityEngine::Transform* transform = nullptr;
        Pose rest;          // Where it sits in the hand when nothing moves it
        std::string name;   // For a copy that a trick mod throws in its place
        UnityEngine::Transform* copy = nullptr;
    };

    struct Run {
        Replay replay;
        std::vector<Trick> tricks[2];
        struct Visual visuals[2];
        int looked = 0;
        std::unordered_map<NoteData*, SeenNote> notes;
        std::unordered_map<ObstacleController*, WallEvent> walls;
        std::unordered_map<SaberMovementData*, float> before;
        std::unordered_map<SaberSwingRatingCounter*, float> after;
        std::optional<Pause> pause;
        Clock::time_point pausedAt;
        bool inWall = false, offsets = false, automaticHeight = false;
        int ticks = 0;
        PlayerTransforms* transforms = nullptr;
        SaberManager* sabers = nullptr;
        AudioTimeSyncController* audio = nullptr;
        PlayerHeadAndObstacleInteraction* head = nullptr;
    };
    static std::unique_ptr<Run> run;
    static std::string headset = "Unknown";

    static CutInfo ReadCut(NoteCutInfo const& from, Vec3 note) {
        CutInfo to;
        to.speedOk = from.speedOK;
        to.directionOk = from.directionOK;
        to.saberTypeOk = from.saberTypeOK;
        to.tooSoon = from.wasCutTooSoon;
        to.saberSpeed = from.saberSpeed;
        to.saberDirection = V(from.saberDir);
        to.saberType = from.saberType.value__;
        to.timeDeviation = from.timeDeviation;
        to.directionDeviation = from.cutDirDeviation;
        to.point = V(from.cutPoint);
        to.normal = V(from.cutNormal);
        to.distanceToCenter = from.cutDistanceToCenter;
        to.angle = from.cutAngle;
        to.distancePositive = Dot(to.normal, to.point - note) <= 0;
        return to;
    }

    // ---- after the run ----

    static bool HasMod(std::string_view id) {
        for (auto& mod : modloader::get_all()) {
            auto loaded = std::get_if<modloader::ModData>(&mod);
            if (loaded && std::equal(id.begin(), id.end(), loaded->info.id.begin(), loaded->info.id.end(), [](char a, char b) { return std::tolower(a) == std::tolower(b); })) return true;
        }
        return false;
    }

    /// The presets the player uses, as the REES section. Reads files: not for the game's thread
    static std::string FindSabers() {
        // FreeSabers reads the same presets. A mod that is there but off dresses nothing
        bool used = false;
        for (auto& mod : modloader::get_all()) {
            auto loaded = std::get_if<modloader::ModData>(&mod);
            if (!loaded) continue;
            std::string id = loaded->info.id;
            std::transform(id.begin(), id.end(), id.begin(), [](unsigned char c) { return std::tolower(c); });
            used |= id.find("reesaber") != std::string::npos;
        }
        if (!used) return "";
        auto data = std::filesystem::path(getDataDir(MOD_ID)).lexically_normal();
        auto const mods = (data.has_filename() ? data : data.parent_path()).parent_path();
        std::vector<std::filesystem::path> folders, settings;
        for (auto name : {"ReeSabers", "FreeSabers", "reesabers", "freesabers"}) {
            auto folder = mods / name;
            std::error_code error;
            if (!std::filesystem::is_directory(folder, error)) continue;
            // The headset's storage doesn't tell capitals apart
            if (std::any_of(folders.begin(), folders.end(), [&](auto& other) { std::error_code e; return std::filesystem::equivalent(other, folder, e); })) continue;
            folders.push_back(folder);
            settings.push_back(mods.parent_path() / "Configs" / (std::string(name) + ".json"));
        }
        for (auto& file : FindSaberSettings(folders)) settings.push_back(file);
        auto presets = FindSaberPresets(folders);
        auto section = SaberSection(ChosenSabers(settings, presets), presets);
        logger.info("Sabers for the replay: {} presets, {} bytes", presets.size(), section.size());
        return section;
    }

    std::string Folder() {
        static auto const path = getDataDir(MOD_ID) + "replays/";
        return path;
    }

    /// Clears stay. Of the others, the oldest go once there are more than ten for a map and difficulty
    static void Tidy(std::string const& map) {
        std::vector<std::filesystem::path> others;
        for (auto const& entry : std::filesystem::directory_iterator(Folder())) {
            auto name = entry.path().filename().string();
            if (!name.ends_with(map + Extension)) continue;
            for (auto flag : {"-fail-", "-quit-", "-practice-"}) if (name.find(flag) < 30) { others.push_back(entry.path()); break; }
        }
        // They start with their time
        std::sort(others.begin(), others.end());
        for (size_t i = 0; i + 10 < others.size(); i++) std::filesystem::remove(others[i]);
    }

    static void Save(std::string const& name, std::string const& map, std::string const& bytes) {
        try {
            std::filesystem::create_directories(Folder());
            auto path = Folder() + name + map + Extension;
            // Whoever looks for replays never sees half of one
            auto unfinished = path + ".part";
            std::ofstream file(unfinished, std::ios::binary);
            file.write(bytes.data(), bytes.size());
            file.close();
            if (!file) throw std::runtime_error("could not write");
            std::filesystem::rename(unfinished, path);
            logger.info("Saved a replay of {} bytes: {}", bytes.size(), path);
            Tidy(map);
        } catch (std::exception const& e) {
            logger.error("Could not save the replay: {}", e.what());
        }
    }

    static std::string Modifiers(GameplayModifiers* m, float energy) {
        std::vector<char const*> list;
        if (m->disappearingArrows) list.push_back("DA");
        if (m->songSpeed == GameplayModifiers::SongSpeed::Faster) list.push_back("FS");
        if (m->songSpeed == GameplayModifiers::SongSpeed::Slower) list.push_back("SS");
        if (m->songSpeed == GameplayModifiers::SongSpeed::SuperFast) list.push_back("SF");
        if (m->ghostNotes) list.push_back("GN");
        if (m->noArrows) list.push_back("NA");
        if (m->noBombs) list.push_back("NB");
        if (m->noFailOn0Energy && energy == 0) list.push_back("NF");
        if (m->enabledObstacleType == GameplayModifiers::EnabledObstacleType::NoObstacles) list.push_back("NO");
        if (m->strictAngles) list.push_back("SA");
        if (m->proMode) list.push_back("PM");
        if (m->smallCubes) list.push_back("SC");
        if (m->failOnSaberClash) list.push_back("CS");
        if (m->instaFail) list.push_back("IF");
        if (m->energyType == GameplayModifiers::EnergyType::Battery) list.push_back("BE");
        std::string all;
        for (auto name : list) all += (all.empty() ? "" : ",") + std::string(name);
        return all;
    }

    static std::string Controller() {
        switch (OVRPlugin::GetActiveController().value__) {
            case static_cast<int>(OVRPlugin::Controller::__OVRPlugin_Controller_Unwrapped::__E_Touch): return "Oculus Touch";
            case static_cast<int>(OVRPlugin::Controller::__OVRPlugin_Controller_Unwrapped::__E_Hands): return "Hands";
            default: return "Unknown";
        }
    }

    /// The colours and mods the run was played with, for whoever draws the replay
    static std::string Look(std::string const& environment, ColorScheme* colors) {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer writer(buffer);
        auto color = [&](char const* name, UnityEngine::Color c) {
            writer.Key(name);
            writer.StartArray();
            for (float part : {c.r, c.g, c.b}) writer.Double(std::isfinite(part) ? part : 0);
            writer.EndArray();
        };
        writer.StartObject();
        writer.Key("environment");
        writer.String(environment.c_str());
        if (colors) {
            writer.Key("colors");
            writer.StartObject();
            color("left", colors->_saberAColor);
            color("right", colors->_saberBColor);
            color("envLeft", colors->_environmentColor0);
            color("envRight", colors->_environmentColor1);
            if (colors->_supportsEnvironmentColorBoost) {
                color("envLeftBoost", colors->_environmentColor0Boost);
                color("envRightBoost", colors->_environmentColor1Boost);
            }
            color("wall", colors->_obstaclesColor);
            writer.EndObject();
        }
        writer.Key("mods");
        writer.StartArray();
        for (auto mod : {"Chroma", "NoodleExtensions", "Vivify"}) if (HasMod(mod)) writer.String(mod);
        writer.EndArray();
        writer.EndObject();
        return buffer.GetString();
    }

    static std::string Details(ReplayInfo const& info) {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer writer(buffer);
        writer.StartObject();
        writer.Key("mod"); writer.String("Replay4Vivify " VERSION);
        writer.Key("game"); writer.String(info.gameVersion.c_str());
        writer.Key("score"); writer.Int(info.score);
        writer.EndObject();
        return buffer.GetString();
    }

    /// Section TRIK (docs/BSRP.md): one list per hand of the stretches its saber was away from the hand
    static std::string Tricks(std::vector<Trick> const (&tricks)[2]) {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer writer(buffer);
        writer.SetMaxDecimalPlaces(4);
        writer.StartObject();
        for (int side : {0, 1}) {
            writer.Key(side ? "right" : "left");
            writer.StartArray();
            for (auto& trick : tricks[side]) {
                if (trick.times.size() < 2) continue;
                writer.StartObject();
                writer.Key("t");
                writer.StartArray();
                for (float t : trick.times) writer.Double(t);
                writer.EndArray();
                writer.Key("p");
                writer.StartArray();
                for (auto& p : trick.poses) for (float v : {p.position.x, p.position.y, p.position.z, p.rotation.x, p.rotation.y, p.rotation.z, p.rotation.w}) writer.Double(v);
                writer.EndArray();
                writer.EndObject();
            }
            writer.EndArray();
        }
        writer.EndObject();
        return buffer.GetString();
    }

    struct Played {
        BeatmapKey key;
        BeatmapLevel* level;
        GameplayModifiers* modifiers;
        PlayerSpecificSettings* settings;
        std::string environment;
        ColorScheme* colors;
        PracticeSettings* practice = nullptr;
    };

    static void Finish(std::unique_ptr<Run> done, Played map, LevelCompletionResults* results) {
        bool failed = results->levelEndStateType == LevelCompletionResults::LevelEndStateType::Failed;
        bool cleared = results->levelEndStateType == LevelCompletionResults::LevelEndStateType::Cleared;
        if (!done->audio || !map.key.IsValid()) return;
        // Left right away: nothing to look at
        if (!cleared && (done->replay.notes.empty() || done->audio->songTime < 5)) return;
        // As in the file names of BeatLeader, which tell what a BSOR doesn't
        std::string flags = map.practice ? "practice-" : "";
        if (failed) flags += "fail-";
        else if (!cleared) flags += "quit-";
        auto hash = static_cast<std::string>(map.key.levelId);
        if (hash.starts_with("custom_level_")) hash = hash.substr(13);
        auto& info = done->replay.info;
        info.score = results->multipliedScore;
        info.hash = hash;
        info.songName = static_cast<std::string>(map.level->songName);
        info.mapper = static_cast<std::string>(map.level->songAuthorName);
        info.difficulty = static_cast<std::string>(BeatmapDifficultySerializedMethods::SerializedName(map.key.difficulty));
        info.mode = static_cast<std::string>(UnityW(map.key.beatmapCharacteristic)->serializedName);
        info.environment = map.environment;
        info.modifiers = Modifiers(map.modifiers, results->energy);
        info.leftHanded = map.settings->leftHanded;
        info.height = map.settings->automaticPlayerHeight ? 0 : map.settings->playerHeight;
        if (map.practice) {
            info.startTime = map.practice->startSongTime;
            info.speed = map.practice->songSpeedMul;
        }
        if (!cleared) info.failTime = std::max(0.02f, done->audio->songTime);
        // Left from the pause menu
        if (done->pause) {
            done->pause->duration = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - done->pausedAt).count();
            done->replay.pauses.push_back(*done->pause);
        }
        auto look = Look(map.environment, map.colors);
        // Packing a megabyte takes a moment: not on the game's thread
        bool tricked = !done->tricks[0].empty() || !done->tricks[1].empty();
        auto tricks = tricked ? Tricks(done->tricks) : std::string();
        // The name can't have the sign that separates the parts
        auto song = MetaCore::Strings::SanitizedPath(info.songName);
        std::replace(song.begin(), song.end(), '-', '_');
        // Some file systems stop at 255 bytes. A letter must not be cut in half
        size_t length = std::min<size_t>(song.size(), 80);
        while (length > 0 && length < song.size() && (song[length] & 0xc0) == 0x80) length--;
        song.resize(length);
        auto name = info.timestamp + "-" + flags;
        auto file = fmt::format("{}-{}-{}-{}", song, info.difficulty, info.mode, hash);
        std::thread([replay = std::make_shared<Replay>(std::move(done->replay)), look, tricks, name, file] {
            auto sabers = FindSabers();
            std::vector<std::pair<std::string, std::string>> sections{{"INFO", Details(replay->info)}, {"BSOR", EncodeBsor(*replay)}, {"ENVR", look}};
            if (!sabers.empty()) sections.emplace_back("REES", std::move(sabers));
            if (!tricks.empty()) sections.emplace_back("TRIK", tricks);
            Save(name, file, WriteBsrp(sections));
        }).detach();
    }

    MAKE_HOOK_MATCH(ProcessResultsSolo, &StandardLevelScenesTransitionSetupDataSO::Finish, void, StandardLevelScenesTransitionSetupDataSO* self, LevelCompletionResults* results) {
        ProcessResultsSolo(self, results);
        auto done = std::move(run);
        if (!done || !results) return;
        auto environment = self->beatmapLevel->GetEnvironmentName(self->beatmapKey.beatmapCharacteristic, self->beatmapKey.difficulty);
        Finish(std::move(done), {self->beatmapKey, self->beatmapLevel, self->gameplayModifiers, self->gameplayCoreSceneSetupData->playerSpecificSettings,
                                 static_cast<std::string>(environment._environmentName), self->colorScheme, self->practiceSettings}, results);
    }

    MAKE_HOOK_MATCH(ProcessResultsMultiplayer, &MultiplayerLevelScenesTransitionSetupDataSO::Finish, void, MultiplayerLevelScenesTransitionSetupDataSO* self, MultiplayerResultsData* results) {
        ProcessResultsMultiplayer(self, results);
        auto done = std::move(run);
        if (!done || !results || !results->localPlayerResultData) return;
        auto own = results->localPlayerResultData->multiplayerLevelCompletionResults;
        if (!own || !own->get_hasAnyResults() || own->playerLevelEndReason != MultiplayerLevelCompletionResults::MultiplayerPlayerLevelEndReason::Cleared) return;
        auto setup = reinterpret_cast<GameplayCoreSceneSetupData*>(self->gameplayCoreSceneSetupData);
        Finish(std::move(done), {self->beatmapKey, setup->beatmapLevel, setup->gameplayModifiers, setup->playerSpecificSettings,
                                 static_cast<std::string>(self->_loadedMultiplayerEnvironmentInfo->_environmentName), self->colorScheme}, own->levelCompletionResults);
    }

    // ---- during the run ----

    MAKE_HOOK_MATCH(GameplayCoreInstall, &GameplayCoreInstaller::InstallBindings, void, GameplayCoreInstaller* self) {
        GameplayCoreInstall(self);
        run = nullptr;
        if (Manager::Replaying() || !getConfig().RecordReplays.GetValue()) return;
        run = std::make_unique<Run>();
        auto& info = run->replay.info;
        info.version = VERSION;
        info.gameVersion = static_cast<std::string>(UnityEngine::Application::get_version());
        info.timestamp = std::to_string(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
        info.playerName = "Player";
        info.platform = "oculus";
        info.trackingSystem = "Oculus";
        info.hmd = headset;
        info.controller = Controller();

        auto container = self->get_Container();
        run->transforms = reinterpret_cast<PlayerTransforms*>(container->Resolve(csTypeOf(PlayerTransforms*)));
        run->sabers = reinterpret_cast<SaberManager*>(container->Resolve(csTypeOf(SaberManager*)));
        run->automaticHeight = self->_sceneSetupData && self->_sceneSetupData->playerSpecificSettings->automaticPlayerHeight;
        container->BindInterfacesAndSelfTo(csTypeOf(RecorderTicker*))->FromNewComponentOnRoot()->AsSingle();
        // Made now, or it would never tick
        container->Resolve(csTypeOf(RecorderTicker*));
    }

    MAKE_HOOK_MATCH(PlayerHeightDetectorLateUpdate, &PlayerHeightDetector::LateUpdate, void, PlayerHeightDetector* self) {
        PlayerHeightDetectorLateUpdate(self);
        if (run && run->audio && run->automaticHeight) run->replay.heights.push_back({self->_lastReportedHeight, run->audio->songTime});
    }

    MAKE_HOOK_MATCH(SpawnNote, &BeatmapObjectManager::AddSpawnedNoteController, void, BeatmapObjectManager* self, NoteController* note, NoteSpawnData spawn) {
        SpawnNote(self, note, spawn);
        if (!run) return;
        auto data = note->noteData;
        int color = data->colorType.value__ < 0 ? 3 : data->colorType.value__;
        auto& seen = run->notes[data];
        seen = {};
        seen.event.id = (data->scoringType.value__ + 2) * 10000 + data->lineIndex * 1000 + data->noteLineLayer.value__ * 100 + color * 10 + data->cutDirection.value__;
        seen.event.spawnTime = data->time;
    }

    MAKE_HOOK_MATCH(SpawnObstacle, &BeatmapObjectManager::AddSpawnedObstacleController, void, BeatmapObjectManager* self, ObstacleController* wall, ObstacleSpawnData spawn) {
        SpawnObstacle(self, wall, spawn);
        if (!run || !run->audio || !wall->obstacleData) return;
        auto data = wall->obstacleData;
        WallEvent event;
        event.id = data->lineIndex * 100 + data->type.value__ * 10 + data->width;
        event.spawnTime = run->audio->songTime;
        run->walls[wall] = event;
    }

    MAKE_HOOK_MATCH(NoteWasCut, &BeatmapObjectManager::HandleNoteControllerNoteWasCut, void, BeatmapObjectManager* self, NoteController* note, ByRef<NoteCutInfo> cut) {
        // The note may be gone afterwards
        if (run) if (auto seen = run->notes.find(note->noteData); seen != run->notes.end()) seen->second.cut = ReadCut(cut.heldRef, V(note->noteTransform->position));
        NoteWasCut(self, note, cut);
    }

    static void ScoreFinished(ScoringElement* element) {
        if (!run) return;
        auto data = element->noteData;
        auto found = run->notes.find(data);
        if (found == run->notes.end() || found->second.index < 0) return;
        auto& seen = found->second;
        auto& event = run->replay.notes[seen.index];
        bool bomb = data->colorType == ColorType::None;
        if (il2cpp_utils::try_cast<MissScoringElement>(element)) {
            if (!bomb) event.result = NoteResult::Miss;
        } else if (il2cpp_utils::try_cast<BadCutScoringElement>(element)) {
            event.result = bomb ? NoteResult::Bomb : NoteResult::Bad;
            if (seen.cut) event.cut = *seen.cut;
        } else if (auto good = il2cpp_utils::try_cast<GoodCutScoringElement>(element)) {
            auto buffer = (*good)->_cutScoreBuffer;
            auto counter = buffer->_saberSwingRatingCounter;
            if (seen.cut) event.cut = *seen.cut;
            else event.cut = ReadCut(buffer->noteCutInfo, V(buffer->noteCutInfo.notePosition));
            auto movement = reinterpret_cast<SaberMovementData*>(counter->_saberMovementData);
            event.cut.beforeRating = Swing(counter->beforeCutRating, run->before[movement]);
            event.cut.afterRating = Swing(counter->afterCutRating, run->after[counter]);
            run->before[movement] = 0;
            // The game uses counters again
            run->after[counter] = 0;
        }
    }

    static void HeadEntered(UnityW<ObstacleController> wall) {
        if (!run || run->inWall || !run->audio) return;
        auto found = run->walls.find(wall.unsafePtr());
        if (found == run->walls.end()) return;
        found->second.time = run->audio->songTime;
        run->replay.walls.push_back(found->second);
        run->inWall = true;
    }

    MAKE_HOOK_MATCH(ScoreControllerStart, &ScoreController::Start, void, ScoreController* self) {
        ScoreControllerStart(self);
        if (!run) return;
        self->add_scoringForNoteFinishedEvent(custom_types::MakeDelegate<System::Action_1<ScoringElement*>*>(std::function<void(ScoringElement*)>(ScoreFinished)));
        run->head = self->_playerHeadAndObstacleInteraction;
        run->head->add_headDidEnterObstacleEvent(custom_types::MakeDelegate<System::Action_1<UnityW<ObstacleController>>*>(std::function<void(UnityW<ObstacleController>)>(HeadEntered)));
        run->audio = self->_audioTimeSyncController;
    }

    // Notes are stored in the order the game scores them, which this method decides
    MAKE_HOOK_MATCH(ScoreControllerLateUpdate, &ScoreController::LateUpdate, void, ScoreController* self) {
        auto elements = self->_sortedScoringElementsWithoutMultiplier;
        auto waiting = self->_sortedNoteTimesWithoutScoringElements;
        if (run && elements && waiting && self->_audioTimeSyncController) {
            float now = self->_audioTimeSyncController->songTime;
            float nearest = waiting->get_Count() > 0 ? waiting->get_Item(0) : std::numeric_limits<float>::max();
            for (int i = 0, count = elements->get_Count(); i < count; i++) {
                auto element = elements->get_Item(i);
                if (element->get_time() >= now + 0.15f && element->get_time() <= nearest) break;
                auto data = element->noteData;
                if (il2cpp_utils::try_cast<MissScoringElement>(element) && (data->colorType == ColorType::None || data->scoringType == NoteData::ScoringType::NoScore)) continue;
                auto found = run->notes.find(data);
                if (found == run->notes.end() || found->second.index >= 0) continue;
                found->second.event.eventTime = now;
                found->second.index = static_cast<int>(run->replay.notes.size());
                run->replay.notes.push_back(found->second.event);
            }
        }
        ScoreControllerLateUpdate(self);
    }

    // The game stops counting a swing at 100%. These two work it out beyond that, for the slider scoring of the replay.
    MAKE_HOOK_MATCH(ComputeSwingRating, static_cast<float (SaberMovementData::*)(bool, float)>(&SaberMovementData::ComputeSwingRating), float, SaberMovementData* self, bool overrideAngle, float angle) {
        float result = ComputeSwingRating(self, overrideAngle, angle);
        if (!run) return result;
        auto data = self->_data;
        int length = data.size(), index = self->_nextAddIndex - 1;
        if (index < 0) index += length;
        float start = data[index].time, time = start;
        auto normal = data[index].segmentNormal;
        float rating = SaberSwingRating::BeforeCutStepRating(overrideAngle ? angle : data[index].segmentAngle, 0);
        for (int i = 2; start - time < 0.4f && i < self->_validCount; i++) {
            if (--index < 0) index += length;
            float turned = UnityEngine::Vector3::Angle(data[index].segmentNormal, normal);
            if (turned > 90) break;
            rating += SaberSwingRating::BeforeCutStepRating(data[index].segmentAngle, turned);
            time = data[index].time;
        }
        run->before[self] = rating;
        return result;
    }

    MAKE_HOOK_MATCH(ProcessNewSwingData, &SaberSwingRatingCounter::ProcessNewData, void, SaberSwingRatingCounter* self, BladeMovementDataElement now, BladeMovementDataElement previous, bool previousValid) {
        bool alreadyCut = self->_notePlaneWasCut;
        ProcessNewSwingData(self, now, previous, previousValid);
        if (!run) return;
        float& swing = run->after[self];
        if (!self->_rateAfterCut) return;
        using UnityEngine::Vector3;
        if (!alreadyCut && !self->_notePlane.SameSide(now.topPos, previous.topPos)) {
            swing = SaberSwingRating::AfterCutStepRating(
                Vector3::Angle(Vector3::op_Subtraction(self->_cutTopPos, self->_cutBottomPos), Vector3::op_Subtraction(self->_afterCutTopPos, self->_afterCutBottomPos)), 0);
        } else {
            swing += SaberSwingRating::AfterCutStepRating(now.segmentAngle, Vector3::Angle(now.segmentNormal, self->_cutPlaneNormal));
        }
    }

    MAKE_HOOK_MATCH(BeatMapStart, &BeatmapObjectSpawnController::Start, void, BeatmapObjectSpawnController* self) {
        BeatMapStart(self);
        if (run) run->replay.info.jumpDistance = self->_variableMovementDataProvider->get_jumpDistance();
    }

    MAKE_HOOK_MATCH(LevelPause, &PauseMenuManager::ShowMenu, void, PauseMenuManager* self) {
        LevelPause(self);
        if (!run || !run->audio) return;
        run->pause = Pause{0, run->audio->songTime};
        run->pausedAt = Clock::now();
    }

    MAKE_HOOK_MATCH(LevelUnpause, &PauseMenuManager::HandleResumeFromPauseAnimationDidFinish, void, PauseMenuManager* self) {
        LevelUnpause(self);
        if (!run || !run->pause) return;
        run->pause->duration = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - run->pausedAt).count();
        run->replay.pauses.push_back(*run->pause);
        run->pause.reset();
    }

    /// Where the saber sits in the hand: what the player's controller settings do
    static Pose Offset(Saber* saber) {
        auto controller = saber->gameObject->GetComponentInParent<VRController*>();
        auto origin = controller ? controller->transform->parent : nullptr;
        if (!origin) return {};
        UnityEngine::Vector3 position;
        UnityEngine::Quaternion rotation;
        controller->_vrPlatformHelper->GetNodePose(controller->_node, controller->_nodeIdx, byref(position), byref(rotation));
        Quat originTurn = Q(origin->rotation), turn = originTurn * Q(rotation);
        Vec3 at = V(origin->position) + Rotate(originTurn, V(position));
        return {Rotate(Inverse(turn), V(saber->_handleTransform->position) - at), Inverse(turn) * Q(saber->_handleTransform->rotation)};
    }

    static bool Alive(UnityEngine::Transform* t) { return t && t->m_CachedPtr.m_value && t->gameObject->activeInHierarchy; }

    static int Drawn(UnityEngine::Transform* t) {
        int count = 0;
        for (auto renderer : t->GetComponentsInChildren<UnityEngine::Renderer*>(false)) if (renderer->enabled) count++;
        return count;
    }

    static std::string Plain(std::string name) {
        if (auto at = name.find("(Clone)"); at != std::string::npos) name.erase(at);
        while (!name.empty() && name.back() == ' ') name.pop_back();
        return name;
    }

    static Pose Relative(Pose hand, Pose seen) {
        Quat back = Inverse(hand.rotation);
        return {Rotate(back, seen.position - hand.position), back * seen.rotation};
    }

    /// Where the hand would have to be for the visual to be where it is
    static Pose HandFor(Pose seen, Pose rest) {
        Quat turn = seen.rotation * Inverse(rest.rotation);
        return {seen.position - Rotate(turn, rest.position), turn};
    }

    /// The part of the saber or of its controller that draws the most, other than the other hand's saber
    static Visual FindVisual(Saber* saber, Saber* other, Pose hand, std::function<Pose(UnityEngine::Transform*)> const& pose) {
        Visual best;
        int most = 0;
        auto look = [&](UnityEngine::Transform* parent) {
            if (!parent) return;
            for (int i = 0, n = parent->childCount; i < n; i++) {
                auto child = parent->GetChild(i);
                if (!Alive(child) || child == other->transform || child->IsChildOf(other->transform)) continue;
                // The saber itself only counts through its parts
                if (child == saber->transform) continue;
                int drawn = Drawn(child);
                if (drawn > most) { most = drawn; best.transform = child; }
            }
        };
        look(saber->transform);
        look(saber->transform->parent);
        if (best.transform) {
            best.rest = Relative(hand, pose(best.transform));
            best.name = Plain(static_cast<std::string>(best.transform->gameObject->name));
        }
        return best;
    }

    /// The visual for this hand now. A trick mod may hide it and throw a copy, which nothing in the hand holds
    static UnityEngine::Transform* Shown(Run& run, int side) {
        auto& visual = run.visuals[side];
        if (Alive(visual.transform) && Drawn(visual.transform)) return visual.transform;
        if (Alive(visual.copy) && Drawn(visual.copy)) return visual.copy;
        // Looking through every object is slow: a few times a second
        if (visual.name.empty() || run.looked++ % 6) return nullptr;
        visual.copy = nullptr;
        for (auto renderer : UnityEngine::Object::FindObjectsOfType<UnityEngine::Renderer*>()) {
            for (UnityEngine::Transform* t = renderer->transform; t; t = t->parent) {
                if (t == visual.transform || t == run.visuals[1 - side].transform || t == run.visuals[1 - side].copy) break;
                if (Plain(static_cast<std::string>(t->gameObject->name)) == visual.name) { visual.copy = t; break; }
            }
            if (visual.copy) break;
        }
        return Alive(visual.copy) ? visual.copy : nullptr;
    }

    /// Keeps where the saber is drawn when that isn't the hand: more than 1 cm or about 2 degrees from where it sits
    static void TrackTrick(Run& run, int side, float time, Pose hand, std::function<Pose(UnityEngine::Transform*)> const& pose) {
        auto shown = Shown(run, side);
        if (!shown) return;
        auto seen = HandFor(pose(shown), run.visuals[side].rest);
        auto d = seen.position - hand.position;
        float alike = std::abs(seen.rotation.x * hand.rotation.x + seen.rotation.y * hand.rotation.y + seen.rotation.z * hand.rotation.z + seen.rotation.w * hand.rotation.w);
        auto& tricks = run.tricks[side];
        bool away = Dot(d, d) > 1e-4f || alike < 0.99985f;
        bool going = !tricks.empty() && time - tricks.back().times.back() < 0.1f;
        if (!away) {
            // Back in the hand: one more pose there, so the viewer brings it back smoothly
            if (going && tricks.back().poses.size() > 1 && tricks.back().times.back() < time) { tricks.back().times.push_back(time); tricks.back().poses.push_back(hand); }
            return;
        }
        // At most 20 minutes of tricks at 90 a second, per hand
        if (!going) {
            if (tricks.size() >= 4000) return;
            tricks.push_back({});
            tricks.back().times.push_back(time);
            tricks.back().poses.push_back(hand);
        }
        if (tricks.back().times.size() > 120000) return;
        tricks.back().times.push_back(time);
        tricks.back().poses.push_back(seen);
    }

    void RecorderTicker::LateTick() {
        if (!run || !run->sabers || !run->audio) return;
        if (!run->pause) {
            auto origin = run->transforms->_originParentTransform;
            Quat back = Inverse(Q(origin->rotation));
            auto pose = [&](UnityEngine::Transform* t) { return Pose{V(origin->InverseTransformPoint(t->position)), back * Q(t->rotation)}; };
            float delta = UnityEngine::Time::get_deltaTime();
            Pose left = pose(run->sabers->leftSaber->transform), right = pose(run->sabers->rightSaber->transform);
            run->replay.frames.push_back({run->audio->songTime, delta > 0 ? static_cast<int32_t>(1 / delta) : 0, pose(run->transforms->_headTransform), left, right});
            // ReeSabers and other saber mods put their sabers in place in the first frames: then it is known what draws each one
            if (run->ticks > 20 && run->ticks % 90 == 21 && (!run->visuals[0].transform || !run->visuals[1].transform)) {
                if (!run->visuals[0].transform) run->visuals[0] = FindVisual(run->sabers->leftSaber, run->sabers->rightSaber, left, pose);
                if (!run->visuals[1].transform) run->visuals[1] = FindVisual(run->sabers->rightSaber, run->sabers->leftSaber, right, pose);
            }
            if (run->visuals[0].transform) TrackTrick(*run, 0, run->audio->songTime, left, pose);
            if (run->visuals[1].transform) TrackTrick(*run, 1, run->audio->songTime, right, pose);
        }
        if (run->inWall && run->head->_intersectingObstacles->Count == 0) {
            run->replay.walls.back().exitTime = run->audio->songTime;
            run->inWall = false;
        }
        // The controllers need a few frames to be tracked
        if (run->ticks++ > 10 && !run->offsets) {
            run->replay.leftOffset = Offset(run->sabers->leftSaber);
            run->replay.rightOffset = Offset(run->sabers->rightSaber);
            run->offsets = true;
        }
    }

    void Install() {
        char model[PROP_VALUE_MAX];
        if (__system_property_get("ro.product.model", model) > 0) headset = model;
        INSTALL_HOOK(logger, ProcessResultsSolo);
        INSTALL_HOOK(logger, ProcessResultsMultiplayer);
        INSTALL_HOOK(logger, GameplayCoreInstall);
        INSTALL_HOOK(logger, PlayerHeightDetectorLateUpdate);
        INSTALL_HOOK(logger, SpawnNote);
        INSTALL_HOOK(logger, SpawnObstacle);
        INSTALL_HOOK(logger, NoteWasCut);
        INSTALL_HOOK(logger, ScoreControllerStart);
        INSTALL_HOOK(logger, ScoreControllerLateUpdate);
        INSTALL_HOOK(logger, ComputeSwingRating);
        INSTALL_HOOK(logger, ProcessNewSwingData);
        INSTALL_HOOK(logger, BeatMapStart);
        INSTALL_HOOK(logger, LevelPause);
        INSTALL_HOOK(logger, LevelUnpause);
    }
}
