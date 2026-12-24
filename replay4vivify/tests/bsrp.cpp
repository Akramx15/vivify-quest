// Packs and unpacks a recording, and tries damaged files
#include <cstdio>
#include <stdexcept>
#include <string>

#include "recorder/bsrp.hpp"
#include "recorder/replay.hpp"

static int failed = 0;
static void Check(bool good, char const* what) {
    std::printf("%s: %s\n", good ? "ok" : "FAILED", what);
    failed += !good;
}

template <class T>
static bool Throws(T&& action) {
    try {
        action();
        return false;
    } catch (std::runtime_error const&) {
        return true;
    }
}

int main() {
    using namespace Recorder;
    Replay replay;
    replay.info.songName = "Song";
    replay.info.timestamp = "1700000000";
    for (int i = 0; i < 5000; i++)
        replay.frames.push_back({i / 90.f, 90, {}, {{(float) i, 0, 0}, {}}, {}});
    auto bsor = EncodeBsor(replay);
    auto file = WriteBsrp({{"INFO", "{}"}, {"BSOR", bsor}, {"ENVR", "{\"a\":1}"}});
    Check(IsBsrp(file) && !IsBsrp(bsor), "tells the formats apart");
    Check(file.size() < bsor.size(), "is smaller than the recording");
    Check(ReadBsrpSection(file, "BSOR") == bsor, "the recording comes back whole");
    Check(ReadBsrpSection(file, "INFO") == "{}" && ReadBsrpSection(file, "ENVR") == "{\"a\":1}", "so do small sections");
    Check(Throws([&] { ReadBsrpSection(file, "REES"); }), "a missing section");
    int quiet = 0;
    for (size_t length = 0; length < file.size() - 20; length += 97)
        quiet += !Throws([&] { ReadBsrpSection(file.substr(0, length), "ENVR"); });
    Check(quiet == 0, "cut off files");
    auto broken = file;
    broken[400] ^= 1;
    Check(Throws([&] { ReadBsrpSection(broken, "BSOR"); }), "a changed byte");
    return failed;
}
