#include <atomic>
#include "VivifyBundleConvert.hpp"
#include "VivifyAreaLitReconstruction.hpp"
#include "VivifyAreaLitNativePrecision.hpp"
#include "VivifyAreaLitArithmetic.hpp"
#include "VivifyGeometryExpansion.hpp"
#include "VivifyGeometryLowering.hpp"
#include "VivifyGeometrySpecialization.hpp"
#include "VivifyMaterialSpecialization.hpp"
#include "VivifySerializedFile.hpp"
#include "VivifyDxbc.hpp"
#include "VivifyStereoBindings.hpp"
#include "VivifyTriangleTessellation.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <tuple>
#include <cstdio>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <regex>
#include <string>
#include <vector>

namespace Vivify::BundleConvert {

namespace {

// AreaLit's _LightMesh scan has a 64-row ceiling and an empty-row sentinel.
// On Quest the authored/runtime light mesh can be shorter; never fetch past it.
// Match only the row-index + first two fetch sequence (leaves AreaLit/LightMeshClear
// Reversed-Z 1.0 - depth untouched).
unsigned ApplyAreaLitLightMeshBounds(std::string_view shader, std::string& code) {
  if (shader != "AreaLit/Standard" && shader != "AreaLit/Projector" && shader != "AreaLit/LightMesh") return 0;
  static const std::regex scan(
      R"((r[0-9]+\.[xyzw]) = \(uint\((r[0-9]+\.[xyzw])\) >= 64u\) \? -1 : 0;\n    if \(\1 != 0\) break;\n    (r[0-9]+)\.y = \2;\n    r[0-9]+\.xyzw = floatBitsToInt\(texelFetch\(_LightMesh, ivec2\(\3\.wy\), \3\.w\)\.xyzw\);\n    r[0-9]+\.xyzw = floatBitsToInt\(texelFetchOffset\(_LightMesh, ivec2\(\3\.wy\), \3\.w, ivec2\(1, 0\)\)\.xyzw\);)");
  std::string result;
  size_t cursor = 0;
  unsigned count = 0;
  for (std::sregex_iterator it(code.begin(), code.end(), scan), end; it != end; ++it) {
    auto const& m = *it;
    size_t pos = static_cast<size_t>(m.position());
    auto match = m.str();
    auto offset = match.find(">= 64u");
    if (offset == std::string::npos) continue;
    result.append(code, cursor, pos + offset - cursor);
    result += ">= min(64u, uint(max(textureSize(_LightMesh, 0).y, 0)))";
    cursor = pos + offset + 6;
    ++count;
  }
  if (count) {
    result.append(code, cursor, std::string::npos);
    code.swap(result);
  }
  return count;
}

namespace InstanceContractR126 {
inline bool IsIdentChar(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
inline void ReplaceIdentifier(std::string& text, std::string const& from, std::string const& to) {
  for (size_t p = 0; (p = text.find(from, p)) != std::string::npos;) {
    bool const leftOk = p == 0 || !IsIdentChar(text[p - 1]);
    bool const rightOk = p + from.size() == text.size() || !IsIdentChar(text[p + from.size()]);
    if (leftOk && rightOk) {
      text.replace(p, from.size(), to);
      p += to.size();
    } else {
      p += from.size();
    }
  }
}
// Keep DXBC register arithmetic, but transmit instance IDs as integer bits
// through the rasterizer so Adreno interpolation/FTZ cannot corrupt them.
inline bool IntegerInstanceVarying(std::string& vertex, std::string& fragment) {
  std::string const name = "vs_SV_InstanceID0";
  if (vertex.find(name) == std::string::npos && fragment.find(name) == std::string::npos) return true;
  auto replaceDeclaration = [&](std::string& stage, bool output) {
    std::string const dir = output ? "out" : "in";
    std::string decl = dir + " vec4 " + name + ";";
    size_t at = stage.find(decl);
    if (at == std::string::npos) return false;
    if (at >= 5 && stage.substr(at - 5, 5) == "flat ") decl = "flat " + decl;
    size_t const mainAt = stage.find("void main()");
    if (mainAt == std::string::npos || stage.find("void vivify_instance_main()") != std::string::npos) return false;
    std::string const replacement = "flat " + dir + " highp uvec4 " + name + ";\nvec4 vivify_instance_register;";
    ReplaceIdentifier(stage, name, "vivify_instance_register");
    ReplaceIdentifier(decl, name, "vivify_instance_register");
    at = stage.find(decl);
    if (at == std::string::npos) return false;
    stage.replace(at, decl.size(), replacement);
    size_t const newMain = stage.find("void main()");
    if (newMain == std::string::npos) return false;
    stage.replace(newMain, 11, "void vivify_instance_main()");
    stage += output
                 ? "\nvoid main() {\n  vivify_instance_register = vec4(0.0);\n  vivify_instance_main();\n  "
                   "vs_SV_InstanceID0 = floatBitsToUint(vivify_instance_register);\n}\n"
                 : "\nvoid main() {\n  vivify_instance_register = uintBitsToFloat(vs_SV_InstanceID0);\n  "
                   "vivify_instance_main();\n}\n";
    return true;
  };
  std::string v = vertex;
  std::string f = fragment;
  if (!replaceDeclaration(v, true)) return false;
  if (f.find(name) != std::string::npos && !replaceDeclaration(f, false)) return false;
  vertex.swap(v);
  fragment.swap(f);
  return true;
}
// Exact native 1088-byte stereo layout (matches Unity 2021 and Unity 6).
inline bool NamedStereo(std::string& stage) {
  if (stage.find("vivify_cb_UnityStereoGlobals") == std::string::npos) return true;
  static const std::regex decl(
      R"(layout\(std140(?:, binding = ([0-9]+))?\) uniform UnityStereoGlobals \{ vec4 vivify_cb_UnityStereoGlobals\[68\]; \};)");
  std::smatch m;
  if (!std::regex_search(stage, m, decl)) return false;
  static constexpr std::array<char const*, 8> matrices = {
      "unity_StereoMatrixP", "unity_StereoMatrixV", "unity_StereoMatrixInvV", "unity_StereoMatrixVP",
      "unity_StereoCameraProjection", "unity_StereoCameraInvProjection", "unity_StereoWorldToCamera",
      "unity_StereoCameraToWorld"};
  std::string text = m[1].matched
                         ? "layout(std140, binding = " + m[1].str() + ") uniform UnityStereoGlobals {\n"
                         : "layout(std140) uniform UnityStereoGlobals {\n";
  for (auto const* matrixName : matrices) text += "  vec4 hlslcc_mtx4x4" + std::string(matrixName) + "[8];\n";
  text += "  vec3 unity_StereoWorldSpaceCameraPos[2];\n  vec4 unity_StereoScaleOffset[2];\n};\nvec4 vivify_stereo_row(int row) {\n";
  for (size_t i = 0; i < matrices.size(); ++i)
    text += "  if (row < " + std::to_string((i + 1) * 8) + ") return hlslcc_mtx4x4" + matrices[i] +
            "[row - " + std::to_string(i * 8) + "];\n";
  text += "  if (row < 66) return vec4(unity_StereoWorldSpaceCameraPos[row - 64], 0.0);\n  return unity_StereoScaleOffset[row - 66];\n}";
  std::string updated = stage;
  updated.replace(static_cast<size_t>(m.position()), static_cast<size_t>(m.length()), text);
  std::string const from = "vivify_cb_UnityStereoGlobals[";
  for (size_t at = 0; (at = updated.find(from, at)) != std::string::npos;) {
    size_t const start = at + from.size();
    size_t end = start;
    int depth = 1;
    for (; end < updated.size(); ++end) {
      if (updated[end] == '[') ++depth;
      else if (updated[end] == ']' && --depth == 0) break;
    }
    if (end == updated.size()) return false;
    std::string const index = updated.substr(start, end - start);
    std::string const repl = "vivify_stereo_row(" + index + ")";
    updated.replace(at, end - at + 1, repl);
    at += repl.size();
  }
  if (updated.find("vivify_cb_UnityStereoGlobals") != std::string::npos) return false;
  stage.swap(updated);
  return true;
}
}  // namespace InstanceContractR126

namespace ClearWaterDepth {
// Silent/Clear Water perspective depth reconstruction compiled for reversed-Z
// Direct3D. GLES supplies its own projection matrices and _ZBufferParams.
inline bool Repair(std::string_view shader, bool namedWater, std::string& glsl) {
  if (shader != "Silent/Clear Water" || !namedWater ||
      glsl.find("uniform vec4 _ZBufferParams;") == std::string::npos ||
      glsl.find("uniform float _WaveReflectionDistortion;") == std::string::npos ||
      glsl.find("texture(_CameraDepthTexture,") == std::string::npos)
    return false;
  for (int variant : {0, 1, 2}) {
    bool const stereo = variant == 0;
    std::string const scene = stereo ? "r3.y" : "r3.x";
    std::string const surface = stereo ? "r3.x" : "r2.w";
    std::string const eyeDepth = variant == 1 ? "r3.y" : "r3.z";
    std::string const sample = stereo ? "r5.x" : "r3.x";
    std::string const clip = stereo ? "r5.z" : "r4.z";
    std::string const projection = variant == 0 ? "vivify_cb_UnityStereoGlobals[r0.x + 3].z"
                                   : variant == 1 ? "hlslcc_mtx4x4glstate_matrix_projection[3].z"
                                                  : "vivify_cb_UnityStereoGlobals[r3.y + 3].z";
    auto reconstruction = [&](std::string const& dest, std::string const& value) {
      return "  " + dest + " = floatBitsToInt((intBitsToFloat(" + value + ") / " + projection + "));\n" +
             "  " + dest + " = floatBitsToInt((intBitsToFloat(" + dest + ") + vs_TEXCOORD4.x));\n" +
             "  " + dest + " = floatBitsToInt((1.0 / intBitsToFloat(" + dest + ")));\n";
    };
    auto const a = reconstruction(scene, sample);
    auto const b = reconstruction(surface, clip);
    auto const c = "  " + eyeDepth + " = floatBitsToInt((vs_TEXCOORD3.z / _ProjectionParams.y));\n" +
                   "  " + eyeDepth + " = floatBitsToInt(((-intBitsToFloat(" + eyeDepth + ")) + 1.0));\n" +
                   "  " + eyeDepth + " = floatBitsToInt((intBitsToFloat(" + eyeDepth + ") * _ProjectionParams.z));\n" +
                   "  " + eyeDepth + " = floatBitsToInt(max(intBitsToFloat(" + eyeDepth + "), 0.0));\n";
    auto unique = [&](std::string const& x) {
      size_t const at = glsl.find(x);
      return at != std::string::npos && glsl.find(x, at + x.size()) == std::string::npos;
    };
    if (!unique(a) || !unique(b) || !unique(c) || glsl.find(a) >= glsl.find(b) || glsl.find(b) >= glsl.find(c))
      continue;
    glsl.replace(glsl.find(a), a.size(),
                 "  " + scene + " = floatBitsToInt((1.0 / (_ZBufferParams.z * intBitsToFloat(" + sample +
                     ") + _ZBufferParams.w)));\n");
    glsl.replace(glsl.find(b), b.size(), "  " + surface + " = floatBitsToInt(vs_TEXCOORD3.w);\n");
    glsl.replace(glsl.find(c), c.size(), "  " + eyeDepth + " = floatBitsToInt(max(vs_TEXCOORD3.w, 0.0));\n");
    return true;
  }
  return false;
}
}  // namespace ClearWaterDepth

// ---------------------------------------------------------------------------
// Small endian-aware readers over an in-memory buffer.
// ---------------------------------------------------------------------------

class ByteReader {
 public:
  ByteReader(uint8_t const* data, size_t size) : _data(data), _size(size) {}

  bool ok() const { return _ok; }
  size_t position() const { return _pos; }
  size_t remaining() const { return _pos <= _size ? _size - _pos : 0; }

  void seek(size_t pos) {
    if (pos > _size) {
      _ok = false;
      return;
    }
    _pos = pos;
  }

  void align(size_t alignment) {
    if (alignment == 0) return;
    size_t const rem = _pos % alignment;
    if (rem != 0) skip(alignment - rem);
  }

  void skip(size_t count) {
    if (count > remaining()) {
      _ok = false;
      _pos = _size;
      return;
    }
    _pos += count;
  }

  uint8_t u8() {
    if (remaining() < 1) {
      _ok = false;
      return 0;
    }
    return _data[_pos++];
  }

  uint16_t u16be() {
    uint8_t b[2];
    if (!raw(b, 2)) return 0;
    return static_cast<uint16_t>((static_cast<uint16_t>(b[0]) << 8) | b[1]);
  }

  uint32_t u32be() {
    uint8_t b[4];
    if (!raw(b, 4)) return 0;
    return (static_cast<uint32_t>(b[0]) << 24) | (static_cast<uint32_t>(b[1]) << 16) |
           (static_cast<uint32_t>(b[2]) << 8) | static_cast<uint32_t>(b[3]);
  }

  uint64_t u64be() {
    uint8_t b[8];
    if (!raw(b, 8)) return 0;
    uint64_t value = 0;
    for (int i = 0; i < 8; i++) value = (value << 8) | b[i];
    return value;
  }

  // Reads a NUL-terminated string. A missing terminator is a parse failure
  // rather than a silent truncation.
  std::string cstring(size_t maxLength = 4096) {
    std::string out;
    while (out.size() <= maxLength) {
      if (remaining() < 1) {
        _ok = false;
        return out;
      }
      uint8_t const c = _data[_pos++];
      if (c == 0) return out;
      out.push_back(static_cast<char>(c));
    }
    _ok = false;
    return out;
  }

  bool raw(void* dest, size_t count) {
    if (count > remaining()) {
      _ok = false;
      _pos = _size;
      return false;
    }
    std::memcpy(dest, _data + _pos, count);
    _pos += count;
    return true;
  }

 private:
  uint8_t const* _data;
  size_t _size;
  size_t _pos = 0;
  bool _ok = true;
};

uint32_t ReadU32(uint8_t const* p, bool bigEndian) {
  if (bigEndian) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
  }
  return (static_cast<uint32_t>(p[3]) << 24) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[1]) << 8) | static_cast<uint32_t>(p[0]);
}

void WriteU32(uint8_t* p, uint32_t value, bool bigEndian) {
  if (bigEndian) {
    p[0] = static_cast<uint8_t>(value >> 24);
    p[1] = static_cast<uint8_t>(value >> 16);
    p[2] = static_cast<uint8_t>(value >> 8);
    p[3] = static_cast<uint8_t>(value);
  } else {
    p[0] = static_cast<uint8_t>(value);
    p[1] = static_cast<uint8_t>(value >> 8);
    p[2] = static_cast<uint8_t>(value >> 16);
    p[3] = static_cast<uint8_t>(value >> 24);
  }
}

void AppendU16BE(std::vector<uint8_t>& out, uint16_t value) {
  out.push_back(static_cast<uint8_t>(value >> 8));
  out.push_back(static_cast<uint8_t>(value));
}

void AppendU32BE(std::vector<uint8_t>& out, uint32_t value) {
  out.push_back(static_cast<uint8_t>(value >> 24));
  out.push_back(static_cast<uint8_t>(value >> 16));
  out.push_back(static_cast<uint8_t>(value >> 8));
  out.push_back(static_cast<uint8_t>(value));
}

void AppendU64BE(std::vector<uint8_t>& out, uint64_t value) {
  for (int shift = 56; shift >= 0; shift -= 8) {
    out.push_back(static_cast<uint8_t>(value >> shift));
  }
}

void AppendCString(std::vector<uint8_t>& out, std::string const& value) {
  out.insert(out.end(), value.begin(), value.end());
  out.push_back(0);
}

// ---------------------------------------------------------------------------
// LZ4 block decompression (covers both LZ4 and LZ4HC -- same block format).
// ---------------------------------------------------------------------------

bool Lz4DecompressBlock(uint8_t const* src, size_t srcSize, uint8_t* dst, size_t dstSize) {
  size_t sp = 0;
  size_t dp = 0;
  while (sp < srcSize) {
    uint8_t const token = src[sp++];

    size_t literalLength = token >> 4;
    if (literalLength == 15) {
      for (;;) {
        if (sp >= srcSize) return false;
        uint8_t const add = src[sp++];
        literalLength += add;
        if (add != 255) break;
        if (literalLength > dstSize) return false;
      }
    }
    if (literalLength > srcSize - sp) return false;
    if (literalLength > dstSize - dp) return false;
    std::memcpy(dst + dp, src + sp, literalLength);
    sp += literalLength;
    dp += literalLength;

    // The last sequence in a block is literals only and stops here.
    if (sp == srcSize) break;
    if (srcSize - sp < 2) return false;

    size_t const offset = static_cast<size_t>(src[sp]) | (static_cast<size_t>(src[sp + 1]) << 8);
    sp += 2;
    if (offset == 0 || offset > dp) return false;

    size_t matchLength = token & 0x0F;
    if (matchLength == 15) {
      for (;;) {
        if (sp >= srcSize) return false;
        uint8_t const add = src[sp++];
        matchLength += add;
        if (add != 255) break;
        if (matchLength > dstSize) return false;
      }
    }
    matchLength += 4;
    if (matchLength > dstSize - dp) return false;

    // Matches may overlap the bytes they produce, so this must stay a byte
    // copy rather than a memcpy/memmove.
    size_t matchPos = dp - offset;
    for (size_t i = 0; i < matchLength; i++) {
      dst[dp++] = dst[matchPos++];
    }
  }
  return dp == dstSize;
}

// ---------------------------------------------------------------------------
// LZMA1 decompression, following the reference LZMA specification decoder.
// Unity stores 5 property bytes followed by the raw stream, with the
// uncompressed size known from the archive tables rather than from the stream.
// ---------------------------------------------------------------------------

class LzmaDecoder {
 public:
  // props: the 5-byte LZMA property header (lclppb byte + 4-byte dictionary size).
  bool Decode(uint8_t const* props, uint8_t const* src, size_t srcSize, uint8_t* dst, size_t dstSize) {
    uint32_t d = props[0];
    if (d >= 9 * 5 * 5) return false;
    _lc = static_cast<unsigned>(d % 9);
    d /= 9;
    _lp = static_cast<unsigned>(d % 5);
    _pb = static_cast<unsigned>(d / 5);

    _src = src;
    _srcSize = srcSize;
    _srcPos = 0;
    _dst = dst;
    _dstSize = dstSize;
    _dstPos = 0;

    if (!RangeInit()) return false;

    _litProbs.assign(static_cast<size_t>(0x300) << (_lc + _lp), kProbInit);
    _isMatch.assign(kNumStates << kNumPosBitsMax, kProbInit);
    _isRep.assign(kNumStates, kProbInit);
    _isRepG0.assign(kNumStates, kProbInit);
    _isRepG1.assign(kNumStates, kProbInit);
    _isRepG2.assign(kNumStates, kProbInit);
    _isRep0Long.assign(kNumStates << kNumPosBitsMax, kProbInit);
    _posSlot.assign(static_cast<size_t>(kNumLenToPosStates) * (1u << 6), kProbInit);
    _specPos.assign(kNumFullDistances, kProbInit);
    _align.assign(1u << kNumAlignBits, kProbInit);
    _lenDecoder.Reset();
    _repLenDecoder.Reset();

    unsigned state = 0;
    uint32_t rep0 = 0;
    uint32_t rep1 = 0;
    uint32_t rep2 = 0;
    uint32_t rep3 = 0;

    while (_dstPos < _dstSize) {
      unsigned const posState = static_cast<unsigned>(_dstPos) & ((1u << _pb) - 1);
      if (DecodeBit(_isMatch[(state << kNumPosBitsMax) + posState]) == 0) {
        if (!DecodeLiteral(state, rep0)) return false;
        state = state < 4 ? 0 : (state < 10 ? state - 3 : state - 6);
        continue;
      }

      uint32_t len;
      if (DecodeBit(_isRep[state]) != 0) {
        if (_dstPos == 0) return false;
        if (static_cast<uint64_t>(rep0) >= _dstPos) return false;
        if (DecodeBit(_isRepG0[state]) == 0) {
          if (DecodeBit(_isRep0Long[(state << kNumPosBitsMax) + posState]) == 0) {
            state = state < 7 ? 9 : 11;
            _dst[_dstPos] = _dst[_dstPos - rep0 - 1];
            _dstPos++;
            continue;
          }
        } else {
          uint32_t dist;
          if (DecodeBit(_isRepG1[state]) == 0) {
            dist = rep1;
          } else {
            if (DecodeBit(_isRepG2[state]) == 0) {
              dist = rep2;
            } else {
              dist = rep3;
              rep3 = rep2;
            }
            rep2 = rep1;
          }
          rep1 = rep0;
          rep0 = dist;
        }
        if (static_cast<uint64_t>(rep0) >= _dstPos) return false;
        len = _repLenDecoder.Decode(*this, posState);
        state = state < 7 ? 8 : 11;
      } else {
        rep3 = rep2;
        rep2 = rep1;
        rep1 = rep0;
        len = _lenDecoder.Decode(*this, posState);
        state = state < 7 ? 7 : 10;
        rep0 = DecodeDistance(len);
        if (rep0 == 0xFFFFFFFFu) {
          // End-of-stream marker. Only valid if we already produced everything.
          return _dstPos == _dstSize;
        }
        if (static_cast<uint64_t>(rep0) >= _dstPos) return false;
      }

      len += kMatchMinLen;
      if (len > _dstSize - _dstPos) return false;
      size_t matchPos = _dstPos - rep0 - 1;
      for (uint32_t i = 0; i < len; i++) {
        _dst[_dstPos++] = _dst[matchPos++];
      }
      if (_corrupted) return false;
    }
    return !_corrupted && _dstPos == _dstSize;
  }

 private:
  static constexpr unsigned kNumBitModelTotalBits = 11;
  static constexpr unsigned kNumMoveBits = 5;
  static constexpr uint16_t kProbInit = (1u << kNumBitModelTotalBits) / 2;
  static constexpr unsigned kNumPosBitsMax = 4;
  static constexpr unsigned kNumStates = 12;
  static constexpr unsigned kNumLenToPosStates = 4;
  static constexpr unsigned kNumAlignBits = 4;
  static constexpr unsigned kEndPosModelIndex = 14;
  static constexpr unsigned kNumFullDistances = 1u << (kEndPosModelIndex >> 1);
  static constexpr uint32_t kMatchMinLen = 2;
  static constexpr uint32_t kTopValue = 1u << 24;

  uint8_t NextByte() {
    if (_srcPos >= _srcSize) {
      _corrupted = true;
      return 0;
    }
    return _src[_srcPos++];
  }

  bool RangeInit() {
    if (_srcSize < 5) return false;
    if (NextByte() != 0) return false;
    _code = 0;
    _range = 0xFFFFFFFFu;
    for (int i = 0; i < 4; i++) _code = (_code << 8) | NextByte();
    return _code != _range;
  }

  void Normalize() {
    if (_range < kTopValue) {
      _range <<= 8;
      _code = (_code << 8) | NextByte();
    }
  }

  unsigned DecodeBit(uint16_t& prob) {
    uint32_t const bound = (_range >> kNumBitModelTotalBits) * prob;
    unsigned symbol;
    if (_code < bound) {
      prob = static_cast<uint16_t>(prob + (((1u << kNumBitModelTotalBits) - prob) >> kNumMoveBits));
      _range = bound;
      symbol = 0;
    } else {
      prob = static_cast<uint16_t>(prob - (prob >> kNumMoveBits));
      _code -= bound;
      _range -= bound;
      symbol = 1;
    }
    Normalize();
    return symbol;
  }

  uint32_t DecodeDirectBits(unsigned count) {
    uint32_t result = 0;
    do {
      _range >>= 1;
      _code -= _range;
      uint32_t const t = 0u - (_code >> 31);
      _code += _range & t;
      if (_code == _range) _corrupted = true;
      Normalize();
      result <<= 1;
      result += t + 1;
    } while (--count);
    return result;
  }

  uint32_t BitTreeDecode(uint16_t* probs, unsigned numBits) {
    uint32_t m = 1;
    for (unsigned i = 0; i < numBits; i++) m = (m << 1) + DecodeBit(probs[m]);
    return m - (1u << numBits);
  }

  uint32_t BitTreeReverseDecode(uint16_t* probs, unsigned numBits) {
    uint32_t m = 1;
    uint32_t symbol = 0;
    for (unsigned i = 0; i < numBits; i++) {
      unsigned const bit = DecodeBit(probs[m]);
      m = (m << 1) + bit;
      symbol |= static_cast<uint32_t>(bit) << i;
    }
    return symbol;
  }

  struct LenDecoder {
    uint16_t choice = kProbInit;
    uint16_t choice2 = kProbInit;
    uint16_t low[1u << kNumPosBitsMax][8];
    uint16_t mid[1u << kNumPosBitsMax][8];
    uint16_t high[256];

    void Reset() {
      choice = kProbInit;
      choice2 = kProbInit;
      for (auto& row : low) std::fill(std::begin(row), std::end(row), kProbInit);
      for (auto& row : mid) std::fill(std::begin(row), std::end(row), kProbInit);
      std::fill(std::begin(high), std::end(high), kProbInit);
    }

    uint32_t Decode(LzmaDecoder& rc, unsigned posState) {
      if (rc.DecodeBit(choice) == 0) return rc.BitTreeDecode(low[posState], 3);
      if (rc.DecodeBit(choice2) == 0) return 8 + rc.BitTreeDecode(mid[posState], 3);
      return 16 + rc.BitTreeDecode(high, 8);
    }
  };

  bool DecodeLiteral(unsigned state, uint32_t rep0) {
    if (_dstPos >= _dstSize) return false;
    unsigned prevByte = _dstPos > 0 ? _dst[_dstPos - 1] : 0;
    size_t const litState =
        ((_dstPos & ((1u << _lp) - 1)) << _lc) + (prevByte >> (8 - _lc));
    uint16_t* probs = _litProbs.data() + (static_cast<size_t>(0x300) * litState);

    unsigned symbol = 1;
    if (state >= 7) {
      if (static_cast<uint64_t>(rep0) + 1 > _dstPos) return false;
      unsigned matchByte = _dst[_dstPos - rep0 - 1];
      do {
        unsigned const matchBit = (matchByte >> 7) & 1;
        matchByte = static_cast<unsigned>(matchByte << 1) & 0xFF;
        unsigned const bit = DecodeBit(probs[((1 + matchBit) << 8) + symbol]);
        symbol = (symbol << 1) | bit;
        if (matchBit != bit) break;
      } while (symbol < 0x100);
    }
    while (symbol < 0x100) symbol = (symbol << 1) | DecodeBit(probs[symbol]);
    _dst[_dstPos++] = static_cast<uint8_t>(symbol);
    return !_corrupted;
  }

