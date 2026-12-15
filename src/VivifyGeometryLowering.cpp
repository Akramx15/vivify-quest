#include "VivifyGeometryLowering.hpp"

#include "VivifyGeometryExpansion.hpp"

#include <cctype>
#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <regex>
#include <sstream>
#include <vector>

namespace Vivify::GeometryLowering {
namespace {

bool IsName(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

void Rename(std::string& text, std::string const& from, std::string const& to) {
  size_t at = 0;
  while ((at = text.find(from, at)) != std::string::npos) {
    bool const starts = at == 0 || !IsName(text[at - 1]);
    bool const ends = at + from.size() >= text.size() || !IsName(text[at + from.size()]);
    if (starts && ends) {
      text.replace(at, from.size(), to);
      at += to.size();
    } else {
      at += from.size();
    }
  }
}

size_t Count(std::string const& text, std::string const& what) {
  size_t n = 0;
  for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) n++;
  return n;
}

std::string Trim(std::string const& s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) a++;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
  return s.substr(a, b - a);
}

std::vector<std::string> Lines(std::string const& text) {
  std::vector<std::string> lines;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);) lines.push_back(line);
  return lines;
}

// A top-level declaration "[flat] in|out [precision] type name[[]];".
struct Declaration {
  std::string type;       // with any precision qualifier, e.g. "highp int"
  std::string name;
  std::string qualifiers; // "flat " or ""
  bool array = false;
};

std::optional<Declaration> ParseInterface(std::string const& line, std::string const& direction) {
  static std::regex const pattern(
      R"(^\s*(flat\s+|smooth\s+|noperspective\s+)?(in|out)\s+((?:highp\s+|mediump\s+|lowp\s+)?\w+)\s+(\w+)\s*(\[\s*\d*\s*\])?\s*;\s*$)");
  std::smatch m;
  if (!std::regex_match(line, m, pattern) || m[2].str() != direction) return std::nullopt;
  Declaration d;
  d.qualifiers = m[1].matched ? Trim(m[1].str()) + " " : "";
  d.type = m[3].str();
  d.name = m[4].str();
  d.array = m[5].matched;
  return d;
}

// The body of "void main()" ... its closing brace, and everything before it.
bool SplitMain(std::string const& text, std::string& header, std::string& body) {
  size_t const at = text.find("void main()");
  if (at == std::string::npos) return false;
  size_t const open = text.find('{', at);
  if (open == std::string::npos) return false;
  int depth = 0;
  for (size_t i = open; i < text.size(); i++) {
    if (text[i] == '{') depth++;
    else if (text[i] == '}' && --depth == 0) {
      header = text.substr(0, at);
      body = text.substr(open, i - open + 1);
      return true;
    }
  }
  return false;
}

// Removes every "if (VIVIFY_EYE_COPY != 0) { ... }" block (the converter's
// per-eye copy for a geometry stage under multiview; a vertex stage has no
// gl_Layer).
void RemoveEyeCopyBlocks(std::string& body) {
  static std::string const head = "if (VIVIFY_EYE_COPY != 0) {";
  size_t at;
  while ((at = body.find(head)) != std::string::npos) {
    int depth = 0;
    size_t end = std::string::npos;
    for (size_t i = at + head.size() - 1; i < body.size(); i++) {
      if (body[i] == '{') depth++;
      else if (body[i] == '}' && --depth == 0) {
        end = i;
        break;
      }
    }
    if (end == std::string::npos) return;
    body.erase(at, end - at + 1);
  }
}

bool UnrollBoundedForLoops(std::string& source) {
  // Only unroll canonical integer loops with a compile-time bound. The
  // emitted geometry remains subject to the three-output contract below.
  static std::regex const loop(
      R"(for\s*\(\s*int\s+([A-Za-z_]\w*)\s*=\s*0\s*;\s*\1\s*<\s*([1-3])\s*;\s*(?:\1\+\+|\+\+\1|\1\s*\+=\s*1)\s*\)\s*\{)");
  for (unsigned pass = 0; pass < 16; ++pass) {
    std::smatch match;
    if (!std::regex_search(source, match, loop)) return true;
    size_t const start = static_cast<size_t>(match.position());
    size_t const open = start + static_cast<size_t>(match.length()) - 1;
    int depth = 1;
    size_t close = open + 1;
    for (; close < source.size() && depth > 0; ++close) {
      if (source[close] == '{') ++depth;
      else if (source[close] == '}') --depth;
    }
    if (depth != 0) return false;
    size_t const bodyEnd = close - 1;
    std::string body = source.substr(open + 1, bodyEnd - open - 1);
    static std::regex const nested(R"(\b(for|while|do)\b|\b(break|continue)\s*;)");
    if (std::regex_search(body, nested)) return false;
    std::string expanded;
    int const count = std::stoi(match[2].str());
    for (int i = 0; i < count; ++i) {
      std::string iteration = body;
      Rename(iteration, match[1].str(), std::to_string(i));
      expanded += "{\n" + iteration + "\n}\n";
    }
    source.replace(start, close - start, expanded);
  }
  return !std::regex_search(source, loop);
}
}  // namespace

