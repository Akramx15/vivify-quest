#pragma once
#include <regex>
#include <string>
#include <string_view>
namespace Vivify::AreaLitArithmetic {
// DXBC movc with a scalar predicate splatted to multiple lanes. Keep the
// integer bit patterns intact (including NaNs); no float conversion or
// precision change. Collapse only the exact emitted four-statement sequence.
inline unsigned Apply(std::string_view shader, std::string& code) {
  if (shader != "AreaLit/Standard" && shader != "AreaLit/Projector" && shader != "AreaLit/LightMesh")
    return 0;
  static const std::regex start(R"(  ivec([234]) sel_movc([0-9]+) = (r[0-9]+)\.([xyzw]{2,4});\n)");
  unsigned changed = 0;
  std::string result;
  size_t cursor = 0;
  for (std::sregex_iterator it(code.begin(), code.end(), start), end; it != end; ++it) {
    const auto& m = *it;
    size_t pos = static_cast<size_t>(m.position()), after = pos + static_cast<size_t>(m.length());
    if (pos < cursor) continue;
    int n = m[1].str()[0] - '0';
    std::string id = m[2], reg = m[3], sw = m[4], type = "ivec" + std::to_string(n);
    if (sw.size() != static_cast<size_t>(n) || sw.find_first_not_of(sw[0]) != std::string::npos) continue;
    auto line = [&](size_t& p, std::string const& prefix, std::string& out) {
      if (code.compare(p, prefix.size(), prefix) != 0) return false;
      size_t e = code.find(";\n", p + prefix.size());
      if (e == std::string::npos || code.find('\n', p) < e) return false;
      out = code.substr(p + prefix.size(), e - p - prefix.size());
      p = e + 2;
      return !out.empty();
    };
    std::string yes, no, assignment;
    size_t next = after;
    if (!line(next, "  " + type + " set_movc" + id + " = ", yes) ||
        !line(next, "  " + type + " clr_movc" + id + " = ", no) || !line(next, "  ", assignment))
      continue;
    // Expressions are generated pure register reads or bit reinterpretations;
    // keep the gate deliberately narrow so neither arm can have side effects.
    static const std::regex pure(
        R"((r[0-9]+\.[xyzw]{2,4}|floatBitsToInt\([A-Za-z_][A-Za-z_0-9]*\.[xyzw]{2,4}\)))");
    if (!std::regex_match(yes, pure) || !std::regex_match(no, pure)) continue;
    auto eq = assignment.find(" = ");
    if (eq == std::string::npos) continue;
    auto dest = assignment.substr(0, eq);
    static const std::regex target(R"(r[0-9]+\.[xyzw]{2,4})");
    if (!std::regex_match(dest, target) || dest.size() - dest.find('.') - 1 != static_cast<size_t>(n))
      continue;
    std::string expected = dest + " = " + type + "(";
    for (int k = 0; k < n; ++k) {
      if (k) expected += ", ";
      std::string c(1, "xyzw"[k]);
      expected += "(sel_movc" + id + "." + c + " != 0) ? set_movc" + id + "." + c + " : clr_movc" + id +
                  "." + c;
    }
    expected += ")";
    if (assignment != expected) continue;
    result.append(code, cursor, pos - cursor);
    result += "  " + dest + " = (" + reg + "." + sw[0] + " != 0) ? " + yes + " : " + no + ";\n";
    cursor = next;
    ++changed;
  }
  if (changed) {
    result.append(code, cursor, std::string::npos);
    code.swap(result);
  }
  return changed;
}
}  // namespace Vivify::AreaLitArithmetic