  uint32_t DecodeDistance(uint32_t len) {
    unsigned lenState = len < kNumLenToPosStates ? static_cast<unsigned>(len) : kNumLenToPosStates - 1;
    uint32_t const posSlot = BitTreeDecode(_posSlot.data() + (static_cast<size_t>(lenState) << 6), 6);
    if (posSlot < 4) return posSlot;

    unsigned const numDirectBits = static_cast<unsigned>((posSlot >> 1) - 1);
    uint32_t dist = (2 | (posSlot & 1)) << numDirectBits;
    if (posSlot < kEndPosModelIndex) {
      dist += BitTreeReverseDecode(_specPos.data() + dist - posSlot, numDirectBits);
    } else {
      dist += DecodeDirectBits(numDirectBits - kNumAlignBits) << kNumAlignBits;
      dist += BitTreeReverseDecode(_align.data(), kNumAlignBits);
    }
    return dist;
  }

  uint8_t const* _src = nullptr;
  size_t _srcSize = 0;
  size_t _srcPos = 0;
  uint8_t* _dst = nullptr;
  size_t _dstSize = 0;
  size_t _dstPos = 0;

  uint32_t _range = 0;
  uint32_t _code = 0;
  bool _corrupted = false;

  unsigned _lc = 0;
  unsigned _lp = 0;
  unsigned _pb = 0;

  std::vector<uint16_t> _litProbs;
  std::vector<uint16_t> _isMatch;
  std::vector<uint16_t> _isRep;
  std::vector<uint16_t> _isRepG0;
  std::vector<uint16_t> _isRepG1;
  std::vector<uint16_t> _isRepG2;
  std::vector<uint16_t> _isRep0Long;
  std::vector<uint16_t> _posSlot;
  std::vector<uint16_t> _specPos;
  std::vector<uint16_t> _align;
  LenDecoder _lenDecoder;
  LenDecoder _repLenDecoder;
};

// ---------------------------------------------------------------------------
// UnityFS archive structures.
// ---------------------------------------------------------------------------

// Archive-level flag bits (UnityFS header "flags" field).
constexpr uint32_t kArchiveCompressionMask = 0x3F;
constexpr uint32_t kArchiveBlocksAndDirectoryInfoCombined = 0x40;
constexpr uint32_t kArchiveBlocksInfoAtTheEnd = 0x80;
constexpr uint32_t kArchiveBlockInfoNeedPaddingAtStart = 0x200;

// Compression ids shared by the archive header and per-block flags.
constexpr uint32_t kCompressionNone = 0;
constexpr uint32_t kCompressionLzma = 1;
constexpr uint32_t kCompressionLz4 = 2;
constexpr uint32_t kCompressionLz4Hc = 3;
constexpr uint32_t kCompressionLzham = 4;

// Blocks we emit when repacking. Matches Unity's own chunk size.
constexpr uint32_t kOutputBlockSize = 128 * 1024;

// A bundle bigger than this is refused rather than risking an allocation that
// takes the game down. Vivify bundles are a few hundred MB at the very most.
constexpr uint64_t kMaxUncompressedBytes = 2ull * 1024 * 1024 * 1024;

// The blocks/directory table is a few KB in a real bundle (one 10-byte record
// per 128 KB block plus one short path per node). Its uncompressed size is
// read from the header and allocated before anything else is checked, so it
// gets its own, much smaller ceiling: a 1.4 KB file claiming 1.6 GB here used
// to take the game down before the conversion could fail.
constexpr uint64_t kMaxBlocksInfoBytes = 64ull * 1024 * 1024;

// How far each codec can expand its input. LZ4 tops out just under 255:1
// (a run is coded as 255-length bytes), so a header claiming more is corrupt
// or hostile and is refused before the allocation. LZMA has no practical
// ceiling (long zero runs in real bundles compress past 1000:1), so it is
// only held to the absolute limits above.
bool PlausibleExpansion(uint32_t compression, uint64_t compressedSize, uint64_t uncompressedSize) {
  switch (compression) {
    case kCompressionNone:
      return compressedSize == uncompressedSize;
    case kCompressionLz4:
    case kCompressionLz4Hc:
      return uncompressedSize <= compressedSize * 256 + 64;
    default:
      // Unsupported codecs fail later with UnsupportedCompression, which is
      // the more useful message; their sizes are never allocated from.
      return true;
  }
}

struct StorageBlock {
  uint32_t uncompressedSize = 0;
  uint32_t compressedSize = 0;
  uint16_t flags = 0;
};

struct DirectoryNode {
  uint64_t offset = 0;
  uint64_t size = 0;
  uint32_t flags = 0;
  std::string path;
};

struct ArchiveHeader {
  std::string signature;
  uint32_t version = 0;
  std::string unityVersion;
  std::string unityRevision;
  uint64_t size = 0;
  uint32_t compressedBlocksInfoSize = 0;
  uint32_t uncompressedBlocksInfoSize = 0;
  uint32_t flags = 0;
  // Offset of the first storage block within the file.
  uint64_t blocksStart = 0;
};

bool Decompress(uint32_t compression, uint8_t const* src, size_t srcSize, uint8_t* dst, size_t dstSize,
                Status& outStatus) {
  switch (compression) {
    case kCompressionNone:
      if (srcSize != dstSize) {
        outStatus = Status::Corrupt;
        return false;
      }
      // An empty block has no buffer behind it (a null data()), and memcpy
      // from null is undefined even for zero bytes.
      if (dstSize != 0) std::memcpy(dst, src, dstSize);
      return true;
    case kCompressionLz4:
    case kCompressionLz4Hc:
      if (!Lz4DecompressBlock(src, srcSize, dst, dstSize)) {
        outStatus = Status::Corrupt;
        return false;
      }
      return true;
    case kCompressionLzma: {
      if (srcSize < 5) {
        outStatus = Status::Corrupt;
        return false;
      }
      LzmaDecoder decoder;
      if (!decoder.Decode(src, src + 5, srcSize - 5, dst, dstSize)) {
        outStatus = Status::Corrupt;
        return false;
      }
      return true;
    }
    case kCompressionLzham:
    default:
      // LZHAM is legal in the format but Unity has not produced it for years,
      // and shipping a decoder for it would be dead weight.
      outStatus = Status::UnsupportedCompression;
      return false;
  }
}

// Seeking reader over the source bundle. Blocks are pulled in one at a time so
// the compressed archive is never resident alongside the expanded one -- on a
// large bundle that halves peak memory, which matters when this runs on device
// next to the game.
class FileSource {
 public:
  bool Open(std::string const& path, Result& result) {
    std::error_code ec;
    auto const fileSize = std::filesystem::file_size(Utf8Path(path), ec);
    if (ec) {
      result.status = Status::SourceUnreadable;
      result.message = "could not stat '" + path + "'";
      return false;
    }
    _stream.open(Utf8Path(path), std::ios::binary);
    if (!_stream.is_open()) {
      result.status = Status::SourceUnreadable;
      result.message = "could not open '" + path + "'";
      return false;
    }
    _size = static_cast<uint64_t>(fileSize);
    return true;
  }

  uint64_t size() const { return _size; }

  bool ReadAt(uint64_t offset, size_t count, std::vector<uint8_t>& out) {
    if (offset > _size || _size - offset < count) return false;
    out.resize(count);
    if (count == 0) return true;
    _stream.clear();
    _stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!_stream) return false;
    return static_cast<bool>(_stream.read(reinterpret_cast<char*>(out.data()),
                                          static_cast<std::streamsize>(count)));
  }

 private:
  std::ifstream _stream;
  uint64_t _size = 0;
};

// Largest fixed archive header we will ever need to inspect: signature, version,
// two version strings, three sizes and the flags, plus the version-7 alignment.
constexpr size_t kMaxHeaderScan = 512;

// Parses the archive header and the (possibly compressed) blocks/directory
// table. Leaves header.blocksStart pointing at the first storage block.
bool ParseArchive(FileSource& source, ArchiveHeader& header, std::vector<StorageBlock>& blocks,
                  std::vector<DirectoryNode>& nodes, Result& result) {
  std::vector<uint8_t> head;
  if (!source.ReadAt(0, static_cast<size_t>(std::min<uint64_t>(source.size(), kMaxHeaderScan)), head)) {
    result.status = Status::SourceUnreadable;
    result.message = "could not read the archive header";
    return false;
  }
  ByteReader reader(head.data(), head.size());
  header.signature = reader.cstring(32);
  if (!reader.ok()) {
    result.status = Status::NotAUnityBundle;
    result.message = "file does not start with a Unity archive signature";
    return false;
  }
  if (header.signature != "UnityFS") {
    // The signature came from an arbitrary file, so scrub it before it reaches
    // a log line.
    std::string printable;
    for (char c : header.signature) {
      printable.push_back(c >= 0x20 && c < 0x7F ? c : '?');
    }
    result.status = Status::NotAUnityBundle;
    result.message = "unsupported archive signature '" + printable + "' (only UnityFS is handled)";
    return false;
  }
  header.version = reader.u32be();
  header.unityVersion = reader.cstring(64);
  header.unityRevision = reader.cstring(64);
  header.size = reader.u64be();
  header.compressedBlocksInfoSize = reader.u32be();
  header.uncompressedBlocksInfoSize = reader.u32be();
  header.flags = reader.u32be();
  if (!reader.ok()) {
    result.status = Status::Corrupt;
    result.message = "truncated UnityFS header";
    return false;
  }
  if (header.version >= 7) reader.align(16);

  if (header.uncompressedBlocksInfoSize == 0 || header.uncompressedBlocksInfoSize > kMaxBlocksInfoBytes ||
      !PlausibleExpansion(header.flags & kArchiveCompressionMask, header.compressedBlocksInfoSize,
                          header.uncompressedBlocksInfoSize)) {
    result.status = Status::Corrupt;
    result.message = "implausible blocks-info size";
    return false;
  }

  // Position just past the fixed header (and its version-7 padding) -- where
  // the blocks-info sits in the common layout, and where the storage blocks
  // start when the table is stored at the end instead.
  uint64_t const afterHeader = reader.position();

  uint64_t blocksInfoOffset;
  if ((header.flags & kArchiveBlocksInfoAtTheEnd) != 0) {
    if (source.size() < header.compressedBlocksInfoSize) {
      result.status = Status::Corrupt;
      result.message = "blocks-info claims to sit past the end of the file";
      return false;
    }
    blocksInfoOffset = source.size() - header.compressedBlocksInfoSize;
    header.blocksStart = afterHeader;
  } else {
    blocksInfoOffset = afterHeader;
    header.blocksStart = afterHeader + header.compressedBlocksInfoSize;
  }
  if ((header.flags & kArchiveBlockInfoNeedPaddingAtStart) != 0) {
    header.blocksStart += (16 - (header.blocksStart % 16)) % 16;
  }

  std::vector<uint8_t> blocksInfoRaw;
  if (!source.ReadAt(blocksInfoOffset, header.compressedBlocksInfoSize, blocksInfoRaw)) {
    result.status = Status::Corrupt;
    result.message = "blocks-info is out of bounds";
    return false;
  }

  std::vector<uint8_t> blocksInfo(header.uncompressedBlocksInfoSize);
  Status failure = Status::Corrupt;
  if (!Decompress(header.flags & kArchiveCompressionMask, blocksInfoRaw.data(), blocksInfoRaw.size(),
                  blocksInfo.data(), blocksInfo.size(), failure)) {
    result.status = failure;
    result.message = failure == Status::UnsupportedCompression
                         ? "blocks-info uses compression id " +
                               std::to_string(header.flags & kArchiveCompressionMask) + ", which is not supported"
                         : "blocks-info failed to decompress";
    return false;
  }

  ByteReader info(blocksInfo.data(), blocksInfo.size());
  info.skip(16);  // uncompressed data hash
  uint32_t const blockCount = info.u32be();
  if (!info.ok() || blockCount > (1u << 22)) {
    result.status = Status::Corrupt;
    result.message = "implausible storage block count";
    return false;
  }
  blocks.resize(blockCount);
  for (uint32_t i = 0; i < blockCount; i++) {
    blocks[i].uncompressedSize = info.u32be();
    blocks[i].compressedSize = info.u32be();
    blocks[i].flags = info.u16be();
  }
  uint32_t const nodeCount = info.u32be();
  if (!info.ok() || nodeCount > (1u << 20)) {
    result.status = Status::Corrupt;
    result.message = "implausible directory node count";
    return false;
  }
  nodes.resize(nodeCount);
  for (uint32_t i = 0; i < nodeCount; i++) {
    nodes[i].offset = info.u64be();
    nodes[i].size = info.u64be();
    nodes[i].flags = info.u32be();
    nodes[i].path = info.cstring();
  }
  if (!info.ok()) {
    result.status = Status::Corrupt;
    result.message = "truncated blocks/directory table";
    return false;
  }
  return true;
}

bool ReadBlocks(FileSource& source, ArchiveHeader const& header,
                std::vector<StorageBlock> const& blocks, std::vector<uint8_t>& out, Result& result) {
  uint64_t total = 0;
  uint64_t compressedTotal = 0;
  for (auto const& block : blocks) {
    // Checked here, before `out` is sized from these numbers: a table that
    // claims more data than the file holds, or an expansion no codec can
    // produce, is refused instead of allocated.
    if (!PlausibleExpansion(block.flags & kArchiveCompressionMask, block.compressedSize, block.uncompressedSize)) {
      result.status = Status::Corrupt;
      result.message = "a storage block claims an impossible compression ratio";
      return false;
    }
    total += block.uncompressedSize;
    compressedTotal += block.compressedSize;
  }
  if (header.blocksStart > source.size() || compressedTotal > source.size() - header.blocksStart) {
    result.status = Status::Corrupt;
    result.message = "storage blocks run past the end of the file";
    return false;
  }
  if (total == 0 || total > kMaxUncompressedBytes) {
    result.status = total == 0 ? Status::Corrupt : Status::OutOfMemory;
    result.message = total == 0 ? "archive contains no data" : "uncompressed archive exceeds the 2 GiB limit";
    return false;
  }
  out.resize(static_cast<size_t>(total));

  uint64_t srcOffset = header.blocksStart;
  size_t dstOffset = 0;
  std::vector<uint8_t> compressed;
  for (auto const& block : blocks) {
    if (!source.ReadAt(srcOffset, block.compressedSize, compressed)) {
      result.status = Status::Corrupt;
      result.message = "storage block runs past the end of the file";
      return false;
    }
    Status failure = Status::Corrupt;
    if (!Decompress(block.flags & kArchiveCompressionMask, compressed.data(), compressed.size(),
                    out.data() + dstOffset, block.uncompressedSize, failure)) {
      result.status = failure;
      result.message = failure == Status::UnsupportedCompression
                           ? "a storage block uses compression id " +
                                 std::to_string(block.flags & kArchiveCompressionMask) + ", which is not supported"
                           : "a storage block failed to decompress";
      return false;
    }
    srcOffset += block.compressedSize;
    dstOffset += block.uncompressedSize;
  }
  return true;
}

// ---------------------------------------------------------------------------
// SerializedFile target-platform patching.
// ---------------------------------------------------------------------------

struct TargetPlatformField {
  bool found = false;
  size_t offset = 0;   // absolute offset of the int32 within `data`
  bool bigEndian = false;
  int32_t value = 0;
};

// Locates m_TargetPlatform in the SerializedFile that starts at `base`.
// Layout per the SerializedFile header:
//   u32be metadataSize, u32be fileSize, u32be version, u32be dataOffset
//   [version >= 9]  u8 endianness + 3 reserved bytes
//   [version >= 22] u32be metadataSize, u64be fileSize, u64be dataOffset, u64be unknown
//   [version >= 7]  cstring unityVersion
//   [version >= 8]  int32 m_TargetPlatform      <- in the file's own endianness
TargetPlatformField FindTargetPlatform(uint8_t const* data, size_t dataSize, size_t base, uint64_t nodeSize) {
  TargetPlatformField field;
  if (base >= dataSize) return field;
  size_t const available = std::min<uint64_t>(nodeSize, dataSize - base);
  if (available < 32) return field;

  ByteReader reader(data + base, static_cast<size_t>(available));
  uint64_t metadataSize = reader.u32be();
  uint64_t fileSize = reader.u32be();
  uint32_t const version = reader.u32be();
  uint64_t dataOffset = reader.u32be();
  if (!reader.ok() || version < 8 || version > 100) return field;

  bool bigEndian = true;
  if (version >= 9) {
    bigEndian = reader.u8() != 0;
    reader.skip(3);
  }
  if (version >= 22) {
    metadataSize = reader.u32be();
    fileSize = reader.u64be();
    dataOffset = reader.u64be();
    reader.skip(8);  // reserved
  }
  if (!reader.ok()) return field;

  // Bundles also carry raw payload nodes (.resS/.resource streams). Those are
  // not serialized files and must not be "patched"; a serialized file always
  // describes its own extent consistently, which raw data effectively never
  // does by chance.
  if (fileSize == 0 || fileSize > nodeSize) return field;
  if (dataOffset == 0 || dataOffset > fileSize) return field;
  if (metadataSize == 0 || metadataSize > fileSize) return field;
  if (version >= 7) {
    std::string const unityVersion = reader.cstring(64);
    if (!reader.ok() || unityVersion.empty()) return field;
  }
  size_t const fieldOffset = reader.position();
  if (!reader.ok() || available - fieldOffset < 4) return field;

  field.found = true;
  field.offset = base + fieldOffset;
  field.bigEndian = bigEndian;
  field.value = static_cast<int32_t>(ReadU32(data + field.offset, bigEndian));
  return field;
}

// ---------------------------------------------------------------------------
// Repacking.
// ---------------------------------------------------------------------------

// Replaces one directory node's contents inside an unpacked archive.
//
// A node whose length changes moves every node stored after it, and the
// directory table records absolute offsets into the unpacked data, so both the
// bytes and the table have to be rebuilt together. This is the outer half of
// conversion step 4: RewriteSerializedFile fixes the object offsets inside one
// file, and this fixes the node offsets around it.
//
// The gap that preceded each node in the original is preserved, so replacing a
// node with exactly the bytes it already had reproduces the buffer it started
// as.
bool ReplaceNodeData(std::vector<DirectoryNode>& nodes, std::vector<uint8_t>& data,
                     size_t nodeIndex, std::vector<uint8_t> const& replacement) {
  if (nodeIndex >= nodes.size()) return false;

  std::vector<size_t> order(nodes.size());
  for (size_t i = 0; i < order.size(); i++) order[i] = i;
  std::stable_sort(order.begin(), order.end(), [&nodes](size_t a, size_t b) {
    return nodes[a].offset < nodes[b].offset;
  });

  std::vector<uint8_t> rebuilt;
  uint64_t previousEnd = 0;
  for (size_t index : order) {
    DirectoryNode& node = nodes[index];
    if (node.offset < previousEnd) return false;  // overlapping nodes: refuse rather than guess
    if (node.offset > data.size() || node.size > data.size() - node.offset) return false;

    uint64_t const gap = node.offset - previousEnd;
    previousEnd = node.offset + node.size;
    rebuilt.insert(rebuilt.end(), static_cast<size_t>(gap), 0);

    uint8_t const* source = data.data() + node.offset;
    size_t const sourceSize = static_cast<size_t>(node.size);
    node.offset = rebuilt.size();
    if (index == nodeIndex) {
      node.size = replacement.size();
      rebuilt.insert(rebuilt.end(), replacement.begin(), replacement.end());
    } else {
      rebuilt.insert(rebuilt.end(), source, source + sourceSize);
    }
  }

  // Anything past the last node -- Unity does not write it, but a bundle is
  // untrusted input -- is carried over rather than dropped.
  if (previousEnd < data.size()) {
    rebuilt.insert(rebuilt.end(), data.begin() + static_cast<long>(previousEnd), data.end());
  }

  data = std::move(rebuilt);
  return true;
}

bool WriteConverted(std::string const& destPath, ArchiveHeader const& header,
                    std::vector<DirectoryNode> const& nodes, std::vector<uint8_t> const& data, Result& result) {
  // Blocks/directory table for the uncompressed output.
  std::vector<uint8_t> blocksInfo;
  blocksInfo.insert(blocksInfo.end(), 16, 0);  // hash: Unity does not verify this for uncompressed archives

  uint64_t remaining = data.size();
  uint32_t blockCount = static_cast<uint32_t>((remaining + kOutputBlockSize - 1) / kOutputBlockSize);
  AppendU32BE(blocksInfo, blockCount);
  while (remaining > 0) {
    uint32_t const chunk = static_cast<uint32_t>(std::min<uint64_t>(remaining, kOutputBlockSize));
    AppendU32BE(blocksInfo, chunk);  // uncompressed size
    AppendU32BE(blocksInfo, chunk);  // compressed size (identical: stored)
    AppendU16BE(blocksInfo, static_cast<uint16_t>(kCompressionNone));
    remaining -= chunk;
  }

  AppendU32BE(blocksInfo, static_cast<uint32_t>(nodes.size()));
  for (auto const& node : nodes) {
    AppendU64BE(blocksInfo, node.offset);
    AppendU64BE(blocksInfo, node.size);
    AppendU32BE(blocksInfo, node.flags);
    AppendCString(blocksInfo, node.path);
  }

  // Header. Compression is cleared, the table is stored up front, and no
  // padding flag is set, so the reader path stays the simplest one Unity has.
  uint32_t const outFlags = kArchiveBlocksAndDirectoryInfoCombined;

  std::vector<uint8_t> out;
  AppendCString(out, "UnityFS");
  AppendU32BE(out, header.version);
  AppendCString(out, header.unityVersion);
  AppendCString(out, header.unityRevision);
  size_t const sizeFieldOffset = out.size();
  AppendU64BE(out, 0);  // patched below once the total is known
  AppendU32BE(out, static_cast<uint32_t>(blocksInfo.size()));
  AppendU32BE(out, static_cast<uint32_t>(blocksInfo.size()));
  AppendU32BE(out, outFlags);
  if (header.version >= 7) {
    while (out.size() % 16 != 0) out.push_back(0);
  }
  out.insert(out.end(), blocksInfo.begin(), blocksInfo.end());

  uint64_t const totalSize = static_cast<uint64_t>(out.size()) + data.size();
  for (int i = 0; i < 8; i++) {
    out[sizeFieldOffset + i] = static_cast<uint8_t>(totalSize >> (56 - 8 * i));
  }

  std::error_code ec;
  auto const parent = Utf8Path(destPath).parent_path();
  if (!parent.empty()) std::filesystem::create_directories(parent, ec);

  // Write to a scratch name and rename into place, so a conversion that is cut
  // short (the game is closed, the device runs out of space) can never leave a
  // truncated file that a later run would treat as a finished, cached bundle.
  std::string const tempPath = destPath + ".part";
  ec.clear();
  std::filesystem::remove(Utf8Path(tempPath), ec);

  {
    std::ofstream os(Utf8Path(tempPath), std::ios::binary | std::ios::trunc);
    if (!os.is_open()) {
      result.status = Status::DestUnwritable;
      result.message = "could not open '" + tempPath + "' for writing";
      return false;
    }
    os.write(reinterpret_cast<char const*>(out.data()), static_cast<std::streamsize>(out.size()));
    os.write(reinterpret_cast<char const*>(data.data()), static_cast<std::streamsize>(data.size()));
    os.flush();
    if (!os.good()) {
      os.close();
      ec.clear();
      std::filesystem::remove(Utf8Path(tempPath), ec);
      result.status = Status::DestUnwritable;
      result.message = "write to '" + tempPath + "' failed (out of space?)";
      return false;
    }
  }

  ec.clear();
  std::filesystem::rename(Utf8Path(tempPath), Utf8Path(destPath), ec);
  if (ec) {
    ec.clear();
    std::filesystem::remove(Utf8Path(tempPath), ec);
    result.status = Status::DestUnwritable;
    result.message = "could not move the converted bundle into '" + destPath + "'";
    return false;
  }
  result.outputBytes = totalSize;
  return true;
}

// Shared front half of ConvertToAndroid/NeedsAndroidConversion: read, unpack,
// and locate every SerializedFile's target-platform field.
bool LoadAndScan(std::string const& sourcePath, ArchiveHeader& header, std::vector<DirectoryNode>& nodes,
                 std::vector<uint8_t>& data, std::vector<TargetPlatformField>& fields, Result& result) {
  FileSource source;
  if (!source.Open(sourcePath, result)) return false;

  std::vector<StorageBlock> blocks;
  if (!ParseArchive(source, header, blocks, nodes, result)) return false;
  if (!ReadBlocks(source, header, blocks, data, result)) return false;

  for (auto const& node : nodes) {
    if (node.offset > data.size() || data.size() - node.offset < node.size) continue;
    auto field = FindTargetPlatform(data.data(), data.size(), static_cast<size_t>(node.offset), node.size);
    if (field.found) fields.push_back(field);
  }
  result.serializedFilesSeen = static_cast<int>(fields.size());
  if (fields.empty()) {
    result.status = Status::Corrupt;
    result.message = "no SerializedFile headers found inside the archive";
    return false;
  }
  for (auto const& field : fields) {
    if (field.value != kBuildTargetAndroid) {
      result.sourcePlatform = BuildTargetName(field.value);
      break;
    }
  }
  if (result.sourcePlatform.empty()) result.sourcePlatform = BuildTargetName(kBuildTargetAndroid);
  return true;
}

}  // namespace

std::string_view StatusText(Status status) {
  switch (status) {
    case Status::Success: return "converted";
    case Status::AlreadyAndroid: return "already an Android bundle";
    case Status::SourceUnreadable: return "source bundle unreadable";
    case Status::NotAUnityBundle: return "not a UnityFS asset bundle";
    case Status::UnsupportedCompression: return "unsupported bundle compression";
    case Status::Corrupt: return "bundle structure could not be parsed";
    case Status::DestUnwritable: return "could not write the converted bundle";
    case Status::OutOfMemory: return "bundle too large to convert on device";
  }
  return "unknown";
}

