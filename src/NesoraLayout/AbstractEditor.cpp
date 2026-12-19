// SPDX-License-Identifier: MIT
#include "AbstractEditor.h"
#include "CurveEditor.h"
#include "../AbstractPreset.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <vector>
#include <wx/file.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <utility>

namespace {
using Json = AbstractEditor::Json;
const wxString presetFilter = wxS("調整プリセット (*.nesorapreset)|*.nesorapreset");

void ReportPreset(wxWindow* editor, const wxString& action, const wxString& path)
{
    auto* frame = dynamic_cast<wxFrame*>(wxGetTopLevelParent(editor));
    if (frame && frame->GetStatusBar())
        frame->SetStatusText(action + wxS("　") + wxFileName(path).GetFullName());
}

// Mouth banks come first. Each maps to the nasal bank at the same index.
constexpr const char* formantBanks[] = {"u", "i", "A", "a", "m", "n"};
constexpr const char* nasalPartners[] = {"m", "m", "n", "n"};
constexpr auto mouthCount = std::size(nasalPartners);
constexpr const char* sibilants[] = {"s", "sh"};
constexpr const char* fricatives[] = {"s", "sh", "h"};
constexpr const char* voicedObstruents[] = {"g", "d", "b", "j"};
constexpr const char* stops[] = {"k", "t", "p"};
// Mei uses five HTS states of at least one 5 ms frame each.
constexpr double minPhoneDuration = 0.025;
constexpr double samplePeriod = 1. / 48000;
constexpr double frequencyLimit = 23999.0;

const Json* Member(const Json& object, const char* key)
{
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &*it;
}

double Number(const Json& object, const char* key,
              double fallback = std::numeric_limits<double>::quiet_NaN())
{
    const auto* value = Member(object, key);
    if (!value) return fallback;
    return value->is_number() ? value->get<double>() : std::numeric_limits<double>::quiet_NaN();
}

const Json* ArrayMember(const Json& object, const char* key)
{
    const auto* array = Member(object, key);
    return array && array->is_array() ? array : nullptr;
}

const Json* ConsonantTrack(const Json& consonants, const char* phoneme, const char* track)
{
    const auto* consonant = Member(consonants, phoneme);
    return consonant ? ArrayMember(*consonant, track) : nullptr;
}

double Gain(double decibels)
{
    return std::pow(10., decibels / 20);
}

bool CanScaleVolumes(const Json* track, double maxDb)
{
    const double maxGain = Gain(maxDb);
    return track && !track->empty() && std::all_of(track->begin(), track->end(), [maxGain](const Json& point) {
        return std::isfinite(Number(point, "value") * maxGain);
    });
}

void ScaleVolumes(Json& track, double decibels)
{
    if (decibels == 0) return;
    const double gain = Gain(decibels);
    for (auto& point : track) {
        const double value = Number(point, "value");
        if (value != 0) point["value"] = value * gain;
    }
}

bool CanRoundShi(const Json* track)
{
    return track && !track->empty() && std::all_of(track->begin(), track->end(), [](const Json& point) {
        const auto* vector = ArrayMember(point, "vector");
        return vector && vector->size() == 3 && std::all_of(vector->begin(), vector->end(), [](const Json& axis) {
            return axis.is_number() && std::isfinite(axis.get<double>());
        });
    });
}

bool CanAdjustNoise(const Json* track)
{
    if (!track) return false;
    bool hasMixedPoint = false;
    for (const auto& point : *track) {
        const double ratio = Number(point, "value");
        if (!(ratio >= 0 && ratio <= 1)) return false;
        hasMixedPoint |= ratio > 0 && ratio < 1;
    }
    return hasMixedPoint;
}

struct Attack {
    double start;
    double peak;
    double limit;
};

std::optional<Attack> FindAttack(const Json* track)
{
    if (!track) return std::nullopt;

    std::vector<std::pair<double, double>> fromStart;
    double firstFromEnd = std::numeric_limits<double>::max();
    double maxVolume = 0;
    for (const auto& point : *track) {
        const double time = Number(point, "time");
        const double volume = Number(point, "value");
        if (!std::isfinite(time) || !std::isfinite(volume) || volume < 0) return std::nullopt;
        maxVolume = std::max(maxVolume, volume);
        if (time >= 0)
            fromStart.emplace_back(time, volume);
        else
            firstFromEnd = std::min(firstFromEnd, minPhoneDuration + time);
    }

    std::sort(fromStart.begin(), fromStart.end());
    if (fromStart.empty() || fromStart.front().second != 0 || maxVolume == 0)
        return std::nullopt;
    if (std::adjacent_find(fromStart.begin(), fromStart.end(), [](const auto& a, const auto& b) {
        return a.first == b.first;
    }) != fromStart.end()) return std::nullopt;

    const auto peak = std::find_if(fromStart.begin(), fromStart.end(), [maxVolume](const auto& point) {
        return point.second == maxVolume;
    });
    if (peak == fromStart.end()) return std::nullopt;

    const auto next = std::next(peak);
    const double firstFixed = next == fromStart.end() ? firstFromEnd : std::min(next->first, firstFromEnd);
    // A custom curve may already depend on a longer phone. In that case, allow shortening only.
    const double limit = std::max(peak->first, firstFixed - samplePeriod);
    return Attack{fromStart.front().first, peak->first, limit};
}

void ScaleAttack(Json& track, const Attack& attack, double ratio)
{
    const double duration = attack.peak - attack.start;
    const double adjustedDuration = duration * std::min(ratio, (attack.limit - attack.start) / duration);
    if (adjustedDuration == duration) return;

    for (auto& point : track) {
        const double time = Number(point, "time");
        if (time > attack.start && time <= attack.peak) {
            const double fraction = (time - attack.start) / duration;
            point["time"] = attack.start + fraction * adjustedDuration;
        }
    }
}

// Keep row identities while finding neighboring points in each time reference.
struct VolumePoint {
    double time;
    double value;
    std::size_t index;
};

struct VolumePoints {
    std::vector<VolumePoint> start, end;
};

std::optional<VolumePoints> ReadVolumePoints(const Json* track)
{
    if (!track) return std::nullopt;
    VolumePoints points;
    for (std::size_t i = 0; i < track->size(); ++i) {
        const double time = Number((*track)[i], "time");
        const double value = Number((*track)[i], "value");
        if (!std::isfinite(time) || !std::isfinite(value) || value < 0) return std::nullopt;
        auto& side = time < 0 ? points.end : points.start;
        side.push_back({time, value, i});
    }
    for (auto* side : {&points.start, &points.end}) {
        std::sort(side->begin(), side->end(), [](const auto& a, const auto& b) { return a.time < b.time; });
        if (std::adjacent_find(side->begin(), side->end(),
                               [](const auto& a, const auto& b) { return a.time == b.time; }) != side->end())
            return std::nullopt;
    }
    return points;
}

struct Release {
    VolumePoint before, peak, after;
    double earliest, latest;
};

std::optional<Release> FindRelease(const Json* track)
{
    const auto points = ReadVolumePoints(track);
    if (!points) return std::nullopt;
    const auto& end = points->end;
    std::optional<Release> release;
    for (std::size_t i = 1; i + 1 < end.size(); ++i) {
        if (!(end[i - 1].value == 0 && end[i].value > 0 && end[i + 1].value == 0)) continue;
        // Ambiguous templates stay available in the detailed consonant editor.
        if (release) return std::nullopt;
        double earliest = (points->start.empty() ? 0. : points->start.back().time) - minPhoneDuration;
        if (i >= 2) earliest = std::max(earliest, end[i - 2].time);
        const double latest = i + 2 < end.size() ? end[i + 2].time : 0.;
        release = Release{end[i - 1], end[i], end[i + 1],
                          std::min(end[i - 1].time, earliest + samplePeriod),
                          std::max(end[i + 1].time, latest - samplePeriod)};
    }
    return release;
}

struct Tap {
    VolumePoint hold;
    double latest;
};

std::optional<Tap> FindTap(const Json* track)
{
    const auto points = ReadVolumePoints(track);
    if (!points || points->start.size() < 2) return std::nullopt;
    const auto& start = points->start;
    const double holdValue = start[1].value;
    if (start[0].time != 0 || start[0].value != 0 || holdValue > 0.15) return std::nullopt;
    const auto audible = [holdValue](const VolumePoint& point) { return point.value > holdValue; };
    if (!std::any_of(start.begin() + 2, start.end(), audible) &&
        !std::any_of(points->end.begin(), points->end.end(), audible)) return std::nullopt;
    double next = start.size() > 2 ? start[2].time : minPhoneDuration;
    if (!points->end.empty()) next = std::min(next, minPhoneDuration + points->end.front().time);
    return Tap{start[1], std::max(start[1].time, next - samplePeriod)};
}

bool OrderedFrequencies(const Json& bank)
{
    double previous = 0;
    for (const auto& peak : bank) {
        const double frequency = Number(peak, "frequency");
        if (!(frequency > previous && frequency <= frequencyLimit)) return false;
        previous = frequency;
    }
    return true;
}

double BandWeight(double frequency, double center, double spread)
{
    const double distance = std::log2(frequency / center) / spread;
    return std::exp(-0.5 * distance * distance);
}

double Blend(double value, double target, double amount)
{
    return (1 - amount) * value + amount * target;
}

double Semitones(double offset)
{
    return std::exp2(offset / 12);
}

// J09: offset each mouth bank in log frequency around the original per-peak mean.
// Limit both axes together so a peak cannot cross its neighbors or the frequency limit.
void ApplyVowelContrast(Json& formants, const Json& baseline,
                        const std::array<double, 2>& positions)
{
    std::array<std::array<double, 2>, mouthCount> offsets{};
    for (std::size_t peak = 0; peak < positions.size(); ++peak) {
        if (positions[peak] == 0) continue;
        double mean = 0;
        for (std::size_t bank = 0; bank < mouthCount; ++bank) {
            offsets[bank][peak] = std::log2(Number(baseline.at(formantBanks[bank])[peak], "frequency"));
            mean += offsets[bank][peak] / mouthCount;
        }
        for (auto& bank : offsets)
            bank[peak] = 0.35 * positions[peak] * (bank[peak] - mean);
    }

    const double maxFrequency = std::log2(frequencyLimit);
    const double minFrequency = std::log2(std::numeric_limits<double>::denorm_min());
    double scale = 1;
    for (std::size_t bank = 0; bank < mouthCount; ++bank) {
        const auto& peaks = formants.at(formantBanks[bank]);
        double previous = minFrequency;
        double previousOffset = 0;
        for (std::size_t peak = 0; peak < std::min<std::size_t>(peaks.size(), 3); ++peak) {
            const double frequency = std::log2(Number(peaks[peak], "frequency"));
            const double offset = peak < positions.size() ? offsets[bank][peak] : 0;
            if (offset > 0)
                scale = std::min(scale, (maxFrequency - frequency) / offset);
            if (offset < previousOffset)
                scale = std::min(scale, 0.99 * (frequency - previous) / (previousOffset - offset));
            previous = frequency;
            previousOffset = offset;
        }
    }

    if (scale <= 0) return;
    for (std::size_t bank = 0; bank < mouthCount; ++bank) {
        auto& peaks = formants.at(formantBanks[bank]);
        for (std::size_t peak = 0; peak < std::min(peaks.size(), positions.size()); ++peak) {
            const double offset = scale * offsets[bank][peak];
            if (offset != 0)
                peaks[peak]["frequency"] = Number(peaks[peak], "frequency") * std::exp2(offset);
        }
    }
}
}

