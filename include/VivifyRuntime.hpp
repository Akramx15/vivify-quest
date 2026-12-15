#pragma once
#include <functional>
#include <string>

namespace Vivify {
void LateLoad();
void RefreshMultipassRendering();
void RefreshIsolationSettings();

// The selected Vivify map's song folder path, empty when the selected level is
// not a Vivify map.
std::string SelectedVivifyMapPath();
// Chooses the selected map's bundle again, after its Windows-bundle choice
// changed. Does nothing during a level.
void ReselectSelectedMap();

// Progress of a bulk PC->Android bundle conversion pass.
struct BulkConversionProgress {
  int levelsScanned = 0;
  int levelsTotal = 0;
  int converted = 0;
  int alreadyDone = 0;
  int failed = 0;
  bool finished = false;
  // Shaders converted so far in the map being converted (0.17.0), so the bar
  // moves within a map and not only between maps.
  int shadersDone = 0;
  int shadersTotal = 0;
  bool inMap = false;  // the map levelsScanned counts is still converting
  // Name of the song folder currently being worked on, or a closing summary
  // once finished is true.
  std::string status;
};

// Converts every installed custom level that has a PC-built Vivify bundle and
// no Android one, without needing the level to be selected or playable.
//
// A map whose only bundle is a PC build has its play button disabled, so there
// is otherwise no way to reach it -- this is the escape hatch for that.
// Work happens on a background thread; onProgress is invoked on the main thread
// and is called a final time with finished == true.
// Converts every installed custom level's PC bundle that has no Android bundle.
//
// With force=true, a level whose conversion is already cached is converted
// again and the cached file replaced. That matters because a cached bundle is
// keyed on the *source* bundle's identity, so a conversion produced by an older
// (or buggier) version of the converter is reused indefinitely -- there is
// otherwise no way to pick up converter fixes short of deleting the cache
// directory by hand.
void StartBulkPcBundleConversion(std::function<void(BulkConversionProgress const&)> onProgress,
                                 bool force = false);

// True while a bulk pass started by StartBulkPcBundleConversion is running.
bool IsBulkPcBundleConversionRunning();

// Tells the bulk pass whether a song is playing; it pauses between bundles
// while one is.
void SetSongPlaying(bool playing);

// "Reset Vivify (clean slate)": deletes every converted bundle and crash-guard
// note (the whole ConvertedBundles folder), and the PC bundles Vivify
// downloaded into Quest maps' song folders (it downloads them again when
// needed), after unloading whatever is loaded. Runs off the main thread;
// onDone gets a one-line summary on the main thread. Refused while a bulk
// conversion is running.
void ResetToCleanSlate(std::function<void(std::string const&)> onDone);

// "Redownload All Vivify Maps": writes the installed Vivify maps (BeatSaver
// key, song hash, folder, song name) to VivifyMaps.txt, deletes the converted
// bundle cache, then downloads each map from BeatSaver again and puts it in
// place of its folder, so every Vivify map is back to exactly what its mapper
// uploaded. A map's old folder is deleted only once its fresh copy has
// downloaded and extracted, so a failed download never loses a map; the list
// file records the outcome of each. Runs off the main thread; onStatus gets
// progress and a final summary on the main thread. Refused while a bulk
// conversion or reset is running.
void RedownloadVivifyMaps(std::function<void(std::string const&)> onStatus);

// The list RedownloadVivifyMaps writes.
std::string VivifyMapsListPath();
}