std::string BuildTargetName(int32_t target) {
  switch (target) {
    case kBuildTargetStandaloneOSX: return "StandaloneOSX";
    case kBuildTargetStandaloneWindows: return "StandaloneWindows";
    case kBuildTargetiOS: return "iOS";
    case kBuildTargetAndroid: return "Android";
    case kBuildTargetStandaloneWindows64: return "StandaloneWindows64";
    case kBuildTargetWebGL: return "WebGL";
    case kBuildTargetStandaloneLinux64: return "StandaloneLinux64";
    default: return "BuildTarget(" + std::to_string(target) + ")";
  }
}

bool IsUnityBundleFile(std::string const& path) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(Utf8Path(path), ec) || ec) return false;
  std::ifstream in(Utf8Path(path), std::ios::binary);
  if (!in.is_open()) return false;
  char signature[8] = {};
  if (!in.read(signature, sizeof(signature))) return false;
  return std::memcmp(signature, "UnityFS\0", sizeof(signature)) == 0;
}

namespace {

// True for a ShaderGpuProgramType that carries DirectX bytecode.
//
// Every DirectX stage is offered to the translator rather than filtered by
// stage here. Which stages it can actually handle is its own business and it
// says so by name -- a hull program comes back with "tessellation programs are
// not translated" -- and keeping the decision in one place stops this list
// drifting out of step with what the translator grew to support.
bool IsTranslatableDirectXProgram(int32_t programType) {
  switch (programType) {
    case SerializedFileParse::kGpuProgramDX11VertexSM40:
    case SerializedFileParse::kGpuProgramDX11VertexSM50:
    case SerializedFileParse::kGpuProgramDX11PixelSM40:
    case SerializedFileParse::kGpuProgramDX11PixelSM50:
    case SerializedFileParse::kGpuProgramDX11GeometrySM40:
    case SerializedFileParse::kGpuProgramDX11GeometrySM50:
    case SerializedFileParse::kGpuProgramDX11HullSM50:
    case SerializedFileParse::kGpuProgramDX11DomainSM50:
      return true;
    default:
      return false;
  }
}

// Translates one shader's programs in place. Returns false, with a reason, if
// any program in it could not be translated: a shader is converted whole or
// not at all, because a program store holding half GLSL and half DirectX would
// leave Unity picking whichever it found first.
bool TranslateShaderPrograms(std::vector<SerializedFileParse::ShaderSubProgram>& programs,
                             int& programsTranslated, std::string& reason) {
  int translated = 0;
  for (auto& program : programs) {
    if (SerializedFileParse::GpuProgramIsGlslSource(program.programType)) continue;
    if (!IsTranslatableDirectXProgram(program.programType)) {
      reason = "carries a " + std::string(SerializedFileParse::GpuProgramTypeName(program.programType)) +
               " program, which is not DirectX bytecode";
      return false;
    }
    auto const result = Vivify::Dxbc::TranslateDxbcToGlsl(
        program.code.empty() ? nullptr : program.code.data(), program.code.size());
    if (!result.ok) {
      reason = result.error;
      return false;
    }
    program.code.assign(result.source.begin(), result.source.end());
    // Unity's GLES program types do not distinguish vertex from fragment; which
    // stage a program is comes from the sub-program list that points at its
    // blob index, and those are left exactly where they were.
    program.programType = SerializedFileParse::kGpuProgramGLES3;
    // The statistics block describes register and instruction counts for a
    // program that no longer exists. Unity does not need it to link a GLES
    // shader, and leaving DirectX numbers in it would be a lie in the one place
    // a reader would go looking.
    program.stats.assign(program.stats.size(), 0u);
    translated++;
  }
  if (translated == 0) {
    reason = "has no DirectX programs to translate";
    return false;
  }
  programsTranslated += translated;
  return true;
}


// ---------------------------------------------------------------------------
// Conversion through m_ParsedForm
//
// Translating each program's bytecode is only half of converting a shader.
// Unity decides what runs from m_ParsedForm, not from the store: every pass
// lists its keyword variants per stage, each naming a store entry and the
// ShaderGpuProgramType of the program there. Unity keeps only the entries whose
// type its renderer can run, so a store full of GLSL behind a program list that
// still says "Direct3D 11" is a shader with no programs at all on a Quest --
// isSupported = false, which is what every converted shader reported.
//
// GLES also does not take stages one at a time the way D3D does. Unity stores a
// GLES variant as one GLSL source holding every stage between #ifdef VERTEX /
// #ifdef FRAGMENT / #ifdef GEOMETRY sections and compiles it into a linked
// program; the vertex entry carries that source. So each vertex variant is
// linked here with the fragment (and geometry) variant Unity would pair it
// with, and the same linked source is written to every stage's entry, so
// whichever entry Unity reads a GLES program from holds a complete one.
//
// Everything is emitted for multiview (see Dxbc::GlslOptions::multiview): the
// Quest renders both eyes in one pass, and a program that does not declare two
// views cannot draw into that framebuffer at all.
// ---------------------------------------------------------------------------

struct VariantKey {
  int32_t subShader, pass;
  bool player;
  int32_t list;
  bool operator<(VariantKey const& o) const {
    return std::tie(subShader, pass, player, list) < std::tie(o.subShader, o.pass, o.player, o.list);
  }
};

int32_t GlesProgramTypeForVersion(int version) {
  if (version >= 320) return SerializedFileParse::kGpuProgramGLES31AEP;
  if (version >= 310) return SerializedFileParse::kGpuProgramGLES31;
  return SerializedFileParse::kGpuProgramGLES3;
}

bool IsDirectXProgramType(int32_t type) {
  return type >= SerializedFileParse::kGpuProgramDX11VertexSM40 &&
         type <= SerializedFileParse::kGpuProgramDX11DomainSM50;
}

// How well a candidate's keyword set matches the one wanted: every shared
// keyword counts for it, every keyword only one side has counts against it.
int KeywordMatchScore(std::vector<uint16_t> const& want, std::vector<uint16_t> const& have) {
  int score = 0;
  for (uint16_t k : want) {
    score += std::find(have.begin(), have.end(), k) != have.end() ? 4 : -1;
  }
  for (uint16_t k : have) {
    if (std::find(want.begin(), want.end(), k) == want.end()) score -= 2;
  }
  return score;
}

SerializedFileParse::ParsedProgramRef const* BestMatch(
    std::vector<SerializedFileParse::ParsedProgramRef const*> const& candidates,
    SerializedFileParse::ParsedProgramRef const& to) {
  SerializedFileParse::ParsedProgramRef const* best = nullptr;
  int bestScore = 0;
  for (auto const* candidate : candidates) {
    int score = KeywordMatchScore(to.keywordIndices, candidate->keywordIndices);
    if (candidate->hardwareTier != to.hardwareTier) score -= 1;
    if (best == nullptr || score > bestScore) {
      best = candidate;
      bestScore = score;
    }
  }
  return best;
}

// Replaces a translated stage's "#version N es" line with the version the
// whole program links at. GLSL ES will not link stages of different versions.
std::string WithVersion(std::string const& source, int version) {
  size_t const end = source.find('\n');
  if (source.rfind("#version ", 0) != 0 || end == std::string::npos) return source;
  return "#version " + std::to_string(version) + " es" + source.substr(end);
}

// Inserts declarations after a stage's preamble (#version, #extension,
// layout(num_views), precision), where GLSL ES allows them.
std::string InsertDeclarations(std::string const& source, std::string const& declarations) {
  if (declarations.empty()) return source;
  size_t at = source.find("precision highp int;\n");
  if (at != std::string::npos) {
    at += std::string("precision highp int;\n").size();
  } else {
    at = source.find('\n');
    at = at == std::string::npos ? source.size() : at + 1;
  }
  return source.substr(0, at) + declarations + source.substr(at);
}

// Every "<qualifiers>in vec4 vs_X/gs_X;" a stage declares, with qualifiers.
std::map<std::string, std::string> DeclaredVaryings(std::string const& source, std::string const& storage) {
  std::map<std::string, std::string> out;
  for (char const* prefix : {"vs_", "gs_"}) {
    size_t pos = 0;
    std::string const needle = storage + " vec4 " + prefix;
    while ((pos = source.find(needle, pos)) != std::string::npos) {
      size_t const lineStart = source.rfind('\n', pos);
      size_t const begin = lineStart == std::string::npos ? 0 : lineStart + 1;
      size_t const nameStart = pos + needle.size() - 3;  // at "vs_" or "gs_"
      size_t const nameEnd = source.find(';', nameStart);
      if (nameEnd == std::string::npos) break;
      // Only a whole declaration line counts, not a use of the name.
      if (source.find('\n', begin) > nameEnd) {
        out[source.substr(nameStart, nameEnd - nameStart)] = source.substr(begin, pos - begin);
      }
      pos = nameEnd;
    }
  }
  return out;
}

// Links a vertex, a fragment and (optionally) a geometry stage into the single
// source Unity stores for a GLES variant.
//
// Two things GLSL ES checks at link time that stages translated one at a time
// cannot know about each other: an interpolation qualifier on a varying must
// match on both sides, and every varying the next stage reads must be written
// by the one before it. A fragment's `flat`/`centroid` is copied onto the
// vertex (or geometry) output, and a varying the fragment reads but nothing
// writes is declared on the writing side, where it is simply undefined -- which
// is also what D3D gives a pixel shader for an input the vertex shader skipped.
// Replaces every occurrence of identifier `from` in GLSL text with `to`; a
// longer name that merely contains it (vs_TEXCOORD01 for vs_TEXCOORD0) stays.
void RenameIdentifier(std::string& text, std::string const& from, std::string const& to) {
  auto isName = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
  size_t at = 0;
  while ((at = text.find(from, at)) != std::string::npos) {
    bool const startsWord = at == 0 || !isName(text[at - 1]);
    bool const endsWord = at + from.size() >= text.size() || !isName(text[at + from.size()]);
    if (startsWord && endsWord) {
      text.replace(at, from.size(), to);
      at += to.size();
    } else {
      at += from.size();
    }
  }
}

std::string LinkStages(Vivify::Dxbc::GlslResult const& vertex, Vivify::Dxbc::GlslResult const* fragment,
                       Vivify::Dxbc::GlslResult const* geometry, int& version,
                       Vivify::Dxbc::TriangleTessellationResult const* tessellation = nullptr,
                       bool zeroMissingVertexInputs = false) {
  version = vertex.version;
  if (fragment != nullptr) version = std::max(version, fragment->version);
  if (geometry != nullptr) version = std::max(version, geometry->version);
  if (tessellation != nullptr) version = std::max(version, 320);

  std::string vs = WithVersion(vertex.source, version);
  std::string fs = fragment != nullptr ? WithVersion(fragment->source, version) : std::string();
  std::string gs = geometry != nullptr ? WithVersion(geometry->source, version) : std::string();
  // A pass-through varying the geometry stage renamed on its output: the
  // fragment stage reads the new name.
  if (geometry != nullptr && fragment != nullptr) {
    for (auto const& [from, to] : geometry->renamedVaryings) RenameIdentifier(fs, from, to);
  }

  if (fragment != nullptr) {
    std::string& feeder = geometry != nullptr ? gs : vs;
    auto const reads = DeclaredVaryings(fs, "in");
    auto const writes = DeclaredVaryings(feeder, "out");
    std::string missing;
    std::vector<std::string> missingVertexOutputs;
    for (auto const& [name, qualifiers] : reads) {
      auto it = writes.find(name);
      if (it == writes.end()) {
        missing += qualifiers + "out vec4 " + name + ";\n";
        if (zeroMissingVertexInputs && geometry == nullptr) missingVertexOutputs.push_back(name);
        continue;
      }
      if (it->second == qualifiers) continue;
      std::string const from = it->second + "out vec4 " + name + ";";
      std::string const to = qualifiers + "out vec4 " + name + ";";
      size_t const at = feeder.find(from);
      if (at != std::string::npos) feeder.replace(at, from.size(), to);
    }
    feeder = InsertDeclarations(feeder, missing);
    // When a geometry stage is intentionally removed, the fragment shader may
    // still read varyings that only the old geometry stage wrote. An output
    // declaration alone leaves those values undefined on GLES. V4's flat path
    // makes that fallback deterministic by explicitly writing zero after the
    // original vertex main has completed. Do not apply this to native geometry
    // pipelines: their geometry stage owns those varyings.
    if (!missingVertexOutputs.empty()) {
      size_t const mainAt = feeder.find("void main()");
      size_t const open = mainAt == std::string::npos ? std::string::npos : feeder.find('{', mainAt);
      if (open != std::string::npos) {
        int depth = 0;
        size_t close = std::string::npos;
        for (size_t i = open; i < feeder.size(); ++i) {
          if (feeder[i] == '{') ++depth;
          else if (feeder[i] == '}' && --depth == 0) { close = i; break; }
        }
        if (close != std::string::npos) {
          std::string const oldMain = "void main()";
          std::string const replacement = "void vivify_flat_fallback_main()";
          feeder.replace(mainAt, oldMain.size(), replacement);
          close += replacement.size() - oldMain.size();
          std::string wrapper = "\nvoid main() {\n  vivify_flat_fallback_main();\n";
          for (auto const& name : missingVertexOutputs) wrapper += "  " + name + " = vec4(0.0);\n";
          wrapper += "}\n";
          feeder.insert(close + 1, wrapper);
        }
      }
    }
  }

  bool contractApplied = false;
  if (fragment != nullptr && geometry == nullptr && tessellation == nullptr) {
    if (InstanceContractR126::IntegerInstanceVarying(vs, fs)) {
      contractApplied = (vs.find("void vivify_instance_main()") != std::string::npos);
    }
    if (vs.find("vivify:named-instancing-layout") != std::string::npos) {
      std::string v = vs;
      std::string f = fs;
      if (InstanceContractR126::NamedStereo(v) && InstanceContractR126::NamedStereo(f)) {
        vs.swap(v);
        fs.swap(f);
        contractApplied = true;
      }
    }
  }

  std::string linked = "#ifdef VERTEX\n" + vs + "#endif\n";
  if (fragment != nullptr) linked += "#ifdef FRAGMENT\n" + fs + "#endif\n";
  if (geometry != nullptr) linked += "#ifdef GEOMETRY\n" + gs + "#endif\n";
  if (tessellation != nullptr) {
    // Exact section names read by this Unity player's
    // GlslGpuProgramGLES::Create (libunity 0x13e9c0c..0x13e9d0c).
    linked += "#ifdef HULL\n" + WithVersion(tessellation->control.source, version) + "#endif\n";
    linked += "#ifdef DOMAIN\n" + WithVersion(tessellation->evaluation.source, version) + "#endif\n";
  }
  if (contractApplied) linked += "// vivify:r126-native-instance-contract\n";
  return linked;
}

// For a vertex program whose geometry stage was dropped: a pipeline with a
// geometry stage often leaves the projection to it, and the vertex program
// then never writes gl_Position. Adds the standard object-to-clip transform
// -- unity_ObjectToWorld, then the view-projection (per eye from
// UnityStereoGlobals under multiview) -- run after the program's own main.
// False when there is no object-space position input to project.
bool WithProjectedPosition(std::string& vs) {
  if (vs.find("gl_Position") != std::string::npos) return true;
  if (vs.find("in vec4 in_POSITION0;") == std::string::npos) return false;
  size_t const mainAt = vs.find("void main()");
  if (mainAt == std::string::npos) return false;
  bool const multiview = vs.find("num_views") != std::string::npos;
  std::string declarations;
  if (vs.find("hlslcc_mtx4x4unity_ObjectToWorld") == std::string::npos) {
    declarations += "uniform vec4 hlslcc_mtx4x4unity_ObjectToWorld[4];\n";
  }
  std::string projection;
  if (multiview) {
    if (vs.find("uniform UnityStereoGlobals") == std::string::npos) {
      declarations += "layout(std140) uniform UnityStereoGlobals { vec4 vivify_cb_UnityStereoGlobals[68]; };\n";
    } else if (vs.find("vivify_cb_UnityStereoGlobals") == std::string::npos) {
      return false;  // declared under a name this does not know
    }
    // unity_StereoMatrixVP[eye] is rows 24 + 4 * eye of the block.
    projection =
        "  int vivify_row = 24 + 4 * int(gl_ViewID_OVR);\n"
        "  gl_Position = vivify_cb_UnityStereoGlobals[vivify_row] * vivify_world.x +\n"
        "      vivify_cb_UnityStereoGlobals[vivify_row + 1] * vivify_world.y +\n"
        "      vivify_cb_UnityStereoGlobals[vivify_row + 2] * vivify_world.z +\n"
        "      vivify_cb_UnityStereoGlobals[vivify_row + 3] * vivify_world.w;\n";
  } else {
    if (vs.find("hlslcc_mtx4x4unity_MatrixVP") == std::string::npos) {
      declarations += "uniform vec4 hlslcc_mtx4x4unity_MatrixVP[4];\n";
    }
    projection =
        "  gl_Position = hlslcc_mtx4x4unity_MatrixVP[0] * vivify_world.x + hlslcc_mtx4x4unity_MatrixVP[1] * "
        "vivify_world.y +\n"
        "      hlslcc_mtx4x4unity_MatrixVP[2] * vivify_world.z + hlslcc_mtx4x4unity_MatrixVP[3] * vivify_world.w;\n";
  }
  vs.replace(mainAt, std::string("void main()").size(), "void vivify_main()");
  vs.insert(vs.find("void vivify_main()"), declarations);
  // The program's own main can return from anywhere; wrapping it keeps every
  // path through it.
  size_t const end = vs.rfind('}');
  if (end == std::string::npos) return false;
  vs.insert(end + 1,
            "\nvoid main() {\n"
            "  vivify_main();\n"
            "  vec4 vivify_world = hlslcc_mtx4x4unity_ObjectToWorld[0] * in_POSITION0.x +\n"
            "      hlslcc_mtx4x4unity_ObjectToWorld[1] * in_POSITION0.y +\n"
            "      hlslcc_mtx4x4unity_ObjectToWorld[2] * in_POSITION0.z + hlslcc_mtx4x4unity_ObjectToWorld[3];\n" +
                projection + "}\n");
  return true;
}

// Turns a variant's m_ParsedForm parameters into the reflection its DXBC lost
// when Unity stripped RDEF out of it.
Vivify::Dxbc::ExternalReflection ReflectionFrom(SerializedFileParse::ProgramParameters const& parameters, bool explicitEye = false) {
  Vivify::Dxbc::ExternalReflection reflection;
  auto variableType = [](int32_t unityType) -> uint32_t {
    switch (unityType) {
      case 1: case 4: return 2;   // int, short
      case 2: return 1;           // bool
      case 5: return 19;          // uint
      default: return 3;          // float, half
    }
  };
  for (auto const& buffer : parameters.constantBuffers) {
    Vivify::Dxbc::ConstantBufferInfo info;
    info.name = buffer.name;
    info.size = static_cast<uint32_t>(std::max(buffer.size, 0));
    bool bound = false;
    for (auto const& binding : parameters.constantBufferBindings) {
      if (binding.name == buffer.name || (binding.name.empty() && binding.nameIndex == buffer.nameIndex)) {
        info.bindPoint = static_cast<uint32_t>(binding.index);
        bound = true;
        break;
      }
    }
    if (!bound || buffer.name.empty()) continue;
    info.uniformBlock = buffer.hasStructParams;
    // The per-eye camera matrices. Under the Quest's multiview rendering
    // Unity delivers them in a uniform block of this name -- that is how its
    // own multiview shaders read them -- and nothing keeps loose uniforms of
    // the same names current. Read as loose uniforms (as in every conversion
    // before this), they held some other camera's or an earlier frame's
    // matrices, and everything a translated shader drew landed in a
    // plausible but wrong place: Burning Sands' scenery and custom notes,
    // chords and chains included. The block is declared over Unity's full
    // layout (the same in 2019 and 2021): eight float4x4[2] then two
    // float4[2], 1088 bytes. Explicit-eye cameras cannot rely on XR updating
    // this block; retain the reflected named variables so Material setters
    // can supply both eye matrices/positions without touching engine globals.
    if (buffer.name == "UnityStereoGlobals") {
      info.uniformBlock = !explicitEye;
      info.size = std::max<uint32_t>(info.size, 1088u);
    }
    // A shader's own named cbuffer too big for loose uniforms becomes a
    // uniform block, pinned to the binding its parameters give it -- the way
    // Unity's own GLES output declares one (layout(binding = N), with a
    // matching binding entry). GLES gives every loose array element a whole
    // vec4 slot and Adreno has a few hundred, so AudioLink's LeftSampleBuffer/
    // RightSampleBuffer (eight float[1023] arrays) cannot be loose.
    //
    // Small ones stay loose. 0.14.0 made every named cbuffer a block, without
    // a binding, so every block in a program sat on binding 0 and read the
    // same buffer: a non-instanced note shader's colour lives in a small
    // cbuffer (UNITY_INSTANCING_BUFFER_START(Props) is CBUFFER_START(Props)
    // without instancing), and converted maps' custom notes came out grey.
    if (buffer.name != "$Globals" && buffer.name.rfind("Unity", 0) != 0 && buffer.size > 2048) {
      info.uniformBlock = true;
      info.explicitBinding = true;
    }
    // Only the layout Unity's instancing macros produce: an array of
    // whole-register structs, compiled at the placeholder length, ending the
    // buffer.
    if (buffer.hasStructParams && buffer.structSize > 0 && buffer.structSize % 16 == 0 &&
        buffer.structOffset >= 0 && buffer.structOffset % 16 == 0 && buffer.structArraySize > 0 &&
        buffer.structOffset + buffer.structSize * buffer.structArraySize >= buffer.size) {
      info.instancedArrayOffset = static_cast<uint32_t>(buffer.structOffset);
      info.instancedElementSize = static_cast<uint32_t>(buffer.structSize);
    }
    for (auto const& vector : buffer.vectors) {
      if (vector.name.empty()) continue;
      Vivify::Dxbc::ConstantBufferVariable variable;
      variable.name = vector.name;
      variable.startOffset = static_cast<uint32_t>(vector.index);
      variable.rows = 1;
      variable.columns = static_cast<uint32_t>(std::clamp(vector.dim, 1, 4));
      variable.elements = static_cast<uint32_t>(std::max(vector.arraySize, 0));
      variable.variableClass = (variable.elements == 0 && variable.columns == 1) ? 0u : 1u;
      variable.variableType = variableType(vector.type);
      variable.size = variable.elements > 0 ? variable.elements * 16u : variable.columns * 4u;
      info.variables.push_back(std::move(variable));
    }
    for (auto const& matrix : buffer.matrices) {
      if (matrix.name.empty()) continue;
      Vivify::Dxbc::ConstantBufferVariable variable;
      variable.name = matrix.name;
      variable.startOffset = static_cast<uint32_t>(matrix.index);
      variable.rows = static_cast<uint32_t>(std::clamp(matrix.dim, 1, 4));
      variable.columns = 4;
      variable.elements = static_cast<uint32_t>(std::max(matrix.arraySize, 0));
      variable.variableClass = 3;  // column-major matrix, as HLSL packs a cbuffer
      variable.variableType = 3;
      variable.size = 64u * std::max(variable.elements, 1u);
      info.variables.push_back(std::move(variable));
    }
    reflection.constantBuffers.push_back(std::move(info));
  }
  auto addResources = [&reflection](std::vector<SerializedFileParse::ProgramParameter> const& list, uint32_t type) {
    for (auto const& parameter : list) {
      if (parameter.name.empty() || parameter.index < 0) continue;
      Vivify::Dxbc::ResourceBinding binding;
      binding.name = parameter.name;
      binding.type = type;
      binding.bindPoint = static_cast<uint32_t>(parameter.index);
      reflection.resources.push_back(std::move(binding));
    }
  };
  addResources(parameters.textures, 2);
  addResources(parameters.buffers, 5);
  addResources(parameters.uavs, 6);
  return reflection;
}

struct LinkedShader {
  bool converted = false;
  std::string reason;
  std::vector<uint8_t> body;
  int variantsLinked = 0;
  int variantsRefused = 0;
  int stereoRemapped = 0;
  int stereoSplit = 0;
  int geometryDropped = 0;  // variants linked without their geometry stage
  int geometryLowered = 0;  // of those, the ones whose geometry work moved into the vertex stage
  int geometryGated = 0;    // of those, flattened ones that keep the stage's camera check
  int geometryOrthographic = 0;  // variants linked single-view: their geometry stage draws only in orthographic cameras
  int geometryLoweredV4 = 0;     // of the lowered ones, those the V4 lowering did
  int geometryKept = 0;          // V4: variants that kept a translated stage the lowering refused
  std::vector<Vivify::GeometryRouting::Decision> geometryRoutes;  // one per variant with a geometry stage
  int variantsSkipped = 0;  // program refs a Quest never selects, left alone
  int programsTranslated = 0;
  bool tessellationUntranslated = false;
  bool tessellationTranslated = false;
  std::set<std::string> variantReasons;  // why individual variants stayed on DirectX
};

namespace GR = Vivify::GeometryRouting;

// "s<subShader>.p<pass>.k<keyword indices>": names a variant in the route
// diagnostics.
std::string VariantName(SerializedFileParse::ParsedProgramRef const& ref) {
  std::string name = "s" + std::to_string(ref.subShader) + ".p" + std::to_string(ref.pass) + ".k";
  for (size_t i = 0; i < ref.keywordIndices.size(); ++i)
    name += (i ? "-" : "") + std::to_string(ref.keywordIndices[i]);
  return name;
}

// A tessellation shader whose hull/domain stages remain untranslated can carry
// a control-point passthrough vertex shader that writes object-space position
// directly to gl_Position without any MVP transform. When rasterized directly
// (e.g., on Quest without tessellation or multiview geometry), that floods clip
// space with untransformed geometry (Bytesized/Grass in Lifelike). Clip that
// output outside NDC instead of perturbing transformed shaders.
void ClipUntransformedTessellationVertex(std::string& vs) {
  if (vs.find("hlslcc_mtx4x4unity_ObjectToWorld") != std::string::npos ||
      vs.find("hlslcc_mtx4x4unity_MatrixVP") != std::string::npos ||
      vs.find("UnityStereoGlobals") != std::string::npos ||
      vs.find("glstate_matrix_mvp") != std::string::npos ||
      vs.find("unity_MatrixVP") != std::string::npos ||
      vs.find("unity_ObjectToWorld") != std::string::npos) {
    return;
  }
  static constexpr std::string_view kPatterns[] = {
      "gl_Position.xyzw = in_POSITION0.xyzw;",
      "gl_Position = in_POSITION0;",
  };
  for (std::string_view pattern : kPatterns) {
    size_t const at = vs.find(pattern);
    if (at != std::string::npos) {
      vs.replace(at, pattern.size(),
                 "gl_Position = vec4(0.0, 0.0, -2.0, 1.0); // vivify:clipped-untransformed-tessellation");
      return;
    }
  }
}

namespace {
constexpr char kTagCommonStrings[] =
    "AABB\0AnimationClip\0AnimationCurve\0AnimationState\0Array\0Base\0BitField\0bitset\0bool\0char\0"
    "ColorRGBA\0Component\0data\0deque\0double\0dynamic_array\0FastPropertyName\0first\0float\0Font\0"
    "GameObject\0Generic Mono\0GradientNEW\0GUID\0GUIStyle\0int\0list\0long long\0map\0Matrix4x4f\0"
    "MdFour\0MonoBehaviour\0MonoScript\0m_ByteSize\0m_Curve\0m_EditorClassIdentifier\0m_EditorHideFlags\0"
    "m_Enabled\0m_ExtensionPtr\0m_GameObject\0m_Index\0m_IsArray\0m_IsStatic\0m_MetaFlag\0m_Name\0"
    "m_ObjectHideFlags\0m_PrefabInternal\0m_PrefabParentObject\0m_Script\0m_StaticEditorFlags\0m_Type\0"
    "m_Version\0Object\0pair\0PPtr<Component>\0PPtr<GameObject>\0PPtr<Material>\0PPtr<MonoBehaviour>\0"
    "PPtr<MonoScript>\0PPtr<Object>\0PPtr<Prefab>\0PPtr<Sprite>\0PPtr<TextAsset>\0PPtr<Transform>\0"
    "Prefab\0Quaternionf\0Rectf\0RectInt\0RectOffset\0second\0set\0short\0size\0SInt16\0SInt32\0SInt64\0"
    "SInt8\0staticvector\0string\0TextAsset\0TextMesh\0Texture\0Texture2D\0Transform\0TypelessData\0"
    "UInt16\0UInt32\0UInt64\0UInt8\0unsigned int\0unsigned long long\0unsigned short\0vector\0"
    "Vector2f\0Vector3f\0Vector4f\0m_ScriptingClassIdentifier\0Gradient\0Type*\0int2_storage\0"
    "int3_storage\0BoundsInt\0m_CorrespondingSourceObject\0m_PrefabInstance\0m_PrefabAsset\0"
    "FileSize\0Hash128\0RenderingLayerMask\0fixed_array\0EntityId\0LoadableObjectId\0LoadableSceneId\0";

struct TagTypeNode {
  uint8_t level = 0;
  uint8_t typeFlags = 0;
  uint32_t typeStrOffset = 0;
  uint32_t nameStrOffset = 0;
  int32_t byteSize = 0;
  uint32_t metaFlag = 0;
};

struct SerializedShaderTagLayout {
  bool valid = false;
  bool bigEndian = false;
  std::vector<TagTypeNode> nodes;
  std::vector<std::vector<size_t>> children;
  std::string stringBuf;

