#include "VivifyTextureCameraBudget.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "VivifyCompat.hpp"
#include "VivifyRuntimeInternal.hpp"
#include "UnityEngine/Camera.hpp"
#include "UnityEngine/RenderTexture.hpp"
#include "UnityEngine/SystemInfo.hpp"

namespace Vivify::TextureCameraBudget {
namespace {
struct Entry {
  SafePtrUnity<UnityEngine::Camera> camera;
  bool offByUs = false;  // turned off by the budget
};
std::vector<Entry> gCameras;  // oldest first
size_t gRotation = 0;
bool gReported = false;
bool gHalfReported = false;
int gHalved = 0;

bool Quest2OrOlder() {
  static int const cached = [] {
    std::string model = ToStdString(UnityEngine::SystemInfo::get_deviceModel());
    // "Oculus Quest" is the first Quest; "Oculus Quest 2" the second.
    return (model == "Oculus Quest" || model.find("Quest 2") != std::string::npos) ? 1 : 0;
  }();
  return cached == 1;
}

// Cameras drawing every frame, and how many of the rest take a turn each frame
// (0.17.1: Quest 2 from 4 and 2 to 3 and 1; it still went down on End Times).
int Newest() { return Quest2OrOlder() ? 3 : 8; }
int Rotating() { return Quest2OrOlder() ? 1 : 4; }
// Past this many cameras on, the oldest stop taking turns and keep their last
// picture: End Times reaches 314.
int Participating() { return Quest2OrOlder() ? 32 : 96; }
constexpr int kHalfSizeAbove = 16;

// ---- memory (0.17.1) ---------------------------------------------------------
// What Android has left and what the game holds, every 5 s of a level with
// texture cameras: a Quest 2 crash left no sign of whether memory ran out.
// Under kLowMemoryMb, the stopped cameras' textures are given up (their screens
// go dark) before Android ends the game for memory.
constexpr long kLowMemoryMb = 450;
std::chrono::steady_clock::time_point gNextMemoryCheck{};
long gLastLoggedRssMb = 0;
bool gReleasedForMemory = false;
bool gLoggedZeroRelease = false;

long ReadKb(char const* path, char const* key) {
  FILE* file = std::fopen(path, "r");
  if (!file) return -1;
  char line[256];
  long value = -1;
  size_t const keyLength = std::strlen(key);
  while (std::fgets(line, sizeof line, file)) {
    if (std::strncmp(line, key, keyLength) == 0) {
      value = std::strtol(line + keyLength, nullptr, 10);
      break;
    }
  }
  std::fclose(file);
  return value;
}

bool IsOverlayCamera(UnityEngine::Camera* camera) {
  if (!IsManagedAlive(camera)) return false;
  auto go = camera->get_gameObject().unsafe_ptr();
  if (IsManagedAlive(go)) {
    std::string const name = ToStdString(go->get_name());
    if (name.find("DesktopUI") != std::string::npos || name.find("OverlayUI") != std::string::npos ||
        name.find("DesktopHUD") != std::string::npos) {
      return true;
    }
  }
  auto* texture = camera->get_targetTexture().unsafePtr();
  if (IsManagedAlive(texture)) {
    std::string const rtName = ToStdString(texture->get_name());
    if (rtName.find("DesktopUI") != std::string::npos || rtName.find("OverlayUI") != std::string::npos ||
        rtName.find("DesktopHUD") != std::string::npos) {
      return true;
    }
  }
  return false;
}

void HalveTexture(UnityEngine::Camera* camera) {
  if (IsOverlayCamera(camera)) return;
  auto* texture = camera->get_targetTexture().unsafePtr();
  if (!IsManagedAlive(texture)) return;
  // Never Release() or resize already-created, in-flight RenderTextures:
  // Unity worker threads may still reference them (crashed libunity +0xefbe08).
  if (texture->IsCreated()) return;
  int const width = texture->get_width(), height = texture->get_height();
  // Small textures (and already halved ones) stay as they are.
  if (width * height <= 512 * 512) return;
  texture->set_width(std::max(1, width / 2));
  texture->set_height(std::max(1, height / 2));
  gHalved++;
  if (!gHalfReported) {
    gHalfReported = true;
    PaperLogger.info("Vivify map cameras: new texture cameras draw at half size ({}x{} -> {}x{}){}", width, height,
                     width / 2, height / 2, Quest2OrOlder() ? " on this headset" : ": more than 16 of them");
  }
}
}  // namespace

void Register(UnityEngine::Camera* camera) {
  if (!IsManagedAlive(camera) || IsOverlayCamera(camera)) return;
  for (auto const& entry : gCameras) {
    auto* existing = entry.camera ? entry.camera.ptr() : nullptr;
    if (existing == camera) return;
  }
  int live = 0;
  int active = 0;
  for (auto const& entry : gCameras) {
    auto* existing = entry.camera ? entry.camera.ptr() : nullptr;
    if (!IsManagedAlive(existing)) continue;
    live++;
    if (entry.offByUs || existing->get_enabled()) active++;
  }
  Entry next;
  next.camera = camera;
  if (Quest2OrOlder() || live + 1 > kHalfSizeAbove) {
    HalveTexture(camera);
  }
  int const budget = Newest() + Rotating();
  if (camera->get_enabled()) {
    if (active >= budget) {
      camera->set_enabled(false);
      next.offByUs = true;
    }
  }
  gCameras.push_back(std::move(next));
}

void CheckMemory(std::vector<Entry>& cameras, std::vector<size_t> const& on, size_t frozen) {
  auto const now = std::chrono::steady_clock::now();
  if (now < gNextMemoryCheck) return;
  gNextMemoryCheck = now + std::chrono::seconds(5);
  long const availableMb = ReadKb("/proc/meminfo", "MemAvailable:") / 1024;
  long const rssMb = ReadKb("/proc/self/status", "VmRSS:") / 1024;
  if (availableMb < 0 || rssMb < 0) return;
  bool const low = availableMb < 1200;
  if (low || rssMb - gLastLoggedRssMb >= 200) {
    gLastLoggedRssMb = rssMb;
    PaperLogger.info("Vivify memory: {} MB available, game holds {} MB; {} texture camera(s) live", availableMb,
                     rssMb, cameras.size());
  }
  if (availableMb >= kLowMemoryMb || gReleasedForMemory) return;
  // Do NOT Release() or HalveTexture() already-created RenderTextures here:
  // in-flight URP worker threads may still reference them (End Times SIGSEGV).
  // Newly registered cameras beyond kHalfSizeAbove are already halved before Create().
  if (!gLoggedZeroRelease) {
    gLoggedZeroRelease = true;
    PaperLogger.warn("Vivify memory: only {} MB left; skipping live RenderTexture Release/resize to keep worker "
                     "threads safe (on={}, budget={}, frozen={})",
                     availableMb, on.size(), Newest() + Rotating(), frozen);
  }
}

void Tick() {
  if (gCameras.empty()) return;
  // Drop destroyed cameras without churning enabled state on surviving ones.
  std::vector<Entry> alive;
  alive.reserve(gCameras.size());
  for (auto& entry : gCameras) {
    auto* cam = entry.camera ? entry.camera.ptr() : nullptr;
    if (!IsManagedAlive(cam)) continue;
    alive.push_back(std::move(entry));
  }
  gCameras.swap(alive);
  // Cameras the map wants on include those we temporarily turned off last tick.
  std::vector<size_t> on;
  for (size_t i = 0; i < gCameras.size(); i++) {
    auto* cam = gCameras[i].camera ? gCameras[i].camera.ptr() : nullptr;
    if (!IsManagedAlive(cam)) continue;
    if (gCameras[i].offByUs || cam->get_enabled()) on.push_back(i);
  }
  int const newest = Newest(), rotating = Rotating();
  // The oldest past the participating limit stay off for good this frame.
  size_t const frozen = on.size() > static_cast<size_t>(Participating())
                            ? on.size() - static_cast<size_t>(Participating()) : 0;
  CheckMemory(gCameras, on, frozen);
  if (static_cast<int>(on.size()) <= newest + rotating) {
    for (size_t idx : on) {
      auto& entry = gCameras[idx];
      if (!entry.offByUs) continue;
      auto* cam = entry.camera ? entry.camera.ptr() : nullptr;
      if (IsManagedAlive(cam)) cam->set_enabled(true);
      entry.offByUs = false;
    }
    return;
  }
  size_t const older = on.size() - static_cast<size_t>(newest) - frozen;
  // The newest keep drawing; of the older ones, `rotating` take this frame.
  std::vector<bool> keep(on.size(), false);
  for (size_t k = frozen + older; k < on.size(); k++) keep[k] = true;
  if (older > 0) {
    for (int r = 0; r < rotating; r++) keep[frozen + (gRotation + static_cast<size_t>(r)) % older] = true;
    gRotation = (gRotation + static_cast<size_t>(rotating)) % older;
  }
  for (size_t k = 0; k < on.size(); k++) {
    auto& entry = gCameras[on[k]];
    auto* cam = entry.camera ? entry.camera.ptr() : nullptr;
    if (!IsManagedAlive(cam)) continue;
    if (keep[k]) {
      if (entry.offByUs) {
        cam->set_enabled(true);
        entry.offByUs = false;
      }
    } else if (!entry.offByUs) {
      cam->set_enabled(false);
      entry.offByUs = true;
    }
  }
  if (!gReported) {
    gReported = true;
    PaperLogger.info("Vivify map cameras: {} cameras render into textures; the newest {} draw every frame and the "
                     "rest take turns, {} a frame; past {} the oldest keep their last picture (Quest 2: 3, 1, 32; "
                     "others: 8, 4, 96)",
                     on.size(), newest, rotating, Participating());
  }
}

void Reset() {
  for (auto& entry : gCameras) {
    auto* cam = entry.camera ? entry.camera.ptr() : nullptr;
    if (entry.offByUs && IsManagedAlive(cam)) cam->set_enabled(true);
  }
  if (!gCameras.empty() || gHalved > 0)
    PaperLogger.info("Vivify map cameras: level end; {} texture camera(s) were budgeted, {} texture(s) halved",
                     gCameras.size(), gHalved);
  gCameras.clear();
  gRotation = 0;
  gNextMemoryCheck = {};
  gLastLoggedRssMb = 0;
  gReleasedForMemory = false;
  gLoggedZeroRelease = false;
  gReported = false;
  gHalfReported = false;
  gHalved = 0;
}

}  // namespace Vivify::TextureCameraBudget
