// SPDX-License-Identifier: MIT
#pragma once

#include <functional>
#include <nlohmann/json.hpp>
#include <wx/wx.h>

class AbstractEditor;
class CurveEditor;

class VoiceEditor : public wxPanel {
public:
    using Json = nlohmann::ordered_json;
    VoiceEditor(wxWindow* parent, Json& data, std::function<void()> changed,
                std::function<void(const Json&)> preview);
    void Reload();
    void CommitCells();
    bool FinishEditing();

private:
    void ReloadBasicFields(bool keepInvalidText = false);

    Json& data_;
    std::function<void()> changed_;
    struct Field { std::string key; wxTextCtrl* input; bool numeric; };
    std::vector<Field> fields_;
    bool Number(const Field& field, double& value) const;
    wxSlider* pitch_;
    wxCheckBox* matchPitch_;
    AbstractEditor* abstract_;
    CurveEditor* formants_;
    CurveEditor* consonants_;
};