AbstractEditor::AbstractEditor(wxWindow* parent, Json& data, std::function<void()> changed,
                               std::function<void(const Json&)> preview)
    : wxPanel(parent), data_(data), changed_(std::move(changed))
{
    controls_ = new wxScrolledWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL);
    controls_->SetScrollRate(0, FromDIP(12));
    auto* sections = new wxBoxSizer(wxVERTICAL);
    auto addSection = [&](const wxString& title) {
        auto* box = new wxStaticBoxSizer(wxVERTICAL, controls_, title);
        auto* rows = new wxFlexGridSizer(4, FromDIP(5), FromDIP(10));
        rows->AddGrowableCol(2);
        box->Add(rows, 0, wxEXPAND | wxALL, FromDIP(6));
        sections->Add(box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(8));
        return std::make_pair(box->GetStaticBox(), rows);
    };
    static constexpr const char* operations[] = {
        "resonance", "brightness", "pitch", "sibilance", "vowel-contrast1", "vowel-contrast2",
        "nasality", "vowel-core", "vowel-sheen", "sibilance-balance", "shi-roundness",
        "voiced-noise", "fricative-attack", "release-gain", "release-lead", "release-tail",
        "tap-length", "tap-volume",
    };
    static_assert(std::size(operations) == ControlCount);
    const auto executable = std::filesystem::u8path(wxStandardPaths::Get().GetExecutablePath().utf8_string());
    std::vector<std::string> errors;
    definitions_ = AbstractControl::Load(executable.parent_path() / "abstract-controls", errors);
    std::map<std::string, std::pair<wxStaticBox*, wxFlexGridSizer*>> groups;
    for (const auto& rule : definitions_) {
        const auto native = std::find(std::begin(operations), std::end(operations), rule.operation);
        if (!rule.operation.empty() && native == std::end(operations)) {
            errors.push_back(rule.id + ": unknown operation " + rule.operation);
            continue;
        }
        auto group = groups.find(rule.section);
        if (group == groups.end())
            group = groups.emplace(rule.section, addSection(wxString::FromUTF8(rule.section))).first;
        const auto [parent, rows] = group->second;
        const auto name = wxString::FromUTF8(rule.label);
        const auto tip = wxString::FromUTF8(rule.tooltip);
        auto addLabel = [&](const wxString& text, int flags) {
            auto* label = new wxStaticText(parent, wxID_ANY, text);
            label->SetToolTip(tip);
            rows->Add(label, 0, wxALIGN_CENTER_VERTICAL | flags);
        };
        addLabel(name, 0);
        addLabel(wxString::FromUTF8(rule.low), wxALIGN_RIGHT);
        auto* slider = new wxSlider(parent, wxID_ANY, 0, rule.minimum < rule.neutral ? -100 : 0,
                                    rule.maximum > rule.neutral ? 100 : 0);
        slider->SetName(name);
        slider->SetToolTip(tip);
        slider->SetPageSize(10);
        entries_.push_back({&rule, slider});
        rows->Add(slider, 1, wxEXPAND);
        addLabel(wxString::FromUTF8(rule.high), 0);
        slider->Bind(wxEVT_SCROLL_THUMBTRACK, [this, slider](wxScrollEvent&) { ChangeSettings(slider); });
        slider->Bind(wxEVT_SCROLL_THUMBRELEASE, [this, slider](wxScrollEvent&) {
            ChangeSettings(slider);
            history_.EndGroup();
        });
        slider->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) { ChangeSettings(); });

        if (native != std::end(operations)) {
            const auto control = native - std::begin(operations);
            sliders_[control] = slider;
            if (control != Pitch) continue;

            matchPitch_ = new wxCheckBox(parent, wxID_ANY, wxS("平均音程を声の設定に合わせる"));
            matchPitch_->SetToolTip(wxS("読み上げの平均音程を、この声の基本周波数に合わせます。"));
            rows->AddSpacer(1);
            rows->AddSpacer(1);
            rows->Add(matchPitch_, 0, wxALIGN_CENTER_VERTICAL);
            rows->AddSpacer(1);
            matchPitch_->Bind(wxEVT_CHECKBOX, [this, slider](wxCommandEvent&) {
                const bool match = matchPitch_->GetValue();
                slider->Enable(match);
                if (!match) slider->SetValue(0);
                ChangeSettings();
            });
        }
    }
    controls_->SetSizer(sections);

    auto* buttons = new wxBoxSizer(wxHORIZONTAL);
    auto* original = new wxButton(this, wxID_ANY, wxS("調整前の声を試聴"));
    reset_ = new wxButton(this, wxID_ANY, wxS("調整を戻す"));
    original->SetToolTip(wxS("下に入力した文章を、抽象編集タブを開いた時点の声で読み上げます。"));
    reset_->SetToolTip(wxS("このタブのつまみとチェックを、開いた時点の状態に戻します。"));
    buttons->Add(original, 0, wxRIGHT, FromDIP(8));
    buttons->Add(reset_, 0, wxRIGHT, FromDIP(8));
    confirm_ = new wxButton(this, wxID_ANY, wxS("調整を確定…"));
    confirm_->SetToolTip(wxS("確認後、下書きの調整を編集中の声に反映します。"));
    buttons->Add(confirm_);
    if (!errors.empty()) {
        auto* details = new wxButton(this, wxID_ANY, wxS("定義ファイルのエラー"));
        buttons->Add(details, 0, wxLEFT, FromDIP(8));
        wxString message;
        for (const auto& error : errors) message += wxString::FromUTF8(error) + "\n";
        details->Bind(wxEVT_BUTTON, [this, message](wxCommandEvent&) {
            wxMessageBox(message, wxS("抽象編集の定義"), wxOK | wxICON_WARNING, this);
        });
    }
    buttons->AddStretchSpacer();
    auto* openPreset = new wxButton(this, wxID_ANY, wxS("プリセットを開く…"));
    savePreset_ = new wxButton(this, wxID_ANY, wxS("プリセットを保存…"));
    openPreset->SetToolTip(wxS("現在のつまみを保存した位置に置き換えます。確定前に試聴でき、Ctrl+Z で元に戻せます。"));
    savePreset_->SetToolTip(wxS("調整を確定する前に、今のつまみの位置と平均音程の設定を別ファイルに保存します。"));
    buttons->Add(openPreset, 0, wxLEFT, FromDIP(8));
    buttons->Add(savePreset_, 0, wxLEFT, FromDIP(8));
    openPreset->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { OpenPreset(); });
    savePreset_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { SavePreset(); });
    confirm_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { ConfirmDraft(); });
    original->Bind(wxEVT_BUTTON, [this, preview = std::move(preview)](wxCommandEvent&) { preview(baseline_); });
    reset_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        RestoreSettings(InitialSettings());
        ChangeSettings();
    });

    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(new wxStaticText(this, wxID_ANY, wxS("調整前の位置は、両方向のつまみは中央、片方向のつまみは左端です。")),
                0, wxEXPAND | wxALL, FromDIP(8));
    layout->Add(buttons, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(8));
    formulaNotice_ = new wxStaticText(this, wxID_ANY, {});
    formulaNotice_->Hide();
    layout->Add(formulaNotice_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(8));
    graph_ = new CurveEditor(this, draft_, true, {}, &baseline_);
    layout->Add(graph_, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(8));
    layout->Add(controls_, 1, wxEXPAND);
    status_ = new wxStaticText(controls_, wxID_ANY, {});
    sections->Add(status_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(8));
    SetSizer(layout);
}