  std::string_view LookupString(uint32_t offset) const {
    if ((offset & 0x80000000u) != 0u) {
      size_t const idx = offset & 0x7fffffffu;
      constexpr size_t kSize = sizeof(kTagCommonStrings) - 1;
      if (idx >= kSize) return {};
      char const* base = kTagCommonStrings + idx;
      return std::string_view(base, std::strlen(base));
    }
    if (offset >= stringBuf.size()) return {};
    size_t const end = stringBuf.find('\0', offset);
    if (end == std::string::npos) return {};
    return std::string_view(stringBuf.data() + offset, end - offset);
  }
  std::string_view TypeName(size_t i) const { return LookupString(nodes[i].typeStrOffset); }
  std::string_view FieldName(size_t i) const { return LookupString(nodes[i].nameStrOffset); }
};

uint32_t TagReadU32(uint8_t const* data, size_t at, bool be) {
  if (be) {
    return (uint32_t(data[at]) << 24) | (uint32_t(data[at + 1]) << 16) |
           (uint32_t(data[at + 2]) << 8) | uint32_t(data[at + 3]);
  }
  return uint32_t(data[at]) | (uint32_t(data[at + 1]) << 8) |
         (uint32_t(data[at + 2]) << 16) | (uint32_t(data[at + 3]) << 24);
}

int32_t TagReadI32(uint8_t const* data, size_t at, bool be) {
  return static_cast<int32_t>(TagReadU32(data, at, be));
}

void TagWriteU32(std::vector<uint8_t>& out, uint32_t v, bool be) {
  if (be) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>(v & 0xff));
  } else {
    out.push_back(static_cast<uint8_t>(v & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
  }
}

SerializedShaderTagLayout ParseSerializedShaderTagLayout(uint8_t const* sfData, size_t sfSize) {
  SerializedShaderTagLayout layout;
  if (sfData == nullptr || sfSize < 20) return layout;
  uint32_t const sfVersion = TagReadU32(sfData, 8, true);
  bool const be = sfData[16] != 0;
  size_t p = sfVersion >= 22 ? 48 : 20;
  if (p >= sfSize) return layout;
  while (p < sfSize && sfData[p] != 0) ++p;
  if (p + 1 + 5 > sfSize) return layout;
  p += 1 + 4;  // NUL + targetPlatform
  bool const enableTypeTree = sfData[p++] != 0;
  if (!enableTypeTree || p + 4 > sfSize) return layout;
  int32_t const typeCount = TagReadI32(sfData, p, be);
  p += 4;
  if (typeCount <= 0 || typeCount > 100000) return layout;
  for (int32_t t = 0; t < typeCount; ++t) {
    if (p + 4 + 1 + 2 > sfSize) return layout;
    int32_t const classID = TagReadI32(sfData, p, be);
    p += 4 + 1 + 2;  // classID, isStrippedType, scriptTypeIndex
    if (classID == 114) {
      if (p + 16 > sfSize) return layout;
      p += 16;  // scriptID
    }
    if (p + 16 + 8 > sfSize) return layout;
    p += 16;  // oldTypeHash
    int32_t const nodeCount = TagReadI32(sfData, p, be);
    int32_t const stringBufSize = TagReadI32(sfData, p + 4, be);
    p += 8;
    if (nodeCount < 0 || nodeCount > 100000 || stringBufSize < 0 || stringBufSize > 16 * 1024 * 1024) return layout;
    size_t const nodeBytes = sfVersion >= 19 ? 32 : 24;
    size_t const totalNodesBytes = static_cast<size_t>(nodeCount) * nodeBytes;
    if (totalNodesBytes > sfSize - p) return layout;
    std::vector<TagTypeNode> nodes;
    if (classID == 48) nodes.reserve(static_cast<size_t>(nodeCount));
    for (int32_t i = 0; i < nodeCount; ++i) {
      if (classID == 48) {
        TagTypeNode n;
        n.level = sfData[p + 2];
        n.typeFlags = sfData[p + 3];
        n.typeStrOffset = TagReadU32(sfData, p + 4, be);
        n.nameStrOffset = TagReadU32(sfData, p + 8, be);
        n.byteSize = TagReadI32(sfData, p + 12, be);
        n.metaFlag = TagReadU32(sfData, p + 20, be);
        nodes.push_back(n);
      }
      p += nodeBytes;
    }
    if (static_cast<size_t>(stringBufSize) > sfSize - p) return layout;
    std::string stringBuf;
    if (classID == 48) stringBuf.assign(reinterpret_cast<char const*>(sfData + p), static_cast<size_t>(stringBufSize));
    p += static_cast<size_t>(stringBufSize);
    if (sfVersion >= 21) {
      if (p + 4 > sfSize) return layout;
      int32_t const depCount = TagReadI32(sfData, p, be);
      p += 4;
      if (depCount < 0 || static_cast<size_t>(depCount) > (sfSize - p) / 4) return layout;
      p += static_cast<size_t>(depCount) * 4;
    }
    if (classID == 48 && !nodes.empty()) {
      layout.valid = true;
      layout.bigEndian = be;
      layout.nodes = std::move(nodes);
      layout.stringBuf = std::move(stringBuf);
      layout.children.assign(layout.nodes.size(), {});
      std::vector<size_t> stack;
      for (size_t i = 0; i < layout.nodes.size(); ++i) {
        while (!stack.empty() && layout.nodes[stack.back()].level >= layout.nodes[i].level) stack.pop_back();
        if (!stack.empty()) layout.children[stack.back()].push_back(i);
        stack.push_back(i);
      }
      return layout;
    }
  }
  return layout;
}

std::string TagToLower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

// Rebuilds SerializedTagMap (map<string, string>) bytes sorted by key and
// splices VivifyPass1/VivifyPass2 LIGHTMODE tags onto extra passes that share
// the default missing/empty/SRPDefaultUnlit LightMode tag so URP draws both
// core and inverted-hull outline passes (e.g. nasafrasa/Unlit Outline Black/White).
void InjectMultiPassLightModeTags(SerializedShaderTagLayout const* layout,
                                  std::string const& shaderName,
                                  std::vector<uint8_t>& body) {
  if (layout == nullptr || !layout->valid || body.empty()) return;
  if (shaderName == "AreaLit/LightMeshClear") return;

  struct PassTagInfo {
    int32_t type = -1;
    std::string useName;
    std::string textureName;
    bool hasStateTags = false;
    size_t tagStart = 0;
    size_t tagEnd = 0;
    std::vector<std::pair<std::string, std::string>> tags;
  };

  bool const be = layout->bigEndian;
  size_t pos = 0;
  bool ok = true;
  std::vector<std::vector<PassTagInfo>> subShaders;

  auto align4 = [&]() { pos = (pos + 3u) & ~size_t(3u); };
  auto readStr = [&](std::string& out) -> bool {
    if (body.size() - pos < 4) return false;
    uint32_t const len = TagReadU32(body.data(), pos, be);
    pos += 4;
    if (len > 65536 || len > body.size() - pos) return false;
    out.assign(reinterpret_cast<char const*>(body.data() + pos), len);
    pos += len;
    align4();
    return pos <= body.size();
  };

  std::function<void(size_t, int, bool, bool, bool, bool)> walk =
      [&](size_t idx, int depth, bool inParsedForm, bool inSubShader, bool inPass, bool inPassState) {
        if (!ok || depth > 64 || idx >= layout->nodes.size()) { ok = false; return; }
        auto const& node = layout->nodes[idx];
        auto const& kids = layout->children[idx];
        std::string_view const tn = layout->TypeName(idx);
        std::string_view const fn = layout->FieldName(idx);

        if (tn == "SerializedTagMap") {
          size_t const start = pos;
          if (body.size() - pos < 4) { ok = false; return; }
          uint32_t const count = TagReadU32(body.data(), pos, be);
          pos += 4;
          if (count > 256) { ok = false; return; }
          std::vector<std::pair<std::string, std::string>> tags;
          tags.reserve(count);
          for (uint32_t k = 0; k < count; ++k) {
            std::string key, val;
            if (!readStr(key) || !readStr(val)) { ok = false; return; }
            tags.emplace_back(std::move(key), std::move(val));
          }
          size_t const end = pos;
          if (inPassState && fn == "m_Tags" && !subShaders.empty() && !subShaders.back().empty()) {
            auto& pinfo = subShaders.back().back();
            pinfo.hasStateTags = true;
            pinfo.tagStart = start;
            pinfo.tagEnd = end;
            pinfo.tags = std::move(tags);
          }
          if ((node.metaFlag & 0x4000u) != 0u) align4();
          if (pos > body.size()) ok = false;
          return;
        }
        if (tn == "string") {
          std::string s;
          if (!readStr(s)) { ok = false; return; }
          if (inPass && !inPassState && !subShaders.empty() && !subShaders.back().empty()) {
            if (fn == "m_UseName") subShaders.back().back().useName = std::move(s);
            else if (fn == "m_TextureName") subShaders.back().back().textureName = std::move(s);
          }
          if ((node.metaFlag & 0x4000u) != 0u) align4();
          if (pos > body.size()) ok = false;
          return;
        }
        if ((node.typeFlags & 1u) != 0u) {
          if (kids.size() < 2 || body.size() - pos < 4) { ok = false; return; }
          uint32_t const count = TagReadU32(body.data(), pos, be);
          pos += 4;
          size_t const dataNode = kids[1];
          auto const& dn = layout->nodes[dataNode];
          if (dn.byteSize > 0 && layout->children[dataNode].empty()) {
            uint64_t const bytes = uint64_t(count) * uint64_t(dn.byteSize);
            if (bytes > body.size() - pos) { ok = false; return; }
            pos += static_cast<size_t>(bytes);
          } else {
            if (count > body.size() - pos) { ok = false; return; }
            for (uint32_t i = 0; i < count && ok; ++i) {
              if (inParsedForm && inSubShader && !inPass && layout->TypeName(dataNode) == "SerializedSubShader") {
                subShaders.emplace_back();
                walk(dataNode, depth + 1, true, true, false, false);
              } else if (inSubShader && inPass && !inPassState && layout->TypeName(dataNode) == "SerializedPass") {
                if (!subShaders.empty()) subShaders.back().emplace_back();
                walk(dataNode, depth + 1, true, true, true, false);
              } else {
                walk(dataNode, depth + 1, inParsedForm, inSubShader, inPass, inPassState);
              }
            }
          }
        } else if (kids.empty()) {
          if (node.byteSize < 0 || static_cast<size_t>(node.byteSize) > body.size() - pos) { ok = false; return; }
          if (inPass && !inPassState && fn == "m_Type" && node.byteSize == 4 &&
              !subShaders.empty() && !subShaders.back().empty()) {
            subShaders.back().back().type = TagReadI32(body.data(), pos, be);
          }
          pos += static_cast<size_t>(node.byteSize);
        } else {
          bool const childParsed = inParsedForm || (depth == 1 && fn == "m_ParsedForm");
          bool const childSubs = childParsed && (inSubShader || fn == "m_SubShaders");
          bool const childPasses = childSubs && (inPass || fn == "m_Passes");
          bool const childState = childPasses && (inPassState || (inPass && fn == "m_State"));
          for (size_t c : kids) {
            if (!ok) break;
            walk(c, depth + 1, childParsed, childSubs, childPasses, childState);
          }
        }
        if ((node.metaFlag & 0x4000u) != 0u) align4();
        if (pos > body.size()) ok = false;
      };

  walk(0, 0, false, false, false, false);
  if (!ok || pos != body.size()) return;

  struct TagEdit {
    size_t start = 0;
    size_t end = 0;
    std::vector<uint8_t> bytes;
  };
  std::vector<TagEdit> edits;

  for (auto const& passes : subShaders) {
    std::vector<size_t> eligible;
    for (size_t i = 0; i < passes.size(); ++i) {
      auto const& pinfo = passes[i];
      if (!pinfo.hasStateTags || pinfo.type != 0 || !pinfo.useName.empty() || !pinfo.textureName.empty()) continue;
      bool allow = true;
      for (auto const& [k, v] : pinfo.tags) {
        if (TagToLower(k) != "lightmode") continue;
        std::string const lv = TagToLower(v);
        if (!lv.empty() && lv != "srpdefaultunlit") { allow = false; break; }
      }
      if (allow) eligible.push_back(i);
    }
    if (eligible.size() < 2) continue;
    size_t const maxExtra = std::min<size_t>(eligible.size() - 1, 2);
    for (size_t slot = 1; slot <= maxExtra; ++slot) {
      auto const& pinfo = passes[eligible[slot]];
      std::map<std::string, std::string> updated;
      for (auto const& [k, v] : pinfo.tags) {
        if (TagToLower(k) == "lightmode") continue;
        updated[k] = v;
      }
      updated["LIGHTMODE"] = (slot == 1) ? "VivifyPass1" : "VivifyPass2";
      std::vector<uint8_t> encoded;
      TagWriteU32(encoded, static_cast<uint32_t>(updated.size()), be);
      for (auto const& [k, v] : updated) {
        TagWriteU32(encoded, static_cast<uint32_t>(k.size()), be);
        encoded.insert(encoded.end(), k.begin(), k.end());
        while (encoded.size() % 4 != 0) encoded.push_back(0);
        TagWriteU32(encoded, static_cast<uint32_t>(v.size()), be);
        encoded.insert(encoded.end(), v.begin(), v.end());
        while (encoded.size() % 4 != 0) encoded.push_back(0);
      }
      edits.push_back({pinfo.tagStart, pinfo.tagEnd, std::move(encoded)});
    }
  }
  if (edits.empty()) return;
  std::sort(edits.begin(), edits.end(), [](TagEdit const& a, TagEdit const& b) { return a.start > b.start; });
  for (auto const& edit : edits) {
    if (edit.start > edit.end || edit.end > body.size()) return;
    body.erase(body.begin() + static_cast<std::ptrdiff_t>(edit.start),
               body.begin() + static_cast<std::ptrdiff_t>(edit.end));
    body.insert(body.begin() + static_cast<std::ptrdiff_t>(edit.start),
                edit.bytes.begin(), edit.bytes.end());
  }
}

using SubProgramKey = std::tuple<int32_t, int32_t, int32_t, bool, int32_t, int32_t>;

int32_t StageForTagProgramField(std::string_view name) {
  if (name == "progVertex") return SerializedFileParse::kProgramStageVertex;
  if (name == "progFragment") return SerializedFileParse::kProgramStageFragment;
  if (name == "progGeometry") return SerializedFileParse::kProgramStageGeometry;
  if (name == "progHull") return SerializedFileParse::kProgramStageHull;
  if (name == "progDomain") return SerializedFileParse::kProgramStageDomain;
  if (name == "progRayTracing") return SerializedFileParse::kProgramStageRayTracing;
  return -1;
}

// When a plain variant (e.g. VS[0]) is repointed to its stereo twin's blob
// (e.g. VS[1] with STEREO_INSTANCING_ON), copy the twin's serialized
// m_ConstantBuffers / m_ConstantBufferBindings (2019-2021.3.9) and
// m_ParameterBlobIndices entry (2021.3.10+) into m_ParsedForm so Unity binds
// UnityStereoGlobals (1088 B) instead of stale UnityPerFrame metadata.
void SyncRemappedSubProgramConstantBuffers(
    SerializedShaderTagLayout const* layout,
    std::vector<std::pair<SubProgramKey, SubProgramKey>> const& remappedPairs,
    std::vector<uint8_t>& body) {
  if (layout == nullptr || !layout->valid || remappedPairs.empty() || body.empty()) return;

  struct Span {
    bool valid = false;
    size_t start = 0;
    size_t end = 0;
  };
  struct SubProgramCbSpans {
    Span constantBuffers;
    Span constantBufferBindings;
  };
  struct ParamBlobEntry {
    size_t offset = 0;
    uint32_t value = 0;
  };
  struct WalkCtx {
    bool inParsedForm = false;
    int32_t subShader = -1;
    int32_t pass = -1;
    int32_t stage = -1;
    int container = 0;  // 0=none, 1=m_SubPrograms, 2=m_PlayerSubPrograms, 3=m_ParameterBlobIndices
    int32_t list = 0;
    int32_t index = -1;
    bool inParameters = false;
    bool inSubProgramMeta = false;
  };

  bool const be = layout->bigEndian;
  size_t pos = 0;
  bool ok = true;
  std::map<SubProgramKey, SubProgramCbSpans> cbSpans;
  std::map<SubProgramKey, ParamBlobEntry> paramBlobs;

  auto align4 = [&]() { pos = (pos + 3u) & ~size_t(3u); };
  auto readStr = [&]() -> bool {
    if (body.size() - pos < 4) return false;
    uint32_t const len = TagReadU32(body.data(), pos, be);
    pos += 4;
    if (len > 65536 || len > body.size() - pos) return false;
    pos += len;
    align4();
    return pos <= body.size();
  };

  std::function<void(size_t, int, WalkCtx const&)> walk =
      [&](size_t idx, int depth, WalkCtx const& ctx) {
        if (!ok || depth > 64 || idx >= layout->nodes.size()) { ok = false; return; }
        auto const& node = layout->nodes[idx];
        auto const& kids = layout->children[idx];
        std::string_view const tn = layout->TypeName(idx);
        std::string_view const fn = layout->FieldName(idx);

        bool const isCbList = (ctx.container == 1 || ctx.container == 2) && ctx.index >= 0 &&
                              !ctx.inSubProgramMeta &&
                              (fn == "m_ConstantBuffers" || fn == "m_ConstantBufferBindings");
        size_t const fieldStart = pos;

        if (tn == "SerializedTagMap") {
          if (body.size() - pos < 4) { ok = false; return; }
          uint32_t const count = TagReadU32(body.data(), pos, be);
          pos += 4;
          if (count > 256) { ok = false; return; }
          for (uint32_t k = 0; k < count; ++k) {
            if (!readStr() || !readStr()) { ok = false; return; }
          }
        } else if (tn == "string") {
          if (!readStr()) { ok = false; return; }
        } else if ((node.typeFlags & 1u) != 0u) {
          if (kids.size() < 2 || body.size() - pos < 4) { ok = false; return; }
          uint32_t const count = TagReadU32(body.data(), pos, be);
          pos += 4;
          size_t const dataNode = kids[1];
          auto const& dn = layout->nodes[dataNode];
          if (dn.byteSize > 0 && layout->children[dataNode].empty()) {
            uint64_t const bytes = uint64_t(count) * uint64_t(dn.byteSize);
            if (bytes > body.size() - pos) { ok = false; return; }
            if (ctx.container == 3 && ctx.subShader >= 0 && ctx.pass >= 0 && ctx.stage >= 0 &&
                dn.byteSize == 4 && ctx.list >= 0) {
              for (uint32_t i = 0; i < count; ++i) {
                size_t const entryOff = pos + static_cast<size_t>(i) * 4u;
                SubProgramKey const key{ctx.subShader, ctx.pass, ctx.stage, true, ctx.list,
                                        static_cast<int32_t>(i)};
                paramBlobs[key] = {entryOff, TagReadU32(body.data(), entryOff, be)};
              }
            }
            pos += static_cast<size_t>(bytes);
          } else {
            if (count > body.size() - pos) { ok = false; return; }
            for (uint32_t i = 0; i < count && ok; ++i) {
              WalkCtx elem = ctx;
              std::string_view const dtn = layout->TypeName(dataNode);
              if (ctx.inParsedForm && ctx.subShader == -2 && dtn == "SerializedSubShader") {
                elem.subShader = static_cast<int32_t>(i);
                elem.pass = -1;
                elem.stage = -1;
                elem.container = 0;
              } else if (ctx.subShader >= 0 && ctx.pass == -2 && dtn == "SerializedPass") {
                elem.pass = static_cast<int32_t>(i);
                elem.stage = -1;
                elem.container = 0;
              } else if (ctx.container == 1 && ctx.index == -2) {
                elem.list = 0;
                elem.index = static_cast<int32_t>(i);
                elem.inParameters = false;
                elem.inSubProgramMeta = false;
              } else if (ctx.container == 2) {
                if (ctx.list == -2) {
                  elem.list = static_cast<int32_t>(i);
                  elem.index = -2;
                } else if (ctx.index == -2) {
                  elem.index = static_cast<int32_t>(i);
                  elem.inParameters = false;
                  elem.inSubProgramMeta = false;
                }
              } else if (ctx.container == 3 && ctx.list == -2) {
                elem.list = static_cast<int32_t>(i);
              }
              walk(dataNode, depth + 1, elem);
            }
          }
        } else if (kids.empty()) {
          if (node.byteSize < 0 || static_cast<size_t>(node.byteSize) > body.size() - pos) { ok = false; return; }
          pos += static_cast<size_t>(node.byteSize);
        } else {
          WalkCtx child = ctx;
          if (depth == 1 && fn == "m_ParsedForm") {
            child.inParsedForm = true;
          } else if (ctx.inParsedForm && ctx.subShader < 0 && fn == "m_SubShaders") {
            child.subShader = -2;
          } else if (ctx.subShader >= 0 && ctx.pass < 0 && fn == "m_Passes") {
            child.pass = -2;
          } else if (ctx.pass >= 0 && ctx.stage < 0) {
            if (int32_t const st = StageForTagProgramField(fn); st >= 0) child.stage = st;
          } else if (ctx.stage >= 0 && ctx.container == 0) {
            if (fn == "m_SubPrograms") {
              child.container = 1;
              child.list = 0;
              child.index = -2;
            } else if (fn == "m_PlayerSubPrograms") {
              child.container = 2;
              child.list = -2;
              child.index = -1;
            } else if (fn == "m_ParameterBlobIndices") {
              child.container = 3;
              child.list = -2;
              child.index = -1;
            }
          } else if ((ctx.container == 1 || ctx.container == 2) && ctx.index >= 0) {
            if (fn == "m_Parameters") {
              child.inParameters = true;
            } else if (fn == "m_ConstantBuffers" || fn == "m_ConstantBufferBindings") {
              child.inSubProgramMeta = true;
            }
          }
          for (size_t c : kids) {
            if (!ok) break;
            walk(c, depth + 1, child);
          }
        }
        if ((node.metaFlag & 0x4000u) != 0u) align4();
        if (pos > body.size()) { ok = false; return; }
        if (isCbList && ctx.subShader >= 0 && ctx.pass >= 0 && ctx.stage >= 0) {
          SubProgramKey const key{ctx.subShader, ctx.pass, ctx.stage, ctx.container == 2, ctx.list, ctx.index};
          auto& entry = cbSpans[key];
          Span& span = (fn == "m_ConstantBuffers") ? entry.constantBuffers : entry.constantBufferBindings;
          span = {true, fieldStart, pos};
        }
      };

  WalkCtx root;
  walk(0, 0, root);
  if (!ok || pos != body.size()) return;

  struct Edit {
    size_t start = 0;
    size_t end = 0;
    std::vector<uint8_t> bytes;
  };
  std::vector<Edit> edits;
  std::set<SubProgramKey> seenPlain;

  for (auto const& [plainKey, twinKey] : remappedPairs) {
    if (!seenPlain.insert(plainKey).second) continue;
    auto plainCb = cbSpans.find(plainKey);
    auto twinCb = cbSpans.find(twinKey);
    if (plainCb != cbSpans.end() && twinCb != cbSpans.end()) {
      auto copySpan = [&](Span const& dst, Span const& src) {
        if (!dst.valid || !src.valid || dst.end > body.size() || src.end > body.size()) return;
        size_t const srcLen = src.end - src.start;
        size_t const dstLen = dst.end - dst.start;
        if (srcLen == dstLen &&
            std::memcmp(body.data() + dst.start, body.data() + src.start, srcLen) == 0) {
          return;
        }
        edits.push_back({dst.start, dst.end,
                         std::vector<uint8_t>(body.begin() + static_cast<std::ptrdiff_t>(src.start),
                                              body.begin() + static_cast<std::ptrdiff_t>(src.end))});
      };
      copySpan(plainCb->second.constantBuffers, twinCb->second.constantBuffers);
      copySpan(plainCb->second.constantBufferBindings, twinCb->second.constantBufferBindings);
    }
    auto plainBlob = paramBlobs.find(plainKey);
    auto twinBlob = paramBlobs.find(twinKey);
    if (plainBlob != paramBlobs.end() && twinBlob != paramBlobs.end() &&
        plainBlob->second.value != twinBlob->second.value) {
      std::vector<uint8_t> encoded;
      TagWriteU32(encoded, twinBlob->second.value, be);
      edits.push_back({plainBlob->second.offset, plainBlob->second.offset + 4, std::move(encoded)});
    }
  }
  if (edits.empty()) return;
  std::sort(edits.begin(), edits.end(), [](Edit const& a, Edit const& b) {
    if (a.start != b.start) return a.start > b.start;
    return a.end > b.end;
  });
  for (size_t i = 1; i < edits.size(); ++i) {
    if (edits[i].end > edits[i - 1].start) return;
  }
  for (auto const& edit : edits) {
    if (edit.start > edit.end || edit.end > body.size()) return;
    body.erase(body.begin() + static_cast<std::ptrdiff_t>(edit.start),
               body.begin() + static_cast<std::ptrdiff_t>(edit.end));
    body.insert(body.begin() + static_cast<std::ptrdiff_t>(edit.start),
                edit.bytes.begin(), edit.bytes.end());
  }
}
}  // namespace

LinkedShader ConvertThroughParsedForm(uint8_t const* nodeData, size_t nodeSize,
                                      SerializedFileParse::ShaderObject const& shader,
                                      ShaderConversionOptions const& conversionOptions,
                                      std::set<std::string> const& bundleShaderNames = {},
                                      SerializedShaderTagLayout const* tagLayout = nullptr) {
  using SerializedFileParse::ParsedProgramRef;
  bool const v4 = conversionOptions.geometryPatchVersion >= 4;
  int const patchVersion = v4 ? 4 : 3;
  LinkedShader out;

  auto decoded = SerializedFileParse::DecodeShaderPrograms(nodeData, nodeSize, shader);
  if (!decoded.ok) {
    out.reason = decoded.message.empty() ? "its program store could not be read" : decoded.message;
    return out;
  }

  // Only a Direct3D 11 store is converted, and only its one group.
  int32_t group = -1;
  for (size_t i = 0; i < shader.platforms.size(); i++) {
    if (shader.platforms[i] == SerializedFileParse::kShaderPlatformD3D11) group = static_cast<int32_t>(i);
  }
  if (group < 0) {
    out.reason = "it has no Direct3D 11 programs";
    return out;
  }

  std::map<uint32_t, size_t> entryAt;  // blob index -> position in decoded.programs
  int32_t entryCount = 0;
  for (size_t i = 0; i < decoded.programs.size(); i++) {
    if (decoded.programs[i].groupIndex != group) continue;
    entryAt[static_cast<uint32_t>(decoded.programs[i].blobIndex)] = i;
    entryCount++;
  }

  // Working copies: blob indices may be repointed below.
  std::vector<ParsedProgramRef> refs;
  for (auto const& ref : shader.programRefs) {
    if (!IsDirectXProgramType(ref.gpuProgramType)) continue;
    if (ref.stage == SerializedFileParse::kProgramStageRayTracing) continue;
    refs.push_back(ref);
  }
  if (refs.empty()) {
    out.reason = "m_ParsedForm lists no Direct3D 11 programs";
    return out;
  }

  // 2021.3.10+ keeps each variant's parameters in a store entry of its own.
  for (auto& ref : refs) {
    if (!ref.hasParameterBlob) continue;
    auto at = entryAt.find(ref.parameterBlobIndex);
    if (at == entryAt.end()) continue;
    auto const& entry = decoded.programs[at->second];
    SerializedFileParse::ProgramParameters fromBlob;
    if (!entry.raw || !SerializedFileParse::ParseParameterBlob(shader.parameterSchema, entry.rawBytes.data(),
                                                              entry.rawBytes.size(), fromBlob)) {
      continue;
    }
    // Names first: a blob in Unity's inline layout carries only names, so the
    // stage's common parameters are matched against it by name.
    if (auto names = shader.passNames.find({ref.subShader, ref.pass}); names != shader.passNames.end()) {
      ref.parameters.ResolveNames(names->second);
      fromBlob.ResolveNames(names->second);
    }
    fromBlob.Merge(ref.parameters);  // plus the stage's common parameters
    ref.parameters = std::move(fromBlob);
  }

  // Passes that read a GrabPass texture, by (subshader, pass): their programs
  // get the screen-copy y convention of OpenGL (GlslOptions::flipScreenCopyY).
  std::set<std::pair<int32_t, int32_t>> grabPasses;
  for (auto const& ref : refs) {
    for (auto const& texture : ref.parameters.textures) {
      if (texture.name == "_GrabTexture" ||
          std::find(shader.grabTextures.begin(), shader.grabTextures.end(), texture.name) != shader.grabTextures.end())
        grabPasses.emplace(ref.subShader, ref.pass);
    }
  }

  // Unity before 2021.2 has no keyword table in m_ParsedForm; each program
  // carries its keywords by name instead. They are numbered here so variants
  // can be matched the same way either way.
  std::vector<std::string> keywordNames = shader.keywordNames;
  if (keywordNames.empty()) {
    std::map<std::string, uint16_t> ids;
    for (auto& ref : refs) {
      auto at = entryAt.find(ref.blobIndex);
      if (at == entryAt.end()) continue;
      auto const& program = decoded.programs[at->second];
      ref.keywordIndices.clear();
      for (auto const* list : {&program.keywords, &program.localKeywords}) {
        for (auto const& keyword : *list) {
          auto [it, added] = ids.emplace(keyword, static_cast<uint16_t>(keywordNames.size()));
          if (added) keywordNames.push_back(keyword);
          ref.keywordIndices.push_back(it->second);
        }
      }
    }
  }

  std::vector<SerializedFileParse::BytePatch> patches;
  auto patchU32 = [&patches](size_t at, uint32_t value) {
    patches.push_back({at, {static_cast<uint8_t>(value & 0xff), static_cast<uint8_t>((value >> 8) & 0xff),
                            static_cast<uint8_t>((value >> 16) & 0xff), static_cast<uint8_t>((value >> 24) & 0xff)}});
  };

  // Point each plain variant at its single-pass instanced twin. PC Vivify
  // bundles are built for SPI, so a stereo-aware shader carries both: the
  // plain one reads unity_MatrixVP -- one camera -- and the SPI one indexes
  // unity_StereoMatrixVP by an eye taken from the instance ID. On the Quest the
  // STEREO_INSTANCING_ON keyword is never enabled, so Unity picks the plain
  // variant; handing it the SPI code, translated for multiview, is what gives
  // each eye its own projection.
  //
  // Bundles built for Unity 2019 (PC Beat Saber before 1.29.4) use double-wide
  // single-pass stereo instead, keyword UNITY_SINGLE_PASS_STEREO, whose eye
  // comes from unity_StereoEyeIndex; the translator feeds that from the view.
  // Which refs get multiview code. Keyed by the ref's position in `refs`.
  std::vector<bool> multiviewRef(refs.size(), true);
  // Which refs hold single-pass instanced code: a STEREO_INSTANCING_ON variant,
  // or a plain variant pointed at one. Their vertex stage takes the eye from
  // the instance ID even when a geometry stage, not the vertex stage, writes
  // the layer, and the translator has to be told (stereoInstancedProgram).
  // 0.15.1 added that to the translator and never set it here, so its fix for
  // one-eye geometry shaders did not reach a converted bundle until 0.15.4.
  std::vector<bool> spiRef(refs.size(), false);
  for (size_t r = 0; r < refs.size(); r++) {
    for (uint16_t k : refs[r].keywordIndices) {
      if (k < keywordNames.size() && keywordNames[k] == "STEREO_INSTANCING_ON") spiRef[r] = true;
    }
  }

  // The separate-variants path needs to rename the stereo keyword. In a 2021
  // bundle that is one entry of m_KeywordNames, rewritten in place, which only
  // fits for STEREO_INSTANCING_ON: 20 characters against STEREO_MULTIVIEW_ON's
  // 19, the same 24 bytes once aligned.
  //
  // A 2019 bundle is never split. Its variants are chosen through each pass's
  // m_NameIndices, not the keyword strings in the program entries, so renaming
  // the keyword in the entries left the stereo variants unreachable: the eye
  // cameras drew the single-view plain programs, which draw nothing into a
  // multiview target, and notes and most visuals went invisible (0.14.0-0.14.4).
  //
  // 0.14.8 renames it where a 2019 bundle does keep it: each pass's
  // m_NameIndices key, aligned the same way, so the same in-place rewrite
  // fits. Without it single-screen cameras (replay and recording renderers,
  // spectator cameras) drew nothing of a converted 2019 map, since its plain
  // variants held multiview programs.
  bool const namesInEntries = shader.keywordNames.empty();
  int32_t splitKeyword = -1;
  if (conversionOptions.separateStereoVariants && !conversionOptions.singleViewOnly && !namesInEntries) {
    for (size_t i = 0; i < keywordNames.size() && splitKeyword < 0; i++) {
      if (keywordNames[i] == "STEREO_INSTANCING_ON" && i < shader.keywordNameFileOffsets.size() &&
          shader.keywordNameFileOffsets[i] != 0) {
        splitKeyword = static_cast<int32_t>(i);
      }
    }
  }
  if (conversionOptions.separateStereoVariants && !conversionOptions.singleViewOnly &&
      conversionOptions.splitUnity2019 && namesInEntries &&
      !shader.stereoNameIndexFileOffsets.empty()) {
    for (size_t i = 0; i < keywordNames.size() && splitKeyword < 0; i++) {
      if (keywordNames[i] == "STEREO_INSTANCING_ON") splitKeyword = static_cast<int32_t>(i);
    }
  }
  auto hasKeyword = [](ParsedProgramRef const& ref, int32_t keyword) {
    return std::find(ref.keywordIndices.begin(), ref.keywordIndices.end(), keyword) != ref.keywordIndices.end();
  };
  auto twinOf = [&](ParsedProgramRef const& plain, int32_t keyword) -> ParsedProgramRef const* {
    for (auto const& spi : refs) {
      if (spi.subShader != plain.subShader || spi.pass != plain.pass || spi.stage != plain.stage ||
          spi.player != plain.player || spi.list != plain.list || spi.hardwareTier != plain.hardwareTier) {
        continue;
      }
      if (!hasKeyword(spi, keyword)) continue;
      std::vector<uint16_t> without;
      for (uint16_t k : spi.keywordIndices) {
        if (static_cast<int32_t>(k) != keyword) without.push_back(k);
      }
      std::vector<uint16_t> mine = plain.keywordIndices;
      std::sort(without.begin(), without.end());
      std::sort(mine.begin(), mine.end());
      if (without == mine) return &spi;
    }
    return nullptr;
  };

  // Record every (plain, twin) pair whose blobIndex is repointed so their
  // serialized m_ConstantBuffers / m_ConstantBufferBindings / parameter blob
  // index stay in sync with the translated twin program.
  std::vector<std::pair<SubProgramKey, SubProgramKey>> remappedSubProgramPairs;
  auto keyOfRef = [](ParsedProgramRef const& r) -> SubProgramKey {
    return {r.subShader, r.pass, r.stage, r.player, r.list, r.index};
  };

  if (conversionOptions.singleViewOnly) {
    // Replay render mode: every program single-view, each variant its own
    // code, no keyword renamed. Only single-screen cameras can draw these.
    std::fill(multiviewRef.begin(), multiviewRef.end(), false);
    if (conversionOptions.singleViewStereoEye >= 0) {
      // Unlike a spectator camera, an eye-specific camera must retain stereo
      // logic. The mono variant may have eye zero folded into its bytecode.
      // Use its stereo twin where available, then bake the requested eye.
      for (char const* name : {"STEREO_INSTANCING_ON", "UNITY_SINGLE_PASS_STEREO"}) {
        auto keyword = std::find(keywordNames.begin(), keywordNames.end(), name);
        if (keyword == keywordNames.end()) continue;
        auto const index = static_cast<int32_t>(keyword - keywordNames.begin());
        for (size_t r = 0; r < refs.size(); ++r) {
          auto& plain = refs[r];
          if (plain.stereoRemapped || hasKeyword(plain, index)) continue;
          auto const* twin = twinOf(plain, index);
          if (twin == nullptr) continue;
          if (plain.blobIndex != twin->blobIndex) {
            plain.blobIndex = twin->blobIndex;
            plain.parameters = twin->parameters;
            patchU32(plain.blobIndexFileOffset, plain.blobIndex);
            remappedSubProgramPairs.emplace_back(keyOfRef(plain), keyOfRef(*twin));
            out.stereoRemapped++;
          }
          plain.stereoRemapped = true;
          spiRef[r] = std::string_view(name) == "STEREO_INSTANCING_ON";
        }
      }
    }
  } else if (splitKeyword >= 0) {
    // Plain variants that have a stereo twin get single-view code of their
    // own program; the twins keep theirs, translated for multiview, under
    // STEREO_MULTIVIEW_ON. A plain variant without a twin still gets multiview
    // code, as before: it is the only program the eye cameras can use.
    for (size_t r = 0; r < refs.size(); r++) {
      if (hasKeyword(refs[r], splitKeyword)) {
        out.stereoSplit++;
      } else if (twinOf(refs[r], splitKeyword) != nullptr) {
        multiviewRef[r] = false;
      }
    }
    std::vector<uint8_t> name = {19, 0, 0, 0};
    for (char c : std::string_view("STEREO_MULTIVIEW_ON")) name.push_back(static_cast<uint8_t>(c));
    name.push_back(0);  // alignment, where STEREO_INSTANCING_ON's last character was
    if (namesInEntries) {
      for (size_t at : shader.stereoNameIndexFileOffsets) patches.push_back({at, name});
    } else {
      patches.push_back({shader.keywordNameFileOffsets[static_cast<size_t>(splitKeyword)], name});
    }
  } else {
    for (char const* stereoKeyword : {"STEREO_INSTANCING_ON", "UNITY_SINGLE_PASS_STEREO"}) {
    int32_t spiKeyword = -1;
    for (size_t i = 0; i < keywordNames.size(); i++) {
      if (keywordNames[i] == stereoKeyword) spiKeyword = static_cast<int32_t>(i);
    }
    if (spiKeyword >= 0) {
      for (auto& plain : refs) {
        if (plain.stereoRemapped) continue;
        if (std::find(plain.keywordIndices.begin(), plain.keywordIndices.end(), spiKeyword) !=
            plain.keywordIndices.end()) {
          continue;
        }
        for (auto const& spi : refs) {
          if (spi.subShader != plain.subShader || spi.pass != plain.pass || spi.stage != plain.stage ||
              spi.player != plain.player || spi.list != plain.list || spi.hardwareTier != plain.hardwareTier) {
            continue;
          }
          if (std::find(spi.keywordIndices.begin(), spi.keywordIndices.end(), spiKeyword) ==
              spi.keywordIndices.end()) {
            continue;
          }
          std::vector<uint16_t> without;
          for (uint16_t k : spi.keywordIndices) {
            if (static_cast<int32_t>(k) != spiKeyword) without.push_back(k);
          }
          std::vector<uint16_t> mine = plain.keywordIndices;
          std::sort(without.begin(), without.end());
          std::sort(mine.begin(), mine.end());
          if (without != mine) continue;
          if (plain.blobIndex != spi.blobIndex) {
            plain.blobIndex = spi.blobIndex;
            // The twin's code reads the twin's parameters.
            plain.parameters = spi.parameters;
            patchU32(plain.blobIndexFileOffset, spi.blobIndex);
            remappedSubProgramPairs.emplace_back(keyOfRef(plain), keyOfRef(spi));
            out.stereoRemapped++;
          }
          plain.stereoRemapped = true;
          if (std::string_view(stereoKeyword) == "STEREO_INSTANCING_ON") {
            spiRef[static_cast<size_t>(&plain - refs.data())] = true;
          }
          break;
        }
      }
    }
    }
  }

  // Translate each program the variants use, once.
  auto indexOf = [&](ParsedProgramRef const& ref) { return static_cast<size_t>(&ref - refs.data()); };
  // Keyed by entry and mode: one entry can be translated both ways when a
  // plain and a stereo variant share it.
  std::map<std::tuple<uint32_t, bool, bool, bool, bool>, Vivify::Dxbc::GlslResult> translated;
  // Grab textures of an isolated donor get names of their own (0.15.35). A
  // named GrabPass copies the screen once per frame for the first object
  // that uses the name, whatever camera draws it. The separate-eye cameras
  // draw before the main camera, so the left eye's copy was the only one: the
  // right eye refracted the left eye's picture, and the main camera's
  // two-eye copy came from the previous frame. Aether's glass rocks went
  // flat and lagged, and its shockwave became a tilted square. With a name
  // per donor, every eye (and the mono camera) grabs its own picture.
  std::string const grabSuffix =
      !(conversionOptions.namespaceEyeShaders || conversionOptions.namespaceSingleViewShaders) ? std::string() :
      conversionOptions.nativePerspectiveDonor ? std::string("__VivifyNative") :
      conversionOptions.namespaceSingleViewShaders ? std::string("__VivifyMono") :
      std::string(conversionOptions.singleViewBlit ? "__VivifyBlitEye" : "__VivifyEye") +
          std::to_string(conversionOptions.singleViewStereoEye);
  auto renameGrabTextures = [&](Vivify::Dxbc::GlslResult& result) {
    if (grabSuffix.empty() || !result.ok) return;
    auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    for (auto const& grab : shader.grabTextures) {
      if (grab.empty()) continue;
      std::string const renamed = grab + grabSuffix;
      for (size_t at = result.source.find(grab); at != std::string::npos; at = result.source.find(grab, at)) {
        bool const startOk = at == 0 || !word(result.source[at - 1]);
        bool const endOk = at + grab.size() >= result.source.size() || !word(result.source[at + grab.size()]);
        if (startOk && endOk) { result.source.replace(at, grab.size(), renamed); at += renamed.size(); }
        else at += grab.size();
      }
      for (auto* list : {&result.samplers, &result.uniforms})
        for (auto& name : *list) if (name == grab) name = renamed;
    }
  };
  auto translate = [&](ParsedProgramRef const& ref, bool forceMultiview = false,
                       bool forceSingleView = false) -> Vivify::Dxbc::GlslResult const* {
    uint32_t const blob = ref.blobIndex;
    bool const multiview = !forceSingleView && (forceMultiview || multiviewRef[indexOf(ref)]);
    Vivify::Dxbc::GlslOptions options;
    options.multiview = multiview;
    options.singleViewStereoEye = forceMultiview ? -1 : conversionOptions.singleViewStereoEye;
    if (options.singleViewStereoEye >= 0) {
      options.singleViewTextures = {"_CameraDepthTexture", "_CameraDepthNormalsTexture",
                                   "_CameraMotionVectorsTexture", "_CameraOpaqueTexture", "_GrabTexture"};
      options.singleViewTextures.insert(options.singleViewTextures.end(), shader.grabTextures.begin(), shader.grabTextures.end());
      if (conversionOptions.singleViewBlit) options.singleViewTextures.push_back("_MainTex");
    }
    if (multiview) {
      // Under two-eye rendering a screen grab is a two-layer array; a grab the
      // PC shader declared 2D is read at the drawing eye's layer (0.15.36).
      options.viewLayerTextures = {"_GrabTexture"};
      options.viewLayerTextures.insert(options.viewLayerTextures.end(), shader.grabTextures.begin(), shader.grabTextures.end());
    }
    bool const spi = (multiview || options.singleViewStereoEye >= 0) && spiRef[indexOf(ref)];
    options.stereoInstancedProgram = spi;
    options.geometryRightEyeCopy = conversionOptions.geometryRightEyeCopy;
    options.flipScreenCopyY = grabPasses.contains({ref.subShader, ref.pass});
    options.invertReversedZDepthOutput = (shader.name == "AreaLit/LightMeshClear");
    auto cached = translated.find({blob, multiview, spi, options.flipScreenCopyY, options.invertReversedZDepthOutput});
    if (cached == translated.end()) {
      Vivify::Dxbc::GlslResult result;
      auto at = entryAt.find(blob);
      if (at == entryAt.end()) {
        result.error = "entry " + std::to_string(blob) + " is not in the store";
      } else {
        auto const& program = decoded.programs[at->second];
        if (program.raw || !IsTranslatableDirectXProgram(program.programType)) {
          result.error = "entry " + std::to_string(blob) + " is not DirectX bytecode";
        } else {
          auto const reflection = ReflectionFrom(ref.parameters, options.singleViewStereoEye >= 0);
          Vivify::Dxbc::GlslOptions withReflection = options;
          withReflection.reflection = &reflection;
          result = Vivify::Dxbc::TranslateDxbcToGlsl(program.code.empty() ? nullptr : program.code.data(),
                                                     program.code.size(), withReflection);
          if (result.ok) {
            out.programsTranslated++;
            AreaLitReconstruction::Repair(shader.name, result.source);
            AreaLitNativePrecision::Apply(shader.name, result.source);
            AreaLitArithmetic::Apply(shader.name, result.source);
            ApplyAreaLitLightMeshBounds(shader.name, result.source);
            bool const hasWaterGrab =
                std::find(shader.grabTextures.begin(), shader.grabTextures.end(), "_GrabTextureWater") !=
                shader.grabTextures.end();
            ClearWaterDepth::Repair(shader.name, hasWaterGrab, result.source);
            renameGrabTextures(result);
          } else {
            out.variantReasons.insert(result.error);
          }
        }
      }
      cached = translated.emplace(std::make_tuple(blob, multiview, spi, options.flipScreenCopyY, options.invertReversedZDepthOutput), std::move(result)).first;
    }
    return cached->second.ok ? &cached->second : nullptr;
  };

  // Variants a Quest never selects, skipped when asked: their entries stay
  // DirectX, so Unity drops them instead of loading and compiling them. In
  // 743Aether that is 573 of 774 program references:
  //   - GPU instancing (INSTANCING_ON and kin): the mod turns instancing off
  //     on every material of a converted bundle when it loads, so never on;
  //   - unsplit single-pass stereo (STEREO_INSTANCING_ON,
  //     UNITY_SINGLE_PASS_STEREO): never on in a Quest; the plain variant
  //     already carries its code. A split shader's renamed variants are kept.
  auto unusable = [&](ParsedProgramRef const& ref) {
    if (!conversionOptions.skipQuestUnusedVariants) return false;
    for (uint16_t k : ref.keywordIndices) {
      if (k >= keywordNames.size()) continue;
      std::string const& name = keywordNames[k];
      if (name == "INSTANCING_ON" || name == "DOTS_INSTANCING_ON" || name == "PROCEDURAL_INSTANCING_ON") return true;
      if (splitKeyword < 0 && (name == "STEREO_INSTANCING_ON" || name == "UNITY_SINGLE_PASS_STEREO")) return true;
    }
    return false;
  };

  std::map<VariantKey, std::vector<ParsedProgramRef const*>> byStage[5];
  bool tessellation = false;
  std::set<VariantKey> tessellatedPasses;
  for (auto const& ref : refs) {
    VariantKey const key{ref.subShader, ref.pass, ref.player, ref.list};
    if (unusable(ref)) {
      out.variantsSkipped++;
      continue;
    }
    if (ref.stage == SerializedFileParse::kProgramStageHull || ref.stage == SerializedFileParse::kProgramStageDomain) {
      tessellation = true;
      tessellatedPasses.insert(key);
      if (!conversionOptions.uniformTriangleTessellation) {
        out.tessellationUntranslated = true;
        out.variantReasons.insert("hull/domain tessellation stages remain DirectX; linked vertex/fragment/geometry programs are partial coverage");
        continue;
      }
    }
    if (ref.stage >= 0 && ref.stage <= 4) byStage[ref.stage][key].push_back(&ref);
  }

  // What each store entry has been assigned, so an entry shared by variants
  // that link to different programs is split rather than overwritten.
  std::map<uint32_t, std::string> assigned;
  std::vector<SerializedFileParse::ShaderSubProgram> added;
  auto place = [&](ParsedProgramRef const& ref, std::string const& linked, int version) {
    uint32_t blob = ref.blobIndex;
    std::string source = linked;
    if (conversionOptions.specializeImmutableMaterialFeatures)
      MaterialSpecialization::Specialize(source);
    auto existing = assigned.find(blob);
    if (existing != assigned.end() && existing->second != source) {
      // Another variant already wrote a different program here: give this one
      // its own entry, cloned from the original so it keeps its keywords.
      auto base = entryAt.find(ref.blobIndex);
      if (base == entryAt.end()) return false;
      SerializedFileParse::ShaderSubProgram copy = decoded.programs[base->second];
      copy.blobIndex = copy.programIndex = entryCount + static_cast<int32_t>(added.size());
      copy.segment = 0;
      blob = static_cast<uint32_t>(copy.blobIndex);
      added.push_back(std::move(copy));
      patchU32(ref.blobIndexFileOffset, blob);
    }
    assigned[blob] = source;
    int32_t const type = GlesProgramTypeForVersion(version);
    patches.push_back({ref.gpuProgramTypeFileOffset, {static_cast<uint8_t>(static_cast<int8_t>(type))}});
    return true;
  };

  std::set<VariantKey> keys;
  for (auto const& stage : byStage) {
    for (auto const& [key, _] : stage) keys.insert(key);
  }
  bool perspectiveEmpty = conversionOptions.nativePerspectiveDonor && !tessellation && !byStage[2].empty();
  if (perspectiveEmpty) {
    for (auto const& ref : refs) if (ref.stage < 0 || ref.stage > 2) perspectiveEmpty = false;
    for (auto const& program : decoded.programs) if (!program.raw && program.groupIndex == group &&
        program.programType != SerializedFileParse::kGpuProgramDX11VertexSM40 && program.programType != SerializedFileParse::kGpuProgramDX11VertexSM50 &&
        program.programType != SerializedFileParse::kGpuProgramDX11PixelSM40 && program.programType != SerializedFileParse::kGpuProgramDX11PixelSM50 &&
        program.programType != SerializedFileParse::kGpuProgramDX11GeometrySM40 && program.programType != SerializedFileParse::kGpuProgramDX11GeometrySM50) perspectiveEmpty = false;
  }
  if (perspectiveEmpty) for (auto const& key : keys) {
    auto const& vertices = byStage[0][key]; auto const& fragments = byStage[1][key]; auto const& geometries = byStage[2][key];
    if (vertices.empty()) { perspectiveEmpty = false; break; }
    if (geometries.empty()) continue; // ordinary passes retain their full native programs
    for (auto const* geometry : geometries) {
      auto const* translatedGeometry = translate(*geometry);
      if (!translatedGeometry || !GeometrySpecialization::EmptyForPerspective(translatedGeometry->source)) perspectiveEmpty = false;
    }
    for (auto const* vertex : vertices) {
      auto const* translatedVertex = translate(*vertex);
      if (!BestMatch(geometries, *vertex) || !translatedVertex || !GeometrySpecialization::SideEffectFreeVertex(translatedVertex->source)) perspectiveEmpty = false;
    }
    for (auto const* fragment : fragments) if (!BestMatch(geometries, *fragment)) perspectiveEmpty = false;
  }
  // V4: a mesh is expanded once for a shader, so its variants must agree on
  // the layout (0.17.0). Every pair is lowered first; when the layouts
  // differ, all are lowered again for one that holds them all, or, when none
  // does, none is lowered. Each pair is lowered once however many stages
  // link it.
  std::map<std::tuple<Vivify::Dxbc::GlslResult const*, Vivify::Dxbc::GlslResult const*, bool>,
           Vivify::GeometryLowering::V4Result> loweredV4;
  auto lowerV4 = [&](Vivify::Dxbc::GlslResult const* vs, Vivify::Dxbc::GlslResult const* gs,
                     bool tessellated) -> Vivify::GeometryLowering::V4Result const& {
    auto [it, added] = loweredV4.try_emplace({vs, gs, tessellated});
    if (added) {
      Vivify::GeometryLowering::V4Options v4Options;
      v4Options.tessellated = tessellated;
      it->second = Vivify::GeometryLowering::LowerGeometryV4(vs->source, gs->source, v4Options);
      // A mesh the runtime would refuse to expand draws nothing. Which mesh a
      // material is put on is not known here, so any such point mesh counts.
      namespace GX = Vivify::GeometryExpansion;
      auto const layout = it->second.ok ? GX::ParseSignature(it->second.signature) : std::nullopt;
      if (layout && layout->input == GX::InputTopology::Points && conversionOptions.largestPointMesh > 0) {
        std::string why;
        if (conversionOptions.largestPointMesh == ~0u) {
          why = "a point mesh in the bundle keeps no copy the mod can read";
        } else if (auto const plan = GX::MakePlan({conversionOptions.largestPointMesh}, *layout, {}, {}, 0); !plan.ok) {
          why = "a mesh of " + std::to_string(conversionOptions.largestPointMesh) + " points in the bundle needs " + plan.reason;
        }
        if (!why.empty()) {
          it->second = {};
          it->second.reason = std::move(why);
        }
      }
    }
    return it->second;
  };
  if (v4 && conversionOptions.dropGeometryStages) {
    for (auto const& key : keys)
      for (int stage : {0, 1, 2})
        for (auto const* ref : byStage[stage][key]) {
          auto const* vertex = stage == 0 ? ref : BestMatch(byStage[0][key], *ref);
          auto const* geometry = stage == 2 ? ref : BestMatch(byStage[2][key], *ref);
          if (vertex == nullptr || geometry == nullptr) continue;
          auto const* vs = translate(*vertex);
          auto const* gs = translate(*geometry);
          // Linked single-view instead (orthographicOnly below).
          if (gs != nullptr && GeometrySpecialization::EmptyForPerspective(gs->source)) continue;
          if (vs != nullptr && gs != nullptr) lowerV4(vs, gs, tessellatedPasses.contains(key));
        }
    namespace GX = Vivify::GeometryExpansion;
    std::set<std::string> signatures;
    for (auto const& [_, result] : loweredV4)
      if (result.ok) signatures.insert(result.signature);
    if (signatures.size() > 1) {
      std::optional<GX::Layout> merged;
      for (auto const& signature : signatures) {
        auto const layout = GX::ParseSignature(signature);
        merged = !layout ? std::nullopt : signature == *signatures.begin() ? layout : merged ? GX::Merge(*merged, *layout) : merged;
        if (!merged) break;
      }
      for (auto& [pair, result] : loweredV4) {
        if (!result.ok) continue;
        if (merged) {
          Vivify::GeometryLowering::V4Options v4Options;
          v4Options.tessellated = std::get<2>(pair);
          v4Options.meshLayout = GX::Signature(*merged);
          result = Vivify::GeometryLowering::LowerGeometryV4(std::get<0>(pair)->source, std::get<1>(pair)->source, v4Options);
        }
        if (!merged || !result.ok) {
          merged.reset();
          break;
        }
      }
      if (!merged)
        for (auto& [_, result] : loweredV4) {
          if (!result.ok) continue;
          result = {};
          result.reason = "its variants need different mesh layouts";
        }
    }
  }
  for (auto const& key : keys) {
    auto const& vertices = byStage[0][key];
    auto const& fragments = byStage[1][key];
    auto const& geometries = byStage[2][key];
    auto const& hulls = byStage[3][key];
    auto const& domains = byStage[4][key];
    if (conversionOptions.uniformTriangleTessellation && (!hulls.empty() || !domains.empty())) {
      // Stage-local keywords (0.15.30). Unity compiles a keyword only into
      // the stages that use it: Lifelike's Bytesized/Grass has 16 vertex
      // variants but 8 of every other stage, the extra 8 adding a keyword
      // (GPU instancing) that no other stage carries. Requiring every
      // vertex variant to have an identical hull/domain/geometry/fragment
      // twin refused the whole shader, so the grass never tessellated. A
      // variant with a keyword that not all five stages compile is left
      // out of the pairing (it stays as it was: converted materials have
      // instancing turned off, so it is not drawn); the rest pair exactly.
      std::array<std::set<int>, 5> universe;
      std::array<std::vector<ParsedProgramRef const*> const*, 5> const all = {&vertices, &fragments, &geometries,
                                                                              &hulls, &domains};
      for (size_t stage = 0; stage < 5; ++stage)
        for (auto const* ref : *all[stage])
          for (auto keyword : ref->keywordIndices) universe[stage].insert(keyword);
      auto sharedByAll = [&](ParsedProgramRef const* ref) {
        for (auto keyword : ref->keywordIndices)
          for (auto const& stageKeywords : universe)
            if (!stageKeywords.contains(keyword)) return false;
        return true;
      };
      std::array<std::vector<ParsedProgramRef const*>, 5> pairable;
      for (size_t stage = 0; stage < 5; ++stage)
        for (auto const* ref : *all[stage])
          if (sharedByAll(ref)) pairable[stage].push_back(ref);
      auto const& vertices = pairable[0];
      auto const& fragments = pairable[1];
      auto const& geometries = pairable[2];
      auto const& hulls = pairable[3];
      auto const& domains = pairable[4];
      auto refuse = [&](std::string const& reason) {
        out.tessellationUntranslated = true;
        out.reason = "uniform triangle tessellation refused: " + reason;
        out.variantReasons.insert(out.reason);
        ++out.variantsRefused;
      };
      // Every stage must identify exactly the same authored variant. The
      // ordinary best-keyword fallback is not evidence for a five-stage pair.
      auto exact = [](auto const& candidates, ParsedProgramRef const& wanted) -> ParsedProgramRef const* {
        auto keywords = wanted.keywordIndices;
        std::sort(keywords.begin(), keywords.end());
        ParsedProgramRef const* result = nullptr;
        for (auto* candidate : candidates) {
          auto other = candidate->keywordIndices;
          std::sort(other.begin(), other.end());
          if (candidate->hardwareTier != wanted.hardwareTier || other != keywords) continue;
          if (result) return nullptr;
          result = candidate;
        }
        return result;
      };
      bool complete = !vertices.empty() && !fragments.empty() && !geometries.empty() && !hulls.empty() && !domains.empty();
      for (auto const* list : {&vertices, &fragments, &geometries, &hulls, &domains})
        for (auto const* ref : *list)
          for (auto const* stage : {&vertices, &fragments, &geometries, &hulls, &domains})
            complete &= exact(*stage, *ref) != nullptr;
      if (!complete) { refuse("missing, ambiguous or nonidentical five-stage variant"); return out; }
      auto parse = [&](ParsedProgramRef const& ref) {
        auto found = entryAt.find(ref.blobIndex);
        if (found == entryAt.end()) return Vivify::Dxbc::Program{};
        auto const& program = decoded.programs[found->second];
        if (program.raw) return Vivify::Dxbc::Program{};
        return Vivify::Dxbc::ParseProgram(program.code.data(), program.code.size());
      };
      auto feeds = [](auto const& outputs, auto const& inputs) {
        for (auto const& input : inputs) {
          if (input.systemValueType == 7) continue; // geometry primitive ID is generated by the raster pipeline
          bool found = false;
          for (auto const& output : outputs) {
            if (output.semanticName == input.semanticName && output.semanticIndex == input.semanticIndex &&
                output.componentType == input.componentType && output.systemValueType == input.systemValueType &&
                (output.mask & input.mask) == input.mask) found = true;
          }
          if (!found) return false;
        }
        return true;
      };
      for (auto const* vertex : vertices) {
        auto const* fragment = exact(fragments, *vertex);
        auto const* geometry = exact(geometries, *vertex);
        auto const* hull = exact(hulls, *vertex);
        auto const* domain = exact(domains, *vertex);
        auto const vp = parse(*vertex), hp = parse(*hull), dp = parse(*domain), gp = parse(*geometry), fp = parse(*fragment);
        auto const reflection = ReflectionFrom(hull->parameters, true);
        // Unity's actual stage parameter table is the binding authority.
        // RDEF, when retained, must not override its scalar name/address.
        auto reflectedHull = hp;
        reflectedHull.constantBuffers.clear();
        auto pair = Vivify::Dxbc::TranslateTriangleTessellation(reflectedHull, dp, &reflection);
        if (!pair.ok) { refuse(pair.error); return out; }
        if (!vp.ok || vp.stage != Vivify::Dxbc::Stage::Vertex || !gp.ok || gp.stage != Vivify::Dxbc::Stage::Geometry ||
            !fp.ok || fp.stage != Vivify::Dxbc::Stage::Pixel ||
            !feeds(vp.outputSignature, hp.inputSignature) || !feeds(dp.outputSignature, gp.inputSignature)) {
          refuse("vertex/hull or domain/geometry signature mismatch"); return out;
        }
        auto const* vs = translate(*vertex);
        auto const* fs = translate(*fragment);
        auto const* gs = translate(*geometry);
        if (!vs || !fs || !gs) { refuse("vertex, geometry or fragment translation failed"); return out; }
        // Do not make an incomplete tessellation pipeline link by inventing
        // undefined fragment outputs, as the legacy partial fallback can do.
        auto fragmentSource = fs->source;
        for (auto const& [from, to] : gs->renamedVaryings) RenameIdentifier(fragmentSource, from, to);
        auto const writes = DeclaredVaryings(gs->source, "out");
        for (auto const& [name, _] : DeclaredVaryings(fragmentSource, "in"))
          if (!writes.contains(name)) { refuse("fragment varying has no geometry output"); return out; }
        int version = 320;
        auto const source = LinkStages(*vs, fs, gs, version, &pair);
        for (auto const* ref : {vertex, fragment, geometry, hull, domain})
          if (!place(*ref, source, version)) { refuse("could not atomically replace all five references"); return out; }
        ++out.variantsLinked;
        out.programsTranslated += 2;
      }
      out.tessellationTranslated = true;
      continue;
    }
    if (vertices.empty()) continue;
    if (perspectiveEmpty && !geometries.empty()) {
      auto const source = GeometrySpecialization::NativeEmptyProgram();
      for (auto const* vertex : vertices) {
        out.geometryRoutes.push_back(GR::Decision{GR::Route::PerspectiveEmpty, patchVersion, VariantName(*vertex),
                                                  "every geometry variant returns early in perspective cameras"});
        if (place(*vertex, source, 300)) ++out.variantsLinked;
        else ++out.variantsRefused;
      }
      for (auto const* fragment : fragments) if (!place(*fragment, source, 300)) ++out.variantsRefused;
      // Geometry refs retain their DirectX type; Unity skips that stage, as
      // in the existing geometry-drop path. This pass is provably empty.
      continue;
    }

    auto link = [&](ParsedProgramRef const& vertex, ParsedProgramRef const* fragment,
                    ParsedProgramRef const* geometry, std::string& source, int& version) {
      auto const* vs = translate(vertex, perspectiveEmpty);
      auto const* fs = fragment != nullptr ? translate(*fragment, perspectiveEmpty) : nullptr;
      auto const* gs = geometry != nullptr ? translate(*geometry, perspectiveEmpty) : nullptr;
      if (vs == nullptr || (fragment != nullptr && fs == nullptr) || (geometry != nullptr && gs == nullptr)) {
        return false;
      }
      bool const multiview = perspectiveEmpty || multiviewRef[indexOf(vertex)];
      if (tessellatedPasses.contains(key) && !conversionOptions.uniformTriangleTessellation &&
          (gs == nullptr || multiview)) {
        Vivify::Dxbc::GlslResult clipped = *vs;
        ClipUntransformedTessellationVertex(clipped.source);
        source = LinkStages(clipped, fs, gs, version);
      } else {
        source = LinkStages(*vs, fs, gs, version);
      }
      return true;
    };

    // A geometry stage that returns at once unless the camera is
    // orthographic (AreaLit's light-mesh pass, which fills the light data
    // texture from the map's orthographic light camera) can never draw in the
    // headset's two-eye view. Its variant is linked single-view, geometry
    // stage and all (0.16.4): a two-eye program cannot draw into that
    // camera's plain texture, so the light texture stayed empty and every
    // surface it lights came out black (Through The Screen's floor and TV).
    // In the two-eye view the single-view program is not drawn at all, which
    // is what its geometry stage would have done there.
    auto orthographicOnly = [&](ParsedProgramRef const* geometry) {
      if (geometry == nullptr || conversionOptions.singleViewOnly) return false;
      auto const* gs = translate(*geometry, false, true);
      return gs != nullptr && GeometrySpecialization::EmptyForPerspective(gs->source);
    };
    auto linkSingleView = [&](ParsedProgramRef const& vertex, ParsedProgramRef const* fragment,
                              ParsedProgramRef const& geometry, std::string& source, int& version) {
      auto const* vs = translate(vertex, false, true);
      auto const* fs = fragment != nullptr ? translate(*fragment, false, true) : nullptr;
      auto const* gs = translate(geometry, false, true);
      if (vs == nullptr || (fragment != nullptr && fs == nullptr) || gs == nullptr) return false;
      source = LinkStages(*vs, fs, gs, version);
      return true;
    };

    // A geometry stage cannot run here: multiview forbids one, and some do
    // not translate at all. Rather than leave the whole variant on DirectX --
    // which is a grey stand-in, or nothing, on the headset -- its vertex and
    // fragment programs are linked without it. The geometry entries stay
    // DirectX, so Unity finds no geometry program it can run and draws the
    // pass without that stage: effects built on it (exploding triangles,
    // wireframes) come out as the plain mesh with the pass's own shading.
    // Fragment inputs only the geometry stage wrote read as zero.
    auto linkDroppingGeometry = [&](ParsedProgramRef const& vertex, ParsedProgramRef const* fragment,
                                    ParsedProgramRef const* geometry, std::string& source, int& version,
                                    bool& dropped, GR::Decision& decision) {
      dropped = false;
      decision = GR::Decision{GR::Route::Native, patchVersion, VariantName(vertex), ""};
      bool const always = geometry != nullptr && conversionOptions.dropGeometryStages;
      if (!always && link(vertex, fragment, geometry, source, version)) return true;
      decision.route = GR::Route::Refused;
      if (geometry == nullptr || (!always && !conversionOptions.dropUntranslatableGeometry)) {
        decision.reason = "a stage did not translate";
        return false;
      }
      auto const* vs = translate(vertex);
      auto const* fs = fragment != nullptr ? translate(*fragment) : nullptr;
      if (vs == nullptr || (fragment != nullptr && fs == nullptr)) {
        decision.reason = "the vertex or fragment stage did not translate";
        return false;
      }
      auto const* gs = translate(*geometry);
      std::string why = gs == nullptr ? "the geometry stage did not translate" : "no fragment stage";
      // The geometry stage's work is done in the vertex stage instead, on a
      // mesh the mod prepares (VivifyGeometryLowering.hpp). V3 (0.15.55):
      // triangle-in, three-vertex stages. V4: points, lines and triangles,
      // any number of emissions and primitive boundaries.
      if (gs != nullptr && fs != nullptr) {
        Vivify::GeometryLowering::Result lowered;
        std::string signature;
        if (v4) {
          auto const& v4Lowered = lowerV4(vs, gs, tessellatedPasses.contains(key));
          lowered.ok = v4Lowered.ok;
          lowered.source = v4Lowered.source;
          lowered.reason = v4Lowered.reason;
          signature = v4Lowered.signature;
        } else {
          lowered = Vivify::GeometryLowering::LowerTriangleGeometry(vs->source, gs->source);
          signature = "in=triangles out=triangle_strip max=3";
        }
        if (lowered.ok) {
          Vivify::Dxbc::GlslResult loweredVertex = *vs;
          loweredVertex.source = std::move(lowered.source);
          loweredVertex.version = std::max(vs->version, gs->version);
          Vivify::Dxbc::GlslResult renamedFragment = *fs;
          for (auto const& [from, to] : gs->renamedVaryings) RenameIdentifier(renamedFragment.source, from, to);
          source = LinkStages(loweredVertex, &renamedFragment, nullptr, version, nullptr, true);
          dropped = true;
          ++out.geometryLowered;
          if (v4) ++out.geometryLoweredV4;
          decision.route = v4 ? GR::Route::CpuV4 : GR::Route::CpuV3;
          decision.reason = signature;
          return true;
        }
        why = std::string(v4 ? "V4" : "V3") + " lowering refused: " + lowered.reason;
      }
      // V4: a stage outside the lowering's subset that translated is kept,
      // so the runtime can draw it natively (left eye only on a Quest) or
      // through the map's Separate-Eye donor, rather than approximating its
      // control flow on the CPU. V3 flattens it, as before.
      if (v4 && always && gs != nullptr) {
        source = LinkStages(*vs, fs, gs, version);
        ++out.geometryKept;
        decision.route = GR::Route::Kept;
        decision.reason = why;
        return true;
      }
      Vivify::Dxbc::GlslResult projected = *vs;
      if (!WithProjectedPosition(projected.source)) {
        decision.reason = why + "; the vertex stage could not be flattened";
        return false;
      }
      decision.route = GR::Route::Flat;
      decision.reason = why;
      // A stage that draws nothing outside some cameras (AreaLit's light
      // meshes, only in its orthographic light camera) keeps that check
      // (0.16.4, VivifyGeometryLowering.hpp).
      if (gs != nullptr) {
        if (auto gate = Vivify::GeometryLowering::OpeningUniformReturn(gs->source);
            gate && Vivify::GeometryLowering::WithGate(projected.source, *gate)) {
          ++out.geometryGated;
          decision.route = GR::Route::FlatGated;
        }
      }
      if (tessellatedPasses.contains(key) && !conversionOptions.uniformTriangleTessellation) {
        ClipUntransformedTessellationVertex(projected.source);
      }
      source = LinkStages(projected, fs, nullptr, version, nullptr, true);
      dropped = true;
      return true;
    };
    // Every linked program with a geometry stage says which route it took
    // and why, as a comment after the program (GeometryRouting::Tag). The
    // tag leaves out the variant so variants that link the same program
    // still share one entry.
    auto noteRoute = [&](GR::Decision const& decision, std::string* source) {
      out.geometryRoutes.push_back(decision);
      if (source != nullptr) {
        GR::Decision tag = decision;
        tag.variant.clear();
        *source += GR::Tag(tag);
      }
    };
    for (auto const* vertex : vertices) {
      std::string source;
      int version = 300;
      bool dropped = false;
      auto const* fragment = BestMatch(fragments, *vertex);
      auto const* geometry = BestMatch(geometries, *vertex);
      bool const single = orthographicOnly(geometry) && linkSingleView(*vertex, fragment, *geometry, source, version);
      if (single) ++out.geometryOrthographic;
      GR::Decision decision{GR::Route::SingleView, patchVersion, VariantName(*vertex),
                            "the geometry stage draws only in orthographic cameras"};
      bool const linked = single || linkDroppingGeometry(*vertex, fragment, geometry, source, version, dropped, decision);
      if (geometry != nullptr) noteRoute(linked ? decision : GR::Decision{GR::Route::Refused, patchVersion,
                                                                          decision.variant, decision.reason},
                                         linked ? &source : nullptr);
      if (!linked || !place(*vertex, source, version)) {
        out.variantsRefused++;
        continue;
      }
      out.variantsLinked++;
      if (dropped) out.geometryDropped++;
    }
    for (auto const* stageList : {&fragments, &geometries}) {
      for (auto const* ref : *stageList) {
        std::string source;
        int version = 300;
        bool dropped = false;
        auto const* vertex = BestMatch(vertices, *ref);
        if (stageList == &geometries) {
          if (vertex != nullptr && orthographicOnly(ref) &&
              linkSingleView(*vertex, BestMatch(fragments, *ref), *ref, source, version)) {
            place(*ref, source, version);
            continue;
          }
          // A geometry entry only takes a program that keeps its stage; one
          // that dropped it is left on DirectX, so Unity skips the stage.
          if (!conversionOptions.dropGeometryStages && vertex != nullptr &&
              link(*vertex, BestMatch(fragments, *ref), ref, source, version)) {
            GR::Decision decision{GR::Route::Native, patchVersion, "", ""};
            source += GR::Tag(decision);
            place(*ref, source, version);
          } else if (v4 && vertex != nullptr) {
            // V4 keeps a translated stage the lowering refused: its geometry
            // entry needs the same program, or Unity skips the stage.
            GR::Decision decision;
            if (linkDroppingGeometry(*vertex, BestMatch(fragments, *ref), ref, source, version, dropped, decision) &&
                decision.route == GR::Route::Kept) {
              decision.variant.clear();
              source += GR::Tag(decision);
              place(*ref, source, version);
            }
          }
          continue;
        }
        ParsedProgramRef const* geometry = BestMatch(geometries, *ref);
        bool const single = vertex != nullptr && orthographicOnly(geometry) &&
                            linkSingleView(*vertex, ref, *geometry, source, version);
        GR::Decision decision{GR::Route::SingleView, patchVersion, "",
                              "the geometry stage draws only in orthographic cameras"};
        bool const linked =
            vertex != nullptr && (single || linkDroppingGeometry(*vertex, ref, geometry, source, version, dropped, decision));
        if (linked && geometry != nullptr) {
          decision.variant.clear();
          source += GR::Tag(decision);
        }
        if (!linked || !place(*ref, source, version)) {
          out.variantsRefused++;
        }
      }
    }
  }

  if (assigned.empty()) {
    // Nothing linked. Report the first translation failure, which is the
    // useful thing to know about a shader that stays on its stand-in.
    for (auto const& [blob, result] : translated) {
      if (!result.ok) {
        out.reason = result.error;
        break;
      }
    }
    if (out.reason.empty()) out.reason = tessellation ? "it uses tessellation" : "no variant could be linked";
    return out;
  }

  // Write the linked sources into the store.
  std::vector<SerializedFileParse::ShaderSubProgram> programs = std::move(decoded.programs);
  for (auto& program : added) programs.push_back(std::move(program));
  for (auto& program : programs) {
    if (program.groupIndex != group) continue;
    auto it = assigned.find(static_cast<uint32_t>(program.blobIndex));
    if (it == assigned.end()) continue;
    program.code.assign(it->second.begin(), it->second.end());
    // The program's own header type follows the linked version, the same way
    // m_ParsedForm's does; the statistics described the DirectX program.
    int version = 300;
    if (it->second.find("#version 320 es") != std::string::npos) version = 320;
    else if (it->second.find("#version 310 es") != std::string::npos) version = 310;
    program.programType = GlesProgramTypeForVersion(version);
    program.stats.assign(program.stats.size(), 0u);
  }

  std::vector<int32_t> platforms = shader.platforms;
  platforms[static_cast<size_t>(group)] = SerializedFileParse::kShaderPlatformGLES3Plus;
  auto store = SerializedFileParse::EncodeShaderPrograms(platforms, programs, decoded.layouts);
  if (!store.ok) {
    out.reason = store.message;
    return out;
  }
  auto rebuilt = SerializedFileParse::BuildShaderObjectBody(nodeData, nodeSize, shader, platforms, store, patches);
  if (!rebuilt.ok) {
    out.reason = rebuilt.message;
    return out;
  }
  if (conversionOptions.namespaceEyeShaders || conversionOptions.namespaceSingleViewShaders ||
      conversionOptions.specializeImmutableMaterialFeatures) {
    std::string prefix;
    if (conversionOptions.namespaceEyeShaders || conversionOptions.namespaceSingleViewShaders) prefix = conversionOptions.nativePerspectiveDonor ?
        (perspectiveEmpty ? "__VivifyNativePerspective__/" : "__VivifyNativeOther__/") :
        conversionOptions.namespaceSingleViewShaders ? "__VivifyMono__/" :
        std::string(conversionOptions.singleViewBlit ? "__VivifyBlitEye" : "__VivifyEye") +
        std::to_string(conversionOptions.singleViewStereoEye) + "__/";
    if (conversionOptions.specializeImmutableMaterialFeatures) prefix += MaterialSpecialization::kPrefix;
    std::vector<size_t> offsets;
    if (shader.objectNameStringOffset) offsets.push_back(shader.objectNameStringOffset);
    if (shader.parsedFormNameStringOffset) offsets.push_back(shader.parsedFormNameStringOffset);
    // A UsePass ("Sun/Eclipse/DRAWSPHERE") names another shader. In an
    // isolated donor that shader is renamed too, so a reference to it is
    // renamed with it, or Unity cannot resolve the pass and the whole shader
    // is unsupported: 42-flux's Sun/ShadedEclipse failed the renderer
    // preflight in every donor and blocked play (0.15.33). Only references to
    // shaders in this bundle; built-in shaders keep their names. The
    // immutable-material prefix is per shader, so a reference to the one
    // specialized shader is left alone.
    if ((conversionOptions.namespaceEyeShaders || conversionOptions.namespaceSingleViewShaders) &&
        !conversionOptions.specializeImmutableMaterialFeatures) {
      for (auto const& [useName, offset] : shader.usePasses) {
        size_t const slash = useName.rfind('/');
        if (slash == std::string::npos || slash == 0 || offset == 0) continue;
        std::string const target = useName.substr(0, slash);
        if (!bundleShaderNames.contains(target) || target == MaterialSpecialization::kShader) continue;
        offsets.push_back(offset);
      }
    }
    if (offsets.empty()) { out.reason = "shader name fields could not be isolated"; return out; }
    // Grab pass texture names take the donor's suffix (see renameGrabTextures).
    std::set<size_t> suffixed;
    if (!grabSuffix.empty())
      for (size_t offset : shader.grabTextureNameOffsets) if (offset) { suffixed.insert(offset); offsets.push_back(offset); }
    std::sort(offsets.begin(), offsets.end(), std::greater<size_t>());
    offsets.erase(std::unique(offsets.begin(), offsets.end()), offsets.end());
    // Name fields precede the replaced program store. Splice from back to
    // front, preserving four-byte alignment. RewriteSerializedFile updates
    // object byte sizes and offsets around the larger body afterwards.
    for (size_t absolute : offsets) {
      if (absolute < shader.bodyFileOffset) { out.reason = "invalid shader name offset"; return out; }
      size_t const at = absolute - shader.bodyFileOffset;
      if (at > rebuilt.body.size() || rebuilt.body.size() - at < 4) { out.reason = "truncated shader name"; return out; }
      uint32_t length = 0;
      for (int i = 0; i != 4; ++i) length |= uint32_t(rebuilt.body[at + i]) << (i * 8);
      size_t const oldSpan = 4 + ((size_t(length) + 3) & ~size_t(3));
      if (oldSpan > rebuilt.body.size() - at || length > 65536) { out.reason = "invalid shader name length"; return out; }
      std::vector<uint8_t> replacement;
      bool const suffix = suffixed.contains(absolute);
      std::string const& added = suffix ? grabSuffix : prefix;
      if (added.size() > 65536 - length) { out.reason = "isolated shader name is too long"; return out; }
      uint32_t const newLength = static_cast<uint32_t>(added.size() + length);
      for (int i = 0; i != 4; ++i) replacement.push_back(static_cast<uint8_t>(newLength >> (i * 8)));
      if (!suffix) replacement.insert(replacement.end(), prefix.begin(), prefix.end());
      replacement.insert(replacement.end(), rebuilt.body.begin() + at + 4, rebuilt.body.begin() + at + 4 + length);
      if (suffix) replacement.insert(replacement.end(), grabSuffix.begin(), grabSuffix.end());
      while (replacement.size() % 4) replacement.push_back(0);
      rebuilt.body.erase(rebuilt.body.begin() + at, rebuilt.body.begin() + at + oldSpan);
      rebuilt.body.insert(rebuilt.body.begin() + at, replacement.begin(), replacement.end());
    }
  }
  InjectMultiPassLightModeTags(tagLayout, shader.name, rebuilt.body);
  SyncRemappedSubProgramConstantBuffers(tagLayout, remappedSubProgramPairs, rebuilt.body);
  out.converted = true;
  out.body = std::move(rebuilt.body);
  return out;
}

}  // namespace

