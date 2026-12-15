#include "VivifyTextureCameraBudget.hpp"

#include <algorithm>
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
  UnityEngine::Camera* camera = nullptr;
  bool offByUs = false;  // turned off by the budget last frame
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

// Cameras drawing every frame, and how many of the rest take a turn each frame.
int Newest() { return Quest2OrOlder() ? 4 : 8; }
int Rotating() { return Quest2OrOlder() ? 2 : 4; }
constexpr int kHalfSizeAbove = 16;

void HalveTexture(UnityEngine::Camera* camera) {
  auto* texture = camera->get_targetTexture().unsafePtr();
  if (!IsManagedAlive(texture)) return;
  int const width = texture->get_width(), height = texture->get_height();
  // Small textures (and already halved ones) stay as they are.
  if (width * height <= 512 * 512) return;
  if (texture->IsCreated()) texture->Release();
  texture->set_width(std::max(1, width / 2));
  texture->set_height(std::max(1, height / 2));
  gHalved++;
  if (!gHalfReported) {
    gHalfReported = true;
    PaperLogger.info("Vivify map cameras: texture cameras draw at half size ({}x{} -> {}x{}){}", width, height,
                     width / 2, height / 2, Quest2OrOlder() ? " on this headset" : ": more than 16 of them");
  }
}
}  // namespace

void Register(UnityEngine::Camera* camera) {
  if (!IsManagedAlive(camera)) return;
  for (auto const& entry : gCameras)
    if (entry.camera == camera) return;
  gCameras.push_back({camera, false});
  int live = 0;
  for (auto const& entry : gCameras) live += IsManagedAlive(entry.camera) ? 1 : 0;
  if (Quest2OrOlder() || live > kHalfSizeAbove) {
    HalveTexture(camera);
    // Past the threshold, the ones already there too.
    if (live == kHalfSizeAbove + 1)
      for (auto const& entry : gCameras)
        if (IsManagedAlive(entry.camera)) HalveTexture(entry.camera);
  }
}

void Tick() {
  if (gCameras.empty()) return;
  // Give back last frame's, and forget destroyed cameras.
  std::vector<Entry> alive;
  alive.reserve(gCameras.size());
  for (auto& entry : gCameras) {
    if (!IsManagedAlive(entry.camera)) continue;
    if (entry.offByUs) {
      entry.camera->set_enabled(true);
      entry.offByUs = false;
    }
    alive.push_back(entry);
  }
  gCameras.swap(alive);
  // Only the cameras the map has on take part.
  std::vector<size_t> on;
  for (size_t i = 0; i < gCameras.size(); i++)
    if (gCameras[i].camera->get_enabled()) on.push_back(i);
  int const newest = Newest(), rotating = Rotating();
  if (static_cast<int>(on.size()) <= newest + rotating) return;
  size_t const older = on.size() - static_cast<size_t>(newest);
  // The newest keep drawing; of the older ones, `rotating` take this frame.
  std::vector<bool> keep(on.size(), false);
  for (size_t k = older; k < on.size(); k++) keep[k] = true;
  for (int r = 0; r < rotating; r++) keep[(gRotation + static_cast<size_t>(r)) % older] = true;
  gRotation = (gRotation + static_cast<size_t>(rotating)) % older;
  for (size_t k = 0; k < on.size(); k++) {
    if (keep[k]) continue;
    auto& entry = gCameras[on[k]];
    entry.camera->set_enabled(false);
    entry.offByUs = true;
  }
  if (!gReported) {
    gReported = true;
    PaperLogger.info("Vivify map cameras: {} cameras render into textures; the newest {} draw every frame and the "
                     "rest take turns, {} a frame (Quest 2: 4 and 2; others: 8 and 4)",
                     on.size(), newest, rotating);
  }
}

void Reset() {
  for (auto& entry : gCameras)
    if (entry.offByUs && IsManagedAlive(entry.camera)) entry.camera->set_enabled(true);
  if (!gCameras.empty() || gHalved > 0)
    PaperLogger.info("Vivify map cameras: level end; {} texture camera(s) were budgeted, {} texture(s) halved",
                     gCameras.size(), gHalved);
  gCameras.clear();
  gRotation = 0;
  gReported = false;
  gHalfReported = false;
  gHalved = 0;
}

}  // namespace Vivify::TextureCameraBudget
