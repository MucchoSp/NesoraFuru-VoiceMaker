// SPDX-License-Identifier: MIT
#include "AbstractEditor.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
using Json = AbstractEditor::Json;
constexpr const char* formantBanks[] = {"u", "i", "A", "a", "m", "n"};
constexpr const char* sibilants[] = {"s", "sh"};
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

double Semitones(double offset)
{
    return std::exp2(offset / 12);
}
}

AbstractEditor::AbstractEditor(wxWindow* parent, Json& data, std::function<void()> changed,
                               std::function<void(const Json&)> preview)
    : wxScrolledWindow(parent), data_(data), changed_(std::move(changed))
{
    SetScrollRate(0, FromDIP(12));
    auto* rows = new wxFlexGridSizer(4, FromDIP(5), FromDIP(10));
    rows->AddGrowableCol(2);
    const struct { const wchar_t* name; const wchar_t* low; const wchar_t* high; } labels[] = {
        {L"響きの高さ", L"低い", L"高い"},
        {L"明るさ", L"落ち着いた", L"明るい"},
        {L"息の混ざり", L"澄んだ", L"息まじり"},
        {L"声の高さ", L"低い", L"高い"},
        {L"抑揚", L"平ら", L"起伏が大きい"},
        {L"サ行の強さ", L"控えめ", L"くっきり"},
    };
    for (std::size_t i = 0; i < sliders_.size(); ++i) {
        const auto& label = labels[i];
        rows->Add(new wxStaticText(this, wxID_ANY, label.name), 0, wxALIGN_CENTER_VERTICAL);
        rows->Add(new wxStaticText(this, wxID_ANY, label.low), 0, wxALIGN_CENTER_VERTICAL | wxALIGN_RIGHT);
        auto* slider = new wxSlider(this, wxID_ANY, 0, -100, 100);
        slider->SetName(label.name);
        slider->SetPageSize(10);
        sliders_[i] = slider;
        rows->Add(slider, 1, wxEXPAND);
        rows->Add(new wxStaticText(this, wxID_ANY, label.high), 0, wxALIGN_CENTER_VERTICAL);
        slider->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) { Apply(); });

        if (i == Pitch) {
            rows->AddSpacer(1);
            rows->AddSpacer(1);
            matchPitch_ = new wxCheckBox(this, wxID_ANY, wxS("平均音程を声の設定に合わせる"));
            rows->Add(matchPitch_, 0, wxALIGN_CENTER_VERTICAL);
            rows->AddSpacer(1);
            matchPitch_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
                const bool match = matchPitch_->GetValue();
                sliders_[Pitch]->Enable(match);
                if (!match) sliders_[Pitch]->SetValue(0);
                Apply();
            });
        }
    }

    auto* buttons = new wxBoxSizer(wxHORIZONTAL);
    auto* original = new wxButton(this, wxID_ANY, wxS("調整前の声を試聴"));
    reset_ = new wxButton(this, wxID_ANY, wxS("調整を戻す"));
    buttons->Add(original, 0, wxRIGHT, FromDIP(8));
    buttons->Add(reset_);
    original->Bind(wxEVT_BUTTON, [this, preview = std::move(preview)](wxCommandEvent&) { preview(baseline_); });
    reset_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        data_ = baseline_;
        BeginEditing();
        changed_();
    });

    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(new wxStaticText(this, wxID_ANY, wxS("つまみの中央が調整前の声です。下の「読み上げ」で調整後の声を試聴できます。")),
                0, wxEXPAND | wxBOTTOM, FromDIP(12));
    layout->Add(rows, 0, wxEXPAND);
    status_ = new wxStaticText(this, wxID_ANY, {});
    layout->Add(status_, 0, wxEXPAND | wxTOP, FromDIP(8));
    layout->Add(buttons, 0, wxTOP, FromDIP(12));
    auto* margin = new wxBoxSizer(wxVERTICAL);
    margin->Add(layout, 0, wxEXPAND | wxALL, FromDIP(12));
    SetSizer(margin);
}

