// Runs a vertex + geometry pair, and the Geometry CPU Patch V4 program made
// from it, on a real GLES 3.2 driver (Mesa's software one will do) and
// compares every primitive they draw, position and varyings, through
// transform feedback. The V4 program draws a mesh expanded here the way
// src/VivifyGeometryShaderPatch.cpp expands it.
//
//   gl_compare <vertex> <geometry> <lowered vertex> [seeds [primitives]]
//
// A fifth argument sets the primitives per draw (40), for programs that draw
// only some primitive numbers.
//
// Exit status: 0 same, 1 different, 2 a program did not build, 77 no GLES 3.2.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "VivifyGeometryExpansion.hpp"

namespace GX = Vivify::GeometryExpansion;
using Vec4 = std::array<float, 4>;

static std::string Slurp(char const* path) {
  std::ifstream in(path);
  std::stringstream s;
  s << in.rdbuf();
  return s.str();
}

static void ReplaceAll(std::string& text, std::string const& from, std::string const& to) {
  for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) text.replace(at, from.size(), to);
}

// One eye of the two-eye program, without the multiview extension.
static std::string OneEye(std::string text, int eye) {
  text = std::regex_replace(text, std::regex(R"(#extension GL_(OVR_multiview2|EXT_multiview_tessellation_geometry_shader)[^\n]*)"), "");
  text = std::regex_replace(text, std::regex(R"(layout\s*\(\s*num_views[^\n]*)"), "");
  ReplaceAll(text, "#ifdef GL_EXT_multiview_tessellation_geometry_shader", "#if 1");
  ReplaceAll(text, "gl_ViewID_OVR", std::to_string(eye) + "u");
  return text;
}

static bool Attach(GLuint program, GLenum stage, std::string const& source, char const* what) {
  GLuint const shader = glCreateShader(stage);
  char const* text = source.c_str();
  glShaderSource(shader, 1, &text, nullptr);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[2000] = {};
    glGetShaderInfoLog(shader, sizeof log, nullptr, log);
    std::fprintf(stderr, "%s does not compile: %s\n", what, log);
    return false;
  }
  glAttachShader(program, shader);
  glDeleteShader(shader);
  return true;
}

static GLuint Build(std::string const& vs, std::string const& gs, std::vector<std::string> const& captured, char const* what) {
  GLuint const program = glCreateProgram();
  if (!Attach(program, GL_VERTEX_SHADER, vs, what)) return 0;
  if (!gs.empty() && !Attach(program, GL_GEOMETRY_SHADER, gs, what)) return 0;
  if (!Attach(program, GL_FRAGMENT_SHADER, "#version 320 es\nvoid main() {}\n", what)) return 0;
  std::vector<char const*> names;
  for (auto const& name : captured) names.push_back(name.c_str());
  glTransformFeedbackVaryings(program, static_cast<GLsizei>(names.size()), names.data(), GL_INTERLEAVED_ATTRIBS);
  glLinkProgram(program);
  GLint ok = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[2000] = {};
    glGetProgramInfoLog(program, sizeof log, nullptr, log);
    std::fprintf(stderr, "%s does not link: %s\n", what, log);
    return 0;
  }
  return program;
}

// The same value for the same uniform name in both programs.
static void SetUniforms(GLuint program, unsigned seed) {
  glUseProgram(program);
  auto randomOf = [&](std::string const& name) {
    std::seed_seq seq(name.begin(), name.end());
    std::array<unsigned, 1> mixed{};
    seq.generate(mixed.begin(), mixed.end());
    return std::mt19937(mixed[0] ^ (seed * 2654435761u));
  };
  std::uniform_real_distribution<float> real(-1.5f, 1.5f);
  GLint count = 0;
  glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &count);
  for (GLint i = 0; i < count; ++i) {
    char name[256];
    GLint size = 0;
    GLenum type = 0;
    glGetActiveUniform(program, static_cast<GLuint>(i), sizeof name, nullptr, &size, &type, name);
    GLint const at = glGetUniformLocation(program, name);
    if (at < 0) continue;
    // Seeded without the array suffix; whole arrays are set, however many
    // elements each program kept, so shared elements agree.
    auto random = randomOf(std::string(name).substr(0, std::string(name).find('[')));
    std::vector<float> f(static_cast<size_t>(size) * 16);
    for (auto& v : f) v = real(random);
    std::vector<int> n(static_cast<size_t>(size) * 4);
    for (auto& v : n) v = static_cast<int>(random() % 4);
    switch (type) {
      case GL_FLOAT: glUniform1fv(at, size, f.data()); break;
      case GL_FLOAT_VEC2: glUniform2fv(at, size, f.data()); break;
      case GL_FLOAT_VEC3: glUniform3fv(at, size, f.data()); break;
      case GL_FLOAT_VEC4: glUniform4fv(at, size, f.data()); break;
      case GL_FLOAT_MAT4: glUniformMatrix4fv(at, size, GL_FALSE, f.data()); break;
      case GL_INT: glUniform1iv(at, size, n.data()); break;
      case GL_INT_VEC4: glUniform4iv(at, size, n.data()); break;
      default: break;  // samplers: unit 0
    }
  }
  GLint blocks = 0;
  glGetProgramiv(program, GL_ACTIVE_UNIFORM_BLOCKS, &blocks);
  for (GLint i = 0; i < blocks; ++i) {
    char name[256];
    GLint size = 0;
    glGetActiveUniformBlockName(program, static_cast<GLuint>(i), sizeof name, nullptr, name);
    glGetActiveUniformBlockiv(program, static_cast<GLuint>(i), GL_UNIFORM_BLOCK_DATA_SIZE, &size);
    auto random = randomOf(name);
    std::vector<float> f(static_cast<size_t>(size) / 4);
    for (auto& v : f) v = real(random);
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBufferBase(GL_UNIFORM_BUFFER, static_cast<GLuint>(i), buffer);
    glBufferData(GL_UNIFORM_BUFFER, size, f.data(), GL_STATIC_DRAW);
    glUniformBlockBinding(program, static_cast<GLuint>(i), static_cast<GLuint>(i));
  }
}

