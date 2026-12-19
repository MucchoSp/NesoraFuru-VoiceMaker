// SPDX-License-Identifier: MIT
#include "AbstractPreset.h"

#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {
using Json = nlohmann::ordered_json;
constexpr char format[] = "NesoraFuruVoiceMaker.AbstractPreset";
}

std::string AbstractPreset::Serialize() const
{
    Json json = {{"format", format}, {"version", 1}, {"positions", positions}};
    if (matchVoiceF0.has_value()) json["matchVoiceF0"] = *matchVoiceF0;
    return json.dump(2) + "\n";
}

AbstractPreset AbstractPreset::Parse(const std::string& text)
{
    const auto json = Json::parse(text, nullptr, false);
    if (!json.is_object() || !json.contains("format") || json.at("format") != format)
        throw std::runtime_error("音諳ふる 声制作器の調整プリセットを選んでください。");
    if (!json.contains("version") || json.at("version") != 1)
        throw std::runtime_error("このバージョンの調整プリセットには対応していません。");
    if (!json.contains("positions") || !json.at("positions").is_object())
        throw std::runtime_error("つまみの位置（positions）が読み取れません。");

    AbstractPreset preset;
    if (json.contains("matchVoiceF0")) {
        const auto& match = json.at("matchVoiceF0");
        if (!match.is_boolean())
            throw std::runtime_error("matchVoiceF0 には true または false を指定してください。");
        preset.matchVoiceF0 = match.get<bool>();
    }
    for (const auto& [id, position] : json.at("positions").items()) {
        if (id.empty() || !position.is_number_integer() ||
            position.get<double>() < -100 || position.get<double>() > 100)
            throw std::runtime_error("つまみの位置は −100 ～ 100 の整数で指定してください。\n" + id);
        preset.positions.emplace(id, position.get<int>());
    }
    return preset;
}
