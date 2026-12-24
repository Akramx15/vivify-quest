#pragma once
// Beat Saber Replay Plus. The layout is in https://github.com/trail-b1az3r/high-saber/blob/main/docs/BSRP.md.
#include <string>
#include <utility>
#include <vector>

namespace Recorder {
    /// Sections are a 4 letter id and its bytes.
    std::string WriteBsrp(std::vector<std::pair<std::string, std::string>> const& sections);

    /// Whether a file starts like one
    bool IsBsrp(std::string const& bytes);
    /// One section, unpacked. Throws std::runtime_error when the file is damaged or doesn't have it.
    std::string ReadBsrpSection(std::string const& bytes, std::string const& id);
}
