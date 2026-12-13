// Host tests for src/VivifyReplaySwap.cpp. Build and run with:
//   g++ -std=c++20 -O1 -g -fsanitize=address,undefined -I include -o /tmp/replayswap \
//       tools/replayswap/main.cpp src/VivifyReplaySwap.cpp && /tmp/replayswap
#include "VivifyReplaySwap.hpp"

#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
namespace rs = Vivify::ReplaySwap;

namespace {

int failures = 0;
int passes = 0;

void Check(bool ok, std::string const& what) {
  if (ok) {
    passes++;
    return;
  }
  failures++;
  std::printf("FAIL %s\n", what.c_str());
}

void Write(fs::path const& path, std::string const& text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::trunc) << text;
}

std::string Read(fs::path const& path) {
  std::ifstream in(path);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

int main() {
  fs::path const root = fs::temp_directory_path() / ("replayswap-" + std::to_string(::getpid()));
  fs::path const loader = root / "Modloader";
  fs::path const off = root / "Mods/Vivify/DisabledMods";
  fs::create_directories(loader / "mods");
  fs::create_directories(loader / "early_mods");
  std::string const L = loader.string(), D = off.string();

  // Both installed, as the updater left many headsets.
  Write(loader / "mods" / rs::kReplayLibrary, "replay");
  Write(loader / "mods" / rs::kForkLibrary, "fork");
  auto o = rs::Inspect(L, D);
  Check(o.replayOn && o.forkOn && !o.replayKept, "inspect both");

  o = rs::UseReplay4Vivify(L, D);
  Check(o.error.empty(), "replace: no error");
  Check(!o.replayOn && o.forkOn && o.replayKept, "replace: Replay off, fork on, Replay kept");
  Check(Read(off / "mods" / rs::kReplayLibrary) == "replay", "replace: Replay kept as it was");
  Check(o.moved.size() == 1, "replace: one move");

  // Again: nothing to do.
  o = rs::UseReplay4Vivify(L, D);
  Check(o.moved.empty() && !o.replayOn && o.forkOn, "replace twice changes nothing");

  // Back: Replay on, fork off (not both).
  o = rs::UseReplay(L, D);
  Check(o.error.empty() && o.replayOn && !o.forkOn && !o.replayKept, "restore: Replay on, fork off");
  Check(Read(loader / "mods" / rs::kReplayLibrary) == "replay", "restore: same file");
  Check(fs::exists(off / "mods" / rs::kForkLibrary), "restore: fork kept");

  // Replace again: the kept fork comes back, no download needed.
  o = rs::UseReplay4Vivify(L, D);
  Check(!o.replayOn && o.forkOn && o.replayKept && o.moved.size() == 2, "replace again brings the fork back");

  // A mod manager installed Replay again while it was off: switched off again,
  // and the newer copy is the one kept.
  Write(loader / "mods" / rs::kReplayLibrary, "replay v2");
  o = rs::UseReplay4Vivify(L, D);
  Check(!o.replayOn && Read(off / "mods" / rs::kReplayLibrary) == "replay v2", "reinstalled Replay off again");

  // Restore when Replay was installed again meanwhile: the installed one
  // stays, the kept one is dropped.
  Write(loader / "mods" / rs::kReplayLibrary, "replay v3");
  o = rs::UseReplay(L, D);
  Check(o.replayOn && !o.replayKept && Read(loader / "mods" / rs::kReplayLibrary) == "replay v3",
        "restore keeps the newer install");
  Check(!o.forkOn, "restore: fork off");

  // Only the fork, no Replay ever: restore changes nothing.
  fs::remove_all(root);
  fs::create_directories(loader / "mods");
  Write(loader / "mods" / rs::kForkLibrary, "fork");
  o = rs::UseReplay(L, D);
  Check(o.moved.empty() && o.forkOn && !o.replayOn, "no Replay: fork stays");

  // Only Replay: replace says the fork still has to be installed.
  fs::remove_all(root);
  fs::create_directories(loader / "mods");
  Write(loader / "mods" / rs::kReplayLibrary, "replay");
  o = rs::UseReplay4Vivify(L, D);
  Check(!o.replayOn && !o.forkOn && o.replayKept, "only Replay: fork to install");

  // Replay as an early mod, under another file name.
  fs::remove_all(root);
  fs::create_directories(loader / "mods");
  fs::create_directories(loader / "early_mods");
  Write(loader / "early_mods" / "libreplay_v2.so", "early");
  o = rs::UseReplay4Vivify(L, D, "libreplay_v2.so");
  Check(!o.replayOn && fs::exists(off / "early_mods" / "libreplay_v2.so"), "early mod, other name");
  o = rs::UseReplay(L, D, "libreplay_v2.so");
  Check(o.replayOn && fs::exists(loader / "early_mods" / "libreplay_v2.so"), "early mod back where it was");

  fs::remove_all(root);
  std::printf("replay swap: %d passed, %d failed\n", passes, failures);
  return failures == 0 ? 0 : 1;
}
