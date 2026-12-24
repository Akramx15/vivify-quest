#pragma once
// The recording and its BSOR form. Field order and layout follow BeatLeader's beatleader-qmod (MIT, see THIRD_PARTY.md).
#include <cstdint>
#include <string>
#include <vector>

namespace Recorder {
    struct Vec3 { float x = 0, y = 0, z = 0; };
    struct Quat { float x = 0, y = 0, z = 0, w = 1; };
    struct Pose { Vec3 position; Quat rotation; };

    struct ReplayInfo {
        std::string version, gameVersion, timestamp;
        std::string playerId, playerName, platform;
        std::string trackingSystem, hmd, controller;
        std::string hash, songName, mapper, difficulty;
        int32_t score = 0;
        std::string mode, environment, modifiers;
        float jumpDistance = 0;
        bool leftHanded = false;
        float height = 0;
        float startTime = 0, failTime = 0, speed = 0;
    };

    struct Frame {
        float time;
        int32_t fps;
        Pose head, left, right;
    };

    struct CutInfo {
        bool speedOk = false, directionOk = false, saberTypeOk = false, tooSoon = false;
        float saberSpeed = 0;
        bool distancePositive = false;
        Vec3 saberDirection;
        int32_t saberType = 0;
        float timeDeviation = 0, directionDeviation = 0;
        Vec3 point, normal;
        float distanceToCenter = 0, angle = 0, beforeRating = 0, afterRating = 0;
    };

    enum class NoteResult : int32_t { Good = 0, Bad = 1, Miss = 2, Bomb = 3 };

    struct NoteEvent {
        int32_t id = 0;
        float spawnTime = 0, eventTime = 0;
        NoteResult result = NoteResult::Good;
        CutInfo cut;
    };

    /// `exitTime` is the field BSOR calls energy: BeatLeader's recorder stores the time the head left the wall there.
    struct WallEvent { int32_t id = 0; float exitTime = 0, time = 0, spawnTime = 0; };
    struct HeightEvent { float height, time; };
    struct Pause { int64_t duration = 0; float time = 0; };

    struct Replay {
        ReplayInfo info;
        std::vector<Frame> frames;
        std::vector<NoteEvent> notes;
        std::vector<WallEvent> walls;
        std::vector<HeightEvent> heights;
        std::vector<Pause> pauses;
        Pose leftOffset, rightOffset;
    };

    std::string EncodeBsor(Replay const& replay);
}
