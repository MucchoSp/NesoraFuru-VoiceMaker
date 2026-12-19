// SPDX-License-Identifier: MIT
#pragma once

#include "EditHistory.h"
#include "../AbstractControl.h"
#include <array>
#include <functional>
#include <optional>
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
    bool HasDraft() const { return draft_ != baseline_ || !formulaError_.empty(); }
    const Json& Draft() const { return draft_; }
    bool ConfirmDraft(bool allowDiscard = false);
    bool StepHistory(bool redo);
    void ReloadAfterDocumentHistory();

private:
    enum Control {
        Resonance, Brightness, Pitch, Sibilance, VowelContrast1, VowelContrast2, Nasality,
        VowelCore, VowelSheen, SibilanceBalance, ShiRoundness, VoicedNoise, FricativeAttack,
        ReleaseGain, ReleaseLead, ReleaseTail, TapLength, TapVolume, ControlCount
    };
    void EnableSlider(Control control, bool enabled);
    double Position(Control control) const;
    void ApplyVowels(Json& adjusted) const;
    void UpdateConsonantSliders();
    void ApplyConsonants(Json& adjusted) const;

    using Settings = std::vector<int>;
    Settings InitialSettings() const;
    Settings ReadSettings() const;
    void RestoreSettings(const Settings& settings);
    void SavePreset();
    void OpenPreset();
    wxString presetDirectory_;
    wxButton* savePreset_;
    void ChangeSettings(const void* group = nullptr);
    void Apply();

    Json& data_;
    Json baseline_;
    Json draft_;
    EditHistory<Settings> history_;
    struct DeferredHistory { Json baseline; EditHistory<Settings> history; };
    std::optional<DeferredHistory> deferredHistory_;
    std::function<void()> changed_;
    std::array<wxSlider*, ControlCount> sliders_{};
    struct Slider { const AbstractControl* definition; wxSlider* widget; };
    std::vector<AbstractControl> definitions_;
    std::vector<Slider> entries_;
    std::string formulaError_;
    void ShowFormulaError();
    wxStaticText* formulaNotice_;
    wxScrolledWindow* controls_;
    wxCheckBox* matchPitch_ = nullptr;
    wxButton* reset_;
    wxButton* confirm_;
    CurveEditor* graph_;
    wxStaticText* status_;
    double resonanceLimit_ = 1.0;
};