namespace {
std::atomic<uint64_t> gProgressGeneration{0};
std::atomic<int> gProgressDone{0};
std::atomic<int> gProgressTotal{0};
}  // namespace

ConversionProgress CurrentConversionProgress() {
  return {gProgressDone.load(std::memory_order_relaxed), gProgressTotal.load(std::memory_order_relaxed)};
}

ShaderConversion ConvertShadersToGles(std::string const& sourcePath,
                                      std::string const& destPath,
                                      ShaderConversionOptions const& options) {
  ShaderConversion conversion;
  uint64_t const progressGeneration = ++gProgressGeneration;
  gProgressDone.store(0, std::memory_order_relaxed);
  gProgressTotal.store(0, std::memory_order_relaxed);
  // Tessellation is translated for isolated single-view scene donors: the
  // two explicit eyes, and (0.15.31) the mono donor that draws map-authored
  // texture cameras and the Replay mod's render camera, which uses the
  // camera's own matrices and nothing eye-specific.
  bool const tessellationEyeDonor = options.singleViewStereoEye >= 0 && options.singleViewStereoEye <= 1 &&
                                    options.namespaceEyeShaders;
  bool const tessellationMonoDonor = options.singleViewStereoEye < 0 && options.namespaceSingleViewShaders &&
                                     !options.namespaceEyeShaders;
  if (options.uniformTriangleTessellation && (!options.singleViewOnly ||
      !(tessellationEyeDonor || tessellationMonoDonor) || options.singleViewBlit ||
      options.nativePerspectiveDonor || options.dropGeometryStages || options.dropUntranslatableGeometry)) {
    conversion.status = Status::Corrupt;
    conversion.message = "uniform triangle tessellation requires an isolated single-view scene-eye donor with complete geometry";
    return conversion;
  }
  if (options.singleViewStereoEye < -1 || options.singleViewStereoEye > 1 ||
      (options.singleViewStereoEye >= 0 && !options.singleViewOnly) ||
      (options.namespaceEyeShaders && options.singleViewStereoEye < 0) ||
      (options.namespaceSingleViewShaders && (!options.singleViewOnly || options.singleViewStereoEye >= 0 || options.namespaceEyeShaders)) ||
      (options.singleViewBlit && options.singleViewStereoEye < 0) ||
      (options.nativePerspectiveDonor && (!options.namespaceEyeShaders || !options.singleViewOnly ||
                                        options.singleViewStereoEye != 0 || options.singleViewBlit || options.namespaceSingleViewShaders))) {
    conversion.status = Status::Corrupt;
    conversion.message = "singleViewStereoEye requires singleViewOnly and an eye index of 0 or 1";
    return conversion;
  }
  ArchiveHeader header;
  std::vector<DirectoryNode> nodes;
  std::vector<uint8_t> data;
  std::vector<TargetPlatformField> fields;
  Result result;
  if (!LoadAndScan(sourcePath, header, nodes, data, fields, result)) {
    conversion.status = result.status;
    conversion.message = result.message;
    return conversion;
  }

  // Retarget first: the platform field is a fixed-width int inside each file's
  // header, so it can be written before anything moves, and doing it here means
  // a bundle whose shaders all refuse still comes out loadable.
  int retargeted = 0;
  for (auto const& field : fields) {
    if (field.value == kBuildTargetAndroid) continue;
    WriteU32(data.data() + field.offset, static_cast<uint32_t>(kBuildTargetAndroid),
             field.bigEndian);
    retargeted++;
  }

  constexpr size_t kMaxLoggedRefusals = 8;
  std::vector<SerializedFileParse::FileReport> safety;
  bool immutableBundle = options.specializeImmutableMaterialFeatures;
  if (immutableBundle) {
    safety.resize(nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i) {
      if (nodes[i].offset > data.size() || nodes[i].size > data.size() - nodes[i].offset) {
        immutableBundle = false; continue;
      }
      safety[i] = SerializedFileParse::InspectSerializedFile(data.data() + nodes[i].offset, nodes[i].size, true);
      if (safety[i].isSerializedFile) immutableBundle &= safety[i].parsed && safety[i].immutableMaterialSafetyRead;
      else if (!nodes[i].path.ends_with(".resS") && !nodes[i].path.ends_with(".resource")) immutableBundle = false;
    }
  }
  int filesRewritten = 0;
  for (size_t index = 0; index < nodes.size(); index++) {
    if (nodes[index].offset > data.size() ||
        nodes[index].size > data.size() - nodes[index].offset) {
      conversion.status = Status::Corrupt;
      conversion.message = "directory node '" + nodes[index].path + "' points outside the data";
      return conversion;
    }
    uint8_t const* const nodeData = data.data() + nodes[index].offset;
    size_t const nodeSize = static_cast<size_t>(nodes[index].size);

    auto file = options.specializeImmutableMaterialFeatures ? std::move(safety[index]) :
                SerializedFileParse::InspectSerializedFile(nodeData, nodeSize);
    if (!file.isSerializedFile) continue;

    // Make the block-compressed textures readable before anything moves.
    //
    // m_IsReadable is a single serialized byte in a fixed-width field, so it is
    // written where it sits: the object does not change size, nothing after it
    // moves, and a bundle whose shaders all refuse still comes out with usable
    // textures. Without the flag Unity drops each texture's CPU copy after
    // upload, and the mod's on-device decoder is left asking for bytes that are
    // no longer there -- which is how converted levels came to render black.
    for (auto const& texture : file.textures) {
      if (!SerializedFileParse::TextureFormatNeedsDecodingOnQuest(texture.textureFormat)) continue;
      conversion.texturesSeen++;
      if (texture.streamed) conversion.texturesStreamed++;
      if (!texture.isReadablePresent || texture.isReadable) continue;
      size_t const at = nodes[index].offset + texture.isReadableFileOffset;
      if (at >= data.size()) continue;
      // Only a byte that currently reads as a bool is touched. Anything else
      // means the field was not where the type tree said it was, and writing
      // over it would corrupt the texture.
      if (data[at] > 1) continue;
      data[at] = 1;
      conversion.texturesMarkedReadable++;
    }

    // Meshes readable where a geometry stage may be lowered into the vertex
    // stage (0.15.55): the mod rebuilds such a mesh per triangle at run time,
    // which needs its CPU copy. Only in a file that has geometry programs to
    // lower, since a readable mesh keeps that copy in memory.
    if ((options.dropGeometryStages || options.dropUntranslatableGeometry) && !file.meshes.empty()) {
      bool geometryHere = false;
      for (auto const& shader : file.shaders) {
        if (geometryHere) break;
        auto const decodedHere = SerializedFileParse::DecodeShaderPrograms(nodeData, nodeSize, shader);
        if (!decodedHere.ok) continue;
        for (auto const& program : decodedHere.programs) {
          if (!program.raw && (program.programType == SerializedFileParse::kGpuProgramDX11GeometrySM40 ||
                               program.programType == SerializedFileParse::kGpuProgramDX11GeometrySM50)) {
            geometryHere = true;
            break;
          }
        }
      }
      if (geometryHere) {
        for (auto const& mesh : file.meshes) {
          if (mesh.readable) continue;
          // Vertex data in a .resS node has no CPU copy to keep; marking such a
          // mesh readable crashes the game when the mod reads it (0.17.1).
          if (mesh.streamed || !mesh.streamChecked) {
            conversion.meshesLeftStreamed++;
            continue;
          }
          size_t const at = nodes[index].offset + mesh.fileOffset;
          if (at >= data.size() || data[at] > 1) continue;
          data[at] = 1;
          conversion.meshesMarkedReadable++;
        }
      }
    }

    if (file.shaders.empty()) continue;

    auto const tagLayout = ParseSerializedShaderTagLayout(nodeData, nodeSize);
    std::set<std::string> bundleShaderNames;
    for (auto const& shader : file.shaders) if (!shader.name.empty()) bundleShaderNames.insert(shader.name);
    std::vector<SerializedFileParse::ObjectEdit> edits;
    if (progressGeneration == gProgressGeneration.load(std::memory_order_relaxed))
      gProgressTotal.fetch_add(static_cast<int>(file.shaders.size()), std::memory_order_relaxed);
    for (auto const& shader : file.shaders) {
      conversion.shadersSeen++;
      if (progressGeneration == gProgressGeneration.load(std::memory_order_relaxed))
        gProgressDone.fetch_add(1, std::memory_order_relaxed);
      bool alreadyRuns = false;
      for (int32_t platform : shader.platforms) {
        if (SerializedFileParse::ShaderPlatformRunsOnQuest(platform)) alreadyRuns = true;
      }
      if (alreadyRuns) {
        if (options.namespaceEyeShaders || options.namespaceSingleViewShaders) {
          conversion.shadersRefused++;
          conversion.refusals.push_back(shader.name + ": isolated eye donors require a DirectX source shader");
          continue;
        }
        conversion.shadersLeftAlone++;
        continue;
      }

      if (shader.parsedFormRead) {
        auto shaderOptions = options;
        int matchingMaterials = 0;
        bool profile = immutableBundle && shader.name == MaterialSpecialization::kShader && shader.materialPropertiesRead;
        if (profile) for (auto const& [name, _] : MaterialSpecialization::kFlags)
          profile &= shader.floatMaterialProperties.contains(std::string(name));
        if (profile) for (auto const& material : file.materialFeatures) {
          if (material.shaderPathID != shader.pathID) continue;
          ++matchingMaterials;
          profile &= MaterialSpecialization::Matches(material.floats);
        }
        shaderOptions.specializeImmutableMaterialFeatures = profile && matchingMaterials > 0;
        for (auto const& mesh : file.meshes) {
          if (mesh.largestPointSubmesh == 0) continue;
          bool const lost = !mesh.readable && (mesh.streamed || !mesh.streamChecked);
          shaderOptions.largestPointMesh = std::max(shaderOptions.largestPointMesh, lost ? ~0u : mesh.largestPointSubmesh);
        }
        auto linked = ConvertThroughParsedForm(nodeData, nodeSize, shader, shaderOptions, bundleShaderNames,
                                               tagLayout.valid ? &tagLayout : nullptr);
        conversion.variantsLinked += linked.variantsLinked;
        conversion.variantsRefused += linked.variantsRefused;
        conversion.stereoVariantsRemapped += linked.stereoRemapped;
        conversion.stereoVariantsSplit += linked.stereoSplit;
        conversion.geometryStagesDropped += linked.geometryDropped;
        conversion.geometryStagesLowered += linked.geometryLowered;
        conversion.geometryStagesGated += linked.geometryGated;
        conversion.geometryOrthographicSingleView += linked.geometryOrthographic;
        conversion.geometryStagesLoweredV4 += linked.geometryLoweredV4;
        conversion.geometryStagesKept += linked.geometryKept;
        for (auto& decision : linked.geometryRoutes)
          conversion.geometryRoutes.push_back({shader.name, std::move(decision)});
        conversion.variantsSkipped += linked.variantsSkipped;
        conversion.tessellationShadersUntranslated += linked.tessellationUntranslated ? 1 : 0;
        for (auto const& reason : linked.variantReasons) {
          if (conversion.variantRefusals.size() >= kMaxLoggedRefusals * 2) break;
          conversion.variantRefusals.push_back(
              (shader.name.empty() ? ("shader@" + std::to_string(shader.pathID)) : shader.name) + ": " + reason);
        }
        if (!linked.converted) {
          conversion.shadersRefused++;
          if (conversion.refusals.size() < kMaxLoggedRefusals) {
            conversion.refusals.push_back(
                (shader.name.empty() ? ("shader@" + std::to_string(shader.pathID)) : shader.name) + ": " +
                linked.reason);
          }
          if (options.uniformTriangleTessellation && linked.tessellationUntranslated) {
            conversion.status = Status::Corrupt;
            conversion.message = "requested tessellation donor refused atomically: " + linked.reason;
            return conversion;
          }
          continue;
        }
        edits.push_back({shader.pathID, std::move(linked.body)});
        conversion.shadersTranslated++;
        conversion.shadersLinked++;
        conversion.tessellationShadersTranslated += linked.tessellationTranslated ? 1 : 0;
        if (linked.tessellationTranslated) conversion.tessellationShaderNamesTranslated.push_back(shader.name);
        if (shaderOptions.specializeImmutableMaterialFeatures) ++conversion.immutableMaterialShaders;
        conversion.programsTranslated += linked.programsTranslated;
        continue;
      }

      if (options.singleViewStereoEye >= 0 || options.namespaceSingleViewShaders) {
        // Without the parsed form, there is no reliable stereo-keyword
        // information. Guessing would silently give both eyes eye zero.
        conversion.shadersRefused++;
        if (conversion.refusals.size() < kMaxLoggedRefusals)
          conversion.refusals.push_back(shader.name + ": eye-specific conversion requires parsed shader variants");
        continue;
      }
      auto decoded = SerializedFileParse::DecodeShaderPrograms(nodeData, nodeSize, shader);
      if (!decoded.ok || decoded.programs.empty()) {
        conversion.shadersRefused++;
        if (conversion.refusals.size() < kMaxLoggedRefusals) {
          conversion.refusals.push_back(
              (shader.name.empty() ? ("shader@" + std::to_string(shader.pathID)) : shader.name) + ": " +
              (decoded.message.empty() ? "no programs decoded" : decoded.message));
        }
        continue;
      }

      std::string reason;
      int translatedHere = 0;
      if (!TranslateShaderPrograms(decoded.programs, translatedHere, reason)) {
        conversion.shadersRefused++;
        if (conversion.refusals.size() < kMaxLoggedRefusals) {
          conversion.refusals.push_back(
              (shader.name.empty() ? ("shader@" + std::to_string(shader.pathID)) : shader.name) + ": " + reason);
        }
        continue;
      }

      std::vector<int32_t> platforms(shader.platforms.size(),
                                     SerializedFileParse::kShaderPlatformGLES3Plus);
      auto store = SerializedFileParse::EncodeShaderPrograms(platforms, decoded.programs, decoded.layouts);
      auto rebuilt = SerializedFileParse::BuildShaderObjectBody(nodeData, nodeSize, shader,
                                                                platforms, store);
      if (!rebuilt.ok) {
        conversion.shadersRefused++;
        if (conversion.refusals.size() < kMaxLoggedRefusals) {
          conversion.refusals.push_back(
              (shader.name.empty() ? ("shader@" + std::to_string(shader.pathID)) : shader.name) + ": " +
              rebuilt.message);
        }
        continue;
      }
      edits.push_back({shader.pathID, std::move(rebuilt.body)});
      conversion.shadersTranslated++;
      conversion.programsTranslated += translatedHere;
    }

    if (options.exposeRenderDependencies) {
      std::vector<int64_t> translated;
      for (auto const& edit : edits) translated.push_back(edit.pathID);
      auto dependencies = SerializedFileParse::ExposeRenderDependencies(nodeData, nodeSize, translated);
      if (!dependencies.ok) {
        conversion.status = Status::Corrupt;
        conversion.message = "render dependency lookup could not be safely extended in '" + nodes[index].path + "'";
        return conversion;
      }
      conversion.renderDependencyEntries += dependencies.added;
      for (auto& edit : dependencies.edits) edits.push_back(std::move(edit));
    }
    if (edits.empty()) continue;
    auto rewritten = SerializedFileParse::RewriteSerializedFile(nodeData, nodeSize, edits);
    if (!rewritten.ok) {
      conversion.status = Status::Corrupt;
      conversion.message = "could not rebuild '" + nodes[index].path + "': " + rewritten.message;
      return conversion;
    }
    if (!ReplaceNodeData(nodes, data, index, rewritten.data)) {
      conversion.status = Status::Corrupt;
      conversion.message = "could not relay the archive around a rebuilt '" + nodes[index].path + "'";
      return conversion;
    }
    filesRewritten++;
  }

  // A companion build loaded beside the main one (the single-view shaders for
  // blits) must not share its internal file names: Unity refuses a second
  // bundle holding the same files. Each "CAB-<hash>" gets the first hex digit
  // of its hash changed, the same way for the file and its .resS, keeping
  // every length. Texture streams still name the old .resS, so a renamed
  // bundle is only good for its shaders and materials, which is all a
  // companion is loaded for.
  if (options.renameArchiveFiles) {
    for (auto& node : nodes) {
      size_t const at = node.path.find("CAB-");
      if (at == std::string::npos || at + 4 >= node.path.size()) continue;
      char& c = node.path[at + 4];
      // Distinct namespaces for ordinary companions, left and right eye.
      // They must all coexist with the main bundle and with one another.
      int const steps = options.nativePerspectiveDonor ? 7 : options.singleViewStereoEye >= 0 ? options.singleViewStereoEye + (options.singleViewBlit ? 5 : 2) :
                        (options.namespaceSingleViewShaders ? 4 : 1);
      for (int i = 0; i < steps; ++i)
        c = c == 'f' ? '0' : (c == '9' ? 'a' : static_cast<char>(c + 1));
    }
  }

  // Nothing to retarget and nothing translated means the bundle already runs
  // here; writing a byte-for-byte copy of it would only cost storage on the
  // headset and hide that fact from the caller.
  if (retargeted == 0 && conversion.shadersTranslated == 0 && conversion.texturesMarkedReadable == 0) {
    conversion.status = Status::AlreadyAndroid;
    conversion.message =
        conversion.shadersRefused > 0
            ? "already targets Android; " + std::to_string(conversion.shadersRefused) +
                  " shader(s) could not be translated and were left as they were"
            : "already targets Android and has no DirectX shaders to translate";
    return conversion;
  }

  if (!WriteConverted(destPath, header, nodes, data, result)) {
    conversion.status = result.status;
    conversion.message = result.message;
    return conversion;
  }

  conversion.status = Status::Success;
  conversion.outputBytes = result.outputBytes;
  conversion.message = "translated " + std::to_string(conversion.shadersTranslated) + " of " +
                       std::to_string(conversion.shadersSeen) + " shader(s) (" +
                       std::to_string(conversion.programsTranslated) + " program(s)) across " +
                       std::to_string(filesRewritten) + " serialized file(s); " +
                       std::to_string(conversion.shadersLeftAlone) + " already ran here, " +
                       std::to_string(conversion.shadersRefused) + " left as they were; " +
                       std::to_string(conversion.texturesMarkedReadable) + " of " +
                       std::to_string(conversion.texturesSeen) +
                       " block-compressed texture(s) marked readable (" +
                       std::to_string(conversion.texturesStreamed) + " streamed)";
  if (conversion.tessellationShadersUntranslated)
    conversion.message += "; " + std::to_string(conversion.tessellationShadersUntranslated) +
                          " shader(s) retain untranslated tessellation stages";
  return conversion;
}

