// SPDX-License-Identifier: MIT
#include "CurveEditor.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <wx/dcbuffer.h>
#include <wx/dcgraph.h>
#include <wx/grid.h>

namespace {
const char* const tracks[] = {"vowelVetors", "volumes", "fricatives", "frequencys"};
const char* const bands[] = {"frequency", "intencity", "width"};
const double missing = std::numeric_limits<double>::quiet_NaN();
wxString Format(double value) { return wxString::Format("%.9g", value); }
}

CurveEditor::CurveEditor(wxWindow* parent, Json& data, bool spectrum, std::function<void()> changed,
                         const Json* comparison)
    : wxPanel(parent), data_(data), spectrum_(spectrum), comparison_(comparison), changed_(std::move(changed))
{
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* bar = new wxBoxSizer(wxHORIZONTAL);
    auto choice = [&](const wxString& label) {
        bar->Add(new wxStaticText(this, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
        auto* control = new wxChoice(this, wxID_ANY);
        control->SetName(label);
        bar->Add(control, 0, wxRIGHT, FromDIP(10));
        control->Bind(wxEVT_CHOICE, [this, control](wxCommandEvent&) {
            if (control == scale_) {
                FinishEditing();
                FitAxes();
                canvas_->Refresh();
            } else {
                ShowTrack();
            }
        });
        return control;
    };

    if (spectrum) {
        bar->Add(new wxStaticText(this, wxID_ANY, wxS("母音・鼻音")), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
        vowels_ = new wxBoxSizer(wxHORIZONTAL);
        bar->Add(vowels_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(12));
        scale_ = choice(wxS("周波数軸"));
        scale_->Append(wxS("対数"));
        scale_->Append(wxS("リニア"));
        scale_->SetSelection(0);
    } else {
        phoneme_ = choice(wxS("子音"));
        track_ = choice(wxS("種類"));
        for (auto label : {wxS("母音ベクトル"), wxS("音量"), wxS("摩擦音"), wxS("周波数")})
            track_->Append(label);
        track_->SetSelection(0);
        component_ = choice(wxS("表示成分"));
        for (auto label : {"X", "Y", "Z"}) component_->Append(label);
        component_->SetSelection(0);
        bar->AddStretchSpacer();
        add_ = new wxButton(this, wxID_ANY, wxS("点を追加"));
        remove_ = new wxButton(this, wxID_ANY, wxS("点を削除"));
        bar->Add(add_, 0, wxRIGHT, FromDIP(4));
        bar->Add(remove_);
        add_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { ChangePointCount(true); });
        remove_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { ChangePointCount(false); });
    }
    layout->Add(bar, 0, wxEXPAND | wxALL, FromDIP(6));
    canvas_ = new wxPanel(this);
    canvas_->SetBackgroundStyle(wxBG_STYLE_PAINT);
    canvas_->SetMinSize(FromDIP(wxSize(240, comparison_ ? 108 : 128)));
    canvas_->Bind(wxEVT_PAINT, &CurveEditor::Paint, this);
    if (!comparison_) {
        canvas_->Bind(wxEVT_LEFT_DOWN, &CurveEditor::StartDrag, this);
        canvas_->Bind(wxEVT_MOTION, &CurveEditor::Drag, this);
        canvas_->Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) { FinishDrag(); });
        if (spectrum_) {
            canvas_->Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
                FinishEditing();
                const double width = Value(selected_, 2);
                if (!std::isfinite(width) || !e.GetWheelDelta()) return;
                const double steps = double(e.GetWheelRotation()) / e.GetWheelDelta();
                const double adjusted = std::max(1., std::round(width * std::pow(1.1, steps)));
                if (!std::isfinite(adjusted)) return;
                SetValue(selected_, 2, adjusted);
                ShowRow(selected_);
                FitAxes();
                canvas_->Refresh();
                changed_();
            });
        }
        canvas_->Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { FinishDrag(); });
    }
    canvas_->Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { canvas_->Refresh(); e.Skip(); });
    layout->Add(canvas_, 3, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(6));
    const wxString hint = comparison_ ? wxS("太線は調整後、灰色の破線は調整前、細線は各フォルマントです。")
        : spectrum ? wxS("太線は合計、細線は各フォルマントです。ドラッグで周波数と強さ、ホイールで幅を調整できます。")
        : wxS("左は開始からの時刻（0 以上）、右は終了までの時刻（負）です。");
    layout->Add(new wxStaticText(this, wxID_ANY, hint), 0, wxALL, FromDIP(6));
    grid_ = new wxGrid(this, wxID_ANY);
    grid_->CreateGrid(0, 0);
    grid_->SetRowLabelSize(FromDIP(42));
    grid_->SetDefaultColSize(FromDIP(110));
    grid_->Bind(wxEVT_GRID_SELECT_CELL, [this](wxGridEvent& e) {
        selected_ = e.GetRow();
        canvas_->Refresh();
        e.Skip();
    });
    grid_->Bind(wxEVT_GRID_CELL_CHANGING, [this](wxGridEvent& e) {
        double v;
        const int col = e.GetCol();
        if (!e.GetString().ToDouble(&v) || !std::isfinite(v) ||
            (spectrum_ && (col == 1 ? v < 0 : v <= 0))) {
            e.Veto();
            wxBell();
        }
    });
    grid_->Bind(wxEVT_GRID_CELL_CHANGED, [this](wxGridEvent& e) {
        double v;
        if (grid_->GetCellValue(e.GetRow(), e.GetCol()).ToDouble(&v)) {
            SetValue(e.GetRow(), e.GetCol(), v);
            FitAxes();
            canvas_->Refresh();
            changed_();
        }
    });
    if (comparison_) grid_->Hide();
    else layout->Add(grid_, 2, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(6));
    SetSizer(layout);
}