static void Attribute(GLuint program, std::string const& name, std::vector<Vec4> const& data) {
  GLint const at = glGetAttribLocation(program, name.c_str());
  if (at < 0) return;
  GLuint buffer = 0;
  glGenBuffers(1, &buffer);
  glBindBuffer(GL_ARRAY_BUFFER, buffer);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(data.size() * sizeof(Vec4)), data.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(static_cast<GLuint>(at));
  glVertexAttribPointer(static_cast<GLuint>(at), 4, GL_FLOAT, GL_FALSE, 0, nullptr);
}

// Draws and returns the captured primitives, each `corners` vertices of
// `floats` floats.
static std::vector<std::vector<float>> Draw(GLenum mode, GLsizei count, GLenum captured, int corners, int floats,
                                            size_t capacity) {
  GLuint buffer = 0, query = 0;
  glGenBuffers(1, &buffer);
  glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
  size_t const bytes = capacity * static_cast<size_t>(corners * floats) * sizeof(float);
  glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, static_cast<GLsizeiptr>(bytes), nullptr, GL_STATIC_READ);
  glGenQueries(1, &query);
  glEnable(GL_RASTERIZER_DISCARD);
  glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, query);
  glBeginTransformFeedback(captured);
  glDrawArrays(mode, 0, count);
  glEndTransformFeedback();
  glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
  GLuint written = 0;
  glGetQueryObjectuiv(query, GL_QUERY_RESULT, &written);
  std::vector<std::vector<float>> primitives;
  if (written) {
    size_t const each = static_cast<size_t>(corners * floats);
    auto const* data = static_cast<float const*>(glMapBufferRange(
        GL_TRANSFORM_FEEDBACK_BUFFER, 0, static_cast<GLsizeiptr>(written * each * sizeof(float)), GL_MAP_READ_BIT));
    if (data)
      for (GLuint i = 0; i < written; ++i) primitives.emplace_back(data + i * each, data + (i + 1) * each);
    glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
  }
  return primitives;
}

static bool Near(float a, float b) {
  if (std::memcmp(&a, &b, 4) == 0 || (std::isnan(a) && std::isnan(b)) || a == b) return true;
  return std::fabs(a - b) <= 1e-4f * std::max({1.0f, std::fabs(a), std::fabs(b)});
}

// Equal, whichever corner either starts from (winding still counts).
static bool Same(std::vector<float> const& a, std::vector<float> const& b, int corners, int floats) {
  for (int turn = 0; turn < (corners == 3 ? 3 : 1); ++turn) {
    bool same = true;
    for (int c = 0; c < corners && same; ++c)
      for (int f = 0; f < floats && same; ++f)
        same = Near(a[static_cast<size_t>(c * floats + f)], b[static_cast<size_t>(((c + turn) % corners) * floats + f)]);
    if (same) return true;
  }
  return false;
}

