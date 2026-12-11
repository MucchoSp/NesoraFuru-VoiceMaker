// SPDX-License-Identifier: MIT
#pragma once

#include "ControlExpression.h"
#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

struct AbstractControl {
    using Json = nlohmann::ordered_json;
    enum class Target { Formant, Consonant, Voice };
    struct Formula {
        Target target;
        std::vector<std::string> keys;
        std::string track;
        std::string field;
        bool multiply;
        ControlExpression expression;
    };

    static std::vector<AbstractControl> Load(const std::filesystem::path& directory,
                                             std::vector<std::string>& errors);
    bool HasTargets(const Json& baseline) const;
    double SliderValue(int position) const;

    std::string label, id, tooltip, low, high, section, operation;
    double minimum, maximum, neutral;
    std::optional<Formula> formula;
};

// All contributions are evaluated against the same baseline. The adjusted document
// is updated only after every active formula and the combined values have validated.
std::string ApplyControlFormulas(const AbstractControl::Json& baseline, AbstractControl::Json& adjusted,
                                 const std::vector<std::pair<const AbstractControl*, double>>& active);
