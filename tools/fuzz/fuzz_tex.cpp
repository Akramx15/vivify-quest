// libFuzzer target (tools/fuzz/README.md).
#include "VivifyTextureDecode.hpp"
#include <vector>
#include <cstring>
using namespace Vivify::TextureDecode;
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {
  if (n < 8) return 0;
  static const int32_t fmts[] = {10, 12, 24, 25, 26, 27, 3, 0};
  Format f = FromUnityTextureFormat(fmts[d[0] % 8]);
  // Hostile header: width/height/mips from input (signed, can be negative/huge).
  int16_t w, h; std::memcpy(&w, d + 1, 2); std::memcpy(&h, d + 3, 2);
  int mips = (int8_t)d[5];
  std::vector<uint8_t> out;
  DecodeToRgba32(f, d + 8, n - 8, w, h, mips, out);
  CompressedSizeWithMips(f, w, h, mips);
  return 0;
}