int main(int argc, char** argv) {
  if (argc < 4) return 2;
  unsigned const seeds = argc > 4 ? static_cast<unsigned>(std::atoi(argv[4])) : 4;
  auto getPlatformDisplay =
      reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
  EGLDisplay const display =
      getPlatformDisplay ? getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr) : EGL_NO_DISPLAY;
  EGLint const configWants[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
  EGLint const contextWants[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
  EGLConfig config;
  EGLint configs = 0;
  EGLContext context = EGL_NO_CONTEXT;
  if (display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_ES_API) &&
      eglChooseConfig(display, configWants, &config, 1, &configs) && configs > 0)
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextWants);
  if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) {
    std::fprintf(stderr, "no GLES 3.2\n");
    return 77;
  }

  // Nothing is rasterized, but without a surface a draw needs a framebuffer.
  GLuint color = 0, framebuffer = 0;
  glGenRenderbuffers(1, &color);
  glBindRenderbuffer(GL_RENDERBUFFER, color);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 16, 16);
  glGenFramebuffers(1, &framebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);

  // Every sampler reads unit 0: a texture of noise for the two usual kinds.
  std::mt19937 noise(7);
  std::vector<unsigned char> texels(16 * 16 * 2 * 4);
  for (auto& t : texels) t = static_cast<unsigned char>(noise() & 255);
  for (GLenum target : {GL_TEXTURE_2D, GL_TEXTURE_2D_ARRAY}) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(target, texture);
    if (target == GL_TEXTURE_2D) glTexImage2D(target, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());
    else glTexImage3D(target, 0, GL_RGBA8, 16, 16, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  }

  std::string const vertex = Slurp(argv[1]), geometry = Slurp(argv[2]), lowered = Slurp(argv[3]);
  size_t const marker = lowered.find("in=");
  auto const layout = GX::ParseSignature(lowered.substr(marker, lowered.find('\n', marker) - marker));
  if (!layout) {
    std::fprintf(stderr, "no layout\n");
    return 2;
  }
  // What to compare: the position, and every varying the geometry stage writes.
  std::vector<std::string> captured{"gl_Position"};
  int floats = 4;
  std::regex const out(R"((?:^|\n)\s*(?:flat\s+)?out\s+(?:highp\s+|mediump\s+)?(\w+)\s+(\w+)\s*;)");
  for (auto it = std::sregex_iterator(geometry.begin(), geometry.end(), out); it != std::sregex_iterator(); ++it) {
    std::string const type = (*it)[1].str();
    // Declared but never written: not part of the linked program.
    std::string const body = geometry.substr(geometry.find("void main()"));
    if (!std::regex_search(body, std::regex("\\b" + (*it)[2].str() + "\\b"))) continue;
    captured.push_back((*it)[2].str());
    floats += type.back() >= '2' && type.back() <= '4' ? type.back() - '0' : 1;
  }
  int const corners = GX::CornersPerElement(layout->output);
  GLenum const modeIn = layout->input == GX::InputTopology::Points ? GL_POINTS
                        : layout->input == GX::InputTopology::Lines ? GL_LINES : GL_TRIANGLES;
  GLenum const modeOut = corners == 1 ? GL_POINTS : corners == 2 ? GL_LINES : GL_TRIANGLES;
  size_t const primitives = argc > 5 ? static_cast<size_t>(std::max(1, std::atoi(argv[5]))) : 40;
  auto const count = static_cast<uint32_t>(primitives * static_cast<size_t>(GX::Corners(layout->input)));
  size_t total = 0;
  for (int eye = 0; eye < 2; ++eye) {
    GLuint const before = Build(OneEye(vertex, eye), OneEye(geometry, eye), captured, "the original");
    GLuint const after = Build(OneEye(lowered, eye), "", captured, "the lowered program");
    if (!before || !after) return 2;
    for (unsigned seed = 1; seed <= seeds; ++seed) {
      std::mt19937 random(seed);
      std::uniform_real_distribution<float> real(-1.0f, 1.0f);
      std::vector<Vec4> positions(count);
      std::vector<std::vector<Vec4>> streams(GX::kCornerStreamCount, std::vector<Vec4>(count));
      for (auto& p : positions) p = {real(random), real(random), real(random), 1.0f};
      for (size_t s = 0; s < streams.size(); ++s)
        for (auto& v : streams[s]) {
          v = {real(random), real(random), real(random), real(random)};
          if (static_cast<GX::CornerStream>(s) == GX::CornerStream::Normal) v[3] = 1.0f;
        }
      GLuint vao = 0;
      glGenVertexArrays(1, &vao);
      glBindVertexArray(vao);
      SetUniforms(before, seed);
      Attribute(before, "in_POSITION0", positions);
      for (int s = 0; s < GX::kCornerStreamCount; ++s)
        Attribute(before, std::string(GX::GlslName(static_cast<GX::CornerStream>(s))), streams[static_cast<size_t>(s)]);
      size_t const capacity = primitives * static_cast<size_t>(GX::ElementsPerPrimitive(*layout) + 1);
      auto const wanted = Draw(modeIn, static_cast<GLsizei>(count), modeOut, corners, floats, capacity);

      // The expanded mesh.
      std::vector<int32_t> indices(count);
      for (uint32_t i = 0; i < count; ++i) indices[i] = static_cast<int32_t>(i);
      auto const source = layout->input == GX::InputTopology::Points ? GX::SourceTopology::Points
                          : layout->input == GX::InputTopology::Lines ? GX::SourceTopology::Lines : GX::SourceTopology::Triangles;
      auto const from = GX::SourcePrimitives(source, indices.data(), indices.size(), count, layout->input);
      std::vector<Vec4> position;
      std::vector<std::vector<Vec4>> selector(4), stream(GX::kCornerStreamCount);
      auto const whole = GX::CornerSlots(*layout);
      auto const packed = GX::PackedSlots(*layout);
      if (!whole || !packed) return 2;
      bool const points = layout->input == GX::InputTopology::Points;
      GX::ForEachExpandedVertex(from, *layout, [&](size_t, uint32_t const* corner, GX::Selector const& s) {
        position.push_back(positions[corner[0]]);
        selector[0].push_back(GX::Encode(s));
        for (int c = 0; c < 3; ++c)
          selector[static_cast<size_t>(c) + 1].push_back(
              c < GX::CornerChannels(layout->input) ? positions[corner[c]] : Vec4{});
        // What nothing fills reads as junk here, so a program that needs it shows.
        for (int i = 0; i < GX::kCornerStreamCount; ++i) {
          bool const own = points || (layout->cornerStreams & GX::Bit(static_cast<GX::CornerStream>(i)));
          stream[static_cast<size_t>(i)].push_back(own ? streams[static_cast<size_t>(i)][corner[0]]
                                                       : Vec4{77.0f, 77.0f, 77.0f, 77.0f});
        }
        for (auto const& slot : *whole)
          stream[static_cast<size_t>(slot.carrier)].back() = streams[static_cast<size_t>(slot.source)][corner[slot.corner]];
        for (auto const& slot : *packed)
          (slot.positionCorner >= 0 ? selector[static_cast<size_t>(slot.positionCorner) + 1]
                                    : stream[static_cast<size_t>(slot.carrier)])
              .back()[static_cast<size_t>(slot.carrierComponent)] =
              streams[static_cast<size_t>(slot.source)][corner[slot.corner]][static_cast<size_t>(slot.component)];
      });
      glGenVertexArrays(1, &vao);
      glBindVertexArray(vao);
      SetUniforms(after, seed);
      Attribute(after, "in_POSITION0", position);
      for (int i = 0; i < 4; ++i) Attribute(after, "in_TEXCOORD" + std::to_string(4 + i), selector[static_cast<size_t>(i)]);
      for (int i = 0; i < GX::kCornerStreamCount; ++i)
        Attribute(after, std::string(GX::GlslName(static_cast<GX::CornerStream>(i))), stream[static_cast<size_t>(i)]);
      auto all = Draw(modeOut, static_cast<GLsizei>(position.size()), modeOut, corners, floats, position.size());
      // Elements the run did not draw are the ones outside the clip volume.
      std::vector<std::vector<float>> got;
      for (auto& primitive : all) {
        bool gone = true;
        for (int c = 0; c < corners; ++c)
          for (int f = 0; f < 4; ++f) gone = gone && primitive[static_cast<size_t>(c * floats + f)] == (f == 3 ? 1.0f : 2.0f);
        if (!gone) got.push_back(std::move(primitive));
      }
      if (GLenum const error = glGetError()) {
        std::fprintf(stderr, "GL error 0x%x\n", error);
        return 2;
      }
      bool same = wanted.size() == got.size();
      size_t at = 0;
      for (; same && at < wanted.size(); ++at) same = Same(wanted[at], got[at], corners, floats);
      if (!same) {
        std::fprintf(stderr, "eye %d seed %u: %zu primitives, the lowered program %zu; first difference at %zu\n", eye, seed,
                     wanted.size(), got.size(), at ? at - 1 : 0);
        if (at)
          for (std::vector<float> const* side : {&wanted[at - 1], &std::as_const(got)[at - 1]})
            for (int c = 0; c < corners; ++c) {
              std::fprintf(stderr, side == &wanted[at - 1] ? "  wanted" : "  got   ");
              for (int f = 0; f < floats; ++f) std::fprintf(stderr, " %g", (*side)[static_cast<size_t>(c * floats + f)]);
              std::fprintf(stderr, "\n");
            }
        return 1;
      }
      total += wanted.size();
    }
  }
  std::printf("%zu primitives match\n", total);
  return 0;
}
