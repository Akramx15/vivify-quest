// libFuzzer target: Vivify::NetPolicy never crashes; IsAllowedDownloadUrl only
// accepts https with a plain host (no userinfo, no odd bytes), and
// PickBeatSaverDownload only picks such URLs and plain keys.
#include "VivifyNetPolicy.hpp"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

extern "C" int LLVMFuzzerTestOneInput(uint8_t const* data, size_t size) {
  std::string_view const url(reinterpret_cast<char const*>(data), size);
  // The same bytes as a BeatSaver answer: whatever is picked must pass the
  // URL policy, and the key must be plain letters and digits.
  {
    std::string const json(url);
    auto const pick = Vivify::NetPolicy::PickBeatSaverDownload(json, size % 2 ? "aaaa" : "");
    if (!pick.url.empty() && !Vivify::NetPolicy::IsAllowedDownloadUrl(pick.url)) abort();
    for (char c : pick.key) {
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) abort();
    }
  }
  if (!Vivify::NetPolicy::IsAllowedDownloadUrl(url)) return 0;
  if (url.substr(0, 8) != "https://" && url.substr(0, 8) != "HTTPS://") {
    // Mixed case is allowed; check case-insensitively.
    for (size_t i = 0; i < 8; i++) {
      char c = url[i];
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      if (c != "https://"[i]) abort();
    }
  }
  for (char c : url) {
    unsigned char const byte = static_cast<unsigned char>(c);
    if (byte <= 0x20 || byte >= 0x7F || c == '\\') abort();
  }
  std::string_view const rest = url.substr(8);
  std::string_view const authority = rest.substr(0, rest.find_first_of("/?#"));
  if (authority.empty() || authority.find('@') != std::string_view::npos) abort();
  return 0;
}
