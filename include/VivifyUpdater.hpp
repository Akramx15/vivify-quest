#pragma once

#include <functional>
#include <string>
#include <vector>

namespace Vivify::Updater {

// Where an update comes from (0.15.12).
enum class Channel {
  Stable,   // the latest numbered GitHub release
  Nightly,  // the rolling `nightly` pre-release (nightly.yml)
  Dev,      // the latest build of main (build.yml's artifact, through nightly.link)
  Version,  // one numbered release, by tag
};

// Downloads the chosen build and puts its library in place of this one, for
// the next start of the game. On a worker thread; `status` is called on the
// main thread with progress and the outcome. Refused when the build needs a
// version of another mod that is not installed. `tag` is used with
// Channel::Version only.
void Install(Channel channel, std::string const& tag, std::function<void(std::string const&)> status);

// The numbered releases that can be installed (0.13.5 and later), newest
// first, on the main thread; empty with `error` set on failure.
void ListVersions(std::function<void(std::vector<std::string> const& tags, std::string const& error)> done);

bool Busy();

// "Replace Replay With Replay4Vivify" (0.16.12). On: Metalit's Replay is
// switched off (its library moved to Mods/Vivify/DisabledMods) and
// Replay4Vivify switched on, downloaded from this version's release if it is
// not installed. Off: Replay back on, if Vivify switched it off, and then
// Replay4Vivify off, so the two never load together. Takes effect at the next
// start. `status` is called on the main thread.
void SetReplayReplaced(bool replace, std::function<void(std::string const&)> status);
// At launch: with the setting on, a Replay installed again since is switched
// off again; with it off and both installed, the log says so.
void KeepReplayChoice(bool replace);
// Whether this build has a Replay4Vivify (the 1.40.8 full build).
bool Replay4VivifyAvailable();

}  // namespace Vivify::Updater
