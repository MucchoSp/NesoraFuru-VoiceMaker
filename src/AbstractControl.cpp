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

AbstractControl::Formula ParseEffect(const Json& json)
{
    const auto& target = json.at("target");
    const auto type = target.at("type").get<std::string>();
    auto field = target.value("field", "value");
    std::vector<std::string> keys;
    std::string track;
    const SourceParameters::Parameter* source = nullptr;
    Target kind;
    if (type == "formant") {
        kind = Target::Formant;
        keys = target.at("banks").get<std::vector<std::string>>();
        if (field == "intencity") field = "intensity";
        if (!IsOneOf(field, {"frequency", "intensity", "width"}))
            throw std::runtime_error("Unsupported formant field");
        for (const auto& key : keys)
            if (!IsOneOf(key, {"A", "a", "i", "u", "m", "n"}))
                throw std::runtime_error("Unknown formant bank: " + key);
    } else if (type == "consonant") {
        kind = Target::Consonant;
        keys = target.at("phonemes").get<std::vector<std::string>>();
        track = target.at("track").get<std::string>();
        const bool vector = track == "vowelVetors" && IsOneOf(field, {"x", "y", "z"});
        if (!vector && (field != "value" || !IsOneOf(track, {"volumes", "fricatives"})))
            throw std::runtime_error("Invalid consonant track or field");
    } else if (type == "voice") {
        kind = Target::Voice;
        keys = {field};
        if (!IsOneOf(field, {"f0", "fricative", "intonationScale"}))
            throw std::runtime_error("Unsupported voice field");
    } else if (IsOneOf(type, {"harmonics", "phonation", "fricativeResponse"})) {
        kind = Target::Source;
        track = target.value("track", "");
        source = SourceParameters::Find(type, track, field);
        if (!source) throw std::runtime_error("Unsupported " + type + " track or field: " + field);
        keys = {type};
    } else {
        throw std::runtime_error("Unknown target type: " + type);
    }
    if (keys.empty() || std::set<std::string>(keys.begin(), keys.end()).size() != keys.size())
        throw std::runtime_error("Target list must contain unique keys");
    const auto mode = json.at("mode").get<std::string>();
    if (!IsOneOf(mode, {"multiply", "add"})) throw std::runtime_error("mode must be multiply or add");
    auto indices = target.value("indices", std::vector<std::size_t>{});
    if (target.contains("indices") && (indices.empty() ||
        std::any_of(target.at("indices").begin(), target.at("indices").end(), [](const Json& i) {
            return !i.is_number_integer() || i < 0;
        }))) throw std::runtime_error("indices must contain nonnegative integers");
    if (source && !indices.empty()) {
        if (source != &SourceParameters::individual)
            throw std::runtime_error("Only harmonics.intensitys accepts source indices");
        if (*std::max_element(indices.begin(), indices.end()) >= SourceParameters::harmonicCount ||
            std::set<std::size_t>(indices.begin(), indices.end()).size() != indices.size())
            throw std::runtime_error("Harmonic indices must be unique and in 0..239");
    }
    const bool floorAtZero = kind == Target::Formant && field == "intensity" && target.value("floorAtZero", false);
    const bool clampMix = ((kind == Target::Voice && field == "fricative") ||
                          (kind == Target::Consonant && track == "fricatives")) && target.value("clampMix", false);
    return {kind, std::move(keys), std::move(track), std::move(field), std::move(indices),
            target.value("excludeStart", false), target.value("excludeZero", false), floorAtZero, clampMix,
            target.value("boundedFrequency", false),
            mode == "multiply", ControlExpression(json.at("expression").get<std::string>()),
            source, source && target.value("clampToRange", false)};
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
        if (control.operation.empty() || (json.contains("expression") || json.contains("effects") || json.contains("parameterOnly") || json.contains("input")) || control.neutral != 0 ||
            control.minimum < -1 || control.maximum > 1)
            throw std::runtime_error("Built-in operations require neutral 0 and a range within [-1, 1]");
        return control;
    }

    control.parameterOnly = json.value("parameterOnly", false);
    control.input = json.value("input", "");
    if (control.parameterOnly) {
        if (json.contains("target") || json.contains("expression") || json.contains("effects") || !control.input.empty())
            throw std::runtime_error("Parameter-only controls do not define effects or inputs");
    } else if (json.contains("effects")) {
        const auto& effects = json.at("effects");
        if (!effects.is_array() || effects.empty() || json.contains("target") || json.contains("expression"))
            throw std::runtime_error("effects must be a non-empty array of targets and expressions");
        for (const auto& effect : effects) control.effects.push_back(ParseEffect(effect));
    } else {
        control.effects.push_back(ParseEffect(json));
    }
    return control;
}

