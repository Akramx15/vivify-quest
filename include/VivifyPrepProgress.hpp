#pragma once

#include <string>

// A progress bar for getting a Vivify map ready (0.17.0), where SongCore shows
// its "Loading songs" bar: which step it is on (download, conversion, shader
// check, PC shader download, shader preparation), how far that step has got,
// and "Ready" when the play button comes back. Before, the steps only showed
// as the greyed play button's hover text.
namespace Vivify::PrepProgress {

enum class Step { Download, Convert, CheckShaders, DownloadPcShaders, PrepareShaders };

// fraction: 0..1 for this step, or below 0 when it cannot be known.
void Show(Step step, float fraction, std::string const& detail = {});
// The map is ready to play: "Ready" for a moment, then the bar goes.
void Done();
// The map cannot be played: the reason for a few seconds, then the bar goes.
void Fail(std::string const& why);
// "Convert All PC Bundles" (0.17.1): the whole pass on the same bar.
void ShowBulk(float overall, std::string const& header, std::string const& detail);
void FinishBulk(std::string const& status);
// Once a frame, menu included: conversion progress and the bar's timers.
void Tick();

}  // namespace Vivify::PrepProgress
