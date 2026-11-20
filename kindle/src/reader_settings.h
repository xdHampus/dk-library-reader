#pragma once

#include <optional>
#include <string>

#include "biblo/biblo.h"

// Device-wide defaults. Reader sessions send and save only these fields.
struct ReaderSettings {
    std::string font = "publisher";
    int textSize = 100;
    std::string margins = "normal";
    std::string lineSpacing = "normal";
    std::string alignment = "publisher";

    biblo::json toJson() const;
    static std::optional<ReaderSettings> fromJson(const biblo::json& data);
    static ReaderSettings load(const std::string& dataDir);
    bool save(const std::string& dataDir) const;
};
