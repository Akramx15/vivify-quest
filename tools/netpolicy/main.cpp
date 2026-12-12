// Host tests for src/VivifyNetPolicy.cpp. Build and run with:
//   g++ -std=c++20 -O1 -g -fsanitize=address,undefined -I include -I extern/includes -o /tmp/netpolicy \
//       tools/netpolicy/main.cpp src/VivifyNetPolicy.cpp && /tmp/netpolicy
#include "VivifyNetPolicy.hpp"

#include <cstdio>
#include <random>
#include <string>

using Vivify::NetPolicy::IsAllowedDownloadUrl;
using Vivify::NetPolicy::PickBeatSaverDownload;

namespace {

int failures = 0;
int passes = 0;

void Expect(bool allowed, std::string const& url) {
  bool const got = IsAllowedDownloadUrl(url);
  if (got == allowed) {
    passes++;
    return;
  }
  failures++;
  std::printf("FAIL %s: '%s'\n", allowed ? "should be allowed" : "should be refused", url.c_str());
}

}  // namespace

int main() {
  // What the bundle repository and BeatSaver actually answer with.
  Expect(true, "https://repo.totalbs.dev/files/bundleAndroid2021.vivify");
  Expect(true, "https://r2cdn.beatsaver.com/0a1b2c3d4e5f60718293a4b5c6d7e8f901234567.zip");
  Expect(true, "https://cdn.example.com:8443/a/b?c=d&e=f#frag");
  Expect(true, "HTTPS://Example.COM/x");
  Expect(true, "https://example.com");
  Expect(true, "https://[2001:db8::1]/bundle");

  // Schemes curl would follow but a download link must never use.
  Expect(false, "http://repo.totalbs.dev/files/x.vivify");
  Expect(false, "file:///sdcard/ModData/com.beatgames.beatsaber/Mods/Vivify/x");
  Expect(false, "ftp://example.com/x");
  Expect(false, "gopher://example.com/x");
  Expect(false, "dict://127.0.0.1:6379/info");
  Expect(false, "//example.com/x");
  Expect(false, "/files/x.vivify");
  Expect(false, "");

  // Hosts that hide where the request really goes.
  Expect(false, "https://repo.totalbs.dev@evil.example/x");
  Expect(false, "https://user:pass@example.com/x");
  Expect(false, "https:///x");
  Expect(false, "https://");
  Expect(false, "https://.example.com/x");
  Expect(false, "https://-example.com/x");
  Expect(false, "https://exa_mple.com/x");
  Expect(false, "https://example.com:/x");
  Expect(false, "https://example.com:123456/x");
  Expect(false, "https://example.com:12a/x");
  Expect(false, "https://[]/x");
  Expect(false, "https://[::1/x");

  // Bytes that do not belong in a URL at all.
  Expect(false, "https://example.com/a b");
  Expect(false, "https://example.com/a\tb");
  Expect(false, "https://example.com/a\r\nHost: evil");
  Expect(false, std::string("https://example.com/a\0b", 23));
  Expect(false, "https://example.com\\@evil.example/x");
  Expect(false, "https://exämple.com/x");
  Expect(false, "https://example.com/\x7f");
  Expect(false, "https://example.com/" + std::string(3000, 'a'));

  // Random strings: never a crash or sanitizer report, and anything accepted
  // really does start with https:// and has no forbidden byte.
  std::mt19937 rng(1234);
  std::string const alphabet = "abcdefghijklmnopqrstuvwxyzABC0123456789:/@?#[]._-\\ %\t\r\n\x7f\x80";
  for (int trial = 0; trial < 200000; trial++) {
    std::string url = trial % 2 ? "https://" : "";
    int const length = static_cast<int>(rng() % 64);
    for (int i = 0; i < length; i++) url += alphabet[rng() % alphabet.size()];
    if (!IsAllowedDownloadUrl(url)) continue;
    bool sane = url.rfind("https://", 0) == 0;
    for (char c : url) {
      unsigned char const byte = static_cast<unsigned char>(c);
      if (byte <= 0x20 || byte >= 0x7F || c == '\\') sane = false;
    }
    std::string const authority = url.substr(8, url.find_first_of("/?#", 8) - 8);
    if (authority.empty() || authority.find('@') != std::string::npos) sane = false;
    if (!sane) {
      failures++;
      std::printf("FAIL random URL accepted: '%s'\n", url.c_str());
      break;
    }
  }
  passes++;

  // --- PickBeatSaverDownload -------------------------------------------------
  auto expectPick = [](char const* name, std::string const& json, std::string const& hash, bool parsed,
                       std::string const& url, std::string const& key) {
    auto const pick = PickBeatSaverDownload(json, hash);
    if (pick.parsed == parsed && pick.url == url && pick.key == key) {
      passes++;
      return;
    }
    failures++;
    std::printf("FAIL pick %s: parsed=%d url='%s' key='%s'\n", name, pick.parsed, pick.url.c_str(),
                pick.key.c_str());
  };
  std::string const twoVersions =
      R"({"id":"3a5f1","versions":[)"
      R"({"hash":"BBBB","downloadURL":"https://r2cdn.beatsaver.com/bbbb.zip"},)"
      R"({"hash":"aaaa","downloadURL":"https://r2cdn.beatsaver.com/aaaa.zip"}]})";
  expectPick("installed version still listed", twoVersions, "aaaa", true, "https://r2cdn.beatsaver.com/aaaa.zip",
             "3a5f1");
  expectPick("hash compared case-insensitively", twoVersions, "bbbb", true, "https://r2cdn.beatsaver.com/bbbb.zip",
             "3a5f1");
  expectPick("installed version gone: keep the map", twoVersions, "cccc", true, "", "3a5f1");
  expectPick("unknown version: newest listed", twoVersions, "", true, "https://r2cdn.beatsaver.com/bbbb.zip",
             "3a5f1");
  expectPick("http download skipped",
             R"({"versions":[{"downloadURL":"http://x.example/a.zip"},{"downloadURL":"https://x.example/b.zip"}]})",
             "", true, "https://x.example/b.zip", "");
  expectPick("only non-https downloads", R"({"versions":[{"downloadURL":"file:///sdcard/x"}]})", "", true, "", "");
  expectPick("key with a path in it is dropped", R"({"id":"../../users/me","versions":[]})", "", true, "", "");
  expectPick("overlong key is dropped", R"({"id":"0123456789abcdef0","versions":[]})", "", true, "", "");
  expectPick("not JSON", "<html>502 Bad Gateway</html>", "", false, "", "");
  expectPick("a JSON array, not an object", R"([{"downloadURL":"https://x.example/a.zip"}])", "", false, "", "");
  expectPick("versions of the wrong type", R"({"versions":{"downloadURL":"https://x.example/a.zip"}})", "", true, "",
             "");
  expectPick("entries of the wrong type", R"({"versions":[1,"x",null,{"downloadURL":7},{"hash":1}]})", "", true, "",
             "");
  // 200,000 levels of nesting: a recursive parse would run off the stack.
  std::string deep = R"({"versions":)" + std::string(200000, '[') + std::string(200000, ']') + "}";
  expectPick("deeply nested answer", deep, "", true, "", "");

  std::printf("%d passed, %d failed\n", passes, failures);
  return failures == 0 ? 0 : 1;
}
