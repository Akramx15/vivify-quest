#include "main.hpp"

#include "CustomTypes/ReplaySettings.hpp"
#include "bsml/shared/BSML.hpp"
#include "config.hpp"
#include "custom-types/shared/register.hpp"
#include "hollywood/shared/hollywood.hpp"
#include "hooks.hpp"
#include "recorder/recorder.hpp"

using namespace GlobalNamespace;

modloader::ModInfo modInfo = {MOD_ID, VERSION, 0};

bool recorderInstalled = false;

extern "C" void setup(CModInfo* info) {
    *info = modInfo.to_c();

    Paper::Logger::RegisterFileContextId(MOD_ID);

    getConfig().Init(modInfo);

    if (!direxists(RendersFolder))
        mkpath(RendersFolder);

    logger.info("Completed setup!");
}

extern "C" void late_load() {
    il2cpp_functions::Init();
    custom_types::Register::AutoRegister();

    // fix proximity sensor state just in case
    // (there is an option to disable it non-indefinitely for this exact purpose but I can't be bothered)
    Hollywood::SetScreenOn(false);

    BSML::Register::RegisterSettingsMenu<Replay::ModSettings*>(MOD_ID);

    Hooks::Install();
    Recorder::Install();

    if (getConfig().Version.GetValue() == 1) {
        logger.info("Migrating config from v1 to v2");
        getConfig().TextHeight.SetValue(getConfig().TextHeight.GetValue() / 2);
        getConfig().Bitrate.SetValue(getConfig().Bitrate.GetValue() / 2);
        getConfig().Version.SetValue(2);
    }
    if (getConfig().Version.GetValue() == 2) {
        logger.info("Migrating config from v2 to v3");
        getConfig().Encoder.SetValue((int) (getConfig().HEVC.GetValue() ? VideoEncoder::HEVC : VideoEncoder::AVC));
        getConfig().Version.SetValue(3);
    }
    if (getConfig().Encoder.GetValue() < 0 || getConfig().Encoder.GetValue() > (int) VideoEncoder::VP9)
        getConfig().Encoder.SetValue((int) VideoEncoder::HEVC);

    if (getConfig().ThirdPerPresets.GetValue().empty()) {
        ThirdPerPreset preset;
        preset.Position = getConfig().ThirdPerPos.GetValue();
        preset.Rotation = getConfig().ThirdPerRot.GetValue();
        getConfig().ThirdPerPresets.SetValue({{"Default", preset}});
    }
    if (!getConfig().ThirdPerPresets.GetValue().contains(getConfig().CurrentThirdPerPreset.GetValue()))
        getConfig().CurrentThirdPerPreset.SetValue(getConfig().ThirdPerPresets.GetValue().begin()->first);

    // no making the text offscreen through config editing
    if (getConfig().TextHeight.GetValue() > 5)
        getConfig().TextHeight.SetValue(5);
    if (getConfig().TextHeight.GetValue() < 1)
        getConfig().TextHeight.SetValue(1);

    auto queue = getConfig().RenderQueue.GetValue();
    if (std::erase_if(queue, [](LevelSelection level) { return level.Temporary; }) > 0)
        getConfig().RenderQueue.SetValue(queue);

    // Replay4Vivify: Vivify records BeatLeader-format replays itself, on the
    // headset, into Mods/bl/replays where this mod reads them, so neither
    // BeatLeader nor ScoreSaber is needed to record. With BeatLeader installed
    // its own replays (and uploads) are used as before.
    CModInfo vivify{.id = "vivify"};
    CModInfo beatleader{.id = "bl"};
    CModInfo scoresaber{.id = "ScoreSaber"};

    // This mod records too (src/recorder), unless that is turned off in its settings.
    if (getConfig().RecordReplays.GetValue())
        recorderInstalled = true;
    else if (modloader_require_mod(&vivify, CMatchType::MatchType_IdOnly) == CLoadResultEnum::MatchType_Loaded)
        recorderInstalled = true;
    else if (modloader_require_mod(&beatleader, CMatchType::MatchType_IdOnly) == CLoadResultEnum::MatchType_Loaded)
        recorderInstalled = true;
    else if (modloader_require_mod(&scoresaber, CMatchType::MatchType_IdOnly) == CLoadResultEnum::MatchType_Loaded)
        recorderInstalled = true;

    logger.info("Recording mod installed: {}", recorderInstalled);
}
