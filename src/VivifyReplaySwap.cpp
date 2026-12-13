#include "VivifyReplaySwap.hpp"

#include <filesystem>

namespace Vivify::ReplaySwap {
namespace {

namespace fs = std::filesystem;

constexpr char const* kFolders[] = {"mods", "early_mods"};

// Renamed, or copied and removed when the two are on different file systems.
// A library already at `to` is replaced: it is an older copy of the same mod.
bool Move(fs::path const& from, fs::path const& to, Outcome& outcome, std::string const& label) {
  std::error_code ec;
  fs::create_directories(to.parent_path(), ec);
  ec.clear();
  fs::rename(from, to, ec);
  if (ec) {
    ec.clear();
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    if (!ec) fs::remove(from, ec);
    if (ec) {
      if (outcome.error.empty()) outcome.error = "could not move " + from.string() + ": " + ec.message();
      return false;
    }
  }
  outcome.moved.push_back(label);
  return true;
}

bool Exists(fs::path const& path) {
  std::error_code ec;
  return fs::is_regular_file(path, ec);
}

void Fill(std::string const& modloaderDir, std::string const& disabledDir, std::string const& replayLibrary,
          Outcome& outcome) {
  outcome.replayOn = outcome.forkOn = outcome.replayKept = false;
  for (char const* folder : kFolders) {
    outcome.replayOn = outcome.replayOn || Exists(fs::path(modloaderDir) / folder / replayLibrary);
    outcome.forkOn = outcome.forkOn || Exists(fs::path(modloaderDir) / folder / kForkLibrary);
    outcome.replayKept = outcome.replayKept || Exists(fs::path(disabledDir) / folder / replayLibrary);
  }
}

// Every loader folder's copy of `library` moved into the disabled folder.
void SwitchOff(std::string const& modloaderDir, std::string const& disabledDir, std::string const& library,
               Outcome& outcome) {
  for (char const* folder : kFolders) {
    fs::path const on = fs::path(modloaderDir) / folder / library;
    if (Exists(on)) Move(on, fs::path(disabledDir) / folder / library, outcome, std::string(folder) + "/" + library + " -> off");
  }
}

// The disabled folder's copies moved back, unless the loader folder already
// has one (installed again since): that newer one stays, the kept one goes.
void SwitchOn(std::string const& modloaderDir, std::string const& disabledDir, std::string const& library,
              Outcome& outcome) {
  for (char const* folder : kFolders) {
    fs::path const off = fs::path(disabledDir) / folder / library;
    if (!Exists(off)) continue;
    fs::path const on = fs::path(modloaderDir) / folder / library;
    if (Exists(on)) {
      std::error_code ec;
      fs::remove(off, ec);
      continue;
    }
    std::error_code ec;
    if (!fs::is_directory(on.parent_path(), ec)) continue;  // no such loader folder here
    Move(off, on, outcome, std::string(folder) + "/" + library + " -> on");
  }
}

}  // namespace

Outcome Inspect(std::string const& modloaderDir, std::string const& disabledDir, std::string const& replayLibrary) {
  Outcome outcome;
  Fill(modloaderDir, disabledDir, replayLibrary, outcome);
  return outcome;
}

Outcome UseReplay4Vivify(std::string const& modloaderDir, std::string const& disabledDir,
                         std::string const& replayLibrary) {
  Outcome outcome;
  SwitchOff(modloaderDir, disabledDir, replayLibrary, outcome);
  SwitchOn(modloaderDir, disabledDir, kForkLibrary, outcome);
  Fill(modloaderDir, disabledDir, replayLibrary, outcome);
  return outcome;
}

Outcome UseReplay(std::string const& modloaderDir, std::string const& disabledDir, std::string const& replayLibrary) {
  Outcome outcome;
  SwitchOn(modloaderDir, disabledDir, replayLibrary, outcome);
  Fill(modloaderDir, disabledDir, replayLibrary, outcome);
  if (outcome.replayOn && outcome.forkOn) SwitchOff(modloaderDir, disabledDir, kForkLibrary, outcome);
  Fill(modloaderDir, disabledDir, replayLibrary, outcome);
  return outcome;
}

}  // namespace Vivify::ReplaySwap