void AbstractEditor::BeginEditing(bool reloadGraph)
{
    deferredHistory_.reset();
    baseline_ = data_;
    draft_ = baseline_;
    formulaError_.clear();
    ShowFormulaError();
    for (const auto& entry : entries_) {
        if (entry.widget == sliders_[Resonance])
            entry.widget->SetMax(entry.definition->maximum > 0 ? 100 : 0);
        entry.widget->SetValue(0);
        if (!entry.definition->effects.empty()) entry.widget->Enable(entry.definition->HasTargets(baseline_));
    }
    for (const auto& entry : entries_) {
        if (!entry.definition->parameterOnly) continue;
        entry.widget->Enable(std::any_of(entries_.begin(), entries_.end(), [&](const Slider& candidate) {
            return candidate.definition->input == entry.definition->id && candidate.widget->IsThisEnabled();
        }));
    }

    bool foundFormants = false;
    bool validFrequencies = true;
    bool validWidths = true;
    bool validHeights = true;
    double highest = 0;
    double widest = 0;
    if (const auto* formants = Member(baseline_, "formants")) {
        for (auto key : formantBanks) {
            const auto* bank = Member(*formants, key);
            if (!bank || !bank->is_array()) continue;
            for (const auto& peak : *bank) {
                foundFormants = true;
                const double frequency = Number(peak, "frequency");
                const double width = Number(peak, "width");
                validFrequencies &= std::isfinite(frequency) && frequency > 0;
                validWidths &= std::isfinite(width) && width * Semitones(-2) > 0;
                validHeights &= std::isfinite(Number(peak, "intensity") * 1.06);
                highest = std::max(highest, frequency);
                widest = std::max(widest, width);
            }
        }
    }
    resonanceLimit_ = Semitones(2);
    if (highest > 0) resonanceLimit_ = std::clamp(frequencyLimit / highest, 1., resonanceLimit_);
    if (widest > std::numeric_limits<double>::max() / resonanceLimit_)
        resonanceLimit_ = std::numeric_limits<double>::max() / widest;
    EnableSlider(Resonance, foundFormants && validFrequencies && validWidths);
    EnableSlider(Brightness, foundFormants && validFrequencies && validHeights);
    if (resonanceLimit_ == 1. && sliders_[Resonance]) sliders_[Resonance]->SetMax(0);

    bool contrast1 = true;
    bool contrast2 = true;
    bool nasality = true;
    bool hasVowelPeaks = false;
    bool validVowelHeights = true;
    if (const auto* formants = Member(baseline_, "formants")) {
        for (std::size_t i = 0; i < mouthCount; ++i) {
            const auto* mouth = ArrayMember(*formants, formantBanks[i]);
            const auto* nasal = ArrayMember(*formants, nasalPartners[i]);
            const bool ordered = mouth && OrderedFrequencies(*mouth);
            contrast1 &= ordered && !mouth->empty();
            contrast2 &= ordered && mouth->size() >= 2;

            const bool paired = ordered && nasal && !mouth->empty() &&
                                mouth->size() == nasal->size() && OrderedFrequencies(*nasal);
            nasality &= paired;
            if (!mouth) continue;
            for (std::size_t peak = 0; peak < mouth->size(); ++peak) {
                hasVowelPeaks = true;
                const auto& source = (*mouth)[peak];
                const double height = Number(source, "intensity");
                const double frequency = Number(source, "frequency");
                validVowelHeights &= std::isfinite(height) && std::isfinite(frequency) && frequency > 0;
                const double sourceWidth = Number(source, "width");
                if (paired) {
                    const auto& target = (*nasal)[peak];
                    const double targetWidth = Number(target, "width");
                    nasality &= std::isfinite(height) && std::isfinite(Number(target, "intensity")) &&
                                std::isfinite(sourceWidth) && sourceWidth > 0 &&
                                std::isfinite(targetWidth) && targetWidth > 0;
                }
            }
        }
    } else {
        contrast1 = contrast2 = nasality = false;
    }
    EnableSlider(VowelContrast1, contrast1);
    EnableSlider(VowelContrast2, contrast2);
    EnableSlider(Nasality, nasality);
    EnableSlider(VowelCore, hasVowelPeaks && validVowelHeights);
    EnableSlider(VowelSheen, hasVowelPeaks && validVowelHeights);

    const double pitch = Number(baseline_, "f0");
    const bool validPitch = pitch * Semitones(-4) > 0 && std::isfinite(pitch * Semitones(4));
    const auto* match = Member(baseline_, "matchVoiceF0");
    const bool matchValid = !match || match->is_boolean();
    if (matchPitch_) {
        matchPitch_->SetValue(match && *match == true);
        matchPitch_->Enable(validPitch && matchValid);
        EnableSlider(Pitch, matchPitch_->IsThisEnabled() && matchPitch_->GetValue());
    }

    UpdateConsonantSliders();

    wxString unavailable;
    for (const auto& entry : entries_) {
        const auto* control = entry.widget == sliders_[Pitch] ? static_cast<wxWindow*>(matchPitch_) : entry.widget;
        if (!control->IsThisEnabled()) {
            if (!unavailable.empty()) unavailable += wxS("、");
            unavailable += entry.widget->GetName();
        }
    }
    wxString status;
    if (!unavailable.empty())
        status = wxS("設定値がないか範囲外の項目　") + unavailable;
    if (sliders_[Resonance] && sliders_[Resonance]->IsThisEnabled() && resonanceLimit_ < Semitones(2)) {
        if (!status.empty()) status += "\n";
        status += wxS("響きの高さは、元の周波数に応じて上方向の範囲が制限されています。");
    }
    status_->SetLabel(status);
    status_->Show(!status.empty());
    status_->Wrap(FromDIP(460));
    reset_->Disable();
    confirm_->Disable();
    savePreset_->Enable();
    history_.Reset(ReadSettings());
    if (reloadGraph) graph_->Reload();
    else graph_->RefreshValues();
    controls_->Layout();
    controls_->FitInside();
}

