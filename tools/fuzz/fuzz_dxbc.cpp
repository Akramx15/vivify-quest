// libFuzzer target (tools/fuzz/README.md).
#include "VivifyDxbc.hpp"
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {
  Vivify::Dxbc::LooksLikeDxbc(d, n);
  Vivify::Dxbc::TranslateDxbcToGlsl(d, n);
  return 0;
}