ShaderMerge MergeShadersInto(std::string const& questPath, std::string const& donorPath,
                             std::vector<std::string> const& names, std::string const& destPath) {
  ShaderMerge merge;
  std::set<std::string> const wanted(names.begin(), names.end());

  // The donor's translated shaders, by name: body bytes, where its object
  // references sit in them, and the Unity version of the file they came from.
  struct DonorShader {
    std::vector<uint8_t> body;
    std::vector<size_t> pptrs;  // body-relative
    std::string unityVersion;
  };
  std::map<std::string, DonorShader> donors;
  std::map<std::string, std::string> donorProblems;
  {
    ArchiveHeader header;
    std::vector<DirectoryNode> nodes;
    std::vector<uint8_t> data;
    std::vector<TargetPlatformField> fields;
    Result result;
    if (!LoadAndScan(donorPath, header, nodes, data, fields, result)) {
      merge.status = result.status;
      merge.message = "the converted PC bundle could not be read: " + result.message;
      return merge;
    }
    for (auto const& node : nodes) {
      if (node.offset > data.size() || node.size > data.size() - node.offset) continue;
      uint8_t const* const nodeData = data.data() + node.offset;
      size_t const nodeSize = static_cast<size_t>(node.size);
      auto file = SerializedFileParse::InspectSerializedFile(nodeData, nodeSize);
      if (!file.isSerializedFile) continue;
      for (auto const& shader : file.shaders) {
        if (!wanted.contains(shader.name) || donors.contains(shader.name)) continue;
        bool runs = false;
        for (int32_t platform : shader.platforms) {
          if (SerializedFileParse::ShaderPlatformRunsOnQuest(platform)) runs = true;
        }
        if (!runs) {
          donorProblems[shader.name] = "it did not translate in the PC bundle";
          continue;
        }
        // A split build's plain variants are single-view, which the headset's
        // two-eye pass draws nothing with (0.14.8's merged kaleidoscope). The
        // donor has to be converted without the split.
        if (std::find(shader.keywordNames.begin(), shader.keywordNames.end(), "STEREO_MULTIVIEW_ON") !=
            shader.keywordNames.end()) {
          donorProblems[shader.name] = "the PC build was converted with the stereo split; merging needs one without";
          continue;
        }
        auto const decoded = SerializedFileParse::DecodeShaderPrograms(nodeData, nodeSize, shader);
        bool hasProgram = false;
        for (auto const& program : decoded.programs) {
          if (!program.raw) hasProgram = true;
        }
        if (!decoded.ok || !hasProgram) {
          donorProblems[shader.name] = "it has no programs in the PC bundle either";
          continue;
        }
        if (shader.bodyFileOffset > nodeSize || shader.bodySize > nodeSize - shader.bodyFileOffset) continue;
        DonorShader donor;
        donor.unityVersion = file.unityVersion;
        donor.body.assign(nodeData + shader.bodyFileOffset, nodeData + shader.bodyFileOffset + shader.bodySize);
        bool fits = true;
        for (size_t at : shader.pptrFileOffsets) {
          if (at < shader.bodyFileOffset || at - shader.bodyFileOffset + 12 > donor.body.size()) {
            fits = false;
            break;
          }
          donor.pptrs.push_back(at - shader.bodyFileOffset);
        }
        if (!fits) {
          donorProblems[shader.name] = "its object references could not be located";
          continue;
        }
        donorProblems.erase(shader.name);
        donors.emplace(shader.name, std::move(donor));
      }
    }
  }

  ArchiveHeader header;
  std::vector<DirectoryNode> nodes;
  std::vector<uint8_t> data;
  std::vector<TargetPlatformField> fields;
  Result result;
  if (!LoadAndScan(questPath, header, nodes, data, fields, result)) {
    merge.status = result.status;
    merge.message = "the Quest bundle could not be read: " + result.message;
    return merge;
  }
  std::set<std::string> handled;
  for (size_t index = 0; index < nodes.size(); index++) {
    if (nodes[index].offset > data.size() || nodes[index].size > data.size() - nodes[index].offset) continue;
    uint8_t const* const nodeData = data.data() + nodes[index].offset;
    size_t const nodeSize = static_cast<size_t>(nodes[index].size);
    auto file = SerializedFileParse::InspectSerializedFile(nodeData, nodeSize);
    if (!file.isSerializedFile) continue;
    std::vector<SerializedFileParse::ObjectEdit> edits;
    std::vector<std::string> editNames;
    for (auto const& shader : file.shaders) {
      if (!wanted.contains(shader.name) || handled.contains(shader.name)) continue;
      handled.insert(shader.name);
      auto donor = donors.find(shader.name);
      if (donor == donors.end()) {
        auto problem = donorProblems.find(shader.name);
        merge.skipped.push_back(shader.name + ": " +
                                (problem != donorProblems.end() ? problem->second : "not in the PC bundle"));
        continue;
      }
      if (donor->second.unityVersion != file.unityVersion) {
        merge.skipped.push_back(shader.name + ": the PC bundle was built with Unity " +
                                donor->second.unityVersion + ", the Quest bundle with " + file.unityVersion);
        continue;
      }
      // The donor's references name objects of the PC bundle. Built from the
      // same source, the Quest shader references the same things (its default
      // textures, its fallback) in the same order, so when the counts agree
      // the Quest shader's own references are carried over; otherwise they are
      // cleared, which loses a default texture but never points at the wrong
      // object.
      std::vector<uint8_t> body = donor->second.body;
      bool const sameReferences = shader.pptrFileOffsets.size() == donor->second.pptrs.size();
      for (size_t i = 0; i < donor->second.pptrs.size(); i++) {
        auto const at = body.begin() + static_cast<std::ptrdiff_t>(donor->second.pptrs[i]);
        size_t const from = sameReferences ? shader.pptrFileOffsets[i] : 0;
        if (sameReferences && from + 12 <= nodeSize) {
          std::copy_n(nodeData + from, 12, at);
        } else {
          std::fill_n(at, 12, 0);
        }
      }
      if (!sameReferences && !donor->second.pptrs.empty()) {
        merge.notes.push_back(shader.name + ": merged, but its " + std::to_string(donor->second.pptrs.size()) +
                                " object reference(s) were cleared (the Quest shader has " +
                                std::to_string(shader.pptrFileOffsets.size()) + ")");
      }
      edits.push_back({shader.pathID, std::move(body)});
      editNames.push_back(shader.name);
    }
    if (edits.empty()) continue;
    auto rewritten = SerializedFileParse::RewriteSerializedFile(nodeData, nodeSize, edits);
    if (!rewritten.ok) {
      merge.status = Status::Corrupt;
      merge.message = "could not rebuild '" + nodes[index].path + "': " + rewritten.message;
      return merge;
    }
    // Read the merged shaders back through the Quest file's own type tree: a
    // body that does not fit it must never reach Unity.
    auto check = SerializedFileParse::InspectSerializedFile(rewritten.data.data(), rewritten.data.size());
    for (auto const& name : editNames) {
      bool ok = false;
      for (auto const& shader : check.shaders) {
        if (shader.name != name) continue;
        for (int32_t platform : shader.platforms) {
          if (SerializedFileParse::ShaderPlatformRunsOnQuest(platform)) ok = true;
        }
        if (ok && !SerializedFileParse::DecodeShaderPrograms(rewritten.data.data(), rewritten.data.size(), shader).ok) {
          ok = false;
        }
      }
      if (!ok) {
        merge.status = Status::Corrupt;
        merge.message = "the merged '" + name + "' does not read back from the Quest bundle";
        return merge;
      }
    }
    if (!ReplaceNodeData(nodes, data, index, rewritten.data)) {
      merge.status = Status::Corrupt;
      merge.message = "could not relay the archive around a rebuilt '" + nodes[index].path + "'";
      return merge;
    }
    merge.merged += static_cast<int>(editNames.size());
    merge.mergedNames.insert(merge.mergedNames.end(), editNames.begin(), editNames.end());
  }
  for (auto const& name : wanted) {
    if (!handled.contains(name)) merge.skipped.push_back(name + ": not in the Quest bundle");
  }

  if (merge.merged == 0) {
    merge.status = Status::Corrupt;
    merge.message = "no shader could be merged";
    return merge;
  }
  if (!WriteConverted(destPath, header, nodes, data, result)) {
    merge.status = result.status;
    merge.message = result.message;
    return merge;
  }
  merge.status = Status::Success;
  merge.outputBytes = result.outputBytes;
  merge.message = "merged " + std::to_string(merge.merged) + " of " + std::to_string(wanted.size()) +
                  " shader(s) from the PC bundle into the Quest bundle";
  return merge;
}