AbstractEditor::Settings AbstractEditor::InitialSettings() const
{
    Settings initial(entries_.size() + 1, 0);
    initial.back() = matchPitch_ && Member(baseline_, "matchVoiceF0") && baseline_.at("matchVoiceF0") == true;
    return initial;
}

AbstractEditor::Settings AbstractEditor::ReadSettings() const
{
    Settings settings;
    settings.reserve(entries_.size() + 1);
    for (const auto& entry : entries_) settings.push_back(entry.widget->GetValue());
    settings.push_back(matchPitch_ && matchPitch_->GetValue());
    return settings;
}

void AbstractEditor::RestoreSettings(const Settings& settings)
{
    for (std::size_t i = 0; i < entries_.size(); ++i)
        entries_[i].widget->SetValue(settings[i]);
    if (matchPitch_) {
        const bool match = settings.back() != 0;
        matchPitch_->SetValue(match);
        EnableSlider(Pitch, match && matchPitch_->IsThisEnabled());
    }
}

void AbstractEditor::SavePreset()
{
    wxFileDialog dialog(this, wxS("調整プリセットを保存"), presetDirectory_, {}, presetFilter,
                        wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dialog.ShowModal() != wxID_OK) return;
    wxFileName path(dialog.GetPath());
    if (!path.HasExt()) {
        path.SetExt("nesorapreset");
        if (path.FileExists() &&
            wxMessageBox(path.GetFullPath() + wxS(" を上書きしますか？"), wxS("調整プリセットを保存"),
                         wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) != wxYES) return;
    }
    if (path.GetExt().CmpNoCase("nesorapreset") != 0) {
        wxMessageBox(wxS("拡張子は .nesorapreset を指定してください。"), wxS("プリセットを保存できません"),
                     wxOK | wxICON_INFORMATION, this);
        return;
    }
    AbstractPreset preset;
    for (const auto& entry : entries_)
        preset.positions.emplace(entry.definition->id, entry.widget->GetValue());
    if (matchPitch_ && matchPitch_->IsThisEnabled()) preset.matchVoiceF0 = matchPitch_->GetValue();
    wxTempFile file(path.GetFullPath());
    if (!file.IsOpened() || !file.Write(wxString::FromUTF8(preset.Serialize()), wxConvUTF8) || !file.Commit()) {
        wxMessageBox(wxS("ファイルに書き込めません。保存先を確認してください。"),
                     wxS("プリセットを保存できません"), wxOK | wxICON_ERROR, this);
        return;
    }
    presetDirectory_ = path.GetPath();
    ReportPreset(this, wxS("調整プリセットを保存しました"), path.GetFullPath());
}

