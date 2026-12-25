#include "VivifyBundleIntegrity.hpp"

#include <sys/stat.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include <vector>

#if defined(__aarch64__)
#include <arm_neon.h>
#include <sys/auxv.h>
#ifndef HWCAP_SHA2
#define HWCAP_SHA2 (1 << 6)
#endif
#endif

namespace Vivify::BundleIntegrity {
namespace {

constexpr uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

constexpr uint32_t kInitial[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                  0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

inline uint32_t Rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void SoftwareBlocks(uint32_t state[8], uint8_t const* data, size_t blocks) {
  uint32_t w[64];
  for (; blocks != 0; --blocks, data += 64) {
    for (int t = 0; t < 16; ++t)
      w[t] = (uint32_t(data[4 * t]) << 24) | (uint32_t(data[4 * t + 1]) << 16) | (uint32_t(data[4 * t + 2]) << 8) |
             uint32_t(data[4 * t + 3]);
    for (int t = 16; t < 64; ++t) {
      uint32_t const s0 = Rotr(w[t - 15], 7) ^ Rotr(w[t - 15], 18) ^ (w[t - 15] >> 3);
      uint32_t const s1 = Rotr(w[t - 2], 17) ^ Rotr(w[t - 2], 19) ^ (w[t - 2] >> 10);
      w[t] = w[t - 16] + s0 + w[t - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int t = 0; t < 64; ++t) {
      uint32_t const t1 = h + (Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25)) + ((e & f) ^ (~e & g)) + kK[t] + w[t];
      uint32_t const t2 = (Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
  }
}

#if defined(__aarch64__)
// The ARMv8 SHA-256 instructions: four rounds each, several times faster than
// the plain code on a Quest, so a few hundred MB bundle hashes in a fraction
// of a second.
__attribute__((target("sha2"))) void HardwareBlocks(uint32_t state[8], uint8_t const* data, size_t blocks) {
  uint32x4_t s0 = vld1q_u32(&state[0]);
  uint32x4_t s1 = vld1q_u32(&state[4]);
  for (; blocks != 0; --blocks, data += 64) {
    uint32x4_t const save0 = s0;
    uint32x4_t const save1 = s1;
    uint32x4_t msg[4];
    for (int i = 0; i < 4; ++i)
      msg[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 16 * i)));
    for (int i = 0; i < 16; ++i) {
      uint32x4_t const wk = vaddq_u32(msg[i & 3], vld1q_u32(&kK[4 * i]));
      // msg[i & 3] holds W[4i..4i+3]; it becomes W[4i+16..4i+19].
      if (i < 12)
        msg[i & 3] = vsha256su1q_u32(vsha256su0q_u32(msg[i & 3], msg[(i + 1) & 3]), msg[(i + 2) & 3],
                                     msg[(i + 3) & 3]);
      uint32x4_t const abcd = s0;
      s0 = vsha256hq_u32(s0, s1, wk);
      s1 = vsha256h2q_u32(s1, abcd, wk);
    }
    s0 = vaddq_u32(s0, save0);
    s1 = vaddq_u32(s1, save1);
  }
  vst1q_u32(&state[0], s0);
  vst1q_u32(&state[4], s1);
}
#endif

std::atomic<bool> gForceSoftware{false};
std::atomic<bool> gEnabled{true};

bool HardwareChecked() {
#if defined(__aarch64__)
  static bool const ok = [] {
    if ((getauxval(AT_HWCAP) & HWCAP_SHA2) == 0) return false;
    // Checked against the plain code before it is trusted with a bundle.
    std::vector<uint8_t> sample(64 * 7);
    for (size_t i = 0; i < sample.size(); ++i) sample[i] = uint8_t(i * 131 + 7);
    uint32_t hw[8], sw[8];
    std::memcpy(hw, kInitial, sizeof hw);
    std::memcpy(sw, kInitial, sizeof sw);
    HardwareBlocks(hw, sample.data(), 7);
    SoftwareBlocks(sw, sample.data(), 7);
    return std::memcmp(hw, sw, sizeof hw) == 0;
  }();
  return ok;
#else
  return false;
#endif
}

// Session cache: files that matched their record, by path, with the stamp
// they had then.
std::mutex gCacheMutex;
std::unordered_map<std::string, std::pair<FileStamp, std::string>> gVerified;

void Remember(std::string const& path, FileStamp stamp, std::string const& hash) {
  std::lock_guard lock(gCacheMutex);
  gVerified[path] = {stamp, hash};
}

bool IsHex64(std::string const& text) {
  if (text.size() != 64) return false;
  for (char c : text)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

bool WriteRecord(std::string const& bundlePath, std::string const& hash, FileStamp stamp) {
  std::string const path = RecordPath(bundlePath);
  std::string const part = path + ".part";
  {
    std::ofstream out(part, std::ios::out | std::ios::trunc);
    if (!out) return false;
    out << "sha256 " << hash << " " << stamp.size << " " << stamp.mtimeNs << "\n";
    out.close();
    if (!out.good()) {
      std::error_code ec;
      std::filesystem::remove(part, ec);
      return false;
    }
  }
  std::error_code rmEc;
  std::filesystem::remove(path, rmEc);
  std::error_code ec;
  std::filesystem::rename(part, path, ec);
  if (ec) {
    // Android 14 FUSE (/sdcard) can refuse rename over an entry; write directly.
    std::ofstream direct(path, std::ios::out | std::ios::trunc);
    bool ok = false;
    if (direct) {
      direct << "sha256 " << hash << " " << stamp.size << " " << stamp.mtimeNs << "\n";
      direct.close();
      ok = direct.good();
    }
    std::error_code cleanupEc;
    std::filesystem::remove(part, cleanupEc);
    return ok;
  }
  return true;
}

}  // namespace

Sha256::Sha256() { std::memcpy(_state, kInitial, sizeof _state); }

void Sha256::Block(uint8_t const* block, size_t blocks) {
#if defined(__aarch64__)
  if (!gForceSoftware.load(std::memory_order_relaxed) && HardwareChecked()) {
    HardwareBlocks(_state, block, blocks);
    return;
  }
#endif
  SoftwareBlocks(_state, block, blocks);
}

void Sha256::Update(void const* data, size_t length) {
  auto const* bytes = static_cast<uint8_t const*>(data);
  _length += length;
  if (_buffered != 0) {
    size_t const take = std::min(length, sizeof _buffer - _buffered);
    std::memcpy(_buffer + _buffered, bytes, take);
    _buffered += take;
    bytes += take;
    length -= take;
    if (_buffered < sizeof _buffer) return;
    Block(_buffer, 1);
    _buffered = 0;
  }
  if (length >= 64) {
    size_t const blocks = length / 64;
    Block(bytes, blocks);
    bytes += blocks * 64;
    length -= blocks * 64;
  }
  if (length != 0) {
    std::memcpy(_buffer, bytes, length);
    _buffered = length;
  }
}

std::array<uint8_t, 32> Sha256::Finish() {
  uint64_t const bits = _length * 8;
  uint8_t pad[72] = {0x80};
  size_t const padLength = (_buffered < 56 ? 56 : 120) - _buffered;
  Update(pad, padLength);
  uint8_t lengthBytes[8];
  for (int i = 0; i < 8; ++i) lengthBytes[i] = uint8_t(bits >> (56 - 8 * i));
  Update(lengthBytes, 8);
  std::array<uint8_t, 32> digest{};
  for (int i = 0; i < 8; ++i)
    for (int j = 0; j < 4; ++j) digest[4 * i + j] = uint8_t(_state[i] >> (24 - 8 * j));
  return digest;
}

std::array<uint8_t, 32> Sha256Of(void const* data, size_t length) {
  Sha256 sha;
  sha.Update(data, length);
  return sha.Finish();
}

std::string ToHex(std::array<uint8_t, 32> const& digest) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string hex(64, '0');
  for (size_t i = 0; i < digest.size(); ++i) {
    hex[2 * i] = kDigits[digest[i] >> 4];
    hex[2 * i + 1] = kDigits[digest[i] & 15];
  }
  return hex;
}

bool UsingHardwareSha() { return !gForceSoftware.load() && HardwareChecked(); }

void ForceSoftwareSha(bool force) { gForceSoftware.store(force); }

std::optional<std::string> HashFile(std::string const& path) {
  std::FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) return std::nullopt;
  Sha256 sha;
  std::vector<uint8_t> buffer(1 << 20);
  bool failed = false;
  for (;;) {
    size_t const got = std::fread(buffer.data(), 1, buffer.size(), file);
    if (got != 0) sha.Update(buffer.data(), got);
    if (got < buffer.size()) {
      failed = std::ferror(file) != 0;
      break;
    }
  }
  std::fclose(file);
  if (failed) return std::nullopt;
  return ToHex(sha.Finish());
}

std::optional<FileStamp> StampOf(std::string const& path) {
  struct stat info {};
  if (::stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) return std::nullopt;
  FileStamp stamp;
  stamp.size = uint64_t(info.st_size);
#if defined(__APPLE__)
  stamp.mtimeNs = int64_t(info.st_mtimespec.tv_sec) * 1000000000 + info.st_mtimespec.tv_nsec;
#else
  stamp.mtimeNs = int64_t(info.st_mtim.tv_sec) * 1000000000 + info.st_mtim.tv_nsec;
#endif
  return stamp;
}

std::string RecordPath(std::string const& bundlePath) { return bundlePath + ".sha256"; }

std::optional<Record> ReadRecord(std::string const& bundlePath) {
  std::ifstream in(RecordPath(bundlePath));
  if (!in) return std::nullopt;
  std::string kind;
  Record record;
  if (!(in >> kind >> record.sha256 >> record.stamp.size >> record.stamp.mtimeNs)) return std::nullopt;
  if (kind != "sha256" || !IsHex64(record.sha256)) return std::nullopt;
  return record;
}

bool RecordFile(std::string const& bundlePath) {
  auto const before = StampOf(bundlePath);
  if (!before) return false;
  auto const hash = HashFile(bundlePath);
  auto const after = StampOf(bundlePath);
  // Rewritten while it was being read: whatever was hashed is not the file.
  if (!hash || !after || !(*before == *after)) return false;
  if (!WriteRecord(bundlePath, *hash, *after)) return false;
  Remember(bundlePath, *after, *hash);
  return true;
}

bool RecordWrittenFile(std::string const& bundlePath, void const* data, size_t length) {
  std::string const expected = ToHex(Sha256Of(data, length));
  auto const stamp = StampOf(bundlePath);
  if (!stamp || stamp->size != length) return false;
  auto const onDisk = HashFile(bundlePath);
  if (!onDisk || *onDisk != expected) return false;
  auto const after = StampOf(bundlePath);
  if (!after || !(*after == *stamp)) return false;
  if (!WriteRecord(bundlePath, expected, *stamp)) return false;
  Remember(bundlePath, *stamp, expected);
  return true;
}

void Forget(std::string const& bundlePath) {
  std::error_code ec;
  std::filesystem::remove(RecordPath(bundlePath), ec);
  std::lock_guard lock(gCacheMutex);
  gVerified.erase(bundlePath);
}

char const* StatusName(Status status) {
  switch (status) {
    case Status::Ok: return "ok";
    case Status::Recorded: return "recorded";
    case Status::Rerecorded: return "re-recorded";
    case Status::Mismatch: return "mismatch";
    case Status::Missing: return "missing";
    case Status::Unreadable: return "unreadable";
  }
  return "?";
}

Result Verify(std::string const& bundlePath) {
  Result result;
  auto const stamp = StampOf(bundlePath);
  if (!stamp) {
    result.status = Status::Missing;
    return result;
  }
  if (!gEnabled.load()) {
    result.status = Status::Ok;
    return result;
  }
  {
    std::lock_guard lock(gCacheMutex);
    auto const found = gVerified.find(bundlePath);
    if (found != gVerified.end() && found->second.first == *stamp) {
      result.status = Status::Ok;
      result.expected = result.actual = found->second.second;
      return result;
    }
  }
  auto const record = ReadRecord(bundlePath);
  auto const hash = HashFile(bundlePath);
  result.hashed = true;
  if (!hash) {
    result.status = Status::Unreadable;
    return result;
  }
  result.actual = *hash;
  auto const after = StampOf(bundlePath);
  // Written to while it was read (a conversion or download finishing): what
  // was read says nothing, so it is neither recorded nor called damaged.
  if (!after || !(*after == *stamp)) {
    result.status = Status::Unreadable;
    return result;
  }
  if (!record) {
    WriteRecord(bundlePath, *hash, *stamp);
    result.status = Status::Recorded;
    Remember(bundlePath, *stamp, *hash);
    return result;
  }
  result.expected = record->sha256;
  if (record->sha256 == *hash) {
    // Same bytes, touched (copied, restored): the record takes the new time.
    if (!(record->stamp == *stamp)) WriteRecord(bundlePath, *hash, *stamp);
    result.status = Status::Ok;
    Remember(bundlePath, *stamp, *hash);
    return result;
  }
  if (!(record->stamp == *stamp)) {
    // Rewritten since: a new file, recorded as it is now.
    WriteRecord(bundlePath, *hash, *stamp);
    result.status = Status::Rerecorded;
    Remember(bundlePath, *stamp, *hash);
    return result;
  }
  result.status = Status::Mismatch;
  return result;
}

void SetEnabled(bool enabled) { gEnabled.store(enabled); }

bool Enabled() { return gEnabled.load(); }

}  // namespace Vivify::BundleIntegrity
