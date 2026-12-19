// SPDX-License-Identifier: MIT
#pragma once

#include "ControlExpression.h"
#include "SourceParameter.h"
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

struct AbstractControl {
    using Json = nlohmann::ordered_json;
    enum class Target { Formant, Consonant, Voice, Source };
    struct Formula {
        Target target;
        std::vector<std::string> keys;
        std::string track;
        std::string field;
        std::vector<std::size_t> indices;
        bool excludeStart;
        bool excludeZero;
        bool floorAtZero;
        bool clampMix;
        bool boundedFrequency;
        bool multiply;
        ControlExpression expression;
        const SourceParameters::Parameter* source = nullptr;
        bool clampToRange = false;
    };

    static std::vector<AbstractControl> Load(const std::filesystem::path& directory,
                                             std::vector<std::string>& errors);
    bool HasTargets(const Json& baseline) const;
    double SliderValue(int position) const;

    std::string label, id, tooltip, low, high, section, operation;
    double minimum, maximum, neutral;
    bool parameterOnly = false;
    std::string input;
    std::vector<Formula> effects;
};

// All contributions are evaluated against the same baseline. The adjusted document
// is updated only after every active formula and the combined values have validated.
std::string ApplyControlFormulas(const AbstractControl::Json& baseline, AbstractControl::Json& adjusted,
                                 const std::vector<std::pair<const AbstractControl*, double>>& active);