void AbstractEditor::BeginEditing()
{
    baseline_ = data_;
    for (auto* slider : sliders_) {
        slider->SetValue(0);
        slider->SetRange(-100, 100);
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
                validHeights &= std::isfinite(Number(peak, "intencity") * 1.06);
                highest = std::max(highest, frequency);
                widest = std::max(widest, width);
            }
        }
    }
    resonanceLimit_ = Semitones(2);
    if (highest > 0) resonanceLimit_ = std::clamp(frequencyLimit / highest, 1., resonanceLimit_);
    if (widest > std::numeric_limits<double>::max() / resonanceLimit_)
        resonanceLimit_ = std::numeric_limits<double>::max() / widest;
    sliders_[Resonance]->Enable(foundFormants && validFrequencies && validWidths);
    sliders_[Brightness]->Enable(foundFormants && validFrequencies && validHeights);
    if (resonanceLimit_ == 1.) sliders_[Resonance]->SetMax(0);

    const double breath = Number(baseline_, "fricative");
    sliders_[Breath]->Enable(breath >= 0 && breath <= 1);
    const double pitch = Number(baseline_, "f0");
    const bool validPitch = pitch * Semitones(-4) > 0 && std::isfinite(pitch * Semitones(4));
    const auto* match = Member(baseline_, "matchVoiceF0");
    const bool matchValid = !match || match->is_boolean();
    matchPitch_->SetValue(match && *match == true);
    matchPitch_->Enable(validPitch && matchValid);
    sliders_[Pitch]->Enable(matchPitch_->IsThisEnabled() && matchPitch_->GetValue());
    const double intonation = Number(baseline_, "intonationScale", 1.0);
    sliders_[Intonation]->Enable(std::isfinite(intonation) && intonation >= 0);

    bool foundVolumes = false;
    bool validVolumes = true;
    if (const auto* consonants = Member(baseline_, "consonants")) {
        for (auto key : sibilants) {
            const auto* consonant = Member(*consonants, key);
            const auto* volumes = consonant ? Member(*consonant, "volumes") : nullptr;
            if (!volumes || !volumes->is_array()) continue;
            for (const auto& point : *volumes) {
                foundVolumes = true;
                validVolumes &= std::isfinite(Number(point, "value") * std::pow(10., 3. / 20));
            }
        }
    }
    sliders_[Sibilance]->Enable(foundVolumes && validVolumes);

    wxString unavailable;
    for (std::size_t i = 0; i < sliders_.size(); ++i) {
        if (!(i == Pitch ? matchPitch_->IsThisEnabled() : sliders_[i]->IsThisEnabled())) {
            if (!unavailable.empty()) unavailable += wxS("、");
            unavailable += sliders_[i]->GetName();
        }
    }
    wxString status;
    if (!unavailable.empty())
        status = wxS("設定値がないか範囲外の項目　") + unavailable;
    if (sliders_[Resonance]->IsThisEnabled() && resonanceLimit_ < Semitones(2)) {
        if (!status.empty()) status += "\n";
        status += wxS("響きの高さは、元の周波数に応じて上方向の範囲が制限されています。");
    }
    status_->SetLabel(status);
    status_->Show(!status.empty());
    reset_->Disable();
    Layout();
    FitInside();
}

void AbstractEditor::Apply()
{
    auto position = [this](Control control) { return sliders_[control]->GetValue() / 100.; };
    const double resonance = position(Resonance);
    const double brightness = position(Brightness);
    Json adjusted = baseline_;
    if (resonance != 0 || brightness != 0) {
        const double ratio = std::min(Semitones(2 * resonance), resonanceLimit_);
        for (auto key : formantBanks) {
            auto bank = adjusted["formants"].find(key);
            if (bank == adjusted["formants"].end() || !bank->is_array()) continue;
            for (auto& peak : *bank) {
                const double frequency = Number(peak, "frequency");
                if (ratio != 1) {
                    peak["frequency"] = frequency * ratio;
                    peak["width"] = Number(peak, "width") * ratio;
                }
                if (brightness != 0 && frequency > 1500) {
                    const double weight = std::min(std::log2(frequency / 1500) / 2, 1.);
                    peak["intencity"] = Number(peak, "intencity") * (1 + 0.06 * brightness * weight);
                }
            }
        }
    }

    const double breath = position(Breath);
    if (breath != 0) {
        const double base = Number(baseline_, "fricative");
        adjusted["fricative"] = breath < 0 ? base * (1 + 0.7 * breath) : base + 0.35 * breath * (1 - base);
    }
    const auto* match = Member(baseline_, "matchVoiceF0");
    if (matchPitch_->IsThisEnabled() && matchPitch_->GetValue() != (match && *match == true))
        adjusted["matchVoiceF0"] = matchPitch_->GetValue();
    const double pitch = position(Pitch);
    if (pitch != 0)
        adjusted["f0"] = Number(baseline_, "f0") * Semitones(4 * pitch);
    const double intonation = position(Intonation);
    if (intonation != 0) {
        const double base = Number(baseline_, "intonationScale", 1.0);
        adjusted["intonationScale"] = intonation < 0 ? base * (1 + intonation) : base + 0.8 * intonation;
    }
    const double sibilance = position(Sibilance);
    if (sibilance != 0) {
        const double gain = std::pow(10., 3 * sibilance / 20);
        auto& consonants = adjusted["consonants"];
        for (auto key : sibilants) {
            auto consonant = consonants.find(key);
            if (consonant == consonants.end()) continue;
            auto volumes = consonant->find("volumes");
            if (volumes == consonant->end() || !volumes->is_array()) continue;
            for (auto& point : *volumes) {
                const double value = Number(point, "value");
                if (value != 0) point["value"] = value * gain;
            }
        }
    }
    reset_->Enable(adjusted != baseline_);
    if (adjusted != data_) {
        data_ = std::move(adjusted);
        changed_();
    }
}
