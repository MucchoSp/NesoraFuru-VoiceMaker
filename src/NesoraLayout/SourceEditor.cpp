// SPDX-License-Identifier: MIT
#include "SourceEditor.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <wx/dcbuffer.h>
#include <wx/dcgraph.h>

namespace {
constexpr int harmonicsPerPage = 16;
using SourceParameters::harmonicCount;
constexpr double pi = 3.141592653589793;
using SourceParameters::maxHz;
const wxColour teal(34, 122, 136), orange(200, 105, 44), grid(215, 224, 228);
const auto gains = SourceParameters::individual.Path();

double FrequencyAt(double unit)
{
    return 20 * std::pow(maxHz / 20, std::clamp(unit, 0., 1.));
}

double Position(double hz)
{
    return std::log(std::clamp(hz, 20., maxHz) / 20) / std::log(maxHz / 20);
}

wxString Format(double value) { return wxString::Format("%.9g", value); }
}

SourceEditor::SourceEditor(wxWindow* parent, Json& data, Kind kind,
                           std::function<void(const void*)> changed, std::function<void()> endGroup)
    : wxScrolledWindow(parent), data_(data), kind_(kind), changed_(std::move(changed)),
      endGroup_(std::move(endGroup))
{
    SetScrollRate(FromDIP(12), FromDIP(12));
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* top = new wxBoxSizer(wxHORIZONTAL);
    auto* rows = new wxFlexGridSizer(4, FromDIP(5), FromDIP(10));
    rows->AddGrowableCol(1);
    wxString hint;
    if (kind == Kind::Harmonics) {
        top->Add(new wxStaticText(this, wxID_ANY, wxS("編集する倍音")), 0, wxALIGN_CENTER_VERTICAL);
        harmonic_ = new wxChoice(this, wxID_ANY);
        harmonic_->SetName(wxS("編集する倍音"));
        harmonic_->Append(wxS("1  基音"));
        for (int i = 2; i <= harmonicCount; ++i)
            harmonic_->Append(wxString::Format(wxS("第 %d 倍音"), i));
        harmonic_->SetSelection(0);
        harmonic_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { SelectHarmonic(harmonic_->GetSelection()); });
        top->Add(harmonic_, 0, wxLEFT, FromDIP(8));
        top->AddStretchSpacer();
        auto* clear = new wxButton(this, wxID_ANY, wxS("個別倍率をすべて戻す"));
        clear->SetToolTip(wxS("基音からすべての倍音の個別倍率を 1 に戻します。偶数・奇数と傾きは維持します。"));
        clear->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (!data_.contains(gains) || data_.at(gains).empty()) return;
            data_.at(gains).clear();
            Sync(0);
            canvas_->Refresh();
            changed_(nullptr);
        });
        top->Add(clear);
        hint = wxS("棒を上下にドラッグして個別倍率を調整します。● は偶奇と傾きを含む倍率です（表示上限 2 倍）。");
        AddRow(rows, SourceParameters::individual, wxS("個別倍率"),
               wxS("選択した倍音だけの振幅倍率です。未指定の倍音は 1 倍です。"));
        AddRow(rows, SourceParameters::even, wxS("偶数倍音の倍率"),
               wxS("第 2、第 4、第 6 倍音などをまとめて調整します。"));
        AddRow(rows, SourceParameters::odd, wxS("奇数倍音の倍率"),
               wxS("基音と第 3、第 5 倍音などをまとめて調整します。"));
        AddRow(rows, SourceParameters::tilt, wxS("倍音の傾き"),
               wxS("1 オクターブごとの振幅倍率です。1 より小さいと高い倍音ほど弱くなります。"));
    } else if (kind == Kind::Noise) {
        auto* label = new wxStaticText(this, wxID_ANY, wxS("雑音の周波数応答　　太線は両フィルターを通した結果"));
        top->Add(label, 0, wxALIGN_CENTER_VERTICAL);
        hint = wxS("縦線をドラッグして周波数を変更できます。Q が 0 のときはフィルターがオフになります。");
        AddRow(rows, SourceParameters::lowHz, wxS("ローパス (Hz)"),
               wxS("この周波数より高い雑音を抑えます。母音の息と子音の両方に作用します。"));
        AddRow(rows, SourceParameters::lowQ, wxS("ローパス Q"),
               wxS("境界付近の強調を調整します。0 でオフ、0.707 が目安です。"));
        AddRow(rows, SourceParameters::highHz, wxS("ハイパス (Hz)"),
               wxS("この周波数より低い雑音を抑えます。母音の息と子音の両方に作用します。"));
        AddRow(rows, SourceParameters::highQ, wxS("ハイパス Q"),
               wxS("境界付近の強調を調整します。0 でオフ、0.707 が目安です。"));
    } else {
        top->Add(new wxStaticText(this, wxID_ANY, wxS("発声の揺らぎ　　200 Hz の正弦波による模式図")));
        hint = wxS("灰色は変化前、青緑は調整後の例です。きしみを聴くには、発生率を上げて倍率を下げます。");
        AddRow(rows, SourceParameters::jitter, wxS("音程の揺れ (Hz)"),
               wxS("周期ごとに周波数を上下にずらす最大幅です。"));
        AddRow(rows, SourceParameters::shimmer, wxS("音量の揺れ"),
               wxS("周期ごとの振幅の揺れ幅です。0.1 で最大 ±10% 変化します。"));
        AddRow(rows, SourceParameters::alternation, wxS("交互の倍率"),
               wxS("1 周期おきの振幅倍率です。1 で均一、0 で交互に無音になります。"));
        AddRow(rows, SourceParameters::creakProbability, wxS("きしみの発生率"),
               wxS("周期ごとにきしみが入る確率です。0.1 なら約 10% です。"));
        AddRow(rows, SourceParameters::creakIntensity, wxS("きしみの倍率"),
               wxS("きしみが入った周期の振幅倍率です。1 で変化なし、0 で無音です。"));
    }
    layout->Add(top, 0, wxEXPAND | wxALL, FromDIP(8));
    canvas_ = new wxPanel(this);
    canvas_->SetMinSize(FromDIP(wxSize(420, 128)));
    canvas_->SetBackgroundStyle(wxBG_STYLE_PAINT);
    canvas_->Bind(wxEVT_PAINT, &SourceEditor::Paint, this);
    canvas_->Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { canvas_->Refresh(); e.Skip(); });
    if (kind != Kind::Phonation) {
        canvas_->Bind(wxEVT_LEFT_DOWN, &SourceEditor::StartDrag, this);
        canvas_->Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            if (dragRow_ >= 0 && e.LeftIsDown()) Drag(e.GetPosition());
        });
        canvas_->Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) { FinishDrag(); });
        canvas_->Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { FinishDrag(); });
    }
    layout->Add(canvas_, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(8));
    layout->Add(new wxStaticText(this, wxID_ANY, hint), 0, wxALL, FromDIP(8));
    layout->Add(rows, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(8));
    SetSizer(layout);
}

