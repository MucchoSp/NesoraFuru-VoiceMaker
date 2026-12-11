// SPDX-License-Identifier: MIT
#include "AbstractControl.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>

namespace {
using Json = AbstractControl::Json;
using Target = AbstractControl::Target;
using Pointer = Json::json_pointer;
constexpr double missing = std::numeric_limits<double>::quiet_NaN();

const Json* Member(const Json& object, const char* key)
{
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &*it;
}

double Number(const Json& object, const char* key, double fallback = missing)
{
    const auto* value = Member(object, key);
    return value ? (value->is_number() ? value->get<double>() : missing) : fallback;
}

bool IsOneOf(std::string_view value, std::initializer_list<std::string_view> choices)
{
    return std::find(choices.begin(), choices.end(), value) != choices.end();
}

AbstractControl ParseControl(const Json& json)
{
    AbstractControl control;
    if (json.value("version", 1) != 1) throw std::runtime_error("Unsupported definition version");
    control.id = json.at("id").get<std::string>();
    control.label = json.at("label").get<std::string>();
    control.tooltip = json.value("tooltip", "");
    control.low = json.value("lowLabel", "");
    control.high = json.value("highLabel", "");
    control.section = json.value("section", "追加の調整");
    if (control.id.empty() || control.label.empty() || control.section.empty())
        throw std::runtime_error("id, label and section must be non-empty");

    const auto range = json.value("range", Json::array({-1, 1}));
    if (!range.is_array() || range.size() != 2) throw std::runtime_error("range needs two numbers");
    control.minimum = range[0].get<double>();
    control.maximum = range[1].get<double>();
    control.neutral = json.value("neutral", 0.);
    if (!std::isfinite(control.maximum - control.minimum) || control.minimum >= control.maximum ||
        !std::isfinite(control.neutral) || control.neutral < control.minimum || control.neutral > control.maximum)
        throw std::runtime_error("Invalid range or neutral position");

    if (json.contains("operation")) {
        control.operation = json.at("operation").get<std::string>();
        if (control.operation.empty() || json.contains("expression") || control.neutral != 0 ||
            control.minimum < -1 || control.maximum > 1)
            throw std::runtime_error("Built-in operations require neutral 0 and a range within [-1, 1]");
        return control;
    }

    const auto& target = json.at("target");
    const auto type = target.at("type").get<std::string>();
    auto field = target.value("field", "value");
    std::vector<std::string> keys;
    std::string track;
    Target kind;
    if (type == "formant") {
        kind = Target::Formant;
        keys = target.at("banks").get<std::vector<std::string>>();
        if (field == "intensity") field = "intencity";
        if (!IsOneOf(field, {"frequency", "intencity", "width"}))
            throw std::runtime_error("Unsupported formant field");
        for (const auto& key : keys)
            if (!IsOneOf(key, {"A", "a", "i", "u", "m", "n"}))
                throw std::runtime_error("Unknown formant bank: " + key);
    } else if (type == "consonant") {
        kind = Target::Consonant;
        keys = target.at("phonemes").get<std::vector<std::string>>();
        track = target.at("track").get<std::string>();
        if (field != "value" || !IsOneOf(track, {"volumes", "fricatives"}))
            throw std::runtime_error("Consonant formulas target volumes.value or fricatives.value");
    } else if (type == "voice") {
        kind = Target::Voice;
        keys = {field};
        if (!IsOneOf(field, {"f0", "fricative", "intonationScale"}))
            throw std::runtime_error("Unsupported voice field");
    } else {
        throw std::runtime_error("Unknown target type: " + type);
    }
    if (keys.empty() || std::set<std::string>(keys.begin(), keys.end()).size() != keys.size())
        throw std::runtime_error("Target list must contain unique keys");
    const auto mode = json.at("mode").get<std::string>();
    if (!IsOneOf(mode, {"multiply", "add"})) throw std::runtime_error("mode must be multiply or add");
    control.formula.emplace(AbstractControl::Formula{kind, std::move(keys), std::move(track), std::move(field),
        mode == "multiply", ControlExpression(json.at("expression").get<std::string>())});
    return control;
}

bool ValidValue(const AbstractControl::Formula& formula, double value)
{
    if (!std::isfinite(value)) return false;
    if (formula.field == "frequency") return value > 0 && value <= 23999;
    if (IsOneOf(formula.field, {"width", "f0"})) return value > 0;
    if (formula.field == "fricative" || formula.track == "fricatives") return value >= 0 && value <= 1;
    return formula.track == "volumes" || value >= 0;
}

template<class Visit>
void VisitTargets(const AbstractControl::Formula& formula, const Json& baseline, double x, Visit visit)
{
    if (formula.target == Target::Voice) {
        const double base = Number(baseline, formula.field.c_str(), formula.field == "intonationScale" ? 1. : missing);
        if (ValidValue(formula, base))
            visit(Pointer{} / formula.field, ControlExpression::Values{x, base, missing, missing, missing, missing, 0.});
        return;
    }

    const bool isFormant = formula.target == Target::Formant;
    const char* category = isFormant ? "formants" : "consonants";
    const auto* section = Member(baseline, category);
    if (!section) return;
    for (const auto& key : formula.keys) {
        const auto it = section->find(key);
        if (it == section->end()) continue;
        const auto* points = &*it;
        auto path = Pointer{} / category / key;
        if (points && !isFormant) {
            points = Member(*points, formula.track.c_str());
            path /= formula.track;
        }
        if (!points || !points->is_array()) continue;
        for (std::size_t i = 0; i < points->size(); ++i) {
            const auto& point = (*points)[i];
            const double base = Number(point, formula.field.c_str());
            if (!ValidValue(formula, base)) continue;
            visit(path / i / formula.field, ControlExpression::Values{x, base,
                isFormant ? Number(point, "frequency") : missing,
                isFormant ? Number(point, "width") : missing,
                isFormant ? Number(point, "intencity") : missing,
                isFormant ? missing : Number(point, "time"), static_cast<double>(i)});
        }
    }
}

struct Contribution {
    double multiplier = 1;
    double addition = 0;
    double base = 0;
    const AbstractControl* last = nullptr;
};
}

