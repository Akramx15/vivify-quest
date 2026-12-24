#pragma once
#include <string>

namespace Recorder {
    /// One file of a zip, or nothing when it is missing, damaged or longer than `longest`
    std::string Unzip(std::string const& zip, std::string const& wanted, size_t longest);
}
