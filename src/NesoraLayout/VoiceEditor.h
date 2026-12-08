// SPDX-License-Identifier: MIT
#pragma once

#include <functional>
#include <nlohmann/json.hpp>
#include <wx/wx.h>

class CurveEditor;

class VoiceEditor : public wxPanel {
public:
    using Json = nlohmann::ordered_json;
    VoiceEditor(wxWindow* parent, Json& data, std::function<void()> changed);
    void Reload();
    void CommitCells();
    bool FinishEditing();

private:
    Json& data_;
    std::function<void()> changed_;
    struct Field { std::string key; wxTextCtrl* input; bool numeric; };
    std::vector<Field> fields_;
    std::string Key(const Field& field) const;
    bool Number(const Field& field, double& value) const;
    wxSlider* pitch_;
    CurveEditor* formants_;
    CurveEditor* consonants_;
};