bool CurveEditor::IsVector() const { return !spectrum_ && activeTrack_ == 0; }

CurveEditor::Json* CurveEditor::Points()
{
    auto section = data_.find(spectrum_ ? "formants" : "consonants");
    if (section == data_.end() || !section->is_object()) return nullptr;
    auto group = section->find(activePhoneme_);
    if (group == section->end()) return nullptr;
    if (spectrum_) return group->is_array() ? &*group : nullptr;
    if (!group->is_object()) return nullptr;
    auto values = group->find(tracks[activeTrack_]);
    return values != group->end() && values->is_array() ? &*values : nullptr;
}

double CurveEditor::Value(int row, int col)
{
    auto* points = Points();
    if (!points || row < 0 || static_cast<size_t>(row) >= points->size()) return missing;
    const auto& obj = (*points)[row];
    const char* key = spectrum_ ? bands[col] : col == 0 ? "time" : IsVector() ? "vector" : "value";
    auto it = obj.find(key);
    if (it == obj.end()) return missing;
    const Json* number = &*it;
    if (IsVector() && col > 0) {
        if (!it->is_array() || it->size() < static_cast<size_t>(col)) return missing;
        number = &(*it)[col - 1];
    }
    if (!number->is_number()) return missing;
    double value = number->get<double>();
    return !spectrum_ && col == 0 ? value * 1000.0 : value;
}

void CurveEditor::SetValue(int row, int col, double v)
{
    auto& point = Points()->at(row);
    if (spectrum_) point[bands[col]] = v;
    else if (col == 0) point["time"] = v / 1000.0;
    else if (IsVector()) point["vector"][col - 1] = v;
    else point["value"] = v;
}

void CurveEditor::FinishDrag()
{
    if (!dragging_) return;
    dragging_ = false;
    if (canvas_->HasCapture()) canvas_->ReleaseMouse();
    FitAxes();
    canvas_->Refresh();
    changed_();
}

void CurveEditor::FinishEditing()
{
    FinishDrag();
    if (grid_->IsCellEditControlEnabled()) grid_->DisableCellEditControl();
}

