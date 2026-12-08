// SPDX-License-Identifier: MIT
#pragma once

#include <filesystem>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

struct VoiceField {
    std::string label;
    std::string value;
};

struct VoiceDocument {
    std::string name;
    std::vector<VoiceField> fields;
    std::string json;
};

VoiceDocument ReadVoiceDirectory(const std::filesystem::path& directory);
VoiceDocument DescribeVoice(const nlohmann::ordered_json& data, const std::filesystem::path& directory);
