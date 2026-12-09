#pragma once

// What the mod accepts from the network, kept free of Unity and WebUtils so the
// host tests (tools/netpolicy) can check it.
//
// Bundles are fetched in two steps: a metadata request to the bundle repository
// returns a `downloadUrl`, and that URL is then fetched as-is. The repository's
// answer is the only thing deciding where the second request goes, so it is
// held to the same rules as a URL written in this code: HTTPS only, a real
// host, no credentials, no whitespace or control characters.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace Vivify::NetPolicy {

// Largest bundle the mod will save. The download is held in memory whole
// before it is written, and the biggest Vivify bundles in the wild are a few
// hundred MB; a larger answer is refused rather than written next to a map.
inline constexpr uint64_t kMaxBundleDownloadBytes = 1024ull * 1024 * 1024;

// Largest map zip "Redownload All Vivify Maps" will extract.
inline constexpr uint64_t kMaxMapDownloadBytes = 2048ull * 1024 * 1024;

// True when `url` is an absolute https:// URL with a host part and nothing a
// server should not be able to smuggle in (userinfo, spaces, control bytes,
// backslashes). Case-insensitive on the scheme.
bool IsAllowedDownloadUrl(std::string_view url);

// Which download a BeatSaver map document (api.beatsaver.com/maps/...) leads
// to, for "Redownload All Vivify Maps".
struct BeatSaverPick {
  bool parsed = false;   // the answer was a JSON object
  std::string key;       // the document's "id", when it has one
  std::string url;       // empty: nothing to download (see below)
};

// `installedHash` is SongCore's hash of the installed version, lower-case hex,
// or empty when unknown. With a hash, only that exact version is picked: a map
// BeatSaver no longer lists in that version gets no URL, so the player's copy
// is kept rather than replaced by a different map. Without one, the first
// (newest) version listed is picked. URLs failing IsAllowedDownloadUrl are
// never picked.
BeatSaverPick PickBeatSaverDownload(std::string const& json, std::string_view installedHash);

}  // namespace Vivify::NetPolicy
