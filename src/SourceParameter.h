// SPDX-License-Identifier: MIT
#pragma once

#include <nlohmann/json.hpp>
#include <string_view>

// The detail tabs and plug-in formulas use the same defaults and limits.
namespace SourceParameters {
using Json = nlohmann::ordered_json;
constexpr int harmonicCount = 240; // 48 kHz engine, up to Nyquist / 100
constexpr double maxHz = 23999;

struct Parameter {
    const char* type;
    const char* field;
    double initial, maximum;
    const char* track = "";

    bool IsFrequency() const { return std::string_view(field) == "hz"; }
    double Minimum() const { return IsFrequency() ? 1. : 0.; }
    Json::json_pointer Path() const
    {
        auto path = Json::json_pointer{} / type;
        if (*track) path /= track;
        return path / field;
    }
};

inline constexpr Parameter individual{"harmonics", "intensitys", 1, 2};
inline constexpr Parameter even{"harmonics", "evenIntensity", 1, 2};
inline constexpr Parameter odd{"harmonics", "oddIntensity", 1, 2};
inline constexpr Parameter tilt{"harmonics", "tilt", 1, 1.25};
inline constexpr Parameter lowHz{"fricativeResponse", "hz", 1000, maxHz, "lowpass"};
inline constexpr Parameter lowQ{"fricativeResponse", "q", 0, 4, "lowpass"};
inline constexpr Parameter highHz{"fricativeResponse", "hz", 1000, maxHz, "highPass"};
inline constexpr Parameter highQ{"fricativeResponse", "q", 0, 4, "highPass"};
inline constexpr Parameter jitter{"phonation", "jitter", 0, 20};
inline constexpr Parameter shimmer{"phonation", "shimmer", 0, 1};
inline constexpr Parameter alternation{"phonation", "alternation", 1, 1};
inline constexpr Parameter creakProbability{"phonation", "creakProbability", 0, 1};
inline constexpr Parameter creakIntensity{"phonation", "creakIntensity", 1, 1};

inline const Parameter* Find(std::string_view type, std::string_view track, std::string_view field)
{
    for (auto* p : {&individual, &even, &odd, &tilt, &lowHz, &lowQ, &highHz, &highQ,
                    &jitter, &shimmer, &alternation, &creakProbability, &creakIntensity})
        if (type == p->type && track == p->track && field == p->field) return p;
    return nullptr;
}

inline void ExtendHarmonics(Json& data, std::size_t count)
{
    auto& list = data[individual.Path()];
    while (list.size() < count) list.push_back(individual.initial);
}
}