Result LowerTriangleGeometry(std::string const& vertex, std::string const& geometry) {
  Result result;
  auto refuse = [&](std::string why) {
    result.reason = std::move(why);
    return result;
  };
  if (geometry.find("layout(triangles) in;") == std::string::npos) return refuse("the geometry stage does not take triangles");
  if (geometry.find("max_vertices = 3)") == std::string::npos) return refuse("the geometry stage emits more than 3 vertices");
  std::string expandedGeometry = geometry;
  if (!UnrollBoundedForLoops(expandedGeometry))
    return refuse("the geometry stage has a loop that is not a small, canonical, statically bounded for-loop");
  if (Count(expandedGeometry, "EmitVertex();") != 3)
    return refuse("the geometry stage does not emit exactly 3 vertices after bounded-loop expansion");
  if (std::regex_search(expandedGeometry, std::regex(R"(\b(for|while|do)\b)")))
    return refuse("the geometry stage contains a loop that cannot be safely unrolled");
  if (vertex.find("gl_Position") == std::string::npos) return refuse("the vertex stage does not write gl_Position");
  if (vertex.find(kMarker) != std::string::npos) return refuse("already lowered");

  std::string vsHeader, vsBody, gsHeader, gsBody;
  if (!SplitMain(vertex, vsHeader, vsBody) || !SplitMain(expandedGeometry, gsHeader, gsBody))
    return refuse("no main() to lower");

  // The vertex program's header: inputs (only in_POSITION0) and outputs
  // (each becomes a plain global the corner runs fill).
  std::vector<Declaration> vsOutputs;
  std::string vsGlobals;      // header lines kept, outputs turned into globals
  std::string vsPreamble;     // #version, #extension, layout(num_views), precision
  bool position = false;
  for (auto const& line : Lines(vsHeader)) {
    std::string const t = Trim(line);
    if (t.empty()) continue;
    if (t.starts_with("#version") || t.starts_with("#extension") || t.starts_with("layout(num_views") ||
        t.starts_with("precision ")) {
      vsPreamble += t + "\n";
      continue;
    }
    if (auto in = ParseInterface(t, "in")) {
      if (in->name != "in_POSITION0" || in->array) return refuse("the vertex stage reads " + in->name);
      position = true;
      continue;
    }
    if (auto out = ParseInterface(t, "out")) {
      if (out->array) return refuse("an array output from the vertex stage");
      vsOutputs.push_back(*out);
      continue;
    }
    if (t.starts_with("in ") || t.starts_with("out ") || t.find(" in ") != std::string::npos ||
        t.find(" out ") != std::string::npos) {
      if (t.find("uniform") == std::string::npos) return refuse("an interface declaration not understood: " + t);
    }
    vsGlobals += t + "\n";
  }
  if (!position) return refuse("the vertex stage has no in_POSITION0");

  // The geometry program's header: inputs (arrays of the vertex outputs),
  // outputs (the lowered program's own), uniforms.
  std::vector<Declaration> gsOutputs;
  std::vector<std::string> gsInputs;
  std::string gsGlobals;
  {
    int skipDepth = 0;  // inside "#ifdef GL_EXT_multiview_tessellation_geometry_shader"
    for (auto const& line : Lines(gsHeader)) {
      std::string const t = Trim(line);
      if (t.empty()) continue;
      if (skipDepth > 0) {
        if (t.starts_with("#if")) skipDepth++;
        else if (t.starts_with("#endif")) skipDepth--;
        continue;
      }
      if (t == "#ifdef GL_EXT_multiview_tessellation_geometry_shader") {
        skipDepth = 1;
        continue;
      }
      if (t.starts_with("#version") || t.starts_with("#extension") || t.starts_with("precision ") ||
          t.starts_with("layout(triangles") || t.starts_with("layout(triangle_strip") ||
          t.starts_with("layout(invocations") || t.starts_with("layout(num_views") ||
          t.starts_with("#define VIVIFY_EYE_COPY"))
        continue;
      if (t.starts_with("#")) return refuse("a preprocessor line in the geometry stage: " + t);
      if (auto in = ParseInterface(t, "in")) {
        if (!in->array) return refuse("a geometry input that is not per vertex: " + in->name);
        gsInputs.push_back(in->name);
        continue;
      }
      if (auto out = ParseInterface(t, "out")) {
        if (out->array) return refuse("an array output from the geometry stage");
        gsOutputs.push_back(*out);
        continue;
      }
      if (t.find("uniform") == std::string::npos) return refuse("a geometry declaration not understood: " + t);
      // The same uniform twice is fine; a different one under a taken name is not.
      if (vsGlobals.find(t) != std::string::npos) continue;
      gsGlobals += t + "\n";
    }
  }
  for (auto const& name : gsInputs) {
    bool found = false;
    for (auto const& out : vsOutputs) found = found || out.name == name;
    if (!found) return refuse("the geometry stage reads " + name + ", which the vertex stage does not write");
  }

  // The vertex body, as a function over globals.
  std::string vs = vsBody;
  Rename(vs, "in_POSITION0", "vivify_corner_position");
  Rename(vs, "gl_Position", "vivify_v_Position");
  for (auto const& out : vsOutputs) Rename(vs, out.name, "vivify_v_" + out.name);
  Rename(vsGlobals, "in_POSITION0", "vivify_corner_position");

  // The geometry body: inputs from the three corner runs, outputs into
  // temporaries kept for this vertex's corner when it emits.
  std::string gs = gsBody;
  RemoveEyeCopyBlocks(gs);
  {
    std::string kept;
    for (auto const& line : Lines(gs)) {
      if (line.find("gl_InvocationID") != std::string::npos || line.find("vivify_LeftToRight") != std::string::npos ||
          line.find("EndPrimitive") != std::string::npos)
        continue;
      kept += line + "\n";
    }
    gs = kept;
  }
  if (gs.find("gl_Layer") != std::string::npos || gs.find("VIVIFY_EYE_COPY") != std::string::npos ||
      gs.find("gl_PrimitiveIDIn") != std::string::npos)
    return refuse("the geometry stage uses a per-primitive or per-layer value");
  gs = std::regex_replace(gs, std::regex(R"(gl_in\[\s*([^\]]+?)\s*\]\.gl_Position)"), "vivify_c_Position[$1]");
  if (gs.find("gl_in") != std::string::npos) return refuse("the geometry stage reads gl_in beyond gl_Position");
  for (auto const& name : gsInputs) Rename(gs, name, "vivify_c_" + name);
  for (auto const& out : gsOutputs) Rename(gs, out.name, "vivify_g_" + out.name);
  Rename(gs, "gl_Position", "vivify_g_Position");
  Rename(gs, "EmitVertex", "vivify_emit_vertex");

  std::string text;
  text += vsPreamble;
  text += std::string(kMarker) + "\n";
  text += "in vec4 in_POSITION0;\nin vec4 in_TEXCOORD4;\nin vec4 in_TEXCOORD5;\nin vec4 in_TEXCOORD6;\nin vec4 in_TEXCOORD7;\n";
  for (auto const& out : gsOutputs) text += out.qualifiers + "out " + out.type + " " + out.name + ";\n";
  text += "vec4 vivify_corner_position;\nvec4 vivify_v_Position;\nvec4 vivify_c_Position[3];\nvec4 vivify_g_Position;\n";
  text += "int vivify_corner;\nint vivify_emit;\n";
  for (auto const& out : vsOutputs) {
    text += out.type + " vivify_v_" + out.name + ";\n";
    text += out.type + " vivify_c_" + out.name + "[3];\n";
  }
  for (auto const& out : gsOutputs) text += out.type + " vivify_g_" + out.name + ";\n";
  text += vsGlobals;
  text += gsGlobals;
  text += "void vivify_vertex() " + vs + "\n";
  text += "void vivify_emit_vertex() {\n  if (vivify_emit == vivify_corner) {\n    gl_Position = vivify_g_Position;\n";
  for (auto const& out : gsOutputs) text += "    " + out.name + " = vivify_g_" + out.name + ";\n";
  text += "  }\n  vivify_emit++;\n}\n";
  text += "void vivify_geometry() " + gs + "\n";
  text += "void main() {\n";
  text += "  bool vivify_prepared = in_TEXCOORD4.w > 0.5;\n";
  text += "  vivify_corner = vivify_prepared ? clamp(int(in_TEXCOORD4.x + 0.5), 0, 2) : 0;\n";
  char const* corners[3] = {"in_TEXCOORD5", "in_TEXCOORD6", "in_TEXCOORD7"};
  for (int c = 0; c < 3; c++) {
    text += "  vivify_corner_position = vivify_prepared ? " + std::string(corners[c]) + " : in_POSITION0;\n";
    text += "  vivify_vertex();\n";
    text += "  vivify_c_Position[" + std::to_string(c) + "] = vivify_v_Position;\n";
    for (auto const& out : vsOutputs)
      text += "  vivify_c_" + out.name + "[" + std::to_string(c) + "] = vivify_v_" + out.name + ";\n";
  }
  text += "  if (!vivify_prepared) {\n    gl_Position = vivify_c_Position[0];\n";
  for (auto const& out : gsOutputs) text += "    " + out.name + " = " + out.type.substr(out.type.find_last_of(' ') + 1) + "(0);\n";
  text += "    return;\n  }\n";
  // A triangle the geometry stage emits nothing for is not drawn: every
  // corner left at w = 0 is clipped away.
  text += "  gl_Position = vec4(0.0);\n";
  text += "  vivify_emit = 0;\n  vivify_geometry();\n}\n";
  result.ok = true;
  result.source = std::move(text);
  return result;
}