void SourceEditor::AddRow(wxFlexGridSizer* rows, const SourceParameters::Parameter& parameter,
                          const wxString& label, const wxString& hint)
{
    const double initial = parameter.initial, maximum = parameter.maximum;
    const bool frequency = parameter.IsFrequency();
    auto path = parameter.Path();
    if (&parameter == &SourceParameters::individual) path /= 0;
    const int row = static_cast<int>(fields_.size());
    auto* title = new wxStaticText(this, wxID_ANY, label);
    auto* slider = new wxSlider(this, wxID_ANY, 0, 0, frequency ? 1000 : int(maximum * 1000));
    auto* input = new wxTextCtrl(this, wxID_ANY, {}, wxDefaultPosition, FromDIP(wxSize(86, -1)));
    auto* reset = new wxButton(this, wxID_ANY, wxS("初期値"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    fields_.push_back({path, initial, maximum, frequency, input, slider});
    title->SetToolTip(hint);
    input->SetName(label);
    input->SetToolTip(hint + wxS("  入力範囲 ") + (frequency ? "1" : "0") + wxS(" ～ ") + Format(maximum));
    slider->SetName(label);
    slider->SetToolTip(hint);
    reset->SetToolTip(label + wxS("を ") + Format(initial) + wxS(" に戻します。"));
    rows->Add(title, 0, wxALIGN_CENTER_VERTICAL);
    rows->Add(slider, 1, wxEXPAND);
    rows->Add(input, 0, wxALIGN_CENTER_VERTICAL);
    rows->Add(reset, 0, wxALIGN_CENTER_VERTICAL);

    input->Bind(wxEVT_TEXT, [this, row, input](wxCommandEvent&) {
        auto& f = fields_[row];
        double value;
        const bool valid = input->GetValue().ToDouble(&value) && std::isfinite(value) &&
                           value >= (f.frequency ? 1. : 0.) && value <= f.maximum;
        f.invalid = !valid;
        input->SetBackgroundColour(valid ? wxNullColour : wxColour(255, 222, 222));
        input->Refresh();
        if (valid) Write(row, value, input);
    });
    input->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
        endGroup_();
        e.Skip();
    });
    auto slide = [this, row, slider, frequency](const void* group) {
        const double v = slider->GetValue() / 1000.;
        Write(row, frequency ? std::round(FrequencyAt(v)) : v, group);
    };
    slider->Bind(wxEVT_SCROLL_THUMBTRACK, [slide, slider](wxScrollEvent&) { slide(slider); });
    slider->Bind(wxEVT_SCROLL_THUMBRELEASE, [this, slide, slider](wxScrollEvent&) {
        slide(slider);
        endGroup_();
    });
    slider->Bind(wxEVT_SLIDER, [slide](wxCommandEvent&) { slide(nullptr); });
    reset->Bind(wxEVT_BUTTON, [this, row, initial](wxCommandEvent&) { Write(row, initial, nullptr); });
}

