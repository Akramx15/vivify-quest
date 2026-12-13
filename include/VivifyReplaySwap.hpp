#pragma once

// "Replace Replay With Replay4Vivify" (0.16.12), kept free of Unity so the
// host tests (tools/replayswap) can check it.
//
// Metalit's Replay ("replay", libreplay.so) and its fork for Vivify,
// Replay4Vivify ("replay4vivify", libreplay4vivify.so), hook the same parts of
// the game; with both loaded, each adds its buttons and its render camera, and
// a render draws wrong. Only one should load. A mod is switched off by moving
// its library out of the loader's folders (Modloader/mods, Modloader/early_mods)
// into a folder of Vivify's, keeping the folder it came from, and switched
// back on by moving it back. It takes effect at the next start of the game:
// the loader runs copies it makes at launch.

#include <string>
#include <vector>

namespace Vivify::ReplaySwap {

inline constexpr char const* kReplayLibrary = "libreplay.so";
inline constexpr char const* kForkLibrary = "libreplay4vivify.so";

struct Outcome {
  std::vector<std::string> moved;  // "mods/libreplay.so -> off", for the log
  bool replayOn = false;           // Replay's library is in a loader folder now
  bool forkOn = false;             // Replay4Vivify's is
  bool replayKept = false;         // Replay is switched off and kept to switch back on
  std::string error;               // a move that failed
};

// What is in place now, changing nothing.
Outcome Inspect(std::string const& modloaderDir, std::string const& disabledDir,
                std::string const& replayLibrary = kReplayLibrary);

// Replay off, Replay4Vivify back on if Vivify had switched it off. Whether
// Replay4Vivify then still has to be installed is `!forkOn`.
Outcome UseReplay4Vivify(std::string const& modloaderDir, std::string const& disabledDir,
                         std::string const& replayLibrary = kReplayLibrary);

// Back as it was: Replay on again if Vivify switched it off, and then
// Replay4Vivify off, so the two are not loaded together. With no Replay kept,
// nothing changes (Replay4Vivify stays the replay mod).
Outcome UseReplay(std::string const& modloaderDir, std::string const& disabledDir,
                  std::string const& replayLibrary = kReplayLibrary);

}  // namespace Vivify::ReplaySwap
