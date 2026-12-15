#pragma once

namespace UnityEngine {
class Camera;
}

// A per-frame budget for the cameras a map's prefabs bring to render into
// textures (0.17.0). End Times' memory sequence spawns a camera prefab about
// every 0.7 seconds, each with two cameras drawing the whole scene into a
// 900x600 texture, and keeps them until 110 seconds in: 314 extra scene draws
// a frame at its peak. Quest 2 went down at 15.5 seconds, with 46 of them.
// Now the newest few draw every frame and the rest take turns, so every screen
// still updates, less often; a texture whose camera sits a frame out keeps its
// last picture. On Quest 2, or past 16 such cameras, their textures are drawn
// at half size (materials sample them by UV, so nothing moves).
namespace Vivify::TextureCameraBudget {

// A camera with a target texture, from a prefab the map spawned.
void Register(UnityEngine::Camera* camera);
// Once a frame during a level: turns cameras over the budget off for this
// frame and gives back the ones it turned off last frame.
void Tick();
// Level end: everything it turned off is turned back on, and forgotten.
void Reset();

}  // namespace Vivify::TextureCameraBudget