double SourceEditor::Value(int row) const
{
    const auto& f = fields_[row];
    return data_.contains(f.path) && data_.at(f.path).is_number()
        ? data_.at(f.path).get<double>() : f.initial;
}

double SourceEditor::Harmonic(int index) const
{
    if (!data_.contains(gains)) return 1;
    const auto& list = data_.at(gains);
    return list.is_array() && index < list.size() && list[index].is_number() ? list[index].get<double>() : 1;
}

void SourceEditor::Write(int row, double value, const void* group)
{
    if (Value(row) == value) {
        if (fields_[row].invalid) Sync(row);
        return;
    }
    if (harmonic_ && row == 0) {
        // Missing entries have unity gain. Never create JSON nulls between bars.
        SourceParameters::ExtendHarmonics(data_, harmonic_->GetSelection() + 1);
    }
    data_[fields_[row].path] = value;
    Sync(row, group != fields_[row].input);
    canvas_->Refresh();
    changed_(group);
}

void SourceEditor::Sync(int row, bool updateText)
{
    auto& f = fields_[row];
    const double v = Value(row);
    const double position = f.frequency ? Position(v) : std::clamp(v, 0., f.maximum);
    f.slider->SetValue(static_cast<int>(std::round(position * 1000)));
    if (updateText) {
        f.invalid = false;
        f.input->ChangeValue(Format(v));
        f.input->SetBackgroundColour(wxNullColour);
        f.input->Refresh();
    }
}

bool SourceEditor::CheckInput()
{
    for (const auto& f : fields_) {
        if (!f.invalid) continue;
        wxMessageBox(f.input->GetName() + wxS(" に ") + (f.frequency ? "1" : "0") +
                     wxS(" ～ ") + Format(f.maximum) + wxS(" の数値を入力してください。"),
                     wxS("入力範囲の確認"), wxOK | wxICON_INFORMATION, this);
        f.input->SetFocus();
        f.input->SelectAll();
        return false;
    }
    return true;
}

bool SourceEditor::RevertInvalidInput()
{
    for (int row = 0; row < fields_.size(); ++row) {
        if (fields_[row].invalid && fields_[row].input->HasFocus()) {
            Sync(row);
            endGroup_();
            return true;
        }
    }
    return false;
}

void SourceEditor::Reload(bool newVoice)
{
    if (newVoice && harmonic_) SelectHarmonic(0);
    for (int row = 0; row < fields_.size(); ++row) Sync(row);
    canvas_->Refresh();
}

void SourceEditor::SelectHarmonic(int index)
{
    harmonic_->SetSelection(index);
    fields_[0].path = gains / index;
    Sync(0);
    canvas_->Refresh();
}

wxRect SourceEditor::Plot() const
{
    const auto size = canvas_->GetClientSize();
    return {FromDIP(44), FromDIP(18), std::max(1, size.x - FromDIP(80)),
            std::max(1, size.y - FromDIP(44))};
}

void SourceEditor::StartDrag(wxMouseEvent& e)
{
    const auto r = Plot();
    if (!r.Contains(e.GetPosition())) return;
    canvas_->SetFocus();
    if (harmonic_) {
        const int page = harmonic_->GetSelection() / harmonicsPerPage;
        const int bar = (e.GetX() - r.x) * harmonicsPerPage / r.width;
        SelectHarmonic(page * harmonicsPerPage + bar);
        dragRow_ = 0;
    } else {
        const double low = std::abs(e.GetX() - r.x - r.width * Position(Value(0)));
        const double high = std::abs(e.GetX() - r.x - r.width * Position(Value(2)));
        if (std::min(low, high) > FromDIP(12)) return;
        // Both cutoffs default to 1 kHz. Give each its own handle.
        dragRow_ = std::abs(low - high) < FromDIP(4)
            ? (e.GetY() < r.y + r.height / 2 ? 0 : 2) : (low < high ? 0 : 2);
    }
    canvas_->CaptureMouse();
    if (harmonic_) Drag(e.GetPosition());
}

