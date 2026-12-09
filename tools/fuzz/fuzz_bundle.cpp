// libFuzzer target (tools/fuzz/README.md).
#include "VivifyBundleConvert.hpp"
#include <cstdio>
#include <string>
#include <unistd.h>
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {
  static std::string in = "/dev/shm/fzb-in-" + std::to_string(getpid());
  static std::string out = "/dev/shm/fzb-out-" + std::to_string(getpid());
  FILE* f = fopen(in.c_str(), "wb"); fwrite(d, 1, n, f); fclose(f);
  Vivify::BundleConvert::ConvertToAndroid(in, out);
  Vivify::BundleConvert::ScanShaders(in);
  remove(out.c_str());
  return 0;
}
