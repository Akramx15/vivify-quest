#pragma once
#include <string>
#include <string_view>
#include <vector>
#ifdef VIVIFY_GAME_1_45_3
#include "UnityEngine/RenderTextureDescriptor.hpp"
#include "UnityEngine/Rendering/RenderTargetIdentifier.hpp"
#endif
namespace UnityEngine { class Camera; class RenderTexture; class Material; class GameObject; class Shader; class Object; }
namespace UnityEngine::Rendering { class CommandBuffer; }
namespace GlobalNamespace { class MirrorRendererSO; }
namespace Vivify { class CameraApplier; }
namespace Vivify::SeparateEye {
// Conversion is queued in the menu. Unity objects are loaded/polled only on
// the main thread. All entry points except the conversion worker are main-thread.
void Prepare(std::string const& level, std::string const& pcBundle, std::string const& cacheBase);
void Poll();
// Read-only preparation diagnostics; does not start or draw a level.
std::string PreparationState();
int PreparedDonorCount();
// Scene-eye scope only; mono cameras and screen-effect donors are separate.
int UntranslatedTessellationShaderCount();
int ActiveSceneEyeTessellationShaderCount();
int SourceTessellationShaderCount();
std::vector<UnityEngine::Shader*> PreparedShadersForDiagnostics();
void RememberMaterial(UnityEngine::Material* material);
// Match donor shaders by preserved bundle asset identity, including material
// references. Different shaders may legitimately share the same display name.
void RememberAsset(UnityEngine::Object* asset, std::string const& bundlePath);
void RememberFallback(UnityEngine::Material* material);
void RememberRenderers(UnityEngine::GameObject* root);
void NoteTextureCameras();
inline bool IsDonorShaderName(std::string_view name) {
  return name.starts_with("__VivifyEye") || name.starts_with("__VivifyMono__/") || name.starts_with("__VivifyBlitEye") ||
         name.starts_with("__VivifyNativePerspective__/") || name.starts_with("__VivifyNativeOther__/");
}
// Begin before culling/depth generation; restore after the authored camera.
bool BeginTextureCamera(void const* owner, UnityEngine::Camera* camera);
void EndTextureCamera(void const* owner);
UnityEngine::Material* BlitMaterial(UnityEngine::Material* source);
bool IsRenderingEye();
// True while the scene is being drawn once per eye (the separate route).
bool RenderingSeparately();
// Process slices of an existing multiview image without rendering a scene.
bool BeginBlitEye(UnityEngine::Camera* camera, int eye);
void EndBlitEye();
bool CanUseNativeMaterial(UnityEngine::Material* source);
void RenderEyeImage(UnityEngine::Camera* camera, UnityEngine::RenderTexture* src, UnityEngine::RenderTexture* dest);
// Frame resources are per play session. Donors can survive a song restart.
void Reset(bool unloadDonors = false);
// After a stall while the eyes were drawn separately: turns off, for the rest
// of the map, the renderers drawing with geometry-shader effects that were in
// that frame. Returns the shader names newly suspended (none when the scene
// was not on the separate route or had no geometry shaders).
std::vector<std::string> SuspendStalledGeometryEffects();
// Whether this material's geometry stage is proven to draw nothing in a
// perspective camera (AreaLit's light-mesh pass, drawn only by an orthographic
// light camera). False when unknown.
bool DrawsNothingInPerspective(UnityEngine::Material* material);
// Render before the main camera culls. Suppress its redundant scene draw only
// AFTER both complete eye images exist. First frame learns the real descriptor.
void PrepareFrame(UnityEngine::Camera* main, CameraApplier* effects);
void RestoreMainCamera(UnityEngine::Camera* main = nullptr);
void CancelFrame();
void RejectFixedMaterialFeatures();
void RejectCameraBindings();
// PC Vivify keys mirror results by camera identity. Use an isolated native
// cache for each camera, without changing any camera's real field of view.
GlobalNamespace::MirrorRendererSO* MirrorForCurrentCamera(GlobalNamespace::MirrorRendererSO* source);
bool IsPrivateMirror(GlobalNamespace::MirrorRendererSO* renderer);
std::vector<GlobalNamespace::MirrorRendererSO*> MirrorCopies(GlobalNamespace::MirrorRendererSO* source);
void ForgetMirrorCopies(GlobalNamespace::MirrorRendererSO* source);
// Consumes only a completed image from this camera and this frame. No scenes
// are rendered here. On pre-render rejection/failure the main view renders normally.
bool TryRender(UnityEngine::Camera* main, UnityEngine::RenderTexture* src, CameraApplier* effects);
// Beat Saber 1.45.3 (URP), which calls none of the camera callbacks above.
// The game's post-processing pass ran for the main camera this frame, on this
// colour texture (learns the image layout; presentation needs that pass).
void NoteUrpPostPass(UnityEngine::Camera* main, UnityEngine::RenderTexture* color);
#ifdef VIVIFY_GAME_1_45_3
void NoteUrpPostPassDescriptor(UnityEngine::Camera* main, UnityEngine::RenderTextureDescriptor const& desc);
#endif
// From LateUpdate, before URP renders: draws both eye images (camera renders
// are not allowed inside URP's render loop) and, unless Keep Scene Depth is
// on, takes the main camera's scene draw away.
void UrpPrepareFrame(UnityEngine::Camera* main);
// In the game's post-processing pass: records copies of this frame's eye
// images into the main colour texture's two layers. False when there are none.
bool UrpPresent(UnityEngine::Rendering::CommandBuffer* commands, UnityEngine::RenderTexture* color);
#ifdef VIVIFY_GAME_1_45_3
bool UrpPresentTarget(UnityEngine::Rendering::CommandBuffer* commands,
                      UnityEngine::Rendering::RenderTargetIdentifier targetId, char const* label = nullptr);
// Returns 0 or 1 while SeparateEye is drawing that eye camera in URP, else -1.
int UrpActiveEyeIndex();
#endif
}
