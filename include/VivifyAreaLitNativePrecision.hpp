#pragma once
#include <array>
#include <string>
#include <string_view>
namespace Vivify::AreaLitNativePrecision {
// Native TTS GLES2021 reference: these exact sampler types/names are mediump
// in every declaration observed for these three shaders. Do not lower the
// light mesh (positions, bit-packed data), depth, shadows, LTC coordinates,
// arithmetic registers, HDR reflection textures other than the confirmed cube,
// or unknown shaders. No changes to lighting math or checkerboard recovery.
inline unsigned Apply(std::string_view shader, std::string& code) {
  bool standard = shader == "AreaLit/Standard", mesh = shader == "AreaLit/LightMesh",
       projector = shader == "AreaLit/Projector";
  if (!standard && !mesh && !projector) return 0;
  struct Entry {
    std::string_view type, name;
    bool standardOnly, noProjector;
  };
  constexpr std::array entries = {
      Entry{"sampler2D", "_MainTex", false, false},
      Entry{"sampler2D", "_OcclusionMap", false, true},
      Entry{"sampler2D", "_MetallicGlossMap", true, false},
      Entry{"samplerCube", "unity_SpecCube0", true, false},
      Entry{"sampler2D", "_LightTex0", false, false},
      Entry{"sampler2D", "_LightTex1", false, false},
      Entry{"sampler2D", "_LightTex2", false, false},
      Entry{"sampler2DArray", "_LightTex3", false, false},
  };
  unsigned changed = 0;
  for (auto e : entries) {
    if ((e.standardOnly && !standard) || (e.noProjector && projector)) continue;
    auto old = std::string("uniform highp ") + std::string(e.type) + " " + std::string(e.name) + ";";
    auto replacement =
        std::string("uniform mediump ") + std::string(e.type) + " " + std::string(e.name) + ";";
    for (size_t p = 0; (p = code.find(old, p)) != std::string::npos; p += replacement.size()) {
      code.replace(p, old.size(), replacement);
      ++changed;
    }
  }
  return changed;
}
}  // namespace Vivify::AreaLitNativePrecision
