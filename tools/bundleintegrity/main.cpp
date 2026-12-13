// Host tests for src/VivifyBundleIntegrity.cpp. Build and run with:
//   g++ -std=c++20 -O1 -g -fsanitize=address,undefined -I include -o /tmp/bundleintegrity \
//       tools/bundleintegrity/main.cpp src/VivifyBundleIntegrity.cpp && /tmp/bundleintegrity
#include "VivifyBundleIntegrity.hpp"

#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace bi = Vivify::BundleIntegrity;

namespace {

int failures = 0;
int passes = 0;

void Check(bool ok, std::string const& what) {
  if (ok) {
    passes++;
    return;
  }
  failures++;
  std::printf("FAIL %s\n", what.c_str());
}

std::string Hex(std::string const& text) { return bi::ToHex(bi::Sha256Of(text.data(), text.size())); }

void WriteFile(std::string const& path, std::string const& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), std::streamsize(bytes.size()));
}

// Moves a file's time on, so a rewrite of the same size is seen as one.
void Touch(std::string const& path, int seconds) {
  auto const now = std::filesystem::last_write_time(path);
  std::filesystem::last_write_time(path, now + std::chrono::seconds(seconds));
}

void Vectors() {
  // FIPS 180-4 / NIST examples.
  Check(Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "empty");
  Check(Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "abc");
  Check(Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
        "448 bits");
  Check(Hex("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrst"
            "nopqrstu") == "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1",
        "896 bits");
  std::string const million(1000000, 'a');
  Check(Hex(million) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", "million a");
  // Fed in uneven pieces, the same answer.
  std::mt19937 random(12345);
  std::string data(70000, '\0');
  for (auto& c : data) c = char(random());
  std::string const whole = Hex(data);
  for (int trial = 0; trial < 20; ++trial) {
    bi::Sha256 sha;
    size_t at = 0;
    while (at < data.size()) {
      size_t const take = std::min<size_t>(data.size() - at, random() % 200);
      sha.Update(data.data() + at, take);
      at += take;
    }
    Check(bi::ToHex(sha.Finish()) == whole, "pieces " + std::to_string(trial));
  }
  // Every length around the padding boundary against one-shot.
  for (size_t length = 0; length < 200; ++length) {
    bi::Sha256 sha;
    for (size_t i = 0; i < length; ++i) sha.Update(&data[i], 1);
    Check(bi::ToHex(sha.Finish()) == bi::ToHex(bi::Sha256Of(data.data(), length)), "length " + std::to_string(length));
  }
}

void Records(std::string const& dir) {
  std::string const owned = dir + "/converted.vivify";
  std::string const map = dir + "/bundleAndroid2021.vivify";
  std::string const content = "UnityFS" + std::string(300000, 'x');

  Check(bi::Verify(dir + "/none").status == bi::Status::Missing, "missing");

  // Written by Vivify and recorded.
  WriteFile(owned, content);
  Check(bi::RecordWrittenFile(owned, content.data(), content.size()), "record written");
  auto record = bi::ReadRecord(owned);
  Check(record && record->sha256 == Hex(content) && record->stamp.size == content.size(), "record contents");
  auto result = bi::Verify(owned);
  Check(result.status == bi::Status::Ok && !result.hashed, "verified from the session cache");

  // A write that went wrong: what was written is not what was meant.
  WriteFile(owned + ".2", content.substr(0, 1000));
  Check(!bi::RecordWrittenFile(owned + ".2", content.data(), content.size()), "short write refused");
  Check(!bi::ReadRecord(owned + ".2"), "short write not recorded");
  std::string flipped = content;
  flipped[5000] ^= 1;
  WriteFile(owned + ".3", flipped);
  Check(!bi::RecordWrittenFile(owned + ".3", content.data(), content.size()), "flipped write refused");

  // Rewritten without a record (a conversion path that does not record):
  // recorded again, not called damaged.
  bi::Forget(owned);
  WriteFile(owned, content);
  Check(bi::RecordFile(owned), "record file");
  WriteFile(owned, content + "rewritten");
  Touch(owned, 3);
  result = bi::Verify(owned);
  Check(result.status == bi::Status::Rerecorded && bi::Usable(result.status), "rewritten is recorded again");

  // The same damage with the record's size and time left as they were
  // (bit rot): damaged whoever wrote it.
  WriteFile(map, content);
  Check(bi::RecordFile(map), "record map bundle");
  auto const stamp = bi::StampOf(map);
  {
    std::fstream io(map, std::ios::in | std::ios::out | std::ios::binary);
    io.seekp(777);
    io.put('#');
  }
  std::filesystem::last_write_time(map, std::filesystem::file_time_type(std::chrono::nanoseconds(stamp->mtimeNs)));
  // stat's clock and file_time_type's may not share an epoch: write the
  // record with the stamp the file has now, to stand for "unchanged".
  {
    auto const now = bi::StampOf(map);
    std::ofstream out(bi::RecordPath(map), std::ios::trunc);
    out << "sha256 " << Hex(content) << " " << now->size << " " << now->mtimeNs << "\n";
  }
  bi::Forget(map + ".nothing");
  result = bi::Verify(map);
  Check(result.status == bi::Status::Mismatch, "a bundle damaged in place is damaged");
  Check(!bi::Usable(result.status), "damaged is not usable");

  // A map's bundle replaced (map updated): recorded again.
  WriteFile(map, content + "more");
  Touch(map, 5);
  result = bi::Verify(map);
  Check(result.status == bi::Status::Rerecorded, "a replaced map bundle is recorded again");
  Check(bi::ReadRecord(map) && bi::ReadRecord(map)->sha256 == Hex(content + "more"), "new record");
  Check(bi::Verify(map).status == bi::Status::Ok, "and then matches");

  // First sight: recorded.
  std::string const fresh = dir + "/fresh.vivify";
  WriteFile(fresh, "UnityFS fresh");
  result = bi::Verify(fresh);
  Check(result.status == bi::Status::Recorded && bi::ReadRecord(fresh).has_value(), "first sight recorded");

  // Same bytes, new time (copied back): fine, the record takes the time.
  bi::Forget(fresh);
  Check(bi::RecordFile(fresh), "record fresh");
  Touch(fresh, 7);
  // A new session: drop the cache entry but keep the record.
  {
    auto const keep = bi::ReadRecord(fresh);
    bi::Forget(fresh);
    std::ofstream out(bi::RecordPath(fresh), std::ios::trunc);
    out << "sha256 " << keep->sha256 << " " << keep->stamp.size << " " << keep->stamp.mtimeNs << "\n";
  }
  Check(bi::Verify(fresh).status == bi::Status::Ok, "same bytes, new time");
  Check(bi::ReadRecord(fresh)->stamp == *bi::StampOf(fresh), "record takes the new time");

  // A broken record is no record.
  WriteFile(bi::RecordPath(fresh), "sha256 nothex 1 2\n");
  bi::Forget(fresh + ".x");
  Check(!bi::ReadRecord(fresh), "broken record ignored");

  // Checks off: everything present is Ok, nothing read.
  bi::SetEnabled(false);
  Check(bi::Verify(owned).status == bi::Status::Ok, "off");
  Check(bi::Verify(dir + "/none").status == bi::Status::Missing, "off, missing");
  bi::SetEnabled(true);
  Check(bi::Verify(map).status == bi::Status::Ok, "on again");

  // A large file hashes the same through the file reader.
  std::string big(3 * (1 << 20) + 17, '\0');
  std::mt19937 random(7);
  for (auto& c : big) c = char(random());
  WriteFile(dir + "/big", big);
  Check(bi::HashFile(dir + "/big") == Hex(big), "file reader");
}

}  // namespace

int main() {
  Vectors();
  std::string const dir =
      (std::filesystem::temp_directory_path() / ("bundleintegrity-" + std::to_string(::getpid()))).string();
  std::filesystem::create_directories(dir);
  Records(dir);
  std::filesystem::remove_all(dir);
  std::printf("bundle integrity: %d passed, %d failed (hardware SHA: %s)\n", passes, failures,
              bi::UsingHardwareSha() ? "yes" : "no");
  return failures == 0 ? 0 : 1;
}
