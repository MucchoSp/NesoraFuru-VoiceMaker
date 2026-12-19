// SPDX-License-Identifier: MIT
#include "VoiceDocument.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <nlohmann/json.hpp>

using Json = nlohmann::ordered_json;

namespace {
// The current synthesizer reads only the corrected names. Prefer a current
// value if the file contains both spellings, and leave unrelated keys alone.
void PrepareVoice(Json& data)
{
    for (const auto* key : {"/harmonics", "/phonation", "/fricativeResponse",
                            "/fricativeResponse/lowpass", "/fricativeResponse/highPass"}) {
        const Json::json_pointer path(key);
        if (data.contains(path) && !data.at(path).is_object())
            throw std::runtime_error(std::string(key) + " には JSON オブジェクトが必要です。");
    }
    auto rename = [](Json& item, const char* oldKey, const char* key) {
        if (!item.contains(oldKey)) return;
        if (!item.contains(key)) {
            auto value = item.at(oldKey);
            item[key] = std::move(value);
        }
        item.erase(oldKey);
    };
    if (data.contains("formants"))
        for (auto& bank : data.at("formants"))
            if (bank.is_array())
                for (auto& point : bank) rename(point, "intencity", "intensity");
    if (data.contains("harmonics")) {
        auto& h = data.at("harmonics");
        rename(h, "intencitys", "intensitys");
        rename(h, "evenIntencity", "evenIntensity");
        rename(h, "oddIntencity", "oddIntensity");
        if (h.contains("intensitys")) {
            const auto& gains = h.at("intensitys");
            if (!gains.is_array() || !std::all_of(gains.begin(), gains.end(),
                [](const Json& v) { return v.is_number(); }))
                throw std::runtime_error("harmonics.intensitys には数値の配列が必要です。");
        }
    }
    if (data.contains("phonation")) {
        auto& p = data.at("phonation");
        rename(p, "simmer", "shimmer");
        rename(p, "creakProsobability", "creakProbability");
        rename(p, "creakIntencity", "creakIntensity");
    }
}

std::string TextField(const Json& data, const char* key)
{
    const auto it = data.find(key);
    if (it == data.end() || it->is_null())
        return {};
    if (it->is_string())
        return it->get<std::string>();
    return it->dump();
}
}

VoiceDocument ReadVoiceDirectory(const std::filesystem::path& directory)
{
    std::ifstream input(directory / "voice.json", std::ios::binary);
    if (!input)
        throw std::runtime_error("voice.json を開けません。選んだフォルダーの直下にあり、読み取れることを確認してください。");

    Json data;
    try {
        data = Json::parse(input);
    } catch (const Json::parse_error& error) {
        throw std::runtime_error("voice.json の JSON 形式に誤りがあります（" +
                                 std::to_string(error.byte) + " バイト目）。");
    } catch (const Json::exception&) {
        throw std::runtime_error("voice.json に読み取れない値があります。");
    }
    if (!data.is_object())
        throw std::runtime_error("voice.json の最上位には JSON オブジェクトが必要です。");

    PrepareVoice(data);
    return DescribeVoice(data, directory);
}

VoiceDocument DescribeVoice(const Json& data, const std::filesystem::path& directory)
{
    VoiceDocument voice;
    voice.name = TextField(data, "name");
    if (voice.name.empty())
        voice.name = directory.filename().u8string();
    std::string pitch = TextField(data, "f0");
    if (!pitch.empty())
        pitch += " Hz";
    voice.fields = {
        {"説明", TextField(data, "description")},
        {"バージョン", TextField(data, "version")},
        {"作者", TextField(data, "parent")},
        {"声の ID", TextField(data, "ID")},
        {"基本周波数", pitch},
        {"平均音程を基本周波数に合わせる", data.contains("matchVoiceF0") && data["matchVoiceF0"] == true ? "オン" : "オフ"},
        {"抑揚の倍率", data.contains("intonationScale") ? TextField(data, "intonationScale") : "1.0"},
        {"摩擦音の強さ", TextField(data, "fricative")},
        {"著作権", TextField(data, "copyright")}
    };
    voice.json = data.dump(2);
    return voice;
}
