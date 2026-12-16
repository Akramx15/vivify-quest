#pragma once

// Run-time half of geometry-stage lowering (0.15.55); see
// VivifyGeometryLowering.hpp for the converter's half.

#include <map>
#include <string>
#include <vector>

namespace UnityEngine {
class GameObject;
}

namespace Vivify::LoweredGeometry {

// Shader names a bundle scan found lowered (any thread).
void NoteShaders(std::vector<std::string> const& names);

// Geometry CPU Patch V4 (any thread): shader name -> the layout signature its
// lowered programs carry, or "conflict" (GeometryExpansion::Signature).
// Their renderers get meshes expanded per primitive by that layout, within
// the per-mesh and per-level budgets (GeometryExpansion::Budget).
void NoteV4Shaders(std::map<std::string, std::string> const& layouts);

// Active map geometry inventory for the low-FPS guard. The background bundle
// scan may finish after the player has selected another song, so each update
// is tied to its level path.
void SelectLevel(std::string const& levelPath);
void NoteGeometryShaders(std::string const& levelPath, std::vector<std::string> const& names);
bool HasGeometryShaders();

struct SuspendResult { int matched = 0; int disabled = 0; int remaining = 0; };
SuspendResult SuspendGeometryRenderers();
void RestoreSuspendedGeometryRenderers();
void ReapplySuspensionIfGuarded();

// Called once per gameplay update. After the song's first ten seconds, a
// sustained frame time above 1/15 s (1.5 s and at least 8 frames), or three
// stalled frames (0.5 s or more) in a row, suspends the map's geometry
// renderers for the rest of the map, then requests a normal pause-menu exit
// if two disable checks cannot clear them. A single stalled frame (a shader
// compile) does not count.
void UpdateLowFpsWatchdog(float deltaSeconds, bool paused, bool playing, float songTime);
void ResetLowFpsWatchdog();

// Gives every renderer under root that draws with a lowered shader the
// per-triangle copy of its mesh (main thread). Cheap when nothing is lowered.
void Prepare(UnityEngine::GameObject* root);

}  // namespace Vivify::LoweredGeometry
