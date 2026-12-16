#include "VivifyRelayWarning.hpp"

#include "VivifyLogUpload.hpp"
#include "VivifyTypes.hpp"
#include "main.hpp"

#include "VivifyCompat.hpp"
#include "GlobalNamespace/LevelSelectionNavigationController.hpp"
#include "GlobalNamespace/MainMenuViewController.hpp"
#include "GlobalNamespace/ResultsViewController.hpp"
#include "HMUI/ViewController.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Transform.hpp"
#include "UnityEngine/Vector2.hpp"
#include "bsml/shared/BSML.hpp"
#include "bsml/shared/BSML/Components/ModalView.hpp"
#include "bsml/shared/BSML/MainThreadScheduler.hpp"
#include "bsml/shared/BSML-Lite/Creation/Buttons.hpp"
#include "bsml/shared/BSML-Lite/Creation/Layout.hpp"
#include "bsml/shared/BSML-Lite/Creation/Text.hpp"

namespace Vivify::RelayWarning {
namespace {

using LogUpload::RelayStatus;

// The menu view that last came up; a popup goes on it while it is showing.
SafePtrUnity<HMUI::ViewController> gMenuView;
RelayStatus gLastShown = RelayStatus::Unknown;
SafePtrUnity<BSML::ModalView> gModal;

struct Message {
  char16_t const* title;
  char16_t const* body;
};

Message MessageFor(RelayStatus status) {
  switch (status) {
    case RelayStatus::Overloaded:
      return {u"<b>Vivify log server is overloaded</b>",
              u"<size=80%>It has more logs than it can take right now. Yours stay on the Quest and are sent once it "
              u"catches up.</size>"};
    case RelayStatus::Down:
      return {u"<b>Vivify log server is down</b>",
              u"<size=80%>Vivify can't reach it, or the Quest is offline. Your logs stay on the Quest and are sent "
              u"later.</size>"};
    case RelayStatus::Starting:
      return {u"<b>Vivify log server is starting up</b>",
              u"<size=80%>It's online but can't save logs yet. Yours stay on the Quest and are sent once it's "
              u"ready.</size>"};
    default:
      return {nullptr, nullptr};
  }
}

void Show(UnityEngine::Transform* parent, RelayStatus status) {
  Message const message = MessageFor(status);
  if (!message.title) return;
  if (gModal) gModal->Hide();
  auto* modal = BSML::Lite::CreateModal(parent, UnityEngine::Vector2(76.0f, 36.0f), nullptr, true);
  if (!modal) return;
  auto* layout = BSML::Lite::CreateVerticalLayoutGroup(modal->get_transform());
  UnityEngine::Transform* column = layout ? layout->get_transform().unsafePtr() : modal->get_transform().unsafePtr();
  BSML::Lite::CreateText(column, message.title);
  BSML::Lite::CreateText(column, message.body);
  SafePtrUnity<BSML::ModalView> modalPtr(modal);
  BSML::Lite::CreateUIButton(column, u"OK", [modalPtr]() {
    if (modalPtr) modalPtr->Hide();
  });
  gModal = modal;
  modal->Show();
}

// Shows the current status on the menu view that is up, once per state.
void MaybeShow() {
  RelayStatus const status = LogUpload::CurrentRelayStatus();
  if (status == RelayStatus::Unknown) return;
  if (status == RelayStatus::Ok) {
    gLastShown = RelayStatus::Ok;
    return;
  }
  if (status == gLastShown || !GetSendLogs()) return;
  if (!gMenuView || !IsManagedAlive(gMenuView.ptr())) return;
  auto* view = gMenuView.ptr();
  if (!view->get_isActivated() || !view->get_gameObject()->get_activeInHierarchy()) return;
  gLastShown = status;
  PaperLogger.info("Vivify Send Logs: showing the relay warning ({})",
                   status == RelayStatus::Overloaded ? "overloaded" : status == RelayStatus::Down ? "down" : "starting");
  try {
    Show(view->get_transform().unsafePtr(), status);
  } catch (...) {
    PaperLogger.warn("Vivify Send Logs: the relay warning could not be shown");
  }
}

void OnMenuShown(HMUI::ViewController* view) {
  try {
    gMenuView = view;
    MaybeShow();
    LogUpload::CheckRelayStatus();
  } catch (...) {
  }
}

}  // namespace
}  // namespace Vivify::RelayWarning

MAKE_HOOK_MATCH(RelayWarning_MainMenuDidActivate, &GlobalNamespace::MainMenuViewController::DidActivate, void,
                GlobalNamespace::MainMenuViewController* self, bool firstActivation, bool addedToHierarchy,
                bool screenSystemEnabling) {
  RelayWarning_MainMenuDidActivate(self, firstActivation, addedToHierarchy, screenSystemEnabling);
  Vivify::RelayWarning::OnMenuShown(self);
}

MAKE_HOOK_MATCH(RelayWarning_LevelSelectionDidActivate, &GlobalNamespace::LevelSelectionNavigationController::DidActivate,
                void, GlobalNamespace::LevelSelectionNavigationController* self, bool firstActivation,
                bool addedToHierarchy, bool screenSystemEnabling) {
  RelayWarning_LevelSelectionDidActivate(self, firstActivation, addedToHierarchy, screenSystemEnabling);
  Vivify::RelayWarning::OnMenuShown(self);
}

MAKE_HOOK_MATCH(RelayWarning_ResultsDidActivate, &GlobalNamespace::ResultsViewController::DidActivate, void,
                GlobalNamespace::ResultsViewController* self, bool firstActivation, bool addedToHierarchy,
                bool screenSystemEnabling) {
  RelayWarning_ResultsDidActivate(self, firstActivation, addedToHierarchy, screenSystemEnabling);
  Vivify::RelayWarning::OnMenuShown(self);
}

void Vivify::RelayWarning::InstallHooks() {
  INSTALL_HOOK(PaperLogger, RelayWarning_MainMenuDidActivate);
  INSTALL_HOOK(PaperLogger, RelayWarning_LevelSelectionDidActivate);
  INSTALL_HOOK(PaperLogger, RelayWarning_ResultsDidActivate);
  // A check that finishes while a menu is up shows at once; one that finishes
  // during a level waits for the next menu.
  LogUpload::SetRelayStatusListener([]() { BSML::MainThreadScheduler::Schedule([]() { MaybeShow(); }); });
}