void AbstractEditor::OpenPreset()
{
    wxFileDialog dialog(this, wxS("調整プリセットを開く"), presetDirectory_, {}, presetFilter,
                        wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK) return;
    AbstractPreset preset;
    try {
        wxFile file(dialog.GetPath(), wxFile::read);
        wxString text;
        if (!file.IsOpened() || !file.ReadAll(&text, wxConvUTF8))
            throw std::runtime_error("調整プリセットを読み込めません。");
        preset = AbstractPreset::Parse(text.utf8_string());
    } catch (const std::exception& e) {
        wxMessageBox(wxString::FromUTF8(e.what()), wxS("プリセットを開けません"), wxOK | wxICON_ERROR, this);
        return;
    }

    // Start from neutral positions, so a newer control cannot leak into an
    // older preset. Resolve the pitch checkbox before testing its slider.
    auto settings = InitialSettings();
    wxArrayString skipped;
    const bool canMatch = matchPitch_ && matchPitch_->IsThisEnabled();
    if (preset.matchVoiceF0.has_value()) {
        if (canMatch) settings.back() = *preset.matchVoiceF0;
        else if ((settings.back() != 0) != *preset.matchVoiceF0) skipped.Add(wxS("平均音程を声の設定に合わせる"));
    }
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        const auto& entry = entries_[i];
        const auto it = preset.positions.find(entry.definition->id);
        if (it == preset.positions.end()) continue;
        auto* slider = entry.widget;
        const bool enabled = slider == sliders_[Pitch] ? canMatch && settings.back() : slider->IsThisEnabled();
        const int value = it->second;
        if (enabled && value >= slider->GetMin() && value <= slider->GetMax()) settings[i] = value;
        else if (value != 0) skipped.Add(slider->GetName());
        preset.positions.erase(it);
    }
    for (const auto& [id, value] : preset.positions)
        if (value != 0) skipped.Add(wxString::FromUTF8(id));
    if (!skipped.empty()) {
        wxString message = wxS("この声やプラグイン構成で使えない項目があります。\n");
        for (std::size_t i = 0; i < skipped.size() && i < 8; ++i) message += wxS("\n・") + skipped[i];
        if (skipped.size() > 8) message += wxString::Format(wxS("\nほか %d 件"), int(skipped.size() - 8));
        message += wxS("\n\nこれらを除いて、現在の調整を置き換えますか？");
        if (wxMessageBox(message, wxS("調整プリセットの確認"), wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this)
            != wxYES) return;
    }

    const auto previous = ReadSettings();
    RestoreSettings(settings);
    Apply();
    if (!formulaError_.empty()) {
        const auto message = wxString::FromUTF8(formulaError_);
        RestoreSettings(previous);
        Apply();
        wxMessageBox(message, wxS("プリセットを適用できません"), wxOK | wxICON_WARNING, this);
        return;
    }
    // Record one operation only after evaluation succeeded, preserving redo
    // when a preset is cancelled or incompatible with the current voice.
    history_.EndGroup();
    if (history_.Record(ReadSettings())) deferredHistory_.reset();
    presetDirectory_ = dialog.GetDirectory();
    ReportPreset(this, wxS("調整プリセットを読み込みました"), dialog.GetPath());
}

