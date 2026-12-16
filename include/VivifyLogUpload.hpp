#pragma once
// Vivify diagnostic uploads. Automatic uploads send new log data after each
// level ends (and once on startup for retry); the main-menu action sends the
// complete available log files, up to twice the automatic byte budget.

#include <functional>
#include <string>

namespace Vivify::LogUpload {

// How the log relay last answered (0.17.1): a health check from the menus,
// or an upload. The menus warn when it is overloaded, down or starting.
enum class RelayStatus { Unknown, Ok, Overloaded, Down, Starting };

// Ask the relay how it is, in the background, at most every five minutes.
// Does nothing when Send Logs is off or the build has no relay address.
void CheckRelayStatus();
RelayStatus CurrentRelayStatus();
// Called (from any thread) whenever the status changes.
void SetRelayStatusListener(std::function<void()> listener);

// Configure the uploader and make the startup retry.
void StartIfEnabled(std::string const& directory, std::string const& relayUrl, std::string const& version,
                    bool lite);

// Send all available Vivify logs, up to twice the automatic upload budget.
void UploadManual();

// Send newly written log data after a level ends or is quit.
void UploadAfterLevelEnd();

}  // namespace Vivify::LogUpload
