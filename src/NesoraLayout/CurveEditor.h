// SPDX-License-Identifier: MIT
#pragma once

#include <functional>
#include <nlohmann/json.hpp>
#include <wx/wx.h>

class wxGrid;

// A phoneme's formant bank, or one of its time-indexed consonant tracks.
class CurveEditor : public wxPanel {
public:
    using Json = nlohmann::ordered_json;
    CurveEditor(wxWindow* parent, Json& data, bool spectrum, std::function<void()> changed);
    void Reload();
    void FinishEditing();

private:
    Json* Points();
    bool IsVector() const;
    double Value(int row, int col);
    void SetValue(int row, int col, double value);
    void ShowTrack();
    void ShowRow(int row);
    void Select(int row);
    void FitAxes();
    std::vector<double> Spectrum(int steps);
    wxRect Plot() const;
    wxPoint Pixel(double x, double y) const;
    void Paint(wxPaintEvent&);
    void StartDrag(wxMouseEvent&);
    void Drag(wxMouseEvent&);
    void ChangePointCount(bool add);

    Json& data_;
    bool spectrum_;
    std::function<void()> changed_;
    wxChoice* phoneme_;
    wxChoice* track_ = nullptr;
    wxChoice* component_ = nullptr;
    wxButton* add_ = nullptr;
    wxButton* remove_ = nullptr;
    wxPanel* canvas_;
    wxGrid* grid_;
    int selected_ = -1;
    std::string activePhoneme_;
    int activeTrack_ = 0;
    bool dragging_ = false;
    double left_ = 0, right_ = 1, bottom_ = 0, top_ = 1;
};