void CurveEditor::Reload()
{
    if (spectrum_) vowels_->Clear(true);
    else phoneme_->Clear();
    activePhoneme_.clear();
    auto section = data_.find(spectrum_ ? "formants" : "consonants");
    if (section != data_.end() && section->is_object()) {
        for (const auto& item : section->items()) {
            const auto key = item.key();
            const auto label = wxString::FromUTF8(key);
            if (!spectrum_) {
                phoneme_->Append(label);
                continue;
            }
            const bool first = vowels_->IsEmpty();
            auto* button = new wxRadioButton(this, wxID_ANY, label, wxDefaultPosition,
                                             wxDefaultSize, first ? wxRB_GROUP : 0);
            vowels_->Add(button, 0, wxRIGHT, FromDIP(6));
            if (first) {
                button->SetValue(true);
                activePhoneme_ = key;
            }
            button->Bind(wxEVT_RADIOBUTTON, [this, key](wxCommandEvent&) {
                FinishEditing();
                activePhoneme_ = key;
                ShowTrack();
            });
        }
    }
    if (phoneme_ && phoneme_->GetCount()) phoneme_->SetSelection(0);
    Layout();
    ShowTrack();
}

void CurveEditor::RefreshValues()
{
    const auto* points = Points();
    if (grid_->GetNumberRows() != (points ? static_cast<int>(points->size()) : 0)) {
        ShowTrack();
        return;
    }
    for (int row = 0; row < grid_->GetNumberRows(); ++row) ShowRow(row);
    FitAxes();
    canvas_->Refresh();
}

void CurveEditor::ShowTrack()
{
    FinishEditing();
    if (phoneme_) activePhoneme_ = phoneme_->GetStringSelection().utf8_string();
    if (track_) activeTrack_ = track_->GetSelection();
    if (canvas_->HasCapture()) canvas_->ReleaseMouse();
    dragging_ = false;
    grid_->BeginBatch();
    if (grid_->GetNumberRows()) grid_->DeleteRows(0, grid_->GetNumberRows());
    if (grid_->GetNumberCols()) grid_->DeleteCols(0, grid_->GetNumberCols());
    wxArrayString labels;
    if (spectrum_) labels = {wxS("周波数 (Hz)"), wxS("強さ"), wxS("幅 (Hz)")};
    else if (IsVector()) labels = {wxS("時刻 (ms)"), "X", "Y", "Z"};
    else labels = {wxS("時刻 (ms)"), track_->GetStringSelection()};
    grid_->AppendCols(labels.size());
    for (size_t i = 0; i < labels.size(); ++i) grid_->SetColLabelValue(i, labels[i]);
    auto* points = Points();
    if (points && !points->empty()) grid_->AppendRows(points->size());
    for (int i = 0; i < grid_->GetNumberRows(); ++i) ShowRow(i);
    if (component_) component_->Enable(IsVector());
    if (add_) add_->Enable(points != nullptr);
    if (remove_) remove_->Enable(points && !points->empty());
    grid_->EndBatch();
    Select(grid_->GetNumberRows() ? 0 : -1);
    FitAxes();
    canvas_->Refresh();
}

void CurveEditor::ShowRow(int row)
{
    for (int col = 0; col < grid_->GetNumberCols(); ++col) {
        const double v = Value(row, col);
        grid_->SetCellValue(row, col, std::isfinite(v) ? Format(v) : wxString{});
        grid_->SetReadOnly(row, col, !std::isfinite(v));
    }
}

void CurveEditor::Select(int row)
{
    selected_ = row;
    if (row >= 0) {
        grid_->SetGridCursor(row, 0);
        grid_->MakeCellVisible(row, 0);
    }
    canvas_->Refresh();
}