std::optional<Gate> OpeningUniformReturn(std::string const& geometry) {
  size_t const mainAt = geometry.find("void main()");
  if (mainAt == std::string::npos) return std::nullopt;
  size_t const open = geometry.find('{', mainAt);
  if (open == std::string::npos) return std::nullopt;
  // Plain uniforms declared before main: name -> declaration line.
  std::map<std::string, std::string> uniforms;
  {
    std::istringstream head(geometry.substr(0, mainAt));
    static std::regex const decl(R"(^\s*uniform\s+(?:(?:highp|mediump|lowp)\s+)?(\w+)\s+(\w+)\s*(\[\d+\])?\s*;\s*$)");
    for (std::string line; std::getline(head, line);) {
      std::smatch m;
      if (std::regex_match(line, m, decl) && m[1] != "sampler2D") uniforms[m[2]] = line;
    }
  }
  std::istringstream body(geometry.substr(open + 1));
  std::vector<std::string> lines;
  for (std::string line; std::getline(body, line) && lines.size() < 64;) {
    size_t const first = line.find_first_not_of(" \t");
    if (first == std::string::npos) continue;
    lines.push_back(line.substr(first));
  }
  static std::regex const declaration(R"(^(?:ivec4|uvec4|vec4|ivec3|vec3|ivec2|vec2|int|uint|float|bool|mat4)\s+\w.*;$)");
  size_t i = 0;
  while (i < lines.size() && std::regex_match(lines[i], declaration)) i++;
  if (i + 3 >= lines.size()) return std::nullopt;
  static std::regex const test(R"(^(r\d+)\.([xyzw]) = \((.+)\) \? -1 : 0;$)");
  std::smatch m;
  if (!std::regex_match(lines[i], m, test)) return std::nullopt;
  std::string const reg = m[1].str() + "." + m[2].str();
  std::string const condition = m[3];
  if (lines[i + 1] != "if (" + reg + " != 0) {" || lines[i + 2] != "return;" || lines[i + 3] != "}")
    return std::nullopt;
  // Only uniforms, literals and operators: nothing the vertex stage does not have.
  static std::set<std::string> const allowed = {"float", "int", "uint", "abs", "floor", "intBitsToFloat",
                                                "floatBitsToInt", "uintBitsToFloat", "floatBitsToUint"};
  Gate gate;
  gate.condition = condition;
  std::set<std::string> needed;
  for (size_t at = 0; at < condition.size();) {
    char const c = condition[at];
    if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
      size_t end = at;
      while (end < condition.size() &&
             (std::isalnum(static_cast<unsigned char>(condition[end])) || condition[end] == '_'))
        end++;
      std::string const word = condition.substr(at, end - at);
      // A swizzle or member after a dot is not a name.
      bool const member = at > 0 && condition[at - 1] == '.';
      if (!member && !allowed.contains(word)) {
        auto it = uniforms.find(word);
        if (it == uniforms.end()) return std::nullopt;
        needed.insert(word);
      }
      at = end;
    } else if (std::isdigit(static_cast<unsigned char>(c))) {
      // A literal, including 1.0, 9.99e-06 and 0x3f800000.
      while (at < condition.size() &&
             (std::isalnum(static_cast<unsigned char>(condition[at])) || condition[at] == '.' ||
              ((condition[at] == '-' || condition[at] == '+') && at > 0 &&
               (condition[at - 1] == 'e' || condition[at - 1] == 'E'))))
        at++;
    } else {
      at++;
    }
  }
  if (needed.empty()) return std::nullopt;
  for (auto const& name : needed) gate.declarations += uniforms[name] + "\n";
  return gate;
}

