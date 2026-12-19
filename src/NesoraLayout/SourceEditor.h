// SPDX-License-Identifier: MIT
#pragma once

#include "../SourceParameter.h"
#include <functional>
#include <nlohmann/json.hpp>
#include <wx/wx.h>
#include <wx/scrolwin.h>

class SourceEditor : public wxScrolledWindow {
public:
    using Json = nlohmann::ordered_json;
    enum class Kind { Harmonics, Noise, Phonation };
    SourceEditor(wxWindow* parent, Json& data, Kind kind,
                 std::function<void(const void*)> changed, std::function<void()> endGroup);
    void Reload(bool newVoice = false);
    void FinishDrag();
    bool CheckInput();
    bool RevertInvalidInput();

private:
    struct Field {
        Json::json_pointer path;
        double initial, maximum;
        bool frequency;
        wxTextCtrl* input;
        wxSlider* slider;
        bool invalid = false;
    };
    void AddRow(wxFlexGridSizer* rows, const SourceParameters::Parameter& parameter,
                const wxString& label, const wxString& hint);
    double Value(int row) const;
    double Harmonic(int index) const;
    void Write(int row, double value, const void* group);
    void Sync(int row, bool updateText = true);
    void SelectHarmonic(int index);
    wxRect Plot() const;
    void Paint(wxPaintEvent&);
    void DrawHarmonics(wxDC& dc, const wxRect& r) const;
    void DrawResponse(wxDC& dc, const wxRect& r) const;
    void DrawPhonation(wxDC& dc, const wxRect& r) const;
    void StartDrag(wxMouseEvent&);
    void Drag(const wxPoint& pos);

    Json& data_;
    Kind kind_;
    std::function<void(const void*)> changed_;
    std::function<void()> endGroup_;
    std::vector<Field> fields_;
    wxPanel* canvas_;
    wxChoice* harmonic_ = nullptr;
    int dragRow_ = -1;
};