void SourceEditor::Drag(const wxPoint& pos)
{
    const auto r = Plot();
    const double value = harmonic_
        ? std::round(std::clamp(1. - double(pos.y - r.y) / r.height, 0., 1.) * 200) / 100
        : std::round(FrequencyAt(double(pos.x - r.x) / r.width));
    Write(dragRow_, value, canvas_);
}

void SourceEditor::FinishDrag()
{
    if (dragRow_ < 0) return;
    dragRow_ = -1;
    if (canvas_->HasCapture()) canvas_->ReleaseMouse();
    endGroup_();
}

void SourceEditor::Paint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC buffer(canvas_);
    wxGCDC dc(buffer);
    dc.SetBackground(wxBrush(wxColour(247, 249, 251)));
    dc.Clear();
    if (data_.empty()) return;
    dc.SetTextForeground(wxColour(53, 66, 78));
    const auto r = Plot();
    if (r.width < harmonicsPerPage || r.height < 4) return;
    const int divisions = kind_ == Kind::Noise ? 5 : 4;
    for (int i = 0; i <= divisions; ++i) {
        const int y = r.y + i * r.height / divisions;
        dc.SetPen(wxPen(grid));
        dc.DrawLine(r.x, y, r.x + r.width, y);
        const double v = harmonic_ ? 2. - .5 * i : kind_ == Kind::Noise ? 12 - i * 12 : 2 - i;
        const wxString label = Format(v);
        dc.DrawText(label, r.x - dc.GetTextExtent(label).x - FromDIP(7), y - dc.GetCharHeight() / 2);
    }
    switch (kind_) {
        case Kind::Harmonics: DrawHarmonics(dc, r); break;
        case Kind::Noise: DrawResponse(dc, r); break;
        case Kind::Phonation: DrawPhonation(dc, r); break;
    }
}

void SourceEditor::DrawHarmonics(wxDC& dc, const wxRect& r) const
{
    const int current = harmonic_->GetSelection();
    const int start = current / harmonicsPerPage * harmonicsPerPage;
    const double even = Value(1), odd = Value(2), tilt = Value(3);
    dc.SetPen(*wxTRANSPARENT_PEN);
    for (int i = 0; i < harmonicsPerPage; ++i) {
        const int index = start + i;
        const int x = r.x + (2 * i + 1) * r.width / (harmonicsPerPage * 2);
        const int width = r.width * 2 / (harmonicsPerPage * 3);
        const double gain = Harmonic(index);
        const double total = gain * (index % 2 ? even : odd) * std::pow(tilt, std::log2(index + 1.));
        const int h = static_cast<int>(r.height * std::clamp(gain / 2., 0., 1.));
        dc.SetBrush(wxBrush(index == current ? orange : wxColour(117, 180, 188)));
        dc.DrawRectangle(x - width / 2, r.y + r.height - h, width, std::max(h, 1));
        dc.SetBrush(wxBrush(wxColour(35, 68, 92)));
        if (std::isfinite(total))
            dc.DrawCircle(x, r.y + r.height - int(r.height * std::clamp(total / 2., 0., 1.)), FromDIP(3));
        const auto label = wxString::Format("%d", index + 1);
        dc.DrawText(label, x - dc.GetTextExtent(label).x / 2, r.y + r.height + FromDIP(3));
    }
}

