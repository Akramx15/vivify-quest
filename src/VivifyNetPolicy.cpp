#include "VivifyNetPolicy.hpp"

#include "beatsaber-hook/shared/rapidjson/include/rapidjson/document.h"

namespace Vivify::NetPolicy {

namespace {

char Lower(char c) {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool StartsWithNoCase(std::string_view text, std::string_view prefix) {
  if (text.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); i++) {
    if (Lower(text[i]) != prefix[i]) return false;
  }
  return true;
}

}  // namespace

bool IsAllowedDownloadUrl(std::string_view url) {
  // A URL longer than any real one is more likely an error page or garbage
  // than a download link, and it would end up in the log verbatim.
  if (url.empty() || url.size() > 2048) return false;
  for (char c : url) {
    unsigned char const byte = static_cast<unsigned char>(c);
    // Control bytes, spaces, DEL and non-ASCII: curl would either reject them
    // or interpret them; neither belongs in a server-provided link.
    if (byte <= 0x20 || byte >= 0x7F || c == '\\') return false;
  }
  // Only https. Plain http lets anyone on the network swap the bundle, and
  // curl's other schemes (file://, ftp://, ...) have no business here.
  constexpr std::string_view kScheme = "https://";
  if (!StartsWithNoCase(url, kScheme)) return false;

  std::string_view const rest = url.substr(kScheme.size());
  size_t const authorityEnd = rest.find_first_of("/?#");
  std::string_view const authority = rest.substr(0, authorityEnd);
  // "https://user:pass@host" makes the visible host a decoy.
  if (authority.find('@') != std::string_view::npos) return false;
  std::string_view host = authority;
  if (!host.empty() && host.front() == '[') {
    size_t const close = host.find(']');
    if (close == std::string_view::npos || close == 1) return false;
    return true;
  }
  if (size_t const colon = host.find(':'); colon != std::string_view::npos) {
    std::string_view const port = host.substr(colon + 1);
    host = host.substr(0, colon);
    if (port.empty() || port.size() > 5) return false;
    for (char c : port) {
      if (c < '0' || c > '9') return false;
    }
  }
  if (host.empty() || host.front() == '.' || host.front() == '-') return false;
  for (char c : host) {
    bool const ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                    c == '-';
    if (!ok) return false;
  }
  return true;
}

BeatSaverPick PickBeatSaverDownload(std::string const& json, std::string_view installedHash) {
  BeatSaverPick pick;
  rapidjson::Document doc;
  // Iterative: a recursive parse of a deeply nested answer runs off the stack.
  doc.Parse<rapidjson::kParseIterativeFlag>(json.c_str());
  if (doc.HasParseError() || !doc.IsObject()) return pick;
  pick.parsed = true;
  if (doc.HasMember("id") && doc["id"].IsString()) {
    // The key goes into the next request's path, so only a plain BeatSaver
    // key (a few letters and digits) is taken.
    std::string_view const id(doc["id"].GetString(), doc["id"].GetStringLength());
    bool plain = !id.empty() && id.size() <= 16;
    for (char c : id) {
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) plain = false;
    }
    if (plain) pick.key = std::string(id);
  }
  if (!doc.HasMember("versions") || !doc["versions"].IsArray()) return pick;
  std::string latest;
  for (auto const& version : doc["versions"].GetArray()) {
    if (!version.IsObject() || !version.HasMember("downloadURL") || !version["downloadURL"].IsString()) continue;
    std::string url = version["downloadURL"].GetString();
    if (!IsAllowedDownloadUrl(url)) continue;
    if (latest.empty()) latest = url;
    if (!installedHash.empty() && version.HasMember("hash") && version["hash"].IsString()) {
      std::string hash = version["hash"].GetString();
      for (auto& c : hash) c = Lower(c);
      if (hash == installedHash) {
        pick.url = std::move(url);
        return pick;
      }
    }
  }
  // The installed version is known but no longer listed: the latest version
  // is a different map (other notes, other bundle), and replacing the
  // player's copy with it unasked is not a repair.
  if (installedHash.empty()) pick.url = std::move(latest);
  return pick;
}

}  // namespace Vivify::NetPolicy