std::vector<AbstractControl> AbstractControl::Load(const std::filesystem::path& directory,
                                                  std::vector<std::string>& errors)
{
    std::vector<AbstractControl> controls;
    std::vector<std::filesystem::path> files;
    std::error_code error;
    for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
        std::error_code kindError;
        auto extension = it->path().extension().u8string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (extension == ".json" && it->is_regular_file(kindError)) files.push_back(it->path());
    }
    if (error) errors.push_back("abstract-controls: cannot read the definition folder");
    std::sort(files.begin(), files.end());

    std::set<std::string> ids, operations;
    for (const auto& path : files) {
        const auto name = path.filename().u8string();
        auto add = [&](const Json& json) {
            try {
                auto control = ParseControl(json);
                if (ids.count(control.id)) throw std::runtime_error("Duplicate id: " + control.id);
                if (!control.operation.empty() && operations.count(control.operation))
                    throw std::runtime_error("Duplicate operation: " + control.operation);
                ids.insert(control.id);
                if (!control.operation.empty()) operations.insert(control.operation);
                controls.push_back(std::move(control));
            } catch (const std::exception& e) {
                errors.push_back(name + ": " + e.what());
            }
        };
        try {
            std::ifstream input(path, std::ios::binary);
            if (!input) throw std::runtime_error("Cannot open file");
            const auto json = Json::parse(input);
            if (json.is_array()) {
                for (const auto& item : json) add(item);
            } else add(json);
        } catch (const std::exception& e) {
            errors.push_back(name + ": " + e.what());
        }
    }
    return controls;
}

bool AbstractControl::HasTargets(const Json& baseline) const
{
    bool found = false;
    if (formula) VisitTargets(*formula, baseline, neutral, [&](const auto&, const auto&) { found = true; });
    return found;
}

double AbstractControl::SliderValue(int position) const
{
    if (position < 0) return neutral + (neutral - minimum) * (position / 100.);
    return neutral + (maximum - neutral) * (position / 100.);
}

std::string ApplyControlFormulas(const Json& baseline, Json& adjusted,
                                 const std::vector<std::pair<const AbstractControl*, double>>& active)
{
    std::map<std::string, Contribution> combined;
    for (const auto& [control, x] : active) {
        const auto& formula = *control->formula;
        try {
            VisitTargets(formula, baseline, x, [&](const auto& path, const auto& values) {
                const double value = formula.expression.Evaluate(values);
                auto& sums = combined[path.to_string()];
                if (formula.multiply) sums.multiplier *= value;
                else sums.addition += value;
                sums.base = values[ControlExpression::Base];
                sums.last = control;
            });
        } catch (const std::exception& e) {
            return control->label + " (" + control->id + "): " + e.what();
        }
    }
    // Validate before mutating any field, including values shared by several controls.
    std::vector<std::pair<Pointer, double>> updates;
    for (const auto& [name, sums] : combined) {
        const Pointer path(name);
        const double current = adjusted.contains(path) ? adjusted.at(path).get<double>() : sums.base;
        const double next = current * sums.multiplier + sums.addition;
        if (!ValidValue(*sums.last->formula, next))
            return sums.last->label + " (" + sums.last->id + "): " + name + " is outside its valid range";
        if (next != current) updates.emplace_back(path, next);
    }
    for (const auto& [path, value] : updates) adjusted[path] = value;
    return {};
}