ShaderScan ScanShaders(std::string const& bundlePath) {
  ShaderScan scan;
  ArchiveHeader header;
  std::vector<DirectoryNode> nodes;
  std::vector<uint8_t> data;
  Result result;

  FileSource source;
  if (!source.Open(bundlePath, result)) {
    scan.message = result.message.empty() ? "bundle unreadable" : result.message;
    return scan;
  }
  std::vector<StorageBlock> blocks;
  if (!ParseArchive(source, header, blocks, nodes, result) ||
      !ReadBlocks(source, header, blocks, data, result)) {
    scan.message = result.message.empty() ? "bundle could not be unpacked" : result.message;
    return scan;
  }

  std::set<int32_t> platforms;
  std::set<int32_t> programTypes;
  int shadersWithStageInfo = 0;
  for (auto const& node : nodes) {
    if (node.offset >= data.size()) continue;
    size_t const available = static_cast<size_t>(
        std::min<uint64_t>(node.size, data.size() - node.offset));
    auto file = SerializedFileParse::InspectSerializedFile(data.data() + node.offset, available);
    if (!file.isSerializedFile) continue;  // raw .resS payload node, not an error
    scan.serializedFiles++;
    if (scan.unityVersion.empty()) scan.unityVersion = file.unityVersion;
    if (!file.typeTreePresent) scan.typeTreeStripped = true;
    scan.shaderObjects += file.shaderObjectCount;
    for (auto const& shader : file.shaders) {
      bool needsSeparateEye = false;
      bool needsTessellation = false;
      bool hasGeometryStageReference = false;
      if (shader.parsedFormRead) {
        ++shadersWithStageInfo;
        needsSeparateEye = std::any_of(shader.programRefs.begin(), shader.programRefs.end(), [](auto const& ref) {
              return ref.stage == SerializedFileParse::kProgramStageGeometry ||
                     ref.stage == SerializedFileParse::kProgramStageHull || ref.stage == SerializedFileParse::kProgramStageDomain;
            });
        needsTessellation = std::any_of(shader.programRefs.begin(), shader.programRefs.end(), [](auto const& ref) {
          return ref.stage == SerializedFileParse::kProgramStageHull || ref.stage == SerializedFileParse::kProgramStageDomain;
        });
        hasGeometryStageReference = std::any_of(shader.programRefs.begin(), shader.programRefs.end(), [](auto const& ref) {
          return ref.stage == SerializedFileParse::kProgramStageGeometry;
        });
      }
      if (!shader.name.empty()) scan.shaderNames.push_back(shader.name);
      bool runsHere = false;
      for (int32_t platform : shader.platforms) {
        platforms.insert(platform);
        if (SerializedFileParse::ShaderPlatformRunsOnQuest(platform)) runsHere = true;
      }
      if (runsHere) scan.shadersRunnableOnQuest++;

      // Decompress and split the shader's program store. This is what turns
      // "the platform field says Direct3D" into "here are the N programs, and
      // here is what each one is" -- the difference between knowing conversion
      // is needed and being able to do it.
      auto decoded = SerializedFileParse::DecodeShaderPrograms(
          data.data() + node.offset, available, shader);
      if (!decoded.ok) scan.undecodableShaders++;
      StereoBindings::Mask bindings = 0;
      if (!decoded.ok || !shader.parsedFormRead || shader.platforms.size() != 1 || shader.programRefs.empty()) {
        bindings = StereoBindings::All;
      } else {
        std::map<uint32_t, StereoBindings::Mask> referenced;
        for (auto const& ref : shader.programRefs) {
          // Original DX11 entries remain in the archive, but the GLES player
          // cannot select them. Include every runnable GLES variant instead.
          if (!SerializedFileParse::GpuProgramIsGlslSource(ref.gpuProgramType)) continue;
          auto& required = referenced[ref.blobIndex];
          auto parameters = ref.parameters;
          bool parametersRead = !parameters.empty();
          if (ref.hasParameterBlob) {
            SerializedFileParse::ShaderSubProgram const* parameterBlob = nullptr;
            bool unique = true;
            for (auto const& program : decoded.programs) if (program.blobIndex == static_cast<int32_t>(ref.parameterBlobIndex)) {
              if (parameterBlob) unique = false;
              parameterBlob = &program;
            }
            SerializedFileParse::ProgramParameters fromBlob;
            parametersRead = unique && parameterBlob && parameterBlob->raw &&
                SerializedFileParse::ParseParameterBlob(shader.parameterSchema, parameterBlob->rawBytes.data(),
                                                       parameterBlob->rawBytes.size(), fromBlob);
            if (parametersRead) {
              if (auto names = shader.passNames.find({ref.subShader, ref.pass}); names != shader.passNames.end())
                fromBlob.ResolveNames(names->second);
              fromBlob.Merge(parameters);
              parameters = std::move(fromBlob);
            }
          }
          if (!parametersRead) required = StereoBindings::All;
          auto collect = [&](auto const& parameters) {
            for (auto const& parameter : parameters) {
              if (parameter.name.empty()) { required = StereoBindings::All; continue; }
              std::string_view name = parameter.name;
              if (name.starts_with(StereoBindings::MatrixPrefix)) name.remove_prefix(StereoBindings::MatrixPrefix.size());
              for (unsigned i = 0; i < StereoBindings::Names.size(); ++i)
                if (name == StereoBindings::Names[i]) required |= StereoBindings::Mask(1) << i;
            }
          };
          collect(parameters.vectors); collect(parameters.matrices); collect(parameters.textures);
          for (auto const& buffer : parameters.constantBuffers) { collect(buffer.vectors); collect(buffer.matrices); }
        }
        if (referenced.empty()) bindings = StereoBindings::All;
        for (auto [blob, required] : referenced) {
          SerializedFileParse::ShaderSubProgram const* found = nullptr;
          for (auto const& program : decoded.programs) if (!program.raw && program.blobIndex == static_cast<int32_t>(blob)) {
            if (found) { bindings = StereoBindings::All; break; }
            found = &program;
          }
          if (!found || found->code.empty() || !SerializedFileParse::GpuProgramIsGlslSource(found->programType)) { bindings = StereoBindings::All; break; }
          bindings |= StereoBindings::UsedByProgram(std::string_view(reinterpret_cast<char const*>(found->code.data()), found->code.size()), required);
        }
      }
      if (!shader.name.empty()) scan.stereoBindingMasks[shader.name] |= bindings;
      size_t realPrograms = 0;
      bool hasGeometryProgram = hasGeometryStageReference;
      for (auto const& program : decoded.programs) {
        if (!program.raw) realPrograms++;
        if (!program.raw && (program.programType == SerializedFileParse::kGpuProgramDX11HullSM50 ||
                             program.programType == SerializedFileParse::kGpuProgramDX11DomainSM50)) needsTessellation = true;
        // Check the store as well as pass references. An unused/legacy geometry
        // entry may survive even when pass metadata was incomplete or removed.
        if (!program.raw && (program.programType == SerializedFileParse::kGpuProgramDX11GeometrySM40 ||
            program.programType == SerializedFileParse::kGpuProgramDX11GeometrySM50 ||
            program.programType == SerializedFileParse::kGpuProgramDX11HullSM50 ||
            program.programType == SerializedFileParse::kGpuProgramDX11DomainSM50)) needsSeparateEye = true;
        if (!program.raw && (program.programType == SerializedFileParse::kGpuProgramDX11GeometrySM40 ||
            program.programType == SerializedFileParse::kGpuProgramDX11GeometrySM50)) hasGeometryProgram = true;
      }
      if (needsSeparateEye) scan.separateEyeShaderNames.push_back(shader.name);
      if (hasGeometryProgram && !shader.name.empty()) scan.geometryShaderNames.push_back(shader.name);
      if (needsTessellation) scan.tessellationShaderNames.push_back(shader.name.empty() ? "shader@" + std::to_string(shader.pathID) : shader.name);
      if (decoded.ok && realPrograms == 0 && !shader.name.empty()) scan.emptyShaderNames.push_back(shader.name);
      for (auto const& grab : shader.grabTextures)
        if (!grab.empty() && std::find(scan.grabTextureNames.begin(), scan.grabTextureNames.end(), grab) == scan.grabTextureNames.end())
          scan.grabTextureNames.push_back(grab);
      bool depthHere = false;
      bool depthNormalsHere = false;
      for (auto const& program : decoded.programs) {
        static constexpr std::string_view kDepth = "CameraDepthTexture";  // and _LastCameraDepthTexture
        static constexpr std::string_view kDepthNormals = "CameraDepthNormalsTexture";
        auto has = [](std::vector<uint8_t> const& bytes, std::string_view word) {
          return std::search(bytes.begin(), bytes.end(), word.begin(), word.end()) != bytes.end();
        };
        auto names = [&has](std::vector<uint8_t> const& bytes) { return has(bytes, kDepth); };
        if (!depthHere && (names(program.code) || names(program.rawBytes) || names(program.trailing))) {
          depthHere = true;
        }
        if (!depthNormalsHere && (has(program.code, kDepthNormals) || has(program.rawBytes, kDepthNormals) ||
                                  has(program.trailing, kDepthNormals))) {
          depthNormalsHere = true;
        }
      }
      if (depthNormalsHere) {
        // Depth-normals are drawn with the depth pass: it needs depth too.
        depthHere = true;
        scan.samplesDepthNormals = true;
        scan.depthNormalsShaderNames.push_back(shader.name.empty() ? std::string("?") : shader.name);
      }
      if (depthHere) {
        scan.samplesCameraDepth = true;
        scan.cameraDepthShaderNames.push_back(shader.name.empty() ? std::string("?") : shader.name);
      }
      int glslHere = 0;
      bool multiviewHere = false;
      for (auto const& program : decoded.programs) {
        if (program.raw || !SerializedFileParse::GpuProgramIsGlslSource(program.programType)) continue;
        static constexpr std::string_view kMultiview = "GL_OVR_multiview";
        glslHere++;
        if (std::search(program.code.begin(), program.code.end(), kMultiview.begin(), kMultiview.end()) !=
            program.code.end()) {
          multiviewHere = true;
        }
      }
      if (decoded.ok && glslHere > 0 && !multiviewHere && !shader.name.empty()) {
        scan.singleViewOnlyShaderNames.push_back(shader.name);
      }
      // A geometry stage the conversion moved into the vertex stage (0.15.55):
      // its renderers need their meshes prepared per triangle.
      if (decoded.ok && !shader.name.empty()) {
        static constexpr std::string_view kLowered = "vivify:lowered-triangle-geometry";
        for (auto const& program : decoded.programs) {
          if (program.raw || !SerializedFileParse::GpuProgramIsGlslSource(program.programType)) continue;
          if (std::search(program.code.begin(), program.code.end(), kLowered.begin(), kLowered.end()) !=
              program.code.end()) {
            scan.loweredGeometryShaderNames.push_back(shader.name);
            break;
          }
        }
        // V4 (docs/GEOMETRY_CPU_PATCH_V4.md): the marker carries the layout
        // the runtime expands each primitive to. One layout per shader; a
        // shader whose variants disagree is left unprepared.
        static constexpr std::string_view kLoweredV4 = "// vivify:lowered-geometry-v4 ";
        std::set<size_t> routedPrograms;  // a linked program sits in each of its stages' entries: count it once
        for (auto const& program : decoded.programs) {
          if (program.raw || !SerializedFileParse::GpuProgramIsGlslSource(program.programType)) continue;
          std::string_view const text(reinterpret_cast<char const*>(program.code.data()), program.code.size());
          size_t const at = text.find(kLoweredV4);
          if (at != std::string_view::npos) {
            size_t const end = text.find('\n', at);
            std::string signature(text.substr(at + kLoweredV4.size(),
                                              end == std::string_view::npos ? std::string_view::npos
                                                                            : end - at - kLoweredV4.size()));
            if (!signature.empty() && signature.back() == '\r') signature.pop_back();
            auto [it, added] = scan.loweredGeometryV4Layouts.emplace(shader.name, signature);
            if (!added && it->second != signature) it->second = "conflict";
          }
          if (text.find(Vivify::GeometryRouting::kTagPrefix) == std::string_view::npos ||
              !routedPrograms.insert(std::hash<std::string_view>{}(text)).second)
            continue;
          for (auto& decision : Vivify::GeometryRouting::ParseTags(text))
            scan.geometryRoutes[shader.name].push_back(std::move(decision));
        }
      }
      // Uniforms the GLSL declares as int (0.15.9): a material stores such a
      // property as a float, and the mod sets it as an integer too.
      if (decoded.ok && !shader.name.empty()) {
        for (auto const& program : decoded.programs) {
          if (program.raw || !SerializedFileParse::GpuProgramIsGlslSource(program.programType)) continue;
          std::string_view const text(reinterpret_cast<char const*>(program.code.data()), program.code.size());
          size_t at = 0;
          while ((at = text.find("uniform", at)) != std::string_view::npos) {
            size_t const lineEnd = std::min(text.find(';', at), text.find('\n', at));
            if (lineEnd == std::string_view::npos) break;
            std::string_view line = text.substr(at + 7, lineEnd - at - 7);
            at = lineEnd;
            auto trim = [](std::string_view v) {
              while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
              while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.remove_suffix(1);
              return v;
            };
            line = trim(line);
            for (std::string_view precision : {"highp ", "mediump ", "lowp "}) {
              if (line.rfind(precision, 0) == 0) line = trim(line.substr(precision.size()));
            }
            if (line.rfind("int ", 0) != 0 && line.rfind("int\t", 0) != 0) continue;
            std::string_view const name = trim(line.substr(4));
            if (!name.empty() && name.rfind("unity_", 0) != 0 && name.find_first_of(" [\t") == std::string_view::npos) {
              scan.intUniformNames[shader.name].emplace(name);
            }
          }
        }
      }
      // Every texture any of the shader's GLSL programs samples (0.15.10):
      // compared between a converted map's two-eye build and its single-view
      // build, it shows a shader whose two-eye code leaves a texture out.
      if (decoded.ok && !shader.name.empty()) {
        for (auto const& program : decoded.programs) {
          if (program.raw || !SerializedFileParse::GpuProgramIsGlslSource(program.programType)) continue;
          std::string_view const text(reinterpret_cast<char const*>(program.code.data()), program.code.size());
          size_t at = 0;
          while ((at = text.find("sampler", at)) != std::string_view::npos) {
            size_t const lineStart = text.rfind('\n', at) == std::string_view::npos ? 0 : text.rfind('\n', at) + 1;
            size_t const lineEnd = std::min(text.find(';', at), text.find('\n', at));
            at += 7;
            if (lineEnd == std::string_view::npos || text.substr(lineStart, at - lineStart).find("uniform") ==
                                                         std::string_view::npos) {
              continue;
            }
            size_t nameEnd = lineEnd;
            while (nameEnd > at && (text[nameEnd - 1] == ' ' || text[nameEnd - 1] == ']')) nameEnd--;
            size_t nameStart = nameEnd;
            while (nameStart > at && (std::isalnum(static_cast<unsigned char>(text[nameStart - 1])) ||
                                      text[nameStart - 1] == '_')) {
              nameStart--;
            }
            if (nameEnd > nameStart) {
              scan.samplerNamesByShader[shader.name].emplace(text.substr(nameStart, nameEnd - nameStart));
            }
          }
        }
      }
      // Textures the one-eye programs sample and no two-eye program does: the
      // shader's stereo variant leaves part of its effect out.
      if (decoded.ok && glslHere > 0 && multiviewHere && !shader.name.empty()) {
        std::set<std::string> mono, stereo;
        for (auto const& program : decoded.programs) {
          if (program.raw || !SerializedFileParse::GpuProgramIsGlslSource(program.programType)) continue;
          std::string_view const text(reinterpret_cast<char const*>(program.code.data()), program.code.size());
          bool const twoEye = text.find("GL_OVR_multiview") != std::string_view::npos;
          size_t at = 0;
          while ((at = text.find("sampler", at)) != std::string_view::npos) {
            size_t const lineStart = text.rfind('\n', at) == std::string_view::npos ? 0 : text.rfind('\n', at) + 1;
            size_t const lineEnd = std::min(text.find(';', at), text.find('\n', at));
            at += 7;
            if (lineEnd == std::string_view::npos || text.substr(lineStart, at - lineStart).find("uniform") ==
                                                         std::string_view::npos) {
              continue;
            }
            size_t nameEnd = lineEnd;
            while (nameEnd > at && (text[nameEnd - 1] == ' ' || text[nameEnd - 1] == ']')) nameEnd--;
            size_t nameStart = nameEnd;
            while (nameStart > at && (std::isalnum(static_cast<unsigned char>(text[nameStart - 1])) ||
                                      text[nameStart - 1] == '_')) {
              nameStart--;
            }
            if (nameEnd > nameStart) (twoEye ? stereo : mono).emplace(text.substr(nameStart, nameEnd - nameStart));
          }
        }
        for (auto const& name : mono) {
          if (!stereo.contains(name)) {
            scan.stereoDropsTextureShaderNames.push_back(shader.name);
            break;
          }
        }
      }
      for (auto const& program : decoded.programs) {
        scan.programs++;
        programTypes.insert(program.programType);
        if (SerializedFileParse::GpuProgramIsGlslSource(program.programType)) {
          scan.glslSourcePrograms++;
        } else {
          scan.binaryPrograms++;
        }
      }
    }
    if (scan.message.empty() && !file.message.empty()) scan.message = file.message;
  }

  scan.parsed = scan.serializedFiles > 0;
  scan.sceneStageInfoComplete = scan.parsed && !scan.typeTreeStripped && scan.shaderObjects > 0 &&
                                shadersWithStageInfo == scan.shaderObjects && scan.undecodableShaders == 0;
  scan.platforms.assign(platforms.begin(), platforms.end());
  std::sort(scan.tessellationShaderNames.begin(), scan.tessellationShaderNames.end());
  scan.tessellationShaderNames.erase(std::unique(scan.tessellationShaderNames.begin(), scan.tessellationShaderNames.end()), scan.tessellationShaderNames.end());
  scan.programTypes.assign(programTypes.begin(), programTypes.end());
  if (!scan.parsed && scan.message.empty()) {
    scan.message = "no SerializedFile found inside the archive";
  }
  return scan;
}