void CurveEditor::ChangePointCount(bool add)
{
    FinishEditing();
    auto* p = Points();
    if (!p) return;
    int row = selected_;
    if (add) {
        const double time = row >= 0 && std::isfinite(Value(row, 0)) ? Value(row, 0) / 1000 + .001 : 0;
        Json point = {{"time", time}};
        if (IsVector()) point["vector"] = {0., 0., 0.};
        else point["value"] = 0.;
        p->push_back(std::move(point));
        row = static_cast<int>(p->size()) - 1;
    } else {
        if (row < 0 || row >= static_cast<int>(p->size())) return;
        p->erase(p->begin() + row);
        row = std::min(row, static_cast<int>(p->size()) - 1);
    }
    ShowTrack();
    Select(row);
    changed_();
}

const CurveEditor::Json* CurveEditor::ComparisonPoints() const
{
    if (!comparison_) return nullptr;
    const auto banks = comparison_->find("formants");
    if (banks == comparison_->end() || !banks->is_object()) return nullptr;
    const auto bank = banks->find(activePhoneme_);
    return bank == banks->end() ? nullptr : &*bank;
}

void CurveEditor::FitAxes()
{
    left_ = spectrum_ ? (scale_->GetSelection() == 0 ? 80 : 0) : -20;
    right_ = spectrum_ ? 24000 : 20;
    bottom_ = 0;
    top_ = spectrum_ ? 1.4 : 1.1;
    const int y = IsVector() ? component_->GetSelection() + 1 : 1;
    for (int i = 0; i < grid_->GetNumberRows(); ++i) {
        const double x = Value(i, 0), v = Value(i, y);
        if (std::isfinite(x)) {
            if (spectrum_ && x > 0) left_ = std::min(left_, x);
            if (!spectrum_) left_ = std::min(left_, x * 1.1);
            right_ = std::max(right_, x * 1.01);
        }
        if (std::isfinite(v)) {
            top_ = std::max(top_, v * 1.15);
            if (!spectrum_) bottom_ = std::min(bottom_, v * 1.15);
        }
    }
    if (spectrum_) {
        for (double height : Spectrum(256, Points()).sum)
            top_ = std::max(top_, height * 1.1);
        for (double height : Spectrum(256, ComparisonPoints()).sum)
            top_ = std::max(top_, height * 1.1);
    } else {
        right_ = std::max(right_, -left_);
        left_ = -right_;
    }
}

double CurveEditor::FrequencyAt(double fraction) const
{
    if (scale_->GetSelection() == 0)
        return left_ * std::pow(right_ / left_, fraction);
    return left_ + (right_ - left_) * fraction;
}

CurveEditor::Curves CurveEditor::Spectrum(int steps, const Json* points)
{
    // Match the sum of Gaussian bands used by the voiced source.
    Curves curves;
    if (!points || !points->is_array()) return curves;
    curves.sum.resize(steps + 1);
    std::vector<double> frequencies(steps + 1);
    for (int i = 0; i <= steps; ++i) frequencies[i] = FrequencyAt(double(i) / steps);
    curves.bands.resize(points->size());
    for (std::size_t row = 0; row < points->size(); ++row) {
        const auto& peak = (*points)[row];
        auto value = [&](const char* key) {
            const auto it = peak.find(key);
            return it != peak.end() && it->is_number() ? it->get<double>() : missing;
        };
        const double f = value(bands[0]), h = value(bands[1]), w = value(bands[2]);
        if (!std::isfinite(f) || !std::isfinite(h) || !(w > 0)) continue;
        auto& band = curves.bands[row];
        band.resize(steps + 1);
        for (int i = 0; i <= steps; ++i) {
            const double d = (frequencies[i] - f) / w;
            band[i] = h * std::exp(-d * d);
            curves.sum[i] += band[i];
        }
    }
    return curves;
}

wxRect CurveEditor::Plot() const
{
    auto sz = canvas_->GetClientSize();
    const int left = FromDIP(50), bottom = FromDIP(26), margin = FromDIP(spectrum_ ? 12 : 28);
    return {left, margin, std::max(1, sz.x - left - FromDIP(34)), std::max(1, sz.y - bottom - margin)};
}

