#pragma once

#include <string>

#include "UnityEngine/MonoBehaviour.hpp"
#include "Zenject/ILateTickable.hpp"
#include "custom-types/shared/macros.hpp"

namespace Recorder {
    void Install();
    /// Where the recordings are, with a / at the end
    std::string Folder();
    inline constexpr auto Extension = ".bsrp";
}

DECLARE_CLASS_CODEGEN_INTERFACES(Recorder, RecorderTicker, UnityEngine::MonoBehaviour, Zenject::ILateTickable*) {
    DECLARE_OVERRIDE_METHOD(void, LateTick, il2cpp_utils::il2cpp_type_check::MetadataGetter<&Zenject::ILateTickable::LateTick>::methodInfo());
    DECLARE_DEFAULT_CTOR();
};
