// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <functional>
#include <nlohmann/json.hpp>
#include <wx/scrolwin.h>
#include <wx/wx.h>

class AbstractEditor : public wxScrolledWindow {
public:
    using Json = nlohmann::ordered_json;
    AbstractEditor(wxWindow* parent, Json& data, std::function<void()> changed,
                   std::function<void(const Json&)> preview);
    void BeginEditing();

private:
    enum Control { Resonance, Brightness, Breath, Pitch, Intonation, Sibilance, ControlCount };

    void Apply();

    Json& data_;
    Json baseline_;
    std::function<void()> changed_;
    std::array<wxSlider*, ControlCount> sliders_{};
    wxCheckBox* matchPitch_;
    wxButton* reset_;
    wxStaticText* status_;
    double resonanceLimit_ = 1.0;
};
