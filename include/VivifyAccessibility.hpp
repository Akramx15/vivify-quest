#pragma once

#include <string>

// Accessibility (0.17.0): a photosensitivity warning before maps with many
// screen effects, and two vertigo aids (the game's own runway kept under the
// player; a 96-120 Hz refresh rate during Vivify maps).
namespace Vivify::Accessibility {

// A level was selected in the menu: scans its charts for screen effects in
// the background and, past the threshold and with no answer kept for the map,
// holds the play button and asks.
void OnLevelSelected(std::string const& levelPath);
// Once a frame during a Vivify level.
void LevelFrame();
// The level ended: the refresh rate goes back to what it was.
void LevelEnded();

// What a chart's screen effects come to (exposed for tests and the log).
struct FlashStats {
  int blits = 0;          // Blit events in the busiest difficulty
  int peakInTwoSeconds = 0;  // most Blit events starting within any 2 seconds
};
// Reads one difficulty file's custom events (v2, v3 and v4 layouts).
FlashStats ScanChartText(std::string const& text, float beatsPerMinute);
bool NeedsWarning(FlashStats const& stats);

}  // namespace Vivify::Accessibility
