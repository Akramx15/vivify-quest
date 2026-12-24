#pragma once
// Finds the ReeSabers presets on the headset, for the REES section of a recording (https://github.com/trail-b1az3r/high-saber/blob/main/docs/BSRP.md). Reads files: not for the main thread.
#include <filesystem>
#include <string>
#include <vector>

namespace Recorder {
    struct SaberPreset { std::string name; std::filesystem::path file; };
    struct SaberChoice { std::string left, right, notes, bombs; };

    /// Every .reesaber in these folders, and .json files in a folder called Presets
    std::vector<SaberPreset> FindSaberPresets(std::vector<std::filesystem::path> const& folders);

    /// Files in the folders of a saber mod that can be its settings
    std::vector<std::filesystem::path> FindSaberSettings(std::vector<std::filesystem::path> const& folders);

    /// Which presets a saber mod's settings name. With a single preset for sabers, that one when they name none. Settings aren't documented, so this looks for the names themselves:
    /// under a key with "left" or "right" they are for that hand, otherwise for both.
    /// Presets of notes and bombs say so themselves.
    SaberChoice ChosenSabers(std::vector<std::filesystem::path> const& settings, std::vector<SaberPreset> const& presets);

    /// The preset as JSON without spaces. A .reesaber is a zip with a preset.json, older ones are plain JSON. Empty when it can't be read.
    std::string ReadSaberPreset(std::filesystem::path const& file);

    /// The content of REES. Empty when no preset can be read. Models come along up to 2 MiB.
    std::string SaberSection(SaberChoice const& choice, std::vector<SaberPreset> const& presets);
}
