#pragma once

// Log relay warning (0.17.1). In the main menu, the level list and the
// results screen -- never the pause menu or a level -- a popup says when the
// Send Logs relay is overloaded, down or starting up. Each state is shown once
// until the relay is healthy again.
namespace Vivify::RelayWarning {

void InstallHooks();

}  // namespace Vivify::RelayWarning
