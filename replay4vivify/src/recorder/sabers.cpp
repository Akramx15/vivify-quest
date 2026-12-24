#include "recorder/sabers.hpp"
#include "recorder/zip.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <fstream>

#include "beatsaber-hook/shared/rapidjson/include/rapidjson/document.h"
#include "beatsaber-hook/shared/rapidjson/include/rapidjson/stringbuffer.h"
#include "beatsaber-hook/shared/rapidjson/include/rapidjson/writer.h"

namespace fs = std::filesystem;

namespace Recorder {
    /// Presets with big textures are tens of megabytes; the JSON in them is far smaller
    static constexpr size_t MaxFile = 64 << 20, MaxJson = 4 << 20, MaxPresets = 500;
    /// What a recording may carry in models: each one, and all of them
    static constexpr size_t MaxModel = 1 << 20, MaxModels = 2 << 20, MaxSection = 4 << 20;
    /// And in the pictures of its trails
    static constexpr size_t MaxPicture = 1280 << 10, MaxPictures = 2700 << 10;

    static std::string Lower(std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
        return text;
    }

    static std::string ReadFile(fs::path const& path, size_t longest) {
        std::error_code error;
        auto size = fs::file_size(path, error);
        if (error || size > longest) return "";
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), {}};
    }

    std::vector<SaberPreset> FindSaberPresets(std::vector<fs::path> const& folders) {
        std::vector<SaberPreset> found;
        for (auto& folder : folders) {
            std::error_code error;
            fs::recursive_directory_iterator at(folder, fs::directory_options::skip_permission_denied, error), end;
            for (; !error && at != end && found.size() < MaxPresets; at.increment(error)) {
                if (at.depth() > 4) at.disable_recursion_pending();
                std::error_code wrong;
                if (!at->is_regular_file(wrong)) continue;
                auto& path = at->path();
                auto kind = Lower(path.extension().string());
                if (kind == ".reesaber" || (kind == ".json" && Lower(path.parent_path().filename().string()) == "presets")) found.push_back({path.stem().string(), path});
            }
        }
        std::sort(found.begin(), found.end(), [](auto& a, auto& b) { return std::pair(Lower(a.name), a.file) < std::pair(Lower(b.name), b.file); });
        return found;
    }

    static SaberPreset const* Named(std::string const& name, std::vector<SaberPreset> const& presets) {
        // Settings can hold the name, the file's name or its whole path
        auto wanted = Lower(name.substr(name.find_last_of("/\\") + 1));
        for (auto ending : {".reesaber", ".json"}) if (wanted.ends_with(ending)) wanted.resize(wanted.size() - std::string_view(ending).size());
        if (wanted.empty()) return nullptr;
        auto found = std::find_if(presets.begin(), presets.end(), [&](auto& p) { return Lower(p.name) == wanted; });
        return found == presets.end() ? nullptr : &*found;
    }

    /// What a preset dresses. Presets of sabers can be from before it said so.
    struct Dresses { bool sabers = false, notes = false, bombs = false; };
    static Dresses KindOf(SaberPreset const& preset) {
        Dresses kind;
        rapidjson::Document document;
        auto json = ReadSaberPreset(preset.file);
        document.Parse<rapidjson::kParseIterativeFlag>(json.data(), json.size());
        if (document.HasParseError() || !document.IsObject()) return kind;
        auto add = [&](rapidjson::Value const& of) {
            if (!of.IsObject()) return;
            auto type = of.FindMember("Type");
            if (type == of.MemberEnd() || !type->value.IsInt()) return;
            int number = type->value.GetInt();
            kind.sabers |= number == 0;
            kind.bombs |= number == 12;
            kind.notes |= number >= 7 && number <= 13 && number != 12;
        };
        if (auto roots = document.FindMember("Roots"); roots != document.MemberEnd() && roots->value.IsArray()) for (auto& root : roots->value.GetArray()) add(root);
        else if (auto settings = document.FindMember("RootSettings"); settings != document.MemberEnd()) add(settings->value);
        return kind;
    }

    /// "under" are the keys that lead to the value
    static void Search(rapidjson::Value const& value, std::string const& under, int depth, std::vector<SaberPreset> const& presets, SaberChoice& choice, std::string& both) {
        if (depth > 12) return;
        // One that is there but off
        if (value.IsObject()) for (auto word : {"Enabled", "enabled"}) if (auto on = value.FindMember(word); on != value.MemberEnd() && on->value.IsFalse()) return;
        // Newer versions keep a list of presets for each hand
        if (value.IsArray()) for (auto& inside : value.GetArray()) Search(inside, under, depth + 1, presets, choice, both);
        if (value.IsObject()) for (auto& [key, inside] : value.GetObject()) {
            auto name = under + "/" + Lower(key.GetString());
            // ReeSabers can also dress menus and places
            bool other = false;
            for (auto word : {"menu", "pointer", "wall", "environment", "recent", "favorite", "favourite"}) other |= name.find(word) != std::string::npos;
            if (!other) Search(inside, name, depth + 1, presets, choice, both);
        }
        if (!value.IsString()) return;
        auto preset = Named(value.GetString(), presets);
        if (!preset) return;
        auto kind = KindOf(*preset);
        if (kind.notes && choice.notes.empty()) choice.notes = preset->name;
        if (kind.bombs && choice.bombs.empty()) choice.bombs = preset->name;
        bool aside = (kind.notes || kind.bombs) && !kind.sabers;
        for (auto word : {"note", "bomb", "arrow"}) aside |= under.find(word) != std::string::npos;
        if (aside) return;
        auto& hand = under.find("left") != std::string::npos ? choice.left : under.find("right") != std::string::npos ? choice.right : both;
        if (hand.empty()) hand = preset->name;
    }

    std::vector<fs::path> FindSaberSettings(std::vector<fs::path> const& folders) {
        std::vector<fs::path> found;
        for (auto& folder : folders) {
            std::error_code error;
            fs::recursive_directory_iterator at(folder, fs::directory_options::skip_permission_denied, error), end;
            for (; !error && at != end && found.size() < 50; at.increment(error)) {
                std::error_code wrong;
                auto name = Lower(at->path().filename().string()), kind = Lower(at->path().extension().string());
                if (at->is_directory(wrong)) { if (at.depth() >= 3 || name.find("preset") != std::string::npos) at.disable_recursion_pending(); }
                else if (kind == ".json" || kind == ".cfg" || kind == ".config" || kind == ".dat" || kind == ".txt" || kind.empty()) found.push_back(at->path());
            }
        }
        std::sort(found.begin(), found.end());
        return found;
    }

    SaberChoice ChosenSabers(std::vector<fs::path> const& settings, std::vector<SaberPreset> const& presets) {
        SaberChoice choice;
        std::string both;
        for (auto& path : settings) {
            rapidjson::Document document;
            auto text = ReadFile(path, MaxJson);
            document.Parse<rapidjson::kParseIterativeFlag>(text.data(), text.size());
            if (!document.HasParseError()) Search(document, "", 0, presets, choice, both);
        }
        // With a single preset there is nothing to choose
        if (choice.left.empty() && choice.right.empty() && both.empty()) {
            int count = 0;
            for (auto& preset : presets) {
                auto kind = KindOf(preset);
                if ((kind.sabers || (!kind.notes && !kind.bombs)) && !ReadSaberPreset(preset.file).empty() && ++count == 1) both = preset.name;
            }
            if (count != 1) both.clear();
        }
        if (choice.left.empty()) choice.left = both;
        if (choice.right.empty()) choice.right = both;
        return choice;
    }

    static uint32_t Little(std::string const& bytes, size_t at, int count) {
        uint32_t value = 0;
        for (int i = 0; i < count; i++) if (at + i < bytes.size()) value |= static_cast<uint32_t>(static_cast<unsigned char>(bytes[at + i])) << (8 * i);
        return value;
    }

    /// One file of a zip. Every length in it may be a lie.
    std::string Unzip(std::string const& zip, std::string const& wanted, size_t longest) {
        auto end = zip.rfind(std::string("PK\5\6", 4));
        if (end == std::string::npos) return "";
        size_t at = Little(zip, end + 16, 4);
        for (uint32_t i = Little(zip, end + 10, 2); i > 0 && at + 46 <= zip.size() && zip.compare(at, 4, "PK\1\2", 4) == 0; i--) {
            uint32_t method = Little(zip, at + 10, 2), packed = Little(zip, at + 20, 4), raw = Little(zip, at + 24, 4), name = Little(zip, at + 28, 2);
            size_t local = Little(zip, at + 42, 4), crcAt = at + 16;
            bool found = zip.compare(at + 46, name, wanted) == 0;
            at += 46 + size_t{name} + Little(zip, at + 30, 2) + Little(zip, at + 32, 2);
            if (!found) continue;
            if (raw > longest || packed > longest || local + 30 > zip.size()) return "";
            size_t from = local + 30 + Little(zip, local + 26, 2) + Little(zip, local + 28, 2);
            if (from > zip.size() || packed > zip.size() - from) return "";
            if (method == 0) return zip.substr(from, packed);
            if (method != 8) return "";
            std::string out(raw, '\0');
            z_stream stream{};
            if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return "";
            stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(zip.data() + from));
            stream.avail_in = packed;
            stream.next_out = reinterpret_cast<Bytef*>(out.data());
            stream.avail_out = raw;
            int result = inflate(&stream, Z_FINISH);
            size_t made = stream.total_out;
            inflateEnd(&stream);
            return result == Z_STREAM_END && made == raw && crc32(0, reinterpret_cast<Bytef const*>(out.data()), raw) == Little(zip, crcAt, 4) ? out : "";
        }
        return "";
    }

    std::string ReadSaberPreset(fs::path const& file) {
        auto bytes = ReadFile(file, MaxFile);
        if (bytes.starts_with("PK")) bytes = Unzip(bytes, "preset.json", MaxJson);
        if (bytes.starts_with("\xEF\xBB\xBF")) bytes.erase(0, 3);
        if (bytes.empty() || bytes.size() > MaxJson) return "";
        rapidjson::Document document;
        document.Parse<rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
        if (document.HasParseError() || !document.IsObject() || (!document.HasMember("Modules") && !document.HasMember("Roots"))) return "";
        rapidjson::StringBuffer buffer;
        rapidjson::Writer writer(buffer);
        return document.Accept(writer) ? std::string(buffer.GetString(), buffer.GetSize()) : "";
    }

    static std::string Base64(std::string const& bytes) {
        static constexpr std::string_view letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        out.reserve((bytes.size() + 2) / 3 * 4);
        for (size_t i = 0; i < bytes.size(); i += 3) {
            uint32_t three = 0;
            for (size_t k = 0; k < 3; k++) three = three << 8 | (i + k < bytes.size() ? static_cast<unsigned char>(bytes[i + k]) : 0);
            for (size_t k = 0; k < 4; k++) out += i + k <= bytes.size() ? letters[three >> (18 - 6 * k) & 63] : '=';
        }
        return out;
    }

    static void ModelsIn(rapidjson::Value const& value, int depth, std::vector<std::string>& found) {
        if (depth > 64 || found.size() >= 32) return;
        if (value.IsArray()) for (auto& inside : value.GetArray()) ModelsIn(inside, depth + 1, found);
        if (!value.IsObject()) return;
        for (auto& [key, inside] : value.GetObject()) {
            if (std::string_view(key.GetString()) != "modelId" || !inside.IsString()) { ModelsIn(inside, depth + 1, found); continue; }
            std::string name = inside.GetString();
            if (!name.empty() && std::find(found.begin(), found.end(), name) == found.end()) found.push_back(name);
        }
    }

    /// The pictures of its trails. Those of blades and models aren't drawn by HighSaber.
    static void PicturesIn(rapidjson::Value const& value, bool trail, int depth, std::vector<std::string>& found) {
        if (depth > 64 || found.size() >= 16) return;
        if (value.IsArray()) for (auto& inside : value.GetArray()) PicturesIn(inside, trail, depth + 1, found);
        if (!value.IsObject()) return;
        if (auto id = value.FindMember("ModuleId"); id != value.MemberEnd() && id->value.IsString()) trail = std::string_view(id->value.GetString()).ends_with("trail");
        for (auto& [key, inside] : value.GetObject()) {
            std::string_view word = key.GetString();
            if (word != "customTextureId" && word != "opacityTextureId") { PicturesIn(inside, trail, depth + 1, found); continue; }
            std::string name = inside.IsString() ? inside.GetString() : "";
            if (trail && !name.empty() && name != "None" && std::find(found.begin(), found.end(), name) == found.end()) found.push_back(name);
        }
    }

    /// The models or pictures that a preset brings and uses, as members of a JSON object
    static std::string Parts(fs::path const& file, std::string const& json, bool pictures, size_t& room) {
        rapidjson::Document document;
        document.Parse<rapidjson::kParseIterativeFlag>(json.data(), json.size());
        std::vector<std::string> names;
        if (pictures) PicturesIn(document, false, 0, names);
        else ModelsIn(document, 0, names);
        if (names.empty() || !room) return "";
        auto zip = ReadFile(file, MaxFile);
        std::string members;
        for (auto& name : names) {
            auto model = zip.starts_with("PK") ? Unzip(zip, (pictures ? "textures/" : "geometry/") + name, pictures ? MaxPicture : MaxModel) : "";
            if (model.empty() || model.size() > room) continue;
            room -= model.size();
            rapidjson::StringBuffer buffer;
            rapidjson::Writer writer(buffer);
            writer.String(name.c_str());
            members += (members.empty() ? "" : ",") + std::string(buffer.GetString()) + ":\"" + Base64(model) + "\"";
        }
        return members;
    }

    static std::string Section(SaberChoice const& choice, std::vector<SaberPreset> const& presets, size_t room, size_t pictureRoom) {
        auto hand = [&](std::string const& name) -> std::string {
            auto preset = Named(name, presets);
            auto json = preset ? ReadSaberPreset(preset->file) : "";
            if (json.empty()) return "null";
            auto models = Parts(preset->file, json, false, room), pictures = Parts(preset->file, json, true, pictureRoom);
            rapidjson::StringBuffer buffer;
            rapidjson::Writer writer(buffer);
            writer.String(preset->name.c_str());
            return "{\"name\":" + std::string(buffer.GetString()) + ",\"preset\":" + json + (models.empty() ? "" : ",\"models\":{" + models + "}") + (pictures.empty() ? "" : ",\"pictures\":{" + pictures + "}") + "}";
        };
        auto left = hand(choice.left);
        std::string more;
        if (left != "null") more += ",\"left\":" + left;
        // The right hand is only written when it has another one
        if (choice.right != choice.left) {
            auto right = hand(choice.right);
            if (right != "null") more += (left == "null" ? ",\"left\":null" : "") + (",\"right\":" + right);
            else if (left != "null") more += ",\"right\":null";
        }
        auto notes = hand(choice.notes);
        if (notes != "null") more += ",\"notes\":" + notes;
        // One preset can hold both
        auto bombs = choice.bombs == choice.notes ? "null" : hand(choice.bombs);
        if (bombs != "null") more += ",\"bombs\":" + bombs;
        return more.empty() ? "" : "{" + more.substr(1) + "}";
    }

    std::string SaberSection(SaberChoice const& choice, std::vector<SaberPreset> const& presets) {
        // Rather without pictures, and then without models, than without anything
        auto section = Section(choice, presets, MaxModels, MaxPictures);
        if (section.size() > MaxSection) section = Section(choice, presets, MaxModels, 0);
        return section.size() > MaxSection ? Section(choice, presets, 0, 0) : section;
    }
}