wxRect CurveEditor::TimePlot(bool negative) const
{
    auto r = Plot();
    const int gap = std::min(FromDIP(36), r.width / 3);
    const int width = std::max(1, (r.width - gap) / 2);
    if (negative) r.x += r.width - width;
    r.width = width;
    return r;
}

wxPoint CurveEditor::Pixel(double x, double y) const
{
    const auto r = spectrum_ ? Plot() : TimePlot(x < 0);
    double unit;
    if (spectrum_ && scale_->GetSelection() == 0)
        unit = std::log(std::max(left_, x) / left_) / std::log(right_ / left_);
    else if (spectrum_) unit = (x - left_) / (right_ - left_);
    else unit = x < 0 ? (x - left_) / -left_ : x / right_;
    const double bottom = spectrum_ ? 0. : bottom_;
    return {r.x + static_cast<int>(r.width * std::clamp(unit, 0., 1.)),
            r.y + r.height - static_cast<int>(r.height * std::clamp((y-bottom)/(top_-bottom), 0., 1.))};
}

void CurveEditor::Paint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC buffer(canvas_);
    wxGCDC dc(buffer);
    dc.SetBackground(wxBrush(wxColour(247, 249, 251)));
    dc.Clear();
    const auto r = Plot();
    dc.SetTextForeground(wxColour(53, 66, 78));
    const double bottom = spectrum_ ? 0. : bottom_;
    auto tick = [&](double x, const wxString& label) {
        const int px = Pixel(x, 0).x;
        dc.SetPen(wxPen(wxColour(215, 224, 228)));
        dc.DrawLine(px, r.y, px, r.y + r.height);
        dc.DrawText(label, px - dc.GetTextExtent(label).x / 2, r.y + r.height + 2);
    };
    if (spectrum_ && scale_->GetSelection() == 0) {
        for (double f : {100., 300., 1000., 3000., 10000., 24000.})
            if (f >= left_ && f <= right_) tick(f, f < 1000 ? Format(f) : Format(f/1000) + "k");
    } else if (spectrum_) {
        for (int i = 0; i <= 6; ++i) {
            const double f = FrequencyAt(double(i) / 6);
            tick(f, i == 0 ? wxString("0") : Format(f / 1000) + "k");
        }
    } else {
        dc.DrawText(wxS("開始基準 (+)"), TimePlot(false).x, 2);
        dc.DrawText(wxS("終了基準 (−)"), TimePlot(true).x, 2);
        for (double t : {0., right_/2, right_, left_, left_/2})
            tick(t, t > 0 ? "+" + Format(t) : Format(t));
    }
    dc.DrawText(spectrum_ ? "Hz" : "ms", r.x + r.width + FromDIP(10), r.y + r.height);
    for (int i = 0; i <= 4; ++i) {
        const double value = bottom + (top_ - bottom) * i / 4;
        const int y = Pixel(left_, value).y;
        dc.SetPen(wxPen(wxColour(215, 224, 228)));
        if (spectrum_) dc.DrawLine(r.x, y, r.x + r.width, y);
        else {
            for (bool negative : {false, true}) {
                const auto part = TimePlot(negative);
                dc.DrawLine(part.x, y, part.x + part.width, y);
            }
        }
        dc.DrawText(wxString::Format("%.2g", value), 2, y - FromDIP(7));
    }
    dc.SetPen(wxPen(wxColour(34, 122, 136), FromDIP(2)));
    const int count = grid_->GetNumberRows();
    if (spectrum_ && count) {
        const auto curves = Spectrum(r.width, Points());
        std::vector<wxPoint> line(r.width + 1);
        auto draw = [&](const std::vector<double>& heights, const wxPen& pen) {
            if (heights.empty()) return;
            for (int i = 0; i <= r.width; ++i) {
                const double level = std::clamp(heights[i] / top_, 0., 1.);
                line[i] = {r.x + i, r.y + r.height - static_cast<int>(r.height * level)};
            }
            dc.SetPen(pen);
            dc.DrawLines(static_cast<int>(line.size()), line.data());
        };
        for (int i = 0; i < count; ++i)
            draw(curves.bands[i], wxPen(!comparison_ && i == selected_ ? wxColour(200, 116, 52) : wxColour(130, 155, 180),
                                        FromDIP(1), wxPENSTYLE_SHORT_DASH));
        if (comparison_)
            draw(Spectrum(r.width, ComparisonPoints()).sum,
                 wxPen(wxColour(110, 115, 124), FromDIP(2), wxPENSTYLE_SHORT_DASH));
        draw(curves.sum, wxPen(wxColour(34, 122, 136), FromDIP(2)));
    }
    if (comparison_) return;
    const int col = IsVector() ? component_->GetSelection() + 1 : 1;
    if (!spectrum_) {
        // Start-relative and end-relative points have different origins.
        // Only connect events that share the same time reference.
        std::vector<std::pair<double, double>> events;
        for (int i = 0; i < count; ++i) {
            const double x = Value(i, 0), y = Value(i, col);
            if (std::isfinite(x) && std::isfinite(y)) events.emplace_back(x, y);
        }
        std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) {
            return a.first < b.first;
        });
        for (size_t i = 1; i < events.size(); ++i) {
            const auto [x0, y0] = events[i-1];
            const auto [x1, y1] = events[i];
            if ((x0 < 0) == (x1 < 0)) dc.DrawLine(Pixel(x0,y0), Pixel(x1,y1));
        }
    }
    for (int i = 0; i < count; ++i) {
        const double x = Value(i,0), y = Value(i,col);
        if (!std::isfinite(x) || !std::isfinite(y)) continue;
        auto p = Pixel(x,y);
        dc.SetPen(wxPen(wxColour(37, 91, 105), FromDIP(1)));
        if (!spectrum_) dc.DrawLine(Pixel(x,0), p);
        dc.SetBrush(wxBrush(i == selected_ ? wxColour(223, 111, 40) : wxColour(62, 148, 161)));
        dc.DrawCircle(p, FromDIP(i == selected_ ? 6 : 4));
    }
}

