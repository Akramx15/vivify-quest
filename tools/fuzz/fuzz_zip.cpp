// libFuzzer target (tools/fuzz/README.md).
// Fuzz ExtractZip: crash/UB + path traversal + symlink escape.
#include "VivifyZip.hpp"
#include <filesystem>
#include <string>
#include <cstdlib>
#include <cstdio>
#include <unistd.h>
namespace fs = std::filesystem;
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {
  static fs::path root = fs::path("/dev/shm") / ("fzzip-" + std::to_string(getpid()));
  fs::path dest = root / "dest";
  std::error_code ec;
  fs::remove_all(root, ec);
  fs::create_directories(root, ec);
  std::string err;
  Vivify::ExtractZip(std::span<uint8_t const>(d, n), dest, err);
  // Everything written must live under dest; nothing beside it in root.
  for (auto& e : fs::directory_iterator(root, ec))
    if (e.path() != dest) { fprintf(stderr, "ESCAPE: %s\n", e.path().c_str()); abort(); }
  if (fs::exists(dest))
    for (auto& e : fs::recursive_directory_iterator(dest, ec)) {
      if (e.is_symlink()) { fprintf(stderr, "SYMLINK: %s\n", e.path().c_str()); abort(); }
      auto rel = fs::relative(fs::weakly_canonical(e.path()), fs::weakly_canonical(dest));
      if (rel.empty() || *rel.begin() == "..") { fprintf(stderr, "ESCAPE2: %s\n", e.path().c_str()); abort(); }
    }
  fs::remove_all(root, ec);
  return 0;
}
