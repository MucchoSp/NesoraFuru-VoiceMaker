// SPDX-License-Identifier: MIT
#pragma once

#include "EditHistory.h"
#include <array>
#include <functional>
#include <nlohmann/json.hpp>
#include <wx/scrolwin.h>
#include <wx/wx.h>

class CurveEditor;

class AbstractEditor : public wxPanel {
public:
    using Json = nlohmann::ordered_json;
    AbstractEditor(wxWindow* parent, Json& data, std::function<void()> changed,
                   std::function<void(const Json&)> preview);
    void BeginEditing(bool reloadGraph = false);
    bool HasDraft() const { return draft_ != baseline_; }
    const Json& Draft() const { return draft_; }
    bool ConfirmDraft(bool allowDiscard = false);
    bool Undo();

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

    using Settings = std::array<int, ControlCount + 1>;
    Settings ReadSettings() const;
    void RestoreSettings(const Settings& settings);
    void ChangeSettings(const void* group = nullptr);
    void Apply();

    Json& data_;
    Json baseline_;
    Json draft_;
    EditHistory<Settings> history_;
    std::function<void()> changed_;
    std::array<wxSlider*, ControlCount> sliders_{};
    wxScrolledWindow* controls_;
    wxCheckBox* matchPitch_;
    wxButton* reset_;
    wxButton* confirm_;
    CurveEditor* graph_;
    wxStaticText* status_;
    double resonanceLimit_ = 1.0;
};
