#include "VivifyPrepProgress.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "VivifyBundleConvert.hpp"
#include "VivifyCompat.hpp"
#include "VivifyRuntimeInternal.hpp"
#include "HMUI/CurvedTextMeshPro.hpp"
#include "UnityEngine/Canvas.hpp"
#include "UnityEngine/Color.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/RectTransform.hpp"
#include "UnityEngine/RenderMode.hpp"
#include "UnityEngine/Transform.hpp"
#include "UnityEngine/UI/Image.hpp"
#include "UnityEngine/Vector2.hpp"
#include "UnityEngine/Vector3.hpp"
#include "bsml/shared/BSML-Lite/Creation/Text.hpp"
#include "bsml/shared/Helpers/getters.hpp"
#include "UnityEngine/Rect.hpp"
#include "UnityEngine/Sprite.hpp"
#include "UnityEngine/SpriteMeshType.hpp"
#include "UnityEngine/Texture2D.hpp"

namespace Vivify::PrepProgress {
namespace {
using Clock = std::chrono::steady_clock;

constexpr int kSteps = 5;
constexpr float kBarWidth = 120.0f;
char const* const kStepNames[kSteps] = {"Downloading assets", "Converting PC assets", "Checking shaders",
                                        "Downloading PC shaders", "Preparing shaders"};

SafePtrUnity<UnityEngine::GameObject> gRoot;
SafePtrUnity<HMUI::CurvedTextMeshPro> gHeader;
SafePtrUnity<HMUI::CurvedTextMeshPro> gDetail;
SafePtrUnity<UnityEngine::UI::Image> gFill;
bool gConverting = false;
Clock::time_point gStepStarted{};
Clock::time_point gHideAt{};
bool gHideArmed = false;

UnityEngine::UI::Image* MakeImage(UnityEngine::Transform* parent, char const* name, UnityEngine::Vector2 size,
                                  UnityEngine::Color color) {
  auto* image = UnityEngine::GameObject::New_ctor(name)->AddComponent<UnityEngine::UI::Image*>();
  auto* rect = reinterpret_cast<UnityEngine::RectTransform*>(image->get_transform().unsafePtr());
  rect->SetParent(parent, false);
  rect->set_sizeDelta(size);
  // A white sprite and the game's UI material, as SongCore's bar has
  // (0.17.0): with neither, the bar's images could draw nothing on Quest.
  static SafePtrUnity<UnityEngine::Sprite> white;
  if (!white) {
    auto* texture = UnityEngine::Texture2D::get_whiteTexture().unsafePtr();
    white = UnityEngine::Sprite::Create(texture,
                                        UnityEngine::Rect(0.0f, 0.0f, texture->get_width(), texture->get_height()),
                                        UnityEngine::Vector2(0.5f, 0.5f), 100.0f, 1, UnityEngine::SpriteMeshType::FullRect);
  }
  if (white) image->set_sprite(white.ptr());
  if (auto material = BSML::Helpers::GetUINoGlowMat(); material) image->set_material(material);
  image->set_color(color);
  return image;
}

// Built the first time it is needed, beside SongCore's bar: lying on the floor
// three metres ahead, facing up.
bool EnsureBar() {
  if (gRoot && gHeader && gDetail && gFill) return true;
  auto* root = UnityEngine::GameObject::New_ctor("VivifyPrepProgress");
  UnityEngine::Object::DontDestroyOnLoad(root);
  auto* transform = root->get_transform().unsafePtr();
  transform->set_position(UnityEngine::Vector3(0.0f, 0.05f, 3.0f));
  transform->set_eulerAngles(UnityEngine::Vector3(90.0f, 0.0f, 0.0f));
  transform->set_localScale(UnityEngine::Vector3(0.02f, 0.02f, 0.0f));
  auto* canvas = root->AddComponent<UnityEngine::Canvas*>();
  canvas->set_renderMode(UnityEngine::RenderMode::WorldSpace);
  reinterpret_cast<UnityEngine::RectTransform*>(canvas->get_transform().unsafePtr())
      ->set_sizeDelta(UnityEngine::Vector2(130.0f, 50.0f));
  gHeader = BSML::Lite::CreateText(transform, "", 12.0f, UnityEngine::Vector2(0.0f, 14.0f),
                                   UnityEngine::Vector2(130.0f, 16.0f));
  gDetail = BSML::Lite::CreateText(transform, "", 7.0f, UnityEngine::Vector2(0.0f, -12.0f),
                                   UnityEngine::Vector2(130.0f, 10.0f));
  MakeImage(transform, "Background", UnityEngine::Vector2(kBarWidth, 8.0f), UnityEngine::Color(0.0f, 0.0f, 0.0f, 0.35f));
  auto* fill = MakeImage(transform, "Fill", UnityEngine::Vector2(0.0f, 8.0f), UnityEngine::Color(0.4f, 0.8f, 1.0f, 0.9f));
  auto* fillRect = reinterpret_cast<UnityEngine::RectTransform*>(fill->get_transform().unsafePtr());
  // Grows from the left edge of the background.
  fillRect->set_pivot(UnityEngine::Vector2(0.0f, 0.5f));
  fillRect->set_anchoredPosition(UnityEngine::Vector2(-kBarWidth / 2.0f, 0.0f));
  gFill = fill;
  gRoot = root;
  return true;
}

void SetBar(float overall) {
  if (!gFill) return;
  float const clamped = std::clamp(overall, 0.0f, 1.0f);
  reinterpret_cast<UnityEngine::RectTransform*>(gFill->get_transform().unsafePtr())
      ->set_sizeDelta(UnityEngine::Vector2(kBarWidth * clamped, 8.0f));
}

void SetVisible(bool visible) {
  if (gRoot) gRoot->SetActive(visible);
}

void Render(Step step, float fraction, std::string const& detail) {
  if (!EnsureBar()) return;
  int const index = static_cast<int>(step);
  std::string header = "Vivify: " + std::string(kStepNames[index]) +
                       " <size=60%>(step " + std::to_string(index + 1) + " of " + std::to_string(kSteps) + ")</size>";
  // Unknown fraction: a slow sweep, so it is plainly still working.
  float shown = fraction;
  if (fraction < 0.0f) {
    float const seconds = std::chrono::duration<float>(Clock::now() - gStepStarted).count();
    shown = 0.5f - 0.5f * std::cos(seconds * 1.6f);
    header += " <size=60%>" + std::to_string(static_cast<int>(seconds)) + " s</size>";
  }
  gHeader->set_text(StringW(header));
  gDetail->set_text(StringW(detail));
  // The bar shows the whole preparation; this step fills its own part.
  SetBar((static_cast<float>(index) + std::clamp(shown, 0.0f, 1.0f)) / static_cast<float>(kSteps));
  SetVisible(true);
}

Step gStep = Step::Download;
std::string gDetailText;
float gFraction = -1.0f;
bool gReportedShown = false;
bool gReportedError = false;
bool gBulk = false;

// The bar logs nothing else; whether it ever came up was not in any log
// (0.17.1).
void ReportShown(std::string const& what) {
  if (gReportedShown) return;
  gReportedShown = true;
  PaperLogger.info("Vivify progress bar: shown on the floor ahead ({})", what);
}
void ReportError(char const* what) {
  if (gReportedError) return;
  gReportedError = true;
  PaperLogger.warn("Vivify progress bar: could not be drawn: {}", what);
}
}  // namespace

void Show(Step step, float fraction, std::string const& detail) {
  if (step != gStep || gHideArmed || !gRoot || !gRoot->get_activeSelf()) gStepStarted = Clock::now();
  gStep = step;
  gFraction = fraction;
  gDetailText = detail;
  gConverting = step == Step::Convert;
  gHideArmed = false;
  gBulk = false;
  try {
    Render(step, fraction, detail);
    ReportShown(kStepNames[static_cast<int>(step)]);
  } catch (std::exception const& e) {
    ReportError(e.what());
  } catch (...) {
    ReportError("unknown error");
  }
}

void Done() {
  gConverting = false;
  if (!gRoot || !gRoot->get_activeSelf() || gHideArmed) return;
  try {
    gHeader->set_text("Vivify: <color=#80ff80>Ready</color>");
    gDetail->set_text("");
    SetBar(1.0f);
  } catch (std::exception const& e) {
    ReportError(e.what());
  } catch (...) {
    ReportError("unknown error");
  }
  gHideAt = Clock::now() + std::chrono::milliseconds(1500);
  gHideArmed = true;
}

void Fail(std::string const& why) {
  gConverting = false;
  try {
    if (!EnsureBar()) return;
    gHeader->set_text("Vivify: <color=#ff8080>cannot play</color>");
    gDetail->set_text(StringW(why));
    SetVisible(true);
  } catch (std::exception const& e) {
    ReportError(e.what());
  } catch (...) {
    ReportError("unknown error");
  }
  gHideAt = Clock::now() + std::chrono::seconds(4);
  gHideArmed = true;
}

void ShowBulk(float overall, std::string const& header, std::string const& detail) {
  gConverting = false;
  gHideArmed = false;
  gBulk = true;
  try {
    if (!EnsureBar()) return;
    gHeader->set_text(StringW("Vivify: " + header));
    gDetail->set_text(StringW(detail));
    SetBar(overall);
    SetVisible(true);
    ReportShown("converting all PC bundles");
  } catch (std::exception const& e) {
    ReportError(e.what());
  } catch (...) {
    ReportError("unknown error");
  }
}

void FinishBulk(std::string const& status) {
  if (!gBulk) return;
  gBulk = false;
  try {
    if (!EnsureBar()) return;
    gHeader->set_text("Vivify: <color=#80ff80>conversion finished</color>");
    gDetail->set_text(StringW(status));
    SetBar(1.0f);
    SetVisible(true);
  } catch (...) {
  }
  gHideAt = Clock::now() + std::chrono::seconds(4);
  gHideArmed = true;
}

void Tick() {
  if (!gRoot || !gRoot->get_activeSelf() || gBulk) return;
  if (gHideArmed) {
    if (Clock::now() >= gHideAt) {
      gHideArmed = false;
      SetVisible(false);
    }
    return;
  }
  try {
    if (gConverting) {
      auto const progress = BundleConvert::CurrentConversionProgress();
      float const fraction = progress.total > 0 ? static_cast<float>(progress.done) / progress.total : -1.0f;
      Render(Step::Convert, fraction,
             progress.total > 0 ? std::to_string(progress.done) + " of " + std::to_string(progress.total) + " shaders"
                                : gDetailText);
    } else if (gFraction < 0.0f) {
      Render(gStep, gFraction, gDetailText);  // keeps the sweep moving
    }
  } catch (std::exception const& e) {
    ReportError(e.what());
  } catch (...) {
    ReportError("unknown error");
  }
}

}  // namespace Vivify::PrepProgress