void SourceEditor::DrawResponse(wxDC& dc, const wxRect& r) const
{
    const double hz[] = {Value(0), Value(2)};
    const double q[] = {Value(1), Value(3)};
    const wxColour colours[] = {orange, wxColour(70, 105, 176)};
    dc.DrawText("dB", FromDIP(4), 0);
    for (int f : {20, 50, 100, 300, 1000, 3000, 10000, 24000}) {
        const int x = r.x + int(Position(f) * r.width);
        const auto label = f < 1000 ? Format(f) : Format(f / 1000.) + "k";
        dc.SetPen(wxPen(grid));
        dc.DrawLine(x, r.y, x, r.y + r.height);
        dc.DrawText(label, x - dc.GetTextExtent(label).x / 2, r.y + r.height + FromDIP(3));
    }
    dc.DrawText("Hz", r.x + r.width + FromDIP(14), r.y + r.height + FromDIP(3));

    // Magnitude of the two biquads in the engine, evaluated at 48 kHz.
    std::vector<wxPoint> curves[3];
    auto y = [&](double db) { return r.y + int(r.height * std::clamp((12 - db) / 60, 0., 1.)); };
    for (int px = 0; px <= r.width; ++px) {
        const double t = std::tan(pi * FrequencyAt(double(px) / r.width) / 48000);
        double sum = 0;
        for (int k = 0; k < 2; ++k) {
            if (q[k] <= 0) continue;
            const double ratio = t / std::tan(pi * std::clamp(hz[k], 1., maxHz) / 48000);
            const double magnitude = (k ? ratio * ratio : 1) / std::hypot(1 - ratio * ratio, ratio / q[k]);
            const double db = 20 * std::log10(std::max(1e-8, magnitude));
            curves[k].push_back({r.x + px, y(db)});
            sum += db;
        }
        curves[2].push_back({r.x + px, y(sum)});
    }
    for (int k = 0; k < 3; ++k) {
        if (curves[k].empty()) continue;
        dc.SetPen(k == 2 ? wxPen(teal, FromDIP(2)) : wxPen(colours[k], FromDIP(1), wxPENSTYLE_SHORT_DASH));
        dc.DrawLines(static_cast<int>(curves[k].size()), curves[k].data());
    }
    for (int k = 0; k < 2; ++k) {
        const int x = r.x + int(Position(hz[k]) * r.width);
        const int cy = r.y + (k ? r.height - FromDIP(11) : FromDIP(11));
        dc.SetPen(wxPen(colours[k], FromDIP(1), wxPENSTYLE_SHORT_DASH));
        dc.DrawLine(x, r.y, x, r.y + r.height);
        dc.SetBrush(wxBrush(colours[k]));
        dc.DrawCircle(x, cy, FromDIP(5));
        wxString label = k ? wxS("ハイパス") : wxS("ローパス");
        if (q[k] == 0) label += wxS(" OFF");
        dc.SetTextForeground(colours[k]);
        const int offset = x > r.x + r.width / 2 ? -dc.GetTextExtent(label).x - FromDIP(9) : FromDIP(9);
        dc.DrawText(label, x + offset, cy - dc.GetCharHeight() / 2);
    }
}

void SourceEditor::DrawPhonation(wxDC& dc, const wxRect& r) const
{
    const double jitter = Value(0), shimmer = Value(1), alt = Value(2), probability = Value(3), creak = Value(4);
    // Repeat the same draws on each repaint so changes are easy to compare.
    std::minstd_rand random(42);
    auto draw = [&] { return double(random()) / random.max(); };
    for (int i = 0; i <= 5; ++i) {
        const int x = r.x + r.width * i / 5;
        dc.SetPen(wxPen(grid));
        dc.DrawLine(x, r.y, x, r.y + r.height);
        const auto label = wxString::Format("%d", 20 * i);
        dc.DrawText(label, x - dc.GetTextExtent(label).x / 2, r.y + r.height + FromDIP(3));
    }
    dc.DrawText("ms", r.x + r.width + FromDIP(13), r.y + r.height + FromDIP(3));
    double phase = 0, hz = 200, gain = 1;
    std::vector<wxPoint> before, after;
    auto y = [&](double sample) {
        return r.y + int(r.height * (.5 - std::clamp(sample, -2., 2.) / 4));
    };
    for (int px = 0; px <= r.width; ++px) {
        before.push_back({r.x + px, y(std::sin(2 * pi * 20 * px / r.width))});
        after.push_back({r.x + px, y(gain * std::sin(2 * pi * phase))});
        const int cycle = int(phase);
        phase += hz * .1 / r.width;
        if (int(phase) != cycle) {
            hz = 200 + std::clamp(jitter, 0., 100.) * (2 * draw() - 1);
            gain = (1 - shimmer * (2 * draw() - 1)) * (int(phase) % 2 ? alt : 1.);
            if (draw() < probability) gain *= creak;
        }
    }
    dc.SetPen(wxPen(wxColour(160, 173, 185), FromDIP(1)));
    dc.DrawLines(static_cast<int>(before.size()), before.data());
    dc.SetPen(wxPen(teal, FromDIP(2)));
    dc.DrawLines(static_cast<int>(after.size()), after.data());
}
