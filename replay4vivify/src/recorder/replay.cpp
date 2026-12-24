#include "recorder/replay.hpp"

#include <cstring>

namespace Recorder {
    namespace {
        struct Writer {
            std::string out;

            template <class T>
            void Raw(T value) {
                char bytes[sizeof(T)];
                std::memcpy(bytes, &value, sizeof(T));
                out.append(bytes, sizeof(T));
            }
            void Put(int32_t v) { Raw(v); }
            void Put(int64_t v) { Raw(v); }
            void Put(float v) { Raw(v); }
            void Put(bool v) { out.push_back(v ? 1 : 0); }
            void Put(std::string const& v) {
                Put(static_cast<int32_t>(v.size()));
                out += v;
            }
            void Put(Vec3 const& v) { Put(v.x); Put(v.y); Put(v.z); }
            void Put(Quat const& v) { Put(v.x); Put(v.y); Put(v.z); Put(v.w); }
            void Put(Pose const& v) { Put(v.position); Put(v.rotation); }
            void Put(Frame const& v) { Put(v.time); Put(v.fps); Put(v.head); Put(v.left); Put(v.right); }
            void Put(HeightEvent const& v) { Put(v.height); Put(v.time); }
            void Put(Pause const& v) { Put(v.duration); Put(v.time); }
            void Put(WallEvent const& v) { Put(v.id); Put(v.exitTime); Put(v.time); Put(v.spawnTime); }
            void Put(NoteEvent const& v) {
                Put(v.id); Put(v.eventTime); Put(v.spawnTime); Put(static_cast<int32_t>(v.result));
                if (v.result != NoteResult::Good && v.result != NoteResult::Bad) return;
                auto const& c = v.cut;
                Put(c.speedOk); Put(c.directionOk); Put(c.saberTypeOk); Put(c.tooSoon);
                // The lowest bit of the speed says on which side of the centre the cut went
                uint32_t speed;
                std::memcpy(&speed, &c.saberSpeed, 4);
                Raw(c.distancePositive ? speed | 1u : speed & ~1u);
                Put(c.saberDirection); Put(c.saberType); Put(c.timeDeviation); Put(c.directionDeviation);
                Put(c.point); Put(c.normal); Put(c.distanceToCenter); Put(c.angle); Put(c.beforeRating); Put(c.afterRating);
            }
            template <class T>
            void Put(std::vector<T> const& list) {
                Put(static_cast<int32_t>(list.size()));
                for (auto const& item : list) Put(item);
            }
            void Put(ReplayInfo const& v) {
                for (auto text : {&v.version, &v.gameVersion, &v.timestamp, &v.playerId, &v.playerName, &v.platform, &v.trackingSystem, &v.hmd, &v.controller,
                                  &v.hash, &v.songName, &v.mapper, &v.difficulty}) Put(*text);
                Put(v.score); Put(v.mode); Put(v.environment); Put(v.modifiers); Put(v.jumpDistance); Put(v.leftHanded); Put(v.height);
                Put(v.startTime); Put(v.failTime); Put(v.speed);
            }
            void Section(char id) { out.push_back(id); }
        };
    }

    std::string EncodeBsor(Replay const& replay) {
        Writer w;
        w.out.reserve(replay.frames.size() * 92 + replay.notes.size() * 100 + 1024);
        w.Put(static_cast<int32_t>(0x442d3d69));
        w.Section(1);
        w.Section(0); w.Put(replay.info);
        w.Section(1); w.Put(replay.frames);
        w.Section(2); w.Put(replay.notes);
        w.Section(3); w.Put(replay.walls);
        w.Section(4); w.Put(replay.heights);
        w.Section(5); w.Put(replay.pauses);
        w.Section(6); w.Put(replay.leftOffset); w.Put(replay.rightOffset);
        w.Section(7); w.Put(static_cast<int32_t>(0));
        return std::move(w.out);
    }
}