void AbstractEditor::ChangeSettings(const void* group)
{
    if (history_.Record(ReadSettings(), group)) {
        deferredHistory_.reset();
        Apply();
    }
}

bool AbstractEditor::StepHistory(bool redo)
{
    Settings settings;
    if (!(redo ? history_.Redo(settings) : history_.Undo(settings))) return false;
    RestoreSettings(settings);
    Apply();
    return true;
}

void AbstractEditor::ReloadAfterDocumentHistory()
{
    // If undo crossed the start of the draft, redo can return to that voice later.
    auto deferred = std::move(deferredHistory_);
    if (history_.CanRedo())
        deferred = DeferredHistory{baseline_, std::move(history_)};

    BeginEditing();
    if (deferred && deferred->baseline == baseline_)
        history_ = std::move(deferred->history);
    else
        deferredHistory_ = std::move(deferred);
}

bool AbstractEditor::ConfirmDraft(bool allowDiscard)
{
    if (!HasDraft()) return true;
    if (!formulaError_.empty()) {
        const auto error = wxString::FromUTF8(formulaError_);
        if (!allowDiscard) {
            wxMessageBox(error, wxS("調整を確定できません"), wxOK | wxICON_WARNING, this);
            return false;
        }
        wxMessageDialog dialog(this, error + wxS("\n\n下書きを破棄して移動しますか？"),
                               wxS("調整を確定できません"), wxOK | wxCANCEL | wxCANCEL_DEFAULT | wxICON_WARNING);
        dialog.SetOKCancelLabels(wxS("破棄"), wxS("キャンセル"));
        if (dialog.ShowModal() != wxID_OK) return false;
        BeginEditing();
        return true;
    }

    const long choices = allowDiscard ? wxYES_NO | wxCANCEL | wxCANCEL_DEFAULT
                                      : wxOK | wxCANCEL | wxCANCEL_DEFAULT;
    wxMessageDialog dialog(this, wxS("抽象編集の下書きを編集中の声に反映しますか？"),
                           wxS("抽象編集の確定"), choices | wxICON_QUESTION);
    if (allowDiscard) dialog.SetYesNoCancelLabels(wxS("確定"), wxS("破棄"), wxS("キャンセル"));
    else dialog.SetOKCancelLabels(wxS("確定"), wxS("キャンセル"));

    const int answer = dialog.ShowModal();
    if (answer == wxID_CANCEL) return false;
    if (answer == wxID_OK || answer == wxID_YES) {
        data_ = draft_;
        changed_();
    }
    BeginEditing();
    return true;
}

