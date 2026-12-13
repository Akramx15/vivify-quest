#pragma once

// SHA-256 corruption protection for asset bundles (0.16.12), kept free of
// Unity so the host tests (tools/bundleintegrity) can check it.
//
// Every bundle Vivify loads has a record beside it, "<bundle>.sha256": its
// SHA-256, size and modification time. A bundle Vivify writes (a download, a
// conversion) is recorded when it is written; one it finds (a map's own
// bundle) is recorded the first time it is seen. Before a bundle is used it
// is checked against its record. A bundle that hashes differently from its
// record while its size and time say nothing rewrote it is damaged (a write cut
// short, a bad flash block, a copy that went wrong), and is not loaded: Unity
// on Quest can take the game down on a damaged bundle instead of failing.
//
// A file checked once this session is not hashed again unless its size or
// time change, so a map is hashed once per launch. A file whose size or time
// changed was rewritten (a map updated, a conversion redone by a path that
// does not record), and is recorded again: damage leaves both as they were.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Vivify::BundleIntegrity {

// ---- SHA-256 (FIPS 180-4) --------------------------------------------------
class Sha256 {
 public:
  Sha256();
  void Update(void const* data, size_t length);
  std::array<uint8_t, 32> Finish();

 private:
  void Block(uint8_t const* block, size_t blocks);
  uint32_t _state[8];
  uint8_t _buffer[64];
  size_t _buffered = 0;
  uint64_t _length = 0;
};

std::array<uint8_t, 32> Sha256Of(void const* data, size_t length);
std::string ToHex(std::array<uint8_t, 32> const& digest);
// Whether the ARMv8 SHA-256 instructions are in use (checked against the plain
// code on first use; never used if they disagree).
bool UsingHardwareSha();
// For the host tests: the plain code only.
void ForceSoftwareSha(bool force);

// Hex SHA-256 of a whole file, read in 1 MB blocks. Empty if it cannot be read.
std::optional<std::string> HashFile(std::string const& path);

// ---- Records ---------------------------------------------------------------
struct FileStamp {
  uint64_t size = 0;
  int64_t mtimeNs = 0;
  bool operator==(FileStamp const&) const = default;
};
std::optional<FileStamp> StampOf(std::string const& path);

struct Record {
  std::string sha256;  // 64 lower-case hex digits
  FileStamp stamp;
};

std::string RecordPath(std::string const& bundlePath);
std::optional<Record> ReadRecord(std::string const& bundlePath);

// Hashes the file and writes its record (written beside it and renamed into
// place). False if the file cannot be read or the record not written.
bool RecordFile(std::string const& bundlePath);
// The same for a file just written from `data`: the bytes are hashed in
// memory and the file is read back and must hash the same, so a write that
// went wrong is caught. False (and no record) if it does not.
bool RecordWrittenFile(std::string const& bundlePath, void const* data, size_t length);
// Removes the record and forgets the file for this session.
void Forget(std::string const& bundlePath);

enum class Status {
  Ok,          // matches its record
  Recorded,    // had no record (first sight, or written before 0.16.12); recorded now
  Rerecorded,  // rewritten since it was recorded (a map updated, a conversion redone); recorded again
  Mismatch,    // damaged: hashes differently from its record
  Missing,     // no such file
  Unreadable,  // could not be read
};
char const* StatusName(Status status);
// Whether the bundle may be loaded.
inline bool Usable(Status status) {
  return status == Status::Ok || status == Status::Recorded || status == Status::Rerecorded;
}

struct Result {
  Status status = Status::Missing;
  std::string expected;  // the record's hash, when there was one
  std::string actual;    // the file's hash, when it was hashed
  bool hashed = false;   // false when this session had already checked it
};

// A bundle whose size or time changed since its record was rewritten, and is
// recorded again; one whose size and time did not change must hash the same.
Result Verify(std::string const& bundlePath);

// Turns the checks off (Verify answers Ok without reading) and on.
void SetEnabled(bool enabled);
bool Enabled();

}  // namespace Vivify::BundleIntegrity
