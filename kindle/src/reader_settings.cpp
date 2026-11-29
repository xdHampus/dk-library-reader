#include "reader_settings.h"
#include "reader_protocol.h"

#include <filesystem>
#include <fstream>
#include <initializer_list>

#include <glib.h>

namespace {

std::string path(const std::string& dataDir) {
    return dataDir + "/reading-settings.json";
}

bool isChoice(const biblo::json& value, std::initializer_list<const char*> choices) {
    for (const auto* choice : choices)
        if (value == choice) return true;
    return false;
}

} // namespace

biblo::json ReaderSettings::toJson() const {
    return {{"font", font}, {"textSize", textSize}, {"margins", margins},
            {"lineSpacing", lineSpacing}, {"alignment", alignment}};
}

std::optional<ReaderSettings> ReaderSettings::fromJson(const biblo::json& data) {
    if (!data.is_object() || data.size() != 5 || !data.contains("font") ||
        !data.contains("textSize") || !data.contains("margins") ||
        !data.contains("lineSpacing") || !data.contains("alignment"))
        return std::nullopt;
    const auto& size = data["textSize"];
    if (!size.is_number_integer() || size < 75 || size > 180 ||
        !isChoice(data["font"], {"publisher", "serif", "sans"}) ||
        !isChoice(data["margins"], {"narrow", "normal", "wide"}) ||
        !isChoice(data["lineSpacing"], {"compact", "normal", "relaxed"}) ||
        !isChoice(data["alignment"], {"publisher", "start", "justify"}))
        return std::nullopt;
    return ReaderSettings{data["font"].get<std::string>(), size.get<int>(),
                          data["margins"].get<std::string>(), data["lineSpacing"].get<std::string>(),
                          data["alignment"].get<std::string>()};
}

ReaderSettings ReaderSettings::load(const std::string& dataDir) {
    if (dataDir.empty()) return {};
    std::ifstream file(path(dataDir), std::ios::binary);
    char input[reader_protocol::maxSettings + 1];
    file.read(input, sizeof input);
    const auto size = file.gcount();
    if (file.bad() || size > static_cast<std::streamsize>(reader_protocol::maxSettings)) return {};
    return fromJson(biblo::json::parse(input, input + size, nullptr, false)).value_or(ReaderSettings{});
}

bool ReaderSettings::save(const std::string& dataDir) const {
    if (dataDir.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(dataDir, error);
    if (error) return false;
    const auto contents = toJson().dump() + "\n";
    return g_file_set_contents(path(dataDir).c_str(), contents.data(), contents.size(), nullptr);
}