bool WithGate(std::string& vertex, Gate const& gate) {
  size_t const mainAt = vertex.find("void main()");
  if (mainAt == std::string::npos || vertex.find("vivify_gated_main") != std::string::npos) return false;
  size_t const end = vertex.rfind('}');
  if (end == std::string::npos || end < mainAt) return false;
  std::string declarations;
  std::istringstream lines(gate.declarations);
  static std::regex const name(R"(\b(\w+)\s*(\[\d+\])?\s*;\s*$)");
  for (std::string line; std::getline(lines, line);) {
    std::smatch m;
    if (!std::regex_search(line, m, name)) return false;
    // Already declared (as a uniform or anything else): the vertex stage's own wins.
    if (std::regex_search(vertex, std::regex("\\b" + m[1].str() + "\\b"))) continue;
    declarations += line + "\n";
  }
  vertex.insert(end + 1, "\nvoid main() {\n  vivify_gated_main();\n  if (" + gate.condition +
                             ") gl_Position = vec4(0.0);\n}\n");
  vertex.replace(mainAt, std::string("void main()").size(), "void vivify_gated_main()");
  vertex.insert(mainAt, declarations);
  return true;
}

// ---------------------------------------------------------------------------
// Geometry CPU Patch V4: generalized lowering.

namespace {

namespace GX = Vivify::GeometryExpansion;

std::string ZeroOf(std::string const& type) {
  // "highp int" -> "int(0)", "vec4" -> "vec4(0)".
  size_t const space = type.find_last_of(' ');
  return (space == std::string::npos ? type : type.substr(space + 1)) + "(0)";
}

bool Mentions(std::string const& text, std::string const& word) {
  return std::regex_search(text, std::regex("\\b" + word + "\\b"));
}

// Unrolls canonical constant-bounded integer for-loops, innermost first:
//   for (int i = A; i < B; i++) { ... }   (also <=, ++i, i += 1)
// A loop whose body writes the counter, or leaves early (break/continue),
// is not unrolled; nor is one over maxTrip iterations, or past maxTotal in
// all. The caller refuses whatever loop is left.
bool UnrollConstantLoops(std::string& body, V4Options const& options, std::string& why) {
  static std::regex const loop(
      R"(for\s*\(\s*int\s+([A-Za-z_]\w*)\s*=\s*(\d+)\s*;\s*\1\s*(<=|<)\s*(\d+)\s*;\s*(?:\1\s*\+\+|\+\+\s*\1|\1\s*\+=\s*1)\s*\)\s*\{)");
  static std::regex const inner(R"(\b(for|while|do)\b)");
  static std::regex const exits(R"(\b(break|continue)\s*;)");
  int total = 0;
  for (int guard = 0; guard < 4096; ++guard) {
    // The first canonical loop with no loop inside it.
    bool found = false;
    size_t start = 0, open = 0, close = 0;
    std::string var;
    int trip = 0;
    for (auto it = std::sregex_iterator(body.begin(), body.end(), loop); it != std::sregex_iterator(); ++it) {
      auto const& m = *it;
      size_t const s = static_cast<size_t>(m.position());
      size_t const o = s + static_cast<size_t>(m.length()) - 1;
      int depth = 1;
      size_t c = o + 1;
      for (; c < body.size() && depth > 0; ++c) {
        if (body[c] == '{') ++depth;
        else if (body[c] == '}') --depth;
      }
      if (depth != 0) {
        why = "an unbalanced loop body";
        return false;
      }
      std::string const inside = body.substr(o + 1, c - 1 - (o + 1));
      if (std::regex_search(inside, inner)) continue;  // an outer loop: its inner one first
      if (std::regex_search(inside, exits)) {
        why = "a loop that leaves early (break/continue)";
        return false;
      }
      std::string const name = m[1].str();
      if (std::regex_search(inside, std::regex("\\b" + name + R"(\s*(=[^=]|\+\+|--|[-+*/%&|^]=))")) ||
          std::regex_search(inside, std::regex(R"((\+\+|--)\s*)" + name + "\\b"))) {
        why = "a loop whose body changes its counter";
        return false;
      }
      long const from = std::stol(m[2].str());
      long const to = std::stol(m[4].str());
      long const n = (m[3].str() == "<=" ? to + 1 : to) - from;
      trip = n > 0 ? static_cast<int>(std::min<long>(n, 1L << 20)) : 0;
      if (trip > options.maxLoopTrip) {
        why = "a loop of " + std::to_string(n) + " iterations, over the limit of " + std::to_string(options.maxLoopTrip);
        return false;
      }
      start = s;
      open = o;
      close = c;  // one past the closing brace
      var = name;
      found = true;
      total += trip;
      if (total > options.maxUnrolledIterations) {
        why = "loops that unroll to more than " + std::to_string(options.maxUnrolledIterations) + " iterations";
        return false;
      }
      std::string const inner_body = inside;
      std::string expanded;
      for (int i = 0; i < trip; ++i) {
        std::string iteration = inner_body;
        Rename(iteration, var, std::to_string(from + i));
        expanded += "{\n" + iteration + "\n}\n";
      }
      body.replace(start, close - start, expanded);
      if (body.size() > (512u << 10)) {
        why = "loops that unroll to more than 512 KiB of source";
        return false;
      }
      break;
    }
    if (!found) return true;
    (void)open;
  }
  why = "too many loops";
  return false;
}

}  // namespace

