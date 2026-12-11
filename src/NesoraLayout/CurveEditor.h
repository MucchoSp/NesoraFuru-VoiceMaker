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
    CurveEditor(wxWindow* parent, Json& data, bool spectrum, std::function<void()> changed,
                const Json* comparison = nullptr);
    void Reload();
    void FinishEditing();
    void RefreshValues();

private:
    Json* Points();
    const Json* ComparisonPoints() const;
    bool IsVector() const;
    double Value(int row, int col);
    void SetValue(int row, int col, double value);
    void FinishDrag();
    void ShowTrack();
    void ShowRow(int row);
    void Select(int row);
    void FitAxes();
    struct Curves {
        std::vector<std::vector<double>> bands;
        std::vector<double> sum;
    };
    Curves Spectrum(int steps, const Json* points);
    double FrequencyAt(double fraction) const;
    wxRect Plot() const;
    wxRect TimePlot(bool negative) const;
    wxPoint Pixel(double x, double y) const;
    void Paint(wxPaintEvent&);
    void StartDrag(wxMouseEvent&);
    void Drag(wxMouseEvent&);
    void ChangePointCount(bool add);

    Json& data_;
    bool spectrum_;
    const Json* comparison_;
    std::function<void()> changed_;
    wxChoice* phoneme_ = nullptr;
    wxBoxSizer* vowels_ = nullptr;
    wxChoice* scale_ = nullptr;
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
