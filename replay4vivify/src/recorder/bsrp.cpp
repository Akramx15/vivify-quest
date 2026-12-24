#include "recorder/bsrp.hpp"

#include <zlib.h>

#include <cstdint>
#include <stdexcept>

namespace Recorder {
    static void Little(std::string& out, uint32_t value, int bytes) {
        for (int i = 0; i < bytes; i++) out.push_back(static_cast<char>(value >> (8 * i)));
    }

    std::string WriteBsrp(std::vector<std::pair<std::string, std::string>> const& sections) {
        std::string out = "BSRP";
        Little(out, 1, 1);
        Little(out, 0, 1);
        Little(out, sections.size(), 2);
        for (auto const& [id, raw] : sections) {
            if (id.size() != 4) throw std::invalid_argument("A section id is 4 letters.");
            auto bytes = reinterpret_cast<Bytef const*>(raw.data());
            uLongf length = compressBound(raw.size());
            std::string packed(length, '\0');
            if (compress2(reinterpret_cast<Bytef*>(packed.data()), &length, bytes, raw.size(), Z_DEFAULT_COMPRESSION) != Z_OK) length = raw.size();
            bool smaller = length < raw.size();
            packed.resize(smaller ? length : 0);
            out += id;
            Little(out, smaller ? 1 : 0, 1);
            Little(out, raw.size(), 4);
            Little(out, smaller ? packed.size() : raw.size(), 4);
            Little(out, crc32(0, bytes, raw.size()), 4);
            out += smaller ? packed : raw;
        }
        return out;
    }

    bool IsBsrp(std::string const& bytes) { return bytes.starts_with("BSRP"); }

    static uint32_t Little(std::string const& from, size_t at, int bytes) {
        uint32_t value = 0;
        for (int i = 0; i < bytes; i++) value |= static_cast<uint32_t>(static_cast<uint8_t>(from[at + i])) << (8 * i);
        return value;
    }

    std::string ReadBsrpSection(std::string const& bytes, std::string const& id) {
        if (!IsBsrp(bytes) || bytes.size() < 8) throw std::runtime_error("Not a BSRP file");
        if (bytes[4] != 1) throw std::runtime_error("BSRP version not supported");
        size_t at = 8;
        for (uint32_t i = Little(bytes, 6, 2); i > 0; i--) {
            if (bytes.size() - at < 17) throw std::runtime_error("The BSRP file is cut off");
            int method = bytes[at + 4];
            size_t raw = Little(bytes, at + 5, 4), stored = Little(bytes, at + 9, 4);
            uint32_t sum = Little(bytes, at + 13, 4);
            bool wanted = bytes.compare(at, 4, id) == 0;
            at += 17;
            if (bytes.size() - at < stored) throw std::runtime_error("The BSRP file is cut off");
            if (!wanted) {
                at += stored;
                continue;
            }
            if (raw > 128u << 20) throw std::runtime_error("The recording is too long");
            std::string out;
            if (method == 0) out = bytes.substr(at, stored);
            else if (method == 1) {
                out.resize(raw);
                uLongf length = raw;
                if (uncompress(reinterpret_cast<Bytef*>(out.data()), &length, reinterpret_cast<Bytef const*>(bytes.data()) + at, stored) != Z_OK) length = 0;
                out.resize(length);
            } else throw std::runtime_error("The BSRP file is packed the way only HighSaber's server does");
            if (out.size() != raw || crc32(0, reinterpret_cast<Bytef const*>(out.data()), out.size()) != sum) throw std::runtime_error("The BSRP file is damaged");
            return out;
        }
        throw std::runtime_error("The BSRP file has no " + id);
    }
}