bool ValidValue(const AbstractControl::Formula& formula, double value)
{
    if (!std::isfinite(value)) return false;
    if (formula.source)
        return value >= formula.source->Minimum() && value <= formula.source->maximum;
    if (formula.field == "frequency") return value > 0 && value <= 23999;
    if (IsOneOf(formula.field, {"width", "f0"})) return value > 0;
    if (formula.field == "fricative" || formula.track == "fricatives" || formula.track == "vowelVetors") return value >= 0 && value <= 1;
    return formula.track == "volumes" || value >= 0;
}

template<class Visit>
void VisitTargets(const AbstractControl::Formula& formula, const Json& baseline, double x, double y, Visit visit)
{
    const double f0 = Number(baseline, "f0");
    if (const auto* source = formula.source) {
        if (!baseline.is_object()) return;
        auto path = source->Path();
        const auto* section = Member(baseline, source->type);
        if (section && !section->is_object()) return;
        if (*source->track && section) {
            section = Member(*section, source->track);
            if (section && !section->is_object()) return;
        }
        const auto* item = section ? Member(*section, source->field) : nullptr;
        if (source == &SourceParameters::individual) {
            if (item && !item->is_array()) return;
            auto apply = [&](std::size_t i) {
                double base = source->initial;
                if (item && i < item->size()) {
                    if (!(*item)[i].is_number()) return;
                    base = (*item)[i].get<double>();
                }
                if (!ValidValue(formula, base) || (formula.excludeZero && base == 0)) return;
                visit(path / i, ControlExpression::Values{x, base, f0 * (i + 1), missing, base,
                                                         missing, double(i), y, f0, missing});
            };
            if (formula.indices.empty()) {
                for (int i = 0; i < SourceParameters::harmonicCount; ++i) apply(i);
            } else {
                for (auto i : formula.indices) apply(i);
            }
            return;
        }
        const double base = section ? Number(*section, source->field, source->initial) : source->initial;
        if (!ValidValue(formula, base) || (formula.excludeZero && base == 0)) return;
        double hz = missing, q = missing;
        if (*source->track) {
            hz = section ? Number(*section, "hz", SourceParameters::lowHz.initial) : SourceParameters::lowHz.initial;
            q = section ? Number(*section, "q", SourceParameters::lowQ.initial) : SourceParameters::lowQ.initial;
        }
        visit(path, ControlExpression::Values{x, base, hz, missing, missing, missing, 0., y, f0, q});
        return;
    }
    if (formula.target == Target::Voice) {
        const double base = Number(baseline, formula.field.c_str(), formula.field == "intonationScale" ? 1. : missing);
        if (ValidValue(formula, base))
            visit(Pointer{} / formula.field, ControlExpression::Values{x, base, missing, missing, missing, missing, 0., y, f0, missing});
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
            if (!formula.indices.empty() &&
                std::find(formula.indices.begin(), formula.indices.end(), i) == formula.indices.end()) continue;
            const auto& point = (*points)[i];
            const double time = isFormant ? missing : Number(point, "time");
            if (formula.excludeStart && (!std::isfinite(time) || time == 0)) continue;
            if (formula.track == "vowelVetors") {
                const auto* vector = Member(point, "vector");
                const auto axis = static_cast<std::size_t>(formula.field.front() - 'x');
                if (!vector || !vector->is_array() || vector->size() != 3 || !(*vector)[axis].is_number()) continue;
                const double base = (*vector)[axis].get<double>();
                if (ValidValue(formula, base))
                    visit(path / i / "vector" / axis,
                          ControlExpression::Values{x, base, missing, missing, missing, time, double(i), y, f0, missing});
                continue;
            }
            const double base = Number(point, formula.field.c_str());
            if (!ValidValue(formula, base) || (formula.excludeZero && base == 0)) continue;
            visit(path / i / formula.field, ControlExpression::Values{x, base,
                isFormant ? Number(point, "frequency") : missing,
                isFormant ? Number(point, "width") : missing,
                isFormant ? Number(point, "intensity") : missing, time, double(i), y, f0, missing});
        }
    }
}

