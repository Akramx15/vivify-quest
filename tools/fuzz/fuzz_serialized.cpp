// libFuzzer target (tools/fuzz/README.md).
#include "VivifySerializedFile.hpp"
#include <vector>
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {
  SerializedFileParse::InspectSerializedFile(d, n);
  std::vector<uint8_t> dst(n * 4 + 64);
  SerializedFileParse::Lz4DecodeBlock(d, n, dst.data(), dst.size());
  return 0;
}