V4Result LowerGeometryV4(std::string const& vertex, std::string const& geometry, V4Options const& options) {
  V4Result result;
  auto refuse = [&](std::string why) {
    result.ok = false;
    result.reason = std::move(why);
    result.source.clear();
    return result;
  };
  if (vertex.find(kMarker) != std::string::npos || vertex.find(kMarkerV4) != std::string::npos)
    return refuse("already lowered");
  if (vertex.find("gl_Position") == std::string::npos) return refuse("the vertex stage does not write gl_Position");

  std::string vsHeader, vsBody, gsHeader, gsBody;
  if (!SplitMain(vertex, vsHeader, vsBody) || !SplitMain(geometry, gsHeader, gsBody)) return refuse("no main() to lower");

  // The geometry program's header: topologies, interface, uniforms.
  std::optional<GX::InputTopology> input;
  std::optional<GX::OutputTopology> output;
  int maxVertices = 0;
  std::vector<Declaration> gsOutputs;
  std::vector<Declaration> gsInputs;
  std::string gsGlobals;
  // Unity's instancing array size, which every instanced program declares
  // ("#ifndef UNITY_RUNTIME_INSTANCING_ARRAY_SIZE" / "#define ..." / "#endif",
  // 0.17.0): kept, and declared once when the vertex stage has it too.
  std::string gsInstancingBlock;
  int instancingDepth = 0;
  {
    static std::regex const inLayout(R"(^layout\s*\(\s*(\w+)\s*\)\s*in\s*;$)");
    static std::regex const instancingDefine(R"(^#define\s+UNITY_RUNTIME_INSTANCING_ARRAY_SIZE\s+\d+$)");
    static std::regex const outLayout(R"(^layout\s*\(\s*(\w+)\s*,\s*max_vertices\s*=\s*(\d+)\s*\)\s*out\s*;$)");
    int skipDepth = 0;  // inside the converter's "#ifdef GL_EXT_multiview_tessellation_geometry_shader" blocks
    for (auto const& line : Lines(gsHeader)) {
      std::string const t = Trim(line);
      if (t.empty() || t.starts_with("//")) continue;
      if (skipDepth > 0) {
        if (t.starts_with("#if")) skipDepth++;
        else if (t.starts_with("#endif")) skipDepth--;
        continue;
      }
      if (t == "#ifdef GL_EXT_multiview_tessellation_geometry_shader") {
        skipDepth = 1;
        continue;
      }
      if (t.starts_with("#version") || t.starts_with("#extension") || t.starts_with("precision ") ||
          t.starts_with("#define VIVIFY_EYE_COPY"))
        continue;
      if (instancingDepth == 0 && t == "#ifndef UNITY_RUNTIME_INSTANCING_ARRAY_SIZE") {
        instancingDepth = 1;
        gsInstancingBlock += t + "\n";
        continue;
      }
      if (instancingDepth == 1 && std::regex_match(t, instancingDefine)) {
        gsInstancingBlock += t + "\n";
        continue;
      }
      if (instancingDepth == 1 && t == "#endif") {
        instancingDepth = 0;
        gsInstancingBlock += t + "\n";
        continue;
      }
      if (t.starts_with("#")) return refuse("a preprocessor line in the geometry stage: " + t);
      std::smatch m;
      if (std::regex_match(t, m, inLayout)) {
        auto parsed = GX::ParseInputTopology(m[1].str());
        if (!parsed) return refuse("the geometry stage takes " + m[1].str());
        input = parsed;
        continue;
      }
      if (std::regex_match(t, m, outLayout)) {
        auto parsed = GX::ParseOutputTopology(m[1].str());
        if (!parsed) return refuse("the geometry stage emits " + m[1].str());
        output = parsed;
        maxVertices = std::stoi(m[2].str().substr(0, 6));
        continue;
      }
      if (t.starts_with("layout(invocations") || t.starts_with("layout (invocations"))
        return refuse("an instanced geometry stage (invocations)");
      if (t.find("stream") != std::string::npos && t.starts_with("layout"))
        return refuse("a geometry stage with output streams");
      if (t.starts_with("layout(num_views")) continue;
      if (auto in = ParseInterface(t, "in")) {
        if (!in->array) return refuse("a geometry input that is not per vertex: " + in->name);
        gsInputs.push_back(*in);
        continue;
      }
      if (auto out = ParseInterface(t, "out")) {
        if (out->array) return refuse("an array output from the geometry stage");
        gsOutputs.push_back(*out);
        continue;
      }
      if (t.find("uniform") == std::string::npos) return refuse("a geometry declaration not understood: " + t);
      gsGlobals += t + "\n";
    }
  }
  if (instancingDepth != 0) return refuse("an unterminated #ifndef UNITY_RUNTIME_INSTANCING_ARRAY_SIZE");
  if (!input) return refuse("the geometry stage declares no input topology");
  if (!output) return refuse("the geometry stage declares no output topology");
  if (maxVertices < 1) return refuse("the geometry stage declares max_vertices = 0");
  if (maxVertices > options.maxOutputVertices)
    return refuse("max_vertices = " + std::to_string(maxVertices) + ", over the V4 limit of " +
                  std::to_string(options.maxOutputVertices));
  GX::Layout layout{*input, *output, maxVertices, 0};
  if (GX::ElementsPerPrimitive(layout) == 0)
    return refuse("max_vertices = " + std::to_string(maxVertices) + " cannot complete one " +
                  std::string(GX::Name(*output)) + " element");
  int const corners = GX::Corners(*input);
  bool const points = *input == GX::InputTopology::Points;

  // The vertex program's header.
  std::vector<Declaration> vsOutputs;
  // Streams besides the position that every corner needs (lines and
  // triangles input): corner 0 reads the stream's own channel, the other
  // corners the carrier channels GeometryExpansion::CornerSlots assigns.
  struct CornerInput {
    GX::CornerStream stream;
    Declaration declaration;
  };
  std::vector<CornerInput> cornerInputs;
  std::string vsGlobals, vsPreamble, vsInputs;
  bool position = false;
  for (auto const& line : Lines(vsHeader)) {
    std::string const t = Trim(line);
    if (t.empty()) continue;
    if (t.starts_with("#version") || t.starts_with("#extension") || t.starts_with("layout(num_views") ||
        t.starts_with("precision ")) {
      vsPreamble += t + "\n";
      continue;
    }
    if (auto in = ParseInterface(t, "in")) {
      if (in->array) return refuse("an array input to the vertex stage");
      if (in->name == "in_TEXCOORD4" || in->name == "in_TEXCOORD5" || in->name == "in_TEXCOORD6" ||
          in->name == "in_TEXCOORD7")
        return refuse("the vertex stage reads " + in->name + ", which carries the V4 selector or corners");
      if (in->name == "in_POSITION0") position = true;
      else if (!points) {
        auto const stream = GX::CornerStreamOfGlsl(in->name);
        if (!stream)
          return refuse("the vertex stage reads " + in->name +
                        " (only the position, normal, tangent, colour and UV0-UV3 can reach every " +
                        std::string(GX::Name(*input)) + " corner)");
        if (in->type.find("int") != std::string::npos || in->type.find("bool") != std::string::npos)
          return refuse("the vertex stage reads " + in->name + " as " + in->type + ", which a corner channel cannot carry");
        layout.cornerStreams |= GX::Bit(*stream);
        cornerInputs.push_back(CornerInput{*stream, *in});
      }
      vsInputs += t + "\n";
      continue;
    }
    if (auto out = ParseInterface(t, "out")) {
      if (out->array) return refuse("an array output from the vertex stage");
      vsOutputs.push_back(*out);
      continue;
    }
    if (t.starts_with("in ") || t.starts_with("out ") || t.find(" in ") != std::string::npos ||
        t.find(" out ") != std::string::npos) {
      if (t.find("uniform") == std::string::npos) return refuse("an interface declaration not understood: " + t);
    }
    vsGlobals += t + "\n";
  }
  if (!points && !position) return refuse("the vertex stage has no in_POSITION0");
  std::vector<GX::CornerSlot> cornerSlots;
  if (!points && layout.cornerStreams) {
    auto slots = GX::CornerSlots(layout);
    if (!slots)
      return refuse("the vertex stage reads " + std::to_string(cornerInputs.size()) +
                    " streams besides the position, more than the free channels can carry to every " +
                    std::string(GX::Name(*input)) + " corner");
    cornerSlots = *slots;
  }
  if (Mentions(vsBody, "gl_VertexID")) return refuse("the vertex stage reads gl_VertexID");
  for (auto const& in : gsInputs) {
    bool found = false;
    for (auto const& out : vsOutputs) found = found || out.name == in.name;
    if (!found) return refuse("the geometry stage reads " + in.name + ", which the vertex stage does not write");
  }
  // A uniform both stages declare is declared once; the same name declared
  // differently is a conflict.
  {
    std::string kept;
    for (auto const& line : Lines(gsGlobals)) {
      if (vsGlobals.find(line) != std::string::npos) continue;
      static std::regex const named(R"(\b(\w+)\s*(\[\d+\])?\s*;\s*$)");
      std::smatch m;
      if (std::regex_search(line, m, named) && Mentions(vsGlobals, m[1].str()))
        return refuse("the stages declare " + m[1].str() + " differently");
      kept += line + "\n";
    }
    // Before the declarations that size arrays by it.
    if (!gsInstancingBlock.empty() && !Mentions(vsGlobals, "UNITY_RUNTIME_INSTANCING_ARRAY_SIZE"))
      kept = gsInstancingBlock + kept;
    gsGlobals = kept;
  }

  // The geometry body.
  std::string gs = gsBody;
  RemoveEyeCopyBlocks(gs);
  {
    std::string kept;
    // Multiview picks the eye's layer by the view: a stereo-instanced
    // variant's "gl_Layer = eye;" does nothing there, and the eye it reads
    // comes from gl_ViewID_OVR in the vertex stage (0.17.0).
    bool const multiview = Mentions(vertex, "gl_ViewID_OVR");
    static std::regex const layerWrite(R"(^gl_Layer\s*=[^;]*;$)");
    for (auto const& line : Lines(gs)) {
      std::string const t = Trim(line);
      if (t.starts_with("int vivify_EyeCopy =") || t.starts_with("mat4 vivify_LeftToRight =")) continue;
      if (multiview && std::regex_match(t, layerWrite)) continue;
      kept += line + "\n";
    }
    gs = kept;
  }
  struct Banned {
    char const* word;
    char const* why;
  };
  static Banned const banned[] = {
      {"gl_Layer", "writes gl_Layer"},
      {"gl_ViewportIndex", "writes gl_ViewportIndex"},
      {"gl_PrimitiveID", "writes gl_PrimitiveID"},
      {"gl_InvocationID", "reads gl_InvocationID"},
      {"VIVIFY_EYE_COPY", "keeps a per-eye copy the lowering cannot remove"},
      {"vivify_EyeCopy", "keeps a per-eye copy the lowering cannot remove"},
      {"vivify_LeftToRight", "keeps a per-eye copy the lowering cannot remove"},
      {"gl_PointSize", "uses gl_PointSize"},
      {"EmitStreamVertex", "uses output streams"},
      {"EndStreamPrimitive", "uses output streams"},
      {"imageStore", "writes an image"},
      {"barrier", "uses a barrier"},
      {"memoryBarrier", "uses a memory barrier"},
  };
  for (auto const& ban : banned)
    if (Mentions(gs, ban.word)) return refuse(std::string("the geometry stage ") + ban.why);
  if (std::regex_search(gs, std::regex(R"(\b(imageAtomic\w*|atomic\w*)\s*\()")))
    return refuse("the geometry stage uses atomics");
  {
    std::string why;
    if (!UnrollConstantLoops(gs, options, why)) return refuse("the geometry stage has " + why);
  }
  if (std::regex_search(gs, std::regex(R"(\b(for|while|do)\b)")))
    return refuse("the geometry stage has a loop that is not canonical and constant-bounded");
  result.emitCalls = static_cast<int>(Count(gs, "EmitVertex"));
  if (result.emitCalls == 0) return refuse("the geometry stage never emits a vertex");
  gs = std::regex_replace(gs, std::regex(R"(gl_in\s*\.\s*length\s*\(\s*\))"), std::to_string(corners));
  gs = std::regex_replace(gs, std::regex(R"(gl_in\[\s*([^\]]+?)\s*\]\.gl_Position)"), "vivify_c_Position[$1]");
  if (gs.find("gl_in") != std::string::npos) return refuse("the geometry stage reads gl_in beyond gl_Position");
  Rename(gs, "gl_PrimitiveIDIn", "vivify_primitive_id");
  for (auto const& in : gsInputs) Rename(gs, in.name, "vivify_c_" + in.name);
  for (auto const& out : gsOutputs) Rename(gs, out.name, "vivify_g_" + out.name);
  Rename(gs, "gl_Position", "vivify_g_Position");
  Rename(gs, "EmitVertex", "vivify_emit_vertex");
  Rename(gs, "EndPrimitive", "vivify_end_primitive");
  if (std::regex_search(gs, std::regex(R"(\bgl_\w+)"))) {
    std::smatch m;
    std::regex_search(gs, m, std::regex(R"(\bgl_\w+)"));
    return refuse("the geometry stage uses " + m[0].str());
  }

  // The vertex body, as a function over globals.
  std::string vs = vsBody;
  if (!points) {
    Rename(vs, "in_POSITION0", "vivify_corner_position");
    Rename(vsGlobals, "in_POSITION0", "vivify_corner_position");
    for (auto const& in : cornerInputs) {
      Rename(vs, in.declaration.name, "vivify_corner_" + in.declaration.name);
      Rename(vsGlobals, in.declaration.name, "vivify_corner_" + in.declaration.name);
    }
  }
  Rename(vs, "gl_Position", "vivify_v_Position");
  for (auto const& out : vsOutputs) Rename(vs, out.name, "vivify_v_" + out.name);

  std::string const C = std::to_string(corners);
  std::string const MAX = std::to_string(maxVertices);
  int const candidates = GX::CornersPerElement(*output);  // 1, 2 or 3 kept emissions
  int const elements = GX::ElementsPerPrimitive(layout);
  result.signature = GX::Signature(layout);

  std::string text;
  text += vsPreamble;
  text += std::string(kMarkerV4) + " " + result.signature + "\n";
  if (points) text += vsInputs;
  else {
    text += "in vec4 in_POSITION0;\n";
    for (auto const& in : cornerInputs)
      text += in.declaration.qualifiers + "in " + in.declaration.type + " " + in.declaration.name + ";\n";
    for (auto const& slot : cornerSlots)
      for (auto const& in : cornerInputs)
        if (in.stream == slot.source)
          text += in.declaration.qualifiers + "in " + in.declaration.type + " " +
                  std::string(GX::GlslName(slot.carrier)) + ";\n";
  }
  text += "in vec4 in_TEXCOORD4;\n";
  for (int c = 0; c < GX::CornerChannels(*input); ++c) text += "in vec4 in_TEXCOORD" + std::to_string(5 + c) + ";\n";
  for (auto const& out : gsOutputs) text += out.qualifiers + "out " + out.type + " " + out.name + ";\n";
  if (!points) {
    text += "vec4 vivify_corner_position;\n";
    for (auto const& in : cornerInputs) text += in.declaration.type + " vivify_corner_" + in.declaration.name + ";\n";
  }
  text += "vec4 vivify_v_Position;\nvec4 vivify_c_Position[" + C + "];\nvec4 vivify_g_Position;\n";
  text += "int vivify_primitive_id;\nint vivify_emit;\nint vivify_strip;\nint vivify_want;\nint vivify_pos[" + MAX + "];\n";
  for (auto const& out : vsOutputs) {
    text += out.type + " vivify_v_" + out.name + ";\n";
    text += out.type + " vivify_c_" + out.name + "[" + C + "];\n";
  }
  for (auto const& out : gsOutputs) text += out.type + " vivify_g_" + out.name + ";\n";
  for (int k = 0; k < candidates; ++k) {
    text += "vec4 vivify_o" + std::to_string(k) + "_Position;\n";
    for (auto const& out : gsOutputs) text += out.type + " vivify_o" + std::to_string(k) + "_" + out.name + ";\n";
  }
  text += vsGlobals;
  text += gsGlobals;
  text += "void vivify_vertex() " + vs + "\n";

  // EmitVertex: record where in its strip this vertex is, and keep it when
  // it is one this mesh vertex may draw (element .. element + 2).
  text += "void vivify_emit_vertex() {\n  if (vivify_emit < " + MAX + ") {\n    vivify_pos[vivify_emit] = vivify_strip;\n";
  text += "    int vivify_k = vivify_emit - vivify_want;\n";
  for (int k = 0; k < candidates; ++k) {
    std::string const o = "vivify_o" + std::to_string(k) + "_";
    text += std::string(k == 0 ? "    if" : "    else if") + " (vivify_k == " + std::to_string(k) + ") {\n";
    text += "      " + o + "Position = vivify_g_Position;\n";
    for (auto const& out : gsOutputs) text += "      " + o + out.name + " = vivify_g_" + out.name + ";\n";
    text += "    }\n";
  }
  text += "  }\n  vivify_emit++;\n  vivify_strip++;\n}\n";
  text += "void vivify_end_primitive() { vivify_strip = 0; }\n";
  text += "void vivify_geometry() " + gs + "\n";

  // Which kept vertex this corner draws (GeometryExpansion::ResolveCorner).
  text += "int vivify_resolve(int e, int c) {\n";
  text += "  int n = min(vivify_emit, " + MAX + ");\n";
  text += "  if (e < 0 || e >= " + std::to_string(elements) + ") return -1;\n";
  switch (*output) {
    case GX::OutputTopology::Points:
      text += "  return (c == 0 && e < n) ? 0 : -1;\n";
      break;
    case GX::OutputTopology::LineStrip:
      text += "  if (c < 0 || c > 1 || e + 1 >= n || vivify_pos[e + 1] != vivify_pos[e] + 1) return -1;\n";
      text += "  return c;\n";
      break;
    case GX::OutputTopology::TriangleStrip:
      text += "  if (c < 0 || c > 2 || e + 2 >= n || vivify_pos[e + 2] != vivify_pos[e] + 2) return -1;\n";
      text += "  bool odd = (vivify_pos[e] & 1) != 0;\n";
      text += "  if (c == 2) return 2;\n";
      text += "  if (c == 0) return odd ? 1 : 0;\n";
      text += "  return odd ? 0 : 1;\n";
      break;
  }
  text += "}\n";

  text += "void main() {\n";
  text += "  bool vivify_prepared = in_TEXCOORD4.w > 1.5;\n";
  if (points) {
    text += "  vivify_vertex();\n  vivify_c_Position[0] = vivify_v_Position;\n";
    for (auto const& out : vsOutputs) text += "  vivify_c_" + out.name + "[0] = vivify_v_" + out.name + ";\n";
  } else {
    for (int c = 0; c < corners; c++) {
      text += "  vivify_corner_position = vivify_prepared ? in_TEXCOORD" + std::to_string(5 + c) + " : in_POSITION0;\n";
      for (auto const& in : cornerInputs) {
        std::string from = in.declaration.name;
        for (auto const& slot : cornerSlots)
          if (slot.source == in.stream && slot.corner == c)
            from = "(vivify_prepared ? " + std::string(GX::GlslName(slot.carrier)) + " : " + in.declaration.name + ")";
        text += "  vivify_corner_" + in.declaration.name + " = " + from + ";\n";
      }
      text += "  vivify_vertex();\n";
      text += "  vivify_c_Position[" + std::to_string(c) + "] = vivify_v_Position;\n";
      for (auto const& out : vsOutputs)
        text += "  vivify_c_" + out.name + "[" + std::to_string(c) + "] = vivify_v_" + out.name + ";\n";
    }
  }
  std::string const pointSize = *output == GX::OutputTopology::Points ? "  gl_PointSize = 1.0;\n" : "";
  text += "  if (!vivify_prepared) {\n    gl_Position = vivify_c_Position[0];\n";
  for (auto const& out : gsOutputs) text += "    " + out.name + " = " + ZeroOf(out.type) + ";\n";
  text += "  " + pointSize + "    return;\n  }\n";
  text += "  int vivify_element = int(in_TEXCOORD4.x + 0.5);\n";
  text += "  int vivify_corner = int(in_TEXCOORD4.y + 0.5);\n";
  text += "  vivify_primitive_id = int(in_TEXCOORD4.z + 0.5);\n";
  text += "  vivify_want = vivify_element;\n  vivify_emit = 0;\n  vivify_strip = 0;\n";
  text += "  for (int vivify_i = 0; vivify_i < " + MAX + "; vivify_i++) vivify_pos[vivify_i] = -1;\n";
  for (int k = 0; k < candidates; ++k) {
    std::string const o = "vivify_o" + std::to_string(k) + "_";
    text += "  " + o + "Position = vec4(0.0);\n";
    for (auto const& out : gsOutputs) text += "  " + o + out.name + " = " + ZeroOf(out.type) + ";\n";
  }
  text += "  vivify_geometry();\n";
  text += "  int vivify_pick = vivify_resolve(vivify_element, vivify_corner);\n";
  // An element this run did not draw goes outside the clip volume (x > w),
  // so no point, segment or triangle of it is rasterized.
  text += "  gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n";
  for (auto const& out : gsOutputs) text += "  " + out.name + " = " + ZeroOf(out.type) + ";\n";
  for (int k = 0; k < candidates; ++k) {
    std::string const o = "vivify_o" + std::to_string(k) + "_";
    text += std::string(k == 0 ? "  if" : "  else if") + " (vivify_pick == " + std::to_string(k) + ") {\n";
    text += "    gl_Position = " + o + "Position;\n";
    for (auto const& out : gsOutputs) text += "    " + out.name + " = " + o + out.name + ";\n";
    text += "  }\n";
  }
  text += pointSize;
  text += "}\n";
  result.ok = true;
  result.source = std::move(text);
  return result;
}

}  // namespace Vivify::GeometryLowering