struct Contribution {
    double multiplier = 1;
    double addition = 0;
    double base = 0;
    std::size_t harmonicNumber = 0;
    const AbstractControl* last = nullptr;
    const AbstractControl::Formula* effect = nullptr;
    bool boundedFrequency = false;
    bool floorAtZero = false;
    bool clampMix = false;
    bool clampToRange = false;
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
    std::set<std::string> inputs;
    for (const auto& control : controls)
        if (control.parameterOnly) inputs.insert(control.id);
    controls.erase(std::remove_if(controls.begin(), controls.end(), [&](const AbstractControl& control) {
        if (control.input.empty() || inputs.count(control.input)) return false;
        errors.push_back(control.id + ": unknown parameter " + control.input);
        return true;
    }), controls.end());
    return controls;
}

bool AbstractControl::HasTargets(const Json& baseline) const
{
    bool found = false;
    for (const auto& effect : effects)
        VisitTargets(effect, baseline, neutral, 0, [&](const auto&, const auto&) { found = true; });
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
    std::map<std::string, double> inputs;
    for (const auto& [control, x] : active)
        if (control->parameterOnly) inputs.emplace(control->id, x);

    for (const auto& [control, x] : active) {
        try {
            const double y = control->input.empty() ? missing : inputs.at(control->input);
            for (const auto& effect : control->effects) {
                VisitTargets(effect, baseline, x, y, [&](const auto& path, const auto& values) {
                    const double value = effect.expression.Evaluate(values);
                    auto& sums = combined[path.to_string()];
                    if (effect.multiply) sums.multiplier *= value;
                    else sums.addition += value;
                    sums.base = values[ControlExpression::Base];
                    if (effect.source == &SourceParameters::individual)
                        sums.harmonicNumber = static_cast<std::size_t>(values[ControlExpression::Index]) + 1;
                    sums.last = control;
                    sums.effect = &effect;
                    sums.floorAtZero |= effect.floorAtZero;
                    sums.clampMix |= effect.clampMix;
                    sums.clampToRange |= effect.clampToRange;
                    sums.boundedFrequency |= effect.target == Target::Formant && effect.field == "frequency" &&
                                             effect.boundedFrequency;
                });
            }
        } catch (const std::exception& e) {
            return control->label + " (" + control->id + "): " + e.what();
        }
    }
    std::map<std::string, double> updates;
    std::set<std::string> boundedBanks;
    std::size_t harmonicCount = 0;
    for (const auto& [name, sums] : combined) {
        const Pointer path(name);
        const double current = adjusted.contains(path) ? adjusted.at(path).get<double>() : sums.base;
        const double raw = current * sums.multiplier + sums.addition;
        double next = raw;
        if (sums.floorAtZero) next = std::max(0., next);
        if (sums.clampMix) next = std::clamp(next, 0., 1.);
        if (sums.clampToRange)
            next = std::clamp(next, sums.effect->source->Minimum(), sums.effect->source->maximum);
        if (!std::isfinite(raw) || (!sums.boundedFrequency && !ValidValue(*sums.effect, next)))
            return sums.last->label + " (" + sums.last->id + "): " + name + " is outside its valid range";
        if (next == current) continue;
        updates.emplace(name, next);
        harmonicCount = std::max(harmonicCount, sums.harmonicNumber);
        if (sums.boundedFrequency) boundedBanks.insert(path.parent_pointer().parent_pointer().to_string());
    }

    for (const auto& bankPath : boundedBanks) {
        const Pointer bank(bankPath);
        const auto& points = adjusted.at(bank);
        double scale = 1;
        double previousBase = 0, previousDelta = 0;
        bool ordered = true;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const double current = Number(points[i], "frequency");
            if (!(current > previousBase && current <= 23999)) {
                ordered = false;
                break;
            }
            const auto it = updates.find((bank / i / "frequency").to_string());
            const double delta = it != updates.end() ? it->second - current : 0;
            if (delta > 0) scale = std::min(scale, (23999 - current) / delta);
            if (delta < previousDelta)
                scale = std::min(scale, 0.99 * (current - previousBase) / (previousDelta - delta));
            previousBase = current;
            previousDelta = delta;
        }
        for (std::size_t i = 0; i < points.size(); ++i) {
            const auto it = updates.find((bank / i / "frequency").to_string());
            if (it == updates.end()) continue;
            const double current = Number(points[i], "frequency");
            // Unordered imported banks keep their assigned indices without sorting.
            if (!ordered) it->second = std::clamp(it->second, std::numeric_limits<double>::min(), 23999.);
            else if (scale < 1) it->second = current + (it->second - current) * scale;
        }
    }

    if (harmonicCount) SourceParameters::ExtendHarmonics(adjusted, harmonicCount);
    for (const auto& [name, value] : updates) {
        const Pointer path(name);
        if (!adjusted.contains(path) || adjusted.at(path) != value) adjusted[path] = value;
    }
    return {};
}