std::string DescribeShaderScan(ShaderScan const& scan) {
  if (!scan.parsed) return "shader scan failed: " + scan.message;
  std::string text = "unity=" + (scan.unityVersion.empty() ? std::string("?") : scan.unityVersion) +
                     " serializedFiles=" + std::to_string(scan.serializedFiles) +
                     " shaders=" + std::to_string(scan.shaderObjects) +
                     " runnableOnQuest=" + std::to_string(scan.shadersRunnableOnQuest) +
                     " platforms=[";
  for (size_t i = 0; i < scan.platforms.size(); i++) {
    if (i != 0) text += ", ";
    text += std::string(SerializedFileParse::ShaderPlatformName(scan.platforms[i])) + "(" +
            std::to_string(scan.platforms[i]) + ")";
  }
  text += "]";
  text += " programs=" + std::to_string(scan.programs) +
          " glslSource=" + std::to_string(scan.glslSourcePrograms) +
          " binary=" + std::to_string(scan.binaryPrograms) +
          " shadersWithTessellation=" + std::to_string(scan.tessellationShaderNames.size());
  if (!scan.programTypes.empty()) {
    text += " programTypes=[";
    for (size_t i = 0; i < scan.programTypes.size(); i++) {
      if (i != 0) text += ", ";
      text += std::string(SerializedFileParse::GpuProgramTypeName(scan.programTypes[i]));
    }
    text += "]";
  }
  if (scan.undecodableShaders > 0) {
    text += " undecodableShaders=" + std::to_string(scan.undecodableShaders);
  }
  if (scan.typeTreeStripped) text += " typeTree=stripped";
  if (!scan.message.empty()) text += " note='" + scan.message + "'";
  return text;
}

Result RepackBundle(std::string const& sourcePath, std::string const& destPath) {
  Result result;
  ArchiveHeader header;
  std::vector<DirectoryNode> nodes;
  std::vector<uint8_t> data;
  std::vector<TargetPlatformField> fields;
  if (!LoadAndScan(sourcePath, header, nodes, data, fields, result)) return result;

  int rebuilt = 0;
  for (size_t i = 0; i < nodes.size(); i++) {
    if (nodes[i].offset > data.size() || nodes[i].size > data.size() - nodes[i].offset) {
      result.status = Status::Corrupt;
      result.message = "directory node '" + nodes[i].path + "' points outside the unpacked data";
      return result;
    }
    size_t const available = static_cast<size_t>(nodes[i].size);
    auto rewritten = SerializedFileParse::RewriteSerializedFile(
        data.data() + nodes[i].offset, available, {});
    // A node that is not a serialized file is a raw .resS payload; leave it be.
    if (!rewritten.ok) continue;

    if (!ReplaceNodeData(nodes, data, i, rewritten.data)) {
      result.status = Status::Corrupt;
      result.message = "could not relay the archive around a rebuilt '" + nodes[i].path + "'";
      return result;
    }
    rebuilt++;
  }

  if (rebuilt == 0) {
    result.status = Status::Corrupt;
    result.message = "no SerializedFile inside the archive could be rebuilt";
    return result;
  }

  if (!WriteConverted(destPath, header, nodes, data, result)) return result;
  result.status = Status::Success;
  result.serializedFilesRetargeted = rebuilt;
  result.message = "rebuilt " + std::to_string(rebuilt) + " serialized file(s) through the rewriter";
  return result;
}

Result ConvertToAndroid(std::string const& sourcePath, std::string const& destPath) {
  Result result;
  ArchiveHeader header;
  std::vector<DirectoryNode> nodes;
  std::vector<uint8_t> data;
  std::vector<TargetPlatformField> fields;
  if (!LoadAndScan(sourcePath, header, nodes, data, fields, result)) return result;

  for (auto const& field : fields) {
    if (field.value == kBuildTargetAndroid) continue;
    WriteU32(data.data() + field.offset, static_cast<uint32_t>(kBuildTargetAndroid), field.bigEndian);
    result.serializedFilesRetargeted++;
  }
  if (result.serializedFilesRetargeted == 0) {
    result.status = Status::AlreadyAndroid;
    result.message = "every SerializedFile already targets Android";
    return result;
  }

  if (!WriteConverted(destPath, header, nodes, data, result)) return result;

  result.status = Status::Success;
  result.message = "retargeted " + std::to_string(result.serializedFilesRetargeted) + " of " +
                   std::to_string(result.serializedFilesSeen) + " serialized file(s) from " +
                   result.sourcePlatform + " to Android";
  return result;
}

}