void CurveEditor::StartDrag(wxMouseEvent& e)
{
    FinishEditing();
    int nearest = -1;
    double best = FromDIP(10);
    const int col = IsVector() ? component_->GetSelection()+1 : 1;
    for (int i = 0; i < grid_->GetNumberRows(); ++i) {
        double x = Value(i,0), v = Value(i,col);
        if (!std::isfinite(x) || !std::isfinite(v)) continue;
        auto d = e.GetPosition() - Pixel(x,v);
        double distance = std::hypot(d.x,d.y);
        if (distance < best) { nearest = i; best = distance; }
    }
    if (nearest < 0) return;
    Select(nearest);
    dragging_ = true;
    canvas_->CaptureMouse();
}

void CurveEditor::Drag(wxMouseEvent& e)
{
    if (!dragging_ || !e.LeftIsDown() || selected_ < 0) return;
    const bool negative = !spectrum_ && e.GetX() >= TimePlot(true).x;
    const auto r = spectrum_ ? Plot() : TimePlot(negative);
    if (!spectrum_ && !negative && e.GetX() > r.x + r.width) return;
    const double u = std::clamp(double(e.GetX()-r.x)/r.width, 0., 1.);
    const double v = std::clamp(1. - double(e.GetY()-r.y)/r.height, 0., 1.);
    const double bottom = spectrum_ ? 0. : bottom_;
    double x;
    if (spectrum_) x = std::max(1., std::round(FrequencyAt(u)));
    else if (negative) x = std::min(-0.01, std::round(left_*(1.-u)*100)/100.);
    else x = std::round(right_*u*100)/100.;
    SetValue(selected_, 0, x);
    SetValue(selected_, IsVector() ? component_->GetSelection()+1 : 1,
             std::round((bottom + v*(top_-bottom))*1000)/1000.);
    ShowRow(selected_);
    canvas_->Refresh();
}
