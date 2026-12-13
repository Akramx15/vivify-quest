// Settings > Update Vivify, Install Nightly / Dev Build / Version (0.15.12).
// The 1.40.8 full build installs Replay4Vivify from the same build too.
//
// A QMOD is a zip holding the mod's library and its mod.json. Installing one
// here means: download it, check that every mod it depends on is installed at
// a version it accepts, and put its library in place of the one this game is
// running, so the next start loads it. The library is written beside the old
// one and renamed over it: the running game keeps its mapping of the old file,
// which is never written into. Mod managers keep their own record of what is
// installed and go on showing the old version number until they reinstall.
#include "VivifyUpdater.hpp"

#include "VivifyTypes.hpp"
#include "VivifyZip.hpp"
#include "VivifyReplaySwap.hpp"
#include "main.hpp"

#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <regex>
#include <thread>

namespace Vivify::Updater {
namespace {

constexpr char const* kRepo = "trail-b1az3r/vivify-quest";
constexpr char const* kModId = "vivify";
constexpr char const* kModloaderDir = "/sdcard/ModData/com.beatgames.beatsaber/Modloader";
constexpr char const* kStagingDir = "/sdcard/ModData/com.beatgames.beatsaber/Mods/Vivify/Update";
// Mods switched off by "Replace Replay With Replay4Vivify" (0.16.12).
constexpr char const* kDisabledModsDir = "/sdcard/ModData/com.beatgames.beatsaber/Mods/Vivify/DisabledMods";

std::atomic<bool> gBusy = false;

struct Semver {
  int major = 0, minor = 0, patch = 0;
  bool ok = false;
};

Semver ParseSemver(std::string_view text) {
  Semver v;
  while (!text.empty() && !std::isdigit(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
  int parts[3] = {0, 0, 0};
  int index = 0;
  bool any = false;
  for (char c : text) {
    if (std::isdigit(static_cast<unsigned char>(c))) {
      parts[index] = parts[index] * 10 + (c - '0');
      any = true;
    } else if (c == '.' && index < 2) {
      index++;
    } else {
      break;
    }
  }
  v.major = parts[0];
  v.minor = parts[1];
  v.patch = parts[2];
  v.ok = any;
  return v;
}

int Compare(Semver const& a, Semver const& b) {
  if (a.major != b.major) return a.major < b.major ? -1 : 1;
  if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
  if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
  return 0;
}

// The range forms QMODs use: ^x.y.z, ~x.y.z, >=x.y.z, x.y.z, *.
bool Satisfies(std::string const& version, std::string range) {
  range.erase(std::remove(range.begin(), range.end(), ' '), range.end());
  if (range.empty() || range == "*") return true;
  Semver const have = ParseSemver(version);
  Semver const want = ParseSemver(range);
  if (!have.ok || !want.ok) return true;  // unreadable: not a reason to refuse
  if (range.rfind(">=", 0) == 0) return Compare(have, want) >= 0;
  if (range.front() == '^') {
    if (Compare(have, want) < 0) return false;
    if (want.major > 0) return have.major == want.major;
    if (want.minor > 0) return have.major == 0 && have.minor == want.minor;
    return have.major == 0 && have.minor == 0 && have.patch == want.patch;
  }
  if (range.front() == '~') {
    return Compare(have, want) >= 0 && have.major == want.major && have.minor == want.minor;
  }
  return Compare(have, want) == 0;
}

void Report(std::function<void(std::string const&)> const& status, std::string const& text) {
  PaperLogger.info("Vivify updater: {}", text);
  if (!status) return;
  BSML::MainThreadScheduler::Schedule([status, text]() { status(text); });
}

// The URL exactly as written (0.15.16). web-utils percent-escapes a URL by
// default, '?' and '=' included, so "releases?per_page=100" reached GitHub as
// "releases%3Fper_page%3D100", which it refuses: the version list stayed at
// "Latest" and every install said the release could not be found.
WebUtils::URLOptions Request(std::string const& url, int timeoutSeconds) {
  WebUtils::URLOptions options(url, std::nullopt, timeoutSeconds);
  options.noEscape = true;
  return options;
}

// Which site, for messages: the full URL is long enough to push the settings
// list sideways, and says nothing a player can act on.
std::string Host(std::string const& url) {
  auto const start = url.find("://");
  auto const from = start == std::string::npos ? 0 : start + 3;
  return url.substr(from, url.find('/', from) - from);
}

std::optional<std::string> GetText(std::string const& url, std::string& error) {
  auto response = WebUtils::Get<WebUtils::StringResponse>(Request(url, 30));
  if (!response.IsSuccessful() || !response.responseData.has_value()) {
    PaperLogger.warn("Vivify updater: {} failed: http {}, curl {}", url, response.get_HttpCode(),
                     response.get_CurlStatus());
    error = Host(url) + " did not answer (http " + std::to_string(response.get_HttpCode()) + ")";
    return std::nullopt;
  }
  return *response.responseData;
}

std::optional<std::vector<uint8_t>> GetData(std::string const& url, std::string& error) {
  auto response = WebUtils::Get<WebUtils::DataResponse>(Request(url, 300));
  if (!response.IsSuccessful() || !response.responseData.has_value()) {
    error = "download failed (http " + std::to_string(response.get_HttpCode()) + ", curl " +
            std::to_string(response.get_CurlStatus()) + ")";
    return std::nullopt;
  }
  return std::vector<uint8_t>(response.responseData->begin(), response.responseData->end());
}

// Whether a QMOD file name is this build's (0.15.50). Releases and nightlies
// now carry Vivify for each game version ("-bs1.45.3" marks the 1.45.3 one;
// 1.40.8's has no game tag), Lite and full, and the 1.45.3 ports
// (CustomJSONData, Tracks, Noodle Extensions, Chroma). Taking the first
// non-Lite QMOD could install another game version's Vivify, or a port.
#ifdef VIVIFY_GAME_1_45_3
constexpr std::string_view kGameTag = "-bs1.45.3";
#else
constexpr std::string_view kGameTag = "";
#endif
bool IsThisBuildsQmod(std::string_view name) {
  if (!name.starts_with("Vivify") || !name.ends_with(".qmod")) return false;
  if ((name.find("Lite") != std::string_view::npos) != kLiteBuild) return false;
  bool const tagged = name.find("-bs") != std::string_view::npos;
  return kGameTag.empty() ? !tagged : name.find(kGameTag) != std::string_view::npos;
}

// Replay4Vivify is installed with Vivify: it plays back the replays Vivify
// records. It is built for 1.40.8 only, and the Lite build records none.
constexpr char const* kReplayModId = "replay4vivify";
constexpr bool kWithReplay = kGameTag.empty() && !kLiteBuild;
bool IsReplayQmod(std::string_view name) {
  return name.starts_with("Replay4Vivify") && name.ends_with(".qmod");
}

// The asset of a release that a QMOD name test accepts: for Vivify, the same
// game version, and the Lite QMOD for the Lite build, the full one otherwise.
std::string PickAsset(rapidjson::Value const& release, bool (*accepts)(std::string_view)) {
  if (!release.HasMember("assets") || !release["assets"].IsArray()) return {};
  for (auto const& asset : release["assets"].GetArray()) {
    auto name = ReadStringView(asset, "name");
    auto url = ReadStringView(asset, "browser_download_url");
    if (name && url && accepts(*name)) return std::string(*url);
  }
  return {};
}

std::optional<rapidjson::Document> GetReleases(std::string& error) {
  auto text = GetText(std::string("https://api.github.com/repos/") + kRepo + "/releases?per_page=100", error);
  if (!text) return std::nullopt;
  rapidjson::Document doc;
  doc.Parse(text->c_str());
  if (doc.HasParseError() || !doc.IsArray()) {
    error = "GitHub sent an unreadable release list";
    return std::nullopt;
  }
  return doc;
}

// The QMOD to download for a channel, and the name to report. replayUrl is
// Replay4Vivify's download from the same build or release, or empty when it
// has none (releases before it, or a build it is not made for).
bool Resolve(Channel channel, std::string const& tag, std::string& url, std::string& replayUrl, std::string& label,
             std::string& error) {
  replayUrl.clear();
  if (channel == Channel::Dev) {
    // nightly.link serves the newest successful build.yml artifact of main
    // without a GitHub login; its page links the artifact by name.
    auto page = GetText(std::string("https://nightly.link/") + kRepo + "/workflows/build/main", error);
    if (!page) return false;
    // One artifact per game version: "Vivify-v<version>.zip" (1.40.8) and
    // "Vivify-v<version>-bs1.45.3.zip". The run also uploads other
    // artifacts ("Replay4Vivify.zip"), which nightly.link lists first and
    // which carry no game tag: only "Vivify-v" artifacts hold Vivify's QMODs,
    // or the 1.40.8 build downloads Replay4Vivify and finds no matching QMOD.
    std::regex const link("https://nightly\\.link/[^\"' <>]+?\\.zip");
    url.clear();
    for (std::sregex_iterator it(page->begin(), page->end(), link), end; it != end; ++it) {
      std::string const found = it->str();
      std::string_view const file = std::string_view(found).substr(found.rfind('/') + 1);
      if (file.starts_with("Replay4Vivify")) {
        if (kWithReplay && replayUrl.empty()) replayUrl = found;
        continue;
      }
      if (!file.starts_with("Vivify-v") || !url.empty()) continue;
      bool const tagged = file.find("-bs") != std::string_view::npos;
      if (kGameTag.empty() ? !tagged : file.find(kGameTag) != std::string_view::npos) url = found;
    }
    if (url.empty()) {
      error = "no build of main is available for this game version";
      return false;
    }
    label = "the latest build of main";
    return true;
  }
  auto releases = GetReleases(error);
  if (!releases) return false;
  for (auto const& release : releases->GetArray()) {
    auto releaseTag = ReadStringView(release, "tag_name");
    if (!releaseTag) continue;
    bool const prerelease = release.HasMember("prerelease") && release["prerelease"].IsBool() &&
                            release["prerelease"].GetBool();
    bool wanted = false;
    if (channel == Channel::Nightly) wanted = *releaseTag == "nightly";
    if (channel == Channel::Stable) wanted = !prerelease && *releaseTag != "nightly";
    if (channel == Channel::Version) wanted = *releaseTag == tag;
    if (!wanted) continue;
    url = PickAsset(release, IsThisBuildsQmod);
    if (kWithReplay) replayUrl = PickAsset(release, IsReplayQmod);
    auto name = ReadStringView(release, "name");
    label = name ? std::string(*name) : std::string(*releaseTag);
    if (url.empty()) {
      error = "'" + label + "' has no " + std::string(kLiteBuild ? "Lite " : "") + "QMOD for Beat Saber " +
              std::string(kGameTag.empty() ? "1.40.8" : kGameTag.substr(3));
      return false;
    }
    return true;
  }
  error = channel == Channel::Nightly ? "there is no nightly release" : "that release was not found";
  return false;
}

bool InstallQmod(std::vector<uint8_t> const& qmod, char const* modId, std::string& version, std::string& error) {
  std::error_code ec;
  std::filesystem::path const staging(kStagingDir);
  std::filesystem::remove_all(staging, ec);
  if (!ExtractZip(std::span<uint8_t const>(qmod.data(), qmod.size()), staging, error)) {
    error = "the QMOD could not be unpacked: " + error;
    return false;
  }
  std::ifstream in(staging / "mod.json");
  std::string const text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  rapidjson::Document mod;
  mod.Parse(text.c_str());
  if (mod.HasParseError() || !mod.IsObject()) {
    error = "the QMOD has no readable mod.json";
    return false;
  }
  if (ReadStringView(mod, "id").value_or("") != modId) {
    error = std::string("the download is not a ") + modId + " QMOD";
    return false;
  }
  version = std::string(ReadStringView(mod, "version").value_or("?"));
  // A QMOD for another Beat Saber version would not load in this one.
  std::string_view const game = kGameTag.empty() ? std::string_view("1.40.8") : kGameTag.substr(3);
  // "1.40.8_7379", "1.45.3_30054": the game version, then its build number.
  if (auto package = ReadStringView(mod, "packageVersion"); package && package->substr(0, package->find('_')) != game) {
    error = "the download is for Beat Saber " + std::string(*package) + ", not " + std::string(game);
    return false;
  }

  // Every dependency that is installed as a mod must be at a version the new
  // build accepts; a library the loader does not list as a mod is not checked.
  if (mod.HasMember("dependencies") && mod["dependencies"].IsArray()) {
    for (auto const& dependency : mod["dependencies"].GetArray()) {
      auto id = ReadStringView(dependency, "id");
      auto range = ReadStringView(dependency, "version");
      if (!id || !range) continue;
      std::string const idText(*id);
      CModInfo info{idText.c_str(), nullptr, 0};
      auto const found = modloader_get_mod(&info, MatchType_IdOnly);
      if (found.handle == nullptr || found.info.version == nullptr) continue;
      if (!Satisfies(found.info.version, std::string(*range))) {
        error = "it needs " + idText + " " + std::string(*range) + ", and " + found.info.version +
                " is installed; update that mod first (or install this version with a mod manager)";
        return false;
      }
    }
  }

  // Which file to replace (0.15.17). The loader runs a copy of each mod from
  // the game's private folder, made at every launch from Modloader/mods
  // (lateModFiles) and Modloader/early_mods (modFiles) on the SD card, so it
  // is the SD card's file that has to change: replacing the copy that is
  // running is undone at the next start. 0.15.12-0.15.16 asked the loader
  // for the running copy's path, which it did not give ("the game did not
  // say where Vivify's library is").
  std::filesystem::path source;
  std::filesystem::path target;
  for (auto const& [list, folder] : {std::pair{"lateModFiles", "mods"}, std::pair{"modFiles", "early_mods"}}) {
    if (!mod.HasMember(list) || !mod[list].IsArray()) continue;
    for (auto const& file : mod[list].GetArray()) {
      if (!file.IsString() || !std::filesystem::exists(staging / file.GetString(), ec)) continue;
      source = staging / file.GetString();
      target = std::filesystem::path(kModloaderDir) / folder / std::filesystem::path(file.GetString()).filename();
      break;
    }
    if (!source.empty()) break;
  }
  if (source.empty()) {
    error = "the QMOD holds no library";
    return false;
  }
  if (!std::filesystem::is_directory(target.parent_path(), ec)) {
    error = "the mod folder " + target.parent_path().filename().string() + " was not found on the headset";
    return false;
  }
  // The running copy's name, for the log: a build that renamed its library
  // would otherwise leave the old one behind to load as well.
  Dl_info info{};
  if (std::string_view(modId) == kModId && dladdr(reinterpret_cast<void*>(&InstallQmod), &info) != 0 &&
      info.dli_fname != nullptr && std::filesystem::path(info.dli_fname).filename() != target.filename()) {
    PaperLogger.warn("Vivify updater: the running library is {}, the new one is {}", info.dli_fname,
                     target.filename().string());
  }
  PaperLogger.info("Vivify updater: replacing {}", target.string());
  std::filesystem::path const temporary = target.string() + ".new";
  std::filesystem::copy_file(source, temporary, std::filesystem::copy_options::overwrite_existing, ec);
  if (ec) {
    PaperLogger.warn("Vivify updater: could not write {}: {}", temporary.string(), ec.message());
    error = "could not write the new library beside the old one (" + ec.message() + ")";
    return false;
  }
  if (std::rename(temporary.c_str(), target.c_str()) != 0) {
    std::filesystem::remove(temporary, ec);
    PaperLogger.warn("Vivify updater: could not rename over {}", target.string());
    error = "could not put the new library in place of the old one";
    return false;
  }
  std::filesystem::remove_all(staging, ec);
  return true;
}

// A build.yml artifact zip holds the QMODs themselves.
std::optional<std::vector<uint8_t>> QmodFromArtifact(std::vector<uint8_t> const& zip,
                                                     bool (*accepts)(std::string_view), std::string& error) {
  std::error_code ec;
  std::filesystem::path const unpack = std::string(kStagingDir) + "-artifact";
  std::filesystem::remove_all(unpack, ec);
  if (!ExtractZip(std::span<uint8_t const>(zip.data(), zip.size()), unpack, error)) return std::nullopt;
  std::filesystem::path chosen;
  for (auto const& entry : std::filesystem::directory_iterator(unpack, ec)) {
    std::string const name = entry.path().filename().string();
    if (accepts(name)) chosen = entry.path();
  }
  if (chosen.empty()) {
    error = "the build has no matching QMOD";
    return std::nullopt;
  }
  std::ifstream in(chosen, std::ios::binary);
  std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::filesystem::remove_all(unpack, ec);
  return data;
}

// The file name of Metalit's Replay's library: the loaded one's, when it is
// loaded (a mod manager may name it otherwise), else its usual name.
std::string ReplayLibraryName() {
  if (void* handle = LoadedModHandle("replay")) {
    Dl_info info{};
    void* symbol = dlsym(handle, "__IsInRender");
    if (symbol != nullptr && dladdr(symbol, &info) != 0 && info.dli_fname != nullptr) {
      std::string const name = std::filesystem::path(info.dli_fname).filename().string();
      if (!name.empty() && name != ReplaySwap::kForkLibrary) return name;
    }
  }
  return ReplaySwap::kReplayLibrary;
}

void LogMoves(ReplaySwap::Outcome const& outcome) {
  for (auto const& move : outcome.moved) PaperLogger.info("Vivify replay mods: {}", move);
  if (!outcome.error.empty()) PaperLogger.warn("Vivify replay mods: {}", outcome.error);
}

// Replay4Vivify's QMOD from this version's release, else the latest one.
bool ResolveReplay4Vivify(std::string& url, std::string& label, std::string& error) {
  std::string vivifyUrl;
  std::string const version = VERSION;
  for (auto const& [channel, tag] : {std::pair{Channel::Version, version}, std::pair{Channel::Version, "v" + version},
                                     std::pair{Channel::Stable, std::string()}}) {
    std::string tryError;
    if (Resolve(channel, tag, vivifyUrl, url, label, tryError) && !url.empty()) return true;
    error = tryError.empty() ? "no release has Replay4Vivify" : tryError;
  }
  return false;
}

}  // namespace

bool Busy() {
  return gBusy.load();
}

void Install(Channel channel, std::string const& tag, std::function<void(std::string const&)> status) {
  if (gBusy.exchange(true)) {
    Report(status, "An update is already being installed");
    return;
  }
  std::thread([channel, tag, status = std::move(status)]() {
    std::string error;
    std::string url;
    std::string replayUrl;
    std::string label;
    std::string version;
    bool ok = false;
    Report(status, "Looking for the build...");
    if (Resolve(channel, tag, url, replayUrl, label, error)) {
      Report(status, "Downloading " + label + "...");
      auto data = GetData(url, error);
      if (data && channel == Channel::Dev) data = QmodFromArtifact(*data, IsThisBuildsQmod, error);
      if (data) {
        Report(status, "Installing " + label + "...");
        ok = InstallQmod(*data, kModId, version, error);
      }
    }
    // Replay4Vivify from the same build, once Vivify is in place. Vivify stays
    // installed if this part fails; the message says so.
    std::string replayNote;
    // Not beside Metalit's Replay unless it is replaced (0.16.12): with both
    // loaded, renders drew wrong. "Replace Replay With Replay4Vivify" does.
    bool const replace = GetReplaceReplayWithReplay4Vivify();
    auto const before = ReplaySwap::Inspect(kModloaderDir, kDisabledModsDir, ReplayLibraryName());
    if (ok && !replayUrl.empty() && before.replayOn && !replace) {
      replayNote = "; Replay4Vivify was left out, since Replay is installed (Replace Replay With Replay4Vivify "
                   "installs it in Replay's place)";
      replayUrl.clear();
    }
    if (ok && !replayUrl.empty()) {
      std::string replayError;
      std::string replayVersion;
      Report(status, "Downloading Replay4Vivify...");
      auto replay = GetData(replayUrl, replayError);
      if (replay && channel == Channel::Dev) replay = QmodFromArtifact(*replay, IsReplayQmod, replayError);
      if (replay && InstallQmod(*replay, kReplayModId, replayVersion, replayError)) {
        replayNote = " and Replay4Vivify " + replayVersion;
        if (replace) LogMoves(ReplaySwap::UseReplay4Vivify(kModloaderDir, kDisabledModsDir, ReplayLibraryName()));
      } else {
        replayNote = "; Replay4Vivify was not installed: " + replayError;
      }
    }
    if (ok) {
      Report(status, "Installed Vivify " + version + replayNote + " (" + label + "). Restart Beat Saber to use it.");
    } else {
      Report(status, "Not installed: " + error);
    }
    gBusy = false;
  }).detach();
}

bool Replay4VivifyAvailable() {
  return kWithReplay;
}

void SetReplayReplaced(bool replace, std::function<void(std::string const&)> status) {
  if (!kWithReplay) {
    Report(status, "Replay4Vivify is built for Beat Saber 1.40.8 and the full build only");
    return;
  }
  if (gBusy.exchange(true)) {
    Report(status, "An update is being installed; try again when it is done");
    return;
  }
  std::thread([replace, status = std::move(status)]() {
    std::string const library = ReplayLibraryName();
    if (!replace) {
      auto const outcome = ReplaySwap::UseReplay(kModloaderDir, kDisabledModsDir, library);
      LogMoves(outcome);
      if (!outcome.error.empty()) {
        Report(status, "Not done: " + outcome.error);
      } else if (outcome.moved.empty()) {
        Report(status, outcome.replayOn ? "Replay is already the replay mod"
                                        : "Replay was not switched off by Vivify, so Replay4Vivify stays");
      } else {
        Report(status, "Replay is back and Replay4Vivify is off. Restart Beat Saber to use it.");
      }
      gBusy = false;
      return;
    }
    auto outcome = ReplaySwap::UseReplay4Vivify(kModloaderDir, kDisabledModsDir, library);
    LogMoves(outcome);
    if (!outcome.error.empty()) {
      Report(status, "Not done: " + outcome.error);
      gBusy = false;
      return;
    }
    std::string installed;
    if (!outcome.forkOn) {
      Report(status, "Looking for Replay4Vivify...");
      std::string url, label, error, version;
      bool ok = ResolveReplay4Vivify(url, label, error);
      if (ok) {
        Report(status, "Downloading Replay4Vivify...");
        auto data = GetData(url, error);
        ok = data && InstallQmod(*data, kReplayModId, version, error);
      }
      if (!ok) {
        // Replay goes back on: no replay mod at all is worse than both.
        LogMoves(ReplaySwap::UseReplay(kModloaderDir, kDisabledModsDir, library));
        Report(status, "Replay4Vivify was not installed (" + error + "); Replay stays");
        gBusy = false;
        return;
      }
      installed = " Replay4Vivify " + version + " installed (" + label + ").";
    }
    std::string text = outcome.replayKept ? "Replay is off (kept, to switch back)." : "Replay4Vivify is the replay mod.";
    Report(status, text + installed + " Restart Beat Saber to use it.");
    gBusy = false;
  }).detach();
}

void KeepReplayChoice(bool replace) {
  if (!kWithReplay) return;
  auto const now = ReplaySwap::Inspect(kModloaderDir, kDisabledModsDir, ReplayLibraryName());
  // A mod manager installed Replay again while it was replaced: off again,
  // at the next start (0.16.12).
  if (replace && now.replayOn && now.forkOn) {
    LogMoves(ReplaySwap::UseReplay4Vivify(kModloaderDir, kDisabledModsDir, ReplayLibraryName()));
    PaperLogger.warn("Vivify: Replay was installed again beside Replay4Vivify; it is off again from the next start "
                     "('Replace Replay With Replay4Vivify')");
  } else if (!replace && now.replayOn && now.forkOn) {
    PaperLogger.warn("Vivify: Replay and Replay4Vivify are both installed and both load; replays can render wrong. "
                     "'Replace Replay With Replay4Vivify' in Vivify's Maintenance settings keeps only Replay4Vivify");
  }
}

void ListVersions(std::function<void(std::vector<std::string> const&, std::string const&)> done) {
  std::thread([done = std::move(done)]() {
    std::string error;
    std::vector<std::string> tags;
    if (auto releases = GetReleases(error)) {
      Semver const minimum = ParseSemver("0.13.5");
      for (auto const& release : releases->GetArray()) {
        auto tag = ReadStringView(release, "tag_name");
        if (!tag || *tag == "nightly") continue;
        Semver const v = ParseSemver(*tag);
        // 9.12 was a mistyped tag of the 0.9 series.
        if (!v.ok || v.major > 0 || Compare(v, minimum) < 0) continue;
        tags.emplace_back(*tag);
      }
      std::sort(tags.begin(), tags.end(),
                [](std::string const& a, std::string const& b) { return Compare(ParseSemver(a), ParseSemver(b)) > 0; });
    }
    BSML::MainThreadScheduler::Schedule([done, tags, error]() { done(tags, error); });
  }).detach();
}

}  // namespace Vivify::Updater
