#pragma once
#include <regex>
#include <string>
#include <string_view>
#include <vector>
namespace Vivify::AreaLitReconstruction {
// AreaLit interleaves two LTC evaluations over a pixel quad. PC's reconstruction
// assumes fine derivatives; native GLES compilers use a signed-row derivative
// formulation which also reconstructs constant checkerboards with coarse quads.
// Match the complete reconstruction group (2, 3 or 6 accumulators), not arbitrary
// derivatives. Preserve all lighting loops, material values and depth passes.
inline unsigned Repair(std::string_view shader, std::string& code) {
  if (shader != "AreaLit/Standard" && shader != "AreaLit/Projector") return 0;
  if (code.find("uniform highp sampler2D _LightMesh;") == std::string::npos ||
      code.find("dFdx(gl_FragCoord.x)") == std::string::npos)
    return 0;
  static const std::regex start(
      R"(  (r[0-9]+\.[xyzw]{2}) = floatBitsToInt\(\(intBitsToFloat\((r[0-9]+\.[xyzw]{2})\) \* vec2\(-2\.0, -2\.0\) \+ vec2\(1\.0, 1\.0\)\)\);\n  \1 = floatBitsToInt\(\(intBitsToFloat\(\1\) \* vec2\(0\.5, 0\.5\)\)\);\n)");
  static const std::regex group(
      R"(  (r[0-9]+\.[xyzw]{2,4}) = floatBitsToInt\(dFdx\(intBitsToFloat\((r[0-9]+\.[xyzw]{2,4})\)\)\);\n  (r[0-9]+\.[xyzw]{2,4}) = floatBitsToInt\(\(intBitsToFloat\((r[0-9]+\.[xyzw]{2,4})\) \* intBitsToFloat\(\1\) \+ intBitsToFloat\(\2\)\)\);\n  (r[0-9]+\.[xyzw]{2,4}) = floatBitsToInt\(dFdy\(intBitsToFloat\(\2\)\)\);\n  (r[0-9]+\.[xyzw]{2,4}) = floatBitsToInt\(\(intBitsToFloat\((r[0-9]+\.[xyzw]{2,4})\) \* intBitsToFloat\(\5\) \+ intBitsToFloat\(\3\)\)\);\n)");
  std::smatch m;
  if (!std::regex_search(code, m, start)) return 0;
  size_t const begin = static_cast<size_t>(m.position() + m.length());
  std::string const scale = m[1];
  auto dot = scale.find('.');
  auto reg = scale.substr(0, dot + 1);
  char sx = scale[dot + 1], sy = scale[dot + 2];
  struct Change {
    size_t at, len;
    std::string replacement;
  };
  std::vector<Change> changes;
  auto cursor = code.cbegin() + static_cast<std::ptrdiff_t>(begin);
  unsigned count = 0;
  // The six groups are consecutive except for their original add/max result
  // statements. Stop at a new section; only commit an entire matched group.
  while (std::regex_search(cursor, code.cend(), m, group)) {
    size_t at = static_cast<size_t>(cursor - code.cbegin()) + static_cast<size_t>(m.position());
    if (m.position() > 400) break;
    std::string dx = m[1], source = m[2], middle = m[3], x = m[4], dy = m[5], dest = m[6], y = m[7];
    size_t n = source.size() - source.find('.') - 1;
    if (x != reg + std::string(n, sx) || y != reg + std::string(n, sy) ||
        dest.size() - dest.find('.') - 1 != n)
      return 0;
    std::string temp = "vivifyAreaSigned" + std::to_string(count);
    // Native reference: signed = value * sy; delta = .5*(sx*sy*dx(signed)-dy(signed)).
    // Original next statements add this delta to the sample or max the weight.
    std::string replacement = "  vec" + std::to_string(n) + " " + temp + " = intBitsToFloat(" + source +
                              ") * vivifyAreaSigns.y;\n" + "  " + dest +
                              " = floatBitsToInt(0.5 * (vivifyAreaSigns.x * vivifyAreaSigns.y * dFdx(" +
                              temp + ") - dFdy(" + temp + ")));\n";
    changes.push_back({at, static_cast<size_t>(m.length()), std::move(replacement)});
    cursor = code.cbegin() + static_cast<std::ptrdiff_t>(at + static_cast<size_t>(m.length()));
    ++count;
  }
  if (count != 2 && count != 3 && count != 6) return 0;
  for (auto it = changes.rbegin(); it != changes.rend(); ++it)
    code.replace(it->at, it->len, it->replacement);
  code.insert(begin, "  vec2 vivifyAreaSigns = intBitsToFloat(" + scale + ") * 2.0;\n");
  return count;
}
}  // namespace Vivify::AreaLitReconstruction