void AbstractEditor::EnableSlider(Control control, bool enabled)
{
    if (auto* slider = sliders_[control]) slider->Enable(enabled);
}

double AbstractEditor::Position(Control control) const
{
    const auto* slider = sliders_[control];
    if (!slider || !slider->IsThisEnabled()) return 0;
    const auto entry = std::find_if(entries_.begin(), entries_.end(),
        [slider](const Slider& item) { return item.widget == slider; });
    return entry->definition->SliderValue(slider->GetValue());
}

void AbstractEditor::ShowFormulaError()
{
    formulaNotice_->SetLabel(formulaError_.empty() ? wxString{} : wxS("式のエラー　") + wxString::FromUTF8(formulaError_));
    formulaNotice_->Show(!formulaError_.empty());
    if (!formulaError_.empty()) formulaNotice_->Wrap(std::max(FromDIP(240), GetClientSize().x - FromDIP(24)));
    Layout();
}

void AbstractEditor::ApplyVowels(Json& adjusted) const
{
    const double resonance = Position(Resonance);
    const double brightness = Position(Brightness);
    const double core = Position(VowelCore);
    const double sheen = Position(VowelSheen);
    const double nasalMix = 0.20 * Position(Nasality);
    const std::array<double, 2> contrast = {Position(VowelContrast1), Position(VowelContrast2)};
    if (resonance == 0 && brightness == 0 && core == 0 && sheen == 0 &&
        nasalMix == 0 && contrast[0] == 0 && contrast[1] == 0) return;

    const auto& baseline = baseline_.at("formants");
    auto& formants = adjusted.at("formants");
    // J14: blend matched peaks from the original mouth and nasal banks.
    if (nasalMix != 0) {
        for (std::size_t i = 0; i < mouthCount; ++i) {
            auto& mouth = formants.at(formantBanks[i]);
            const auto& nasal = baseline.at(nasalPartners[i]);
            for (std::size_t peak = 0; peak < mouth.size(); ++peak) {
                for (auto key : {"frequency", "width", "intensity"}) {
                    const double value = Number(mouth[peak], key);
                    const double target = Number(nasal[peak], key);
                    if (value == target || value == 0) continue;
                    mouth[peak][key] = Blend(value, target, nasalMix);
                }
            }
        }
    }
    if (contrast[0] != 0 || contrast[1] != 0)
        ApplyVowelContrast(formants, baseline, contrast);

    double ratio = std::min(Semitones(2 * resonance), resonanceLimit_);
    if (ratio > 1) {
        for (auto key : formantBanks) {
            const auto* bank = ArrayMember(formants, key);
            if (!bank) continue;
            for (const auto& peak : *bank)
                ratio = std::min(ratio, std::max(1., frequencyLimit / Number(peak, "frequency")));
        }
    }
    for (std::size_t bankIndex = 0; bankIndex < std::size(formantBanks); ++bankIndex) {
        const auto key = formantBanks[bankIndex];
        auto bank = formants.find(key);
        if (bank == formants.end() || !bank->is_array()) continue;
        const auto& source = baseline.at(key);
        for (std::size_t i = 0; i < bank->size(); ++i) {
            auto& peak = (*bank)[i];
            if (ratio != 1) {
                peak["frequency"] = Number(peak, "frequency") * ratio;
                peak["width"] = Number(peak, "width") * ratio;
            }
            const double frequency = Number(source[i], "frequency");
            const double baseHeight = Number(peak, "intensity");
            const double brightnessWeight = frequency > 1500 ? std::min(std::log2(frequency / 1500) / 2, 1.) : 0;
            double height = baseHeight * (1 + 0.06 * brightness * brightnessWeight);
            // M01: add the two band contributions once, weighted by the original center.
            if (bankIndex < mouthCount && baseHeight > 0 && (core != 0 || sheen != 0)) {
                const double coreDelta = 0.035 * core * BandWeight(frequency, 3400, 0.65);
                const double sheenDelta = 0.025 * sheen * BandWeight(frequency, 8000, 0.40);
                height = std::max(0., height + coreDelta + sheenDelta);
            }
            if (std::isfinite(height) && height != baseHeight) peak["intensity"] = height;
        }
    }
}

void AbstractEditor::UpdateConsonantSliders()
{
    const auto* section = Member(baseline_, "consonants");
    const Json empty;
    const auto& consonants = section ? *section : empty;

    int volumeTracks = 0;
    bool validVolumes = true;
    for (auto key : sibilants) {
        const auto* volumes = ConsonantTrack(consonants, key, "volumes");
        if (!volumes || volumes->empty()) continue;
        ++volumeTracks;
        validVolumes &= CanScaleVolumes(volumes, 5);
    }
    EnableSlider(Sibilance, volumeTracks > 0 && validVolumes);
    EnableSlider(SibilanceBalance, volumeTracks == 2 && validVolumes);
    EnableSlider(ShiRoundness, CanRoundShi(ConsonantTrack(consonants, "sh", "vowelVetors")));
    EnableSlider(VoicedNoise, std::any_of(std::begin(voicedObstruents), std::end(voicedObstruents),
        [&](const char* key) { return CanAdjustNoise(ConsonantTrack(consonants, key, "fricatives")); }));
    EnableSlider(FricativeAttack, std::any_of(std::begin(fricatives), std::end(fricatives),
        [&](const char* key) { return FindAttack(ConsonantTrack(consonants, key, "volumes")).has_value(); }));
    const bool release = std::any_of(std::begin(stops), std::end(stops), [&](const char* key) {
        return FindRelease(ConsonantTrack(consonants, key, "volumes")).has_value();
    });
    EnableSlider(ReleaseGain, release);
    EnableSlider(ReleaseLead, release);
    EnableSlider(ReleaseTail, release);
    const bool tap = FindTap(ConsonantTrack(consonants, "r", "volumes")).has_value();
    EnableSlider(TapLength, tap);
    EnableSlider(TapVolume, tap);
}

