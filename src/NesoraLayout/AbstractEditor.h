// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <functional>
#include <nlohmann/json.hpp>
#include <wx/scrolwin.h>
#include <wx/wx.h>

class AbstractEditor : public wxPanel {
public:
    using Json = nlohmann::ordered_json;
    AbstractEditor(wxWindow* parent, Json& data, std::function<void()> changed,
                   std::function<void(const Json&)> preview);
    void BeginEditing();

private:
    enum Control {
        Resonance, Brightness, Breath, Pitch, Intonation, Sibilance,
        VowelContrast1, VowelContrast2, Nasality, VowelCore, VowelSheen,
        SibilanceBalance, ResonanceShape, ShiRoundness, HBreath, VoicedNoise, FricativeAttack,
        ControlCount
    };
    double Position(Control control) const;
    void ApplyVowels(Json& adjusted) const;
    void UpdateConsonantSliders();
    void ApplyConsonants(Json& adjusted) const;

    void Apply();

    Json& data_;
    Json baseline_;
    std::function<void()> changed_;
    std::array<wxSlider*, ControlCount> sliders_{};
    wxScrolledWindow* controls_;
    wxCheckBox* matchPitch_;
    wxButton* reset_;
    wxStaticText* status_;
    double resonanceLimit_ = 1.0;
};
