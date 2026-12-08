// SPDX-License-Identifier: MIT
#include "VoiceEditor.h"
#include "AbstractEditor.h"
#include "CurveEditor.h"
#include <algorithm>
#include <cmath>
#include <wx/notebook.h>
#include <wx/scrolwin.h>

VoiceEditor::VoiceEditor(wxWindow* parent, Json& data, std::function<void()> changed,
                         std::function<void(const Json&)> preview)
    : wxPanel(parent), data_(data), changed_(std::move(changed))
{
    auto* pages = new wxNotebook(this, wxID_ANY);
    auto* basic = new wxScrolledWindow(pages);
    basic->SetScrollRate(0, FromDIP(12));
    auto* form = new wxFlexGridSizer(2, FromDIP(8), FromDIP(12));
    form->AddGrowableCol(1);
    const std::pair<const char*, wxString> labels[] = {
        {"name", wxS("声の名前")}, {"f0", wxS("基本周波数 (Hz)")},
        {"intonationScale", wxS("抑揚の倍率")}, {"fricative", wxS("摩擦音の強さ")},
        {"version", wxS("バージョン")}, {"parent", wxS("作者")}, {"description", wxS("説明")},
        {"copyright", wxS("著作権")}, {"ID", wxS("声の ID")}
    };
    for (const auto& [key, label] : labels) {
        std::string k(key);
        form->Add(new wxStaticText(basic, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
        auto* input = new wxTextCtrl(basic, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize,
                                     k == "description" ? wxTE_MULTILINE : 0);
        input->SetName(label);
        if (k == "f0") {
            auto* line = new wxBoxSizer(wxHORIZONTAL);
            line->Add(input, 0, wxALIGN_CENTER_VERTICAL);
            pitch_ = new wxSlider(basic, wxID_ANY, 260, 40, 1200);
            pitch_->SetName(label);
            line->Add(pitch_, 1, wxEXPAND | wxLEFT, FromDIP(8));
            form->Add(line, 1, wxEXPAND);
            form->AddSpacer(1);
            matchPitch_ = new wxCheckBox(basic, wxID_ANY, wxS("有声音の平均音程を基本周波数に合わせる"));
            form->Add(matchPitch_);
            matchPitch_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
                data_["matchVoiceF0"] = matchPitch_->GetValue();
                changed_();
            });
            pitch_->Bind(wxEVT_SLIDER, [this, input](wxCommandEvent&) {
                input->SetValue(wxString::Format("%d", pitch_->GetValue()));
            });
        } else {
            form->Add(input, 1, wxEXPAND);
        }
        Field field{k, input, k == "f0" || k == "fricative" || k == "intonationScale"};
        fields_.push_back(field);
        input->Bind(wxEVT_TEXT, [this, field](wxCommandEvent&) {
            if (field.numeric) {
                double v;
                const bool valid = Number(field, v);
                field.input->SetBackgroundColour(valid ? wxNullColour : wxColour(255, 222, 222));
                field.input->Refresh();
                if (valid) {
                    data_[field.key] = v;
                    if (field.key == "f0")
                        pitch_->SetValue(static_cast<int>(std::clamp(v, 40., 1200.)));
                }
            } else {
                data_[field.key] = field.input->GetValue().utf8_string();
            }
            changed_();
        });
    }
    auto* margin = new wxBoxSizer(wxVERTICAL);
    margin->Add(form, 0, wxEXPAND | wxALL, FromDIP(12));
    basic->SetSizer(margin);
    formants_ = new CurveEditor(pages, data_, true, changed_);
    consonants_ = new CurveEditor(pages, data_, false, changed_);
    abstract_ = new AbstractEditor(pages, data_, [this] {
        ReloadBasicFields(true);
        changed_();
    }, std::move(preview));
    pages->AddPage(abstract_, wxS("抽象編集"));
    pages->AddPage(basic, wxS("基本情報"));
    pages->AddPage(formants_, wxS("フォルマント"));
    pages->AddPage(consonants_, wxS("子音"));
    pages->Bind(wxEVT_NOTEBOOK_PAGE_CHANGING, [this](wxBookCtrlEvent& event) {
        CommitCells();
        event.Skip();
    });
    pages->Bind(wxEVT_NOTEBOOK_PAGE_CHANGED, [this, pages](wxBookCtrlEvent& event) {
        // The native Windows changing event can still report the old selection.
        if (pages->GetCurrentPage() == abstract_) abstract_->BeginEditing();
        if (event.GetOldSelection() != wxNOT_FOUND && pages->GetPage(event.GetOldSelection()) == abstract_) {
            formants_->RefreshValues();
            consonants_->RefreshValues();
        }
        event.Skip();
    });
    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(pages, 1, wxEXPAND);
    SetSizer(layout);
}

bool VoiceEditor::Number(const Field& f, double& v) const
{
    return f.input->GetValue().ToDouble(&v) && std::isfinite(v) &&
           (f.key == "f0" ? v > 0 : v >= 0);
}

void VoiceEditor::ReloadBasicFields(bool keepInvalidText)
{
    const auto match = data_.find("matchVoiceF0");
    matchPitch_->SetValue(match != data_.end() && match->is_boolean() && match->get<bool>());
    for (const auto& f : fields_) {
        double v;
        if (keepInvalidText && f.numeric && !Number(f, v)) continue;
        const auto it = data_.find(f.key);
        wxString value;
        if (it != data_.end() && !it->is_null())
            value = wxString::FromUTF8(it->is_string() ? it->get<std::string>() : it->dump());
        else if (it == data_.end() && f.key == "intonationScale")
            value = "1.0";
        f.input->ChangeValue(value);
        f.input->SetBackgroundColour(wxNullColour);
        f.input->Refresh();
        if (f.key == "f0")
            pitch_->SetValue(Number(f, v) ? static_cast<int>(std::clamp(v, 40., 1200.)) : 260);
    }
}

void VoiceEditor::Reload()
{
    ReloadBasicFields();
    formants_->Reload();
    consonants_->Reload();
    abstract_->BeginEditing();
}

void VoiceEditor::CommitCells()
{
    formants_->FinishEditing();
    consonants_->FinishEditing();
}

bool VoiceEditor::FinishEditing()
{
    CommitCells();
    for (const auto& f : fields_) {
        double v;
        if (f.numeric && (data_.contains(f.key) || !f.input->IsEmpty()) && !Number(f, v)) {
            wxMessageBox(f.key == "f0" ? wxS("基本周波数に 0 より大きい数値を入力してください。")
                                      : f.input->GetName() + wxS("に 0 以上の数値を入力してください。"),
                         wxS("基本情報"), wxOK | wxICON_INFORMATION, this);
            return false;
        }
    }
    return true;
}