void AbstractEditor::ApplyConsonants(Json& adjusted) const
{
    const double common = 3 * Position(Sibilance);
    const double balance = 2 * Position(SibilanceBalance);
    const double roundness = 0.30 * Position(ShiRoundness);
    const double noise = 4 * Position(VoicedNoise);
    const double attack = Position(FricativeAttack);
    const double releaseGain = Position(ReleaseGain);
    const double releaseLead = Position(ReleaseLead);
    const double releaseTail = Position(ReleaseTail);
    const double tapLength = Position(TapLength);
    const double tapVolume = Position(TapVolume);
    if (common == 0 && balance == 0 && roundness == 0 && noise == 0 && attack == 0 &&
        releaseGain == 0 && releaseLead == 0 && releaseTail == 0 && tapLength == 0 && tapVolume == 0) return;

    auto& consonants = adjusted.at("consonants");
    const auto& source = baseline_.at("consonants");
    if (releaseGain != 0 || releaseLead != 0 || releaseTail != 0) {
        for (auto key : stops) {
            const auto release = FindRelease(ConsonantTrack(source, key, "volumes"));
            if (!release) continue;
            auto& volumes = consonants.at(key).at("volumes");
            const double peakTime = release->peak.time;
            if (releaseGain != 0) {
                const auto volume = release->peak.value * Gain(4 * releaseGain);
                if (std::isfinite(volume)) volumes[release->peak.index]["value"] = volume;
            }
            if (releaseLead != 0)
                volumes[release->before.index]["time"] = std::max(release->earliest,
                    peakTime + (release->before.time - peakTime) * std::exp2(0.7 * releaseLead));
            if (releaseTail != 0)
                volumes[release->after.index]["time"] = std::min(release->latest,
                    peakTime + (release->after.time - peakTime) * std::exp2(0.7 * releaseTail));
        }
    }
    if (tapLength != 0 || tapVolume != 0) {
        if (const auto tap = FindTap(ConsonantTrack(source, "r", "volumes"))) {
            auto& hold = consonants.at("r").at("volumes")[tap->hold.index];
            if (tapLength != 0) hold["time"] = std::min(tap->latest, tap->hold.time * std::exp2(tapLength));
            if (tapVolume != 0) hold["value"] = Blend(tap->hold.value, 0.15, tapVolume);
        }
    }
    if (attack != 0) {
        for (auto key : fricatives) {
            if (const auto timing = FindAttack(ConsonantTrack(source, key, "volumes")))
                ScaleAttack(consonants.at(key).at("volumes"), *timing, std::exp2(attack));
        }
    }
    for (std::size_t i = 0; i < std::size(sibilants); ++i) {
        const double decibels = common + (i == 0 ? balance : -balance);
        if (decibels != 0 && ConsonantTrack(source, sibilants[i], "volumes"))
            ScaleVolumes(consonants.at(sibilants[i]).at("volumes"), decibels);
    }

    if (roundness != 0) {
        constexpr std::array<double, 3> mouthA = {1, 0, 0};
        for (auto& point : consonants.at("sh").at("vowelVetors")) {
            auto& vector = point.at("vector");
            for (std::size_t axis = 0; axis < mouthA.size(); ++axis) {
                const double value = vector[axis].get<double>();
                if (value != mouthA[axis]) vector[axis] = Blend(value, mouthA[axis], roundness);
            }
        }
    }
    if (noise != 0) {
        const double gain = Gain(noise);
        for (auto key : voicedObstruents) {
            if (!CanAdjustNoise(ConsonantTrack(source, key, "fricatives"))) continue;
            for (auto& point : consonants.at(key).at("fricatives")) {
                const double value = Number(point, "value");
                if (value > 0 && value < 1)
                    point["value"] = value * gain / (1 - value + value * gain);
            }
        }
    }
}

void AbstractEditor::Apply()
{
    Json adjusted = baseline_;
    ApplyVowels(adjusted);
    ApplyConsonants(adjusted);
    const auto* match = Member(baseline_, "matchVoiceF0");
    if (matchPitch_ && matchPitch_->IsThisEnabled() && matchPitch_->GetValue() != (match && *match == true))
        adjusted["matchVoiceF0"] = matchPitch_->GetValue();
    const double pitch = Position(Pitch);
    if (pitch != 0)
        adjusted["f0"] = Number(baseline_, "f0") * Semitones(4 * pitch);
    std::vector<std::pair<const AbstractControl*, double>> active;
    for (const auto& entry : entries_) {
        if (entry.definition->parameterOnly || (!entry.definition->effects.empty() &&
            entry.widget->IsThisEnabled() && entry.widget->GetValue() != 0))
            active.emplace_back(entry.definition, entry.definition->SliderValue(entry.widget->GetValue()));
    }
    auto error = ApplyControlFormulas(baseline_, adjusted, active);
    if (error != formulaError_) {
        formulaError_ = std::move(error);
        ShowFormulaError();
    }
    if (adjusted != draft_) {
        draft_ = std::move(adjusted);
        graph_->RefreshValues();
    }
    reset_->Enable(ReadSettings() != InitialSettings());
    savePreset_->Enable(formulaError_.empty());
    confirm_->Enable(HasDraft() && formulaError_.empty());
}
