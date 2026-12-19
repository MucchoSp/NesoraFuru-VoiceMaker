// SPDX-License-Identifier: MIT
#include "VoiceEditor.h"
#include "AbstractEditor.h"
#include "CurveEditor.h"
#include "SourceEditor.h"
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
                RecordEdit();
            });
            auto updatePitch = [this, input](const void* group) {
                const double pitch = pitch_->GetValue();
                if (data_.contains("f0") && data_["f0"] == pitch &&
                    input->GetValue() == wxString::Format("%d", pitch_->GetValue())) return;
                data_["f0"] = pitch;
                input->ChangeValue(wxString::Format("%d", pitch_->GetValue()));
                input->SetBackgroundColour(wxNullColour);
                input->Refresh();
                RecordEdit(group);
            };
            pitch_->Bind(wxEVT_SCROLL_THUMBTRACK, [this, updatePitch](wxScrollEvent&) { updatePitch(pitch_); });
            pitch_->Bind(wxEVT_SCROLL_THUMBRELEASE, [this, updatePitch](wxScrollEvent&) {
                updatePitch(pitch_);
                history_.EndGroup();
            });
            pitch_->Bind(wxEVT_SLIDER, [updatePitch](wxCommandEvent&) { updatePitch(nullptr); });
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
            RecordEdit(field.input);
        });
        input->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& event) {
            history_.EndGroup();
            event.Skip();
        });
    }
    auto* margin = new wxBoxSizer(wxVERTICAL);
    margin->Add(form, 0, wxEXPAND | wxALL, FromDIP(12));
    basic->SetSizer(margin);
    formants_ = new CurveEditor(pages, data_, true, [this] { RecordEdit(); });
    consonants_ = new CurveEditor(pages, data_, false, [this] { RecordEdit(); });
    abstract_ = new AbstractEditor(pages, data_, [this] {
        ReloadBasicFields(true);
        formants_->RefreshValues();
        consonants_->RefreshValues();
        for (auto* source : sources_) source->Reload();
        RecordEdit();
    }, std::move(preview));
    pages->AddPage(abstract_, wxS("抽象編集"));
    pages->AddPage(basic, wxS("基本情報"));
    pages->AddPage(formants_, wxS("フォルマント"));
    pages->AddPage(consonants_, wxS("子音"));
    auto addSource = [&](SourceEditor::Kind kind, const wxString& title) {
        auto* source = new SourceEditor(pages, data_, kind,
            [this](const void* group) { RecordEdit(group); }, [this] { history_.EndGroup(); });
        sources_.push_back(source);
        pages->AddPage(source, title);
    };
    addSource(SourceEditor::Kind::Harmonics, wxS("倍音"));
    addSource(SourceEditor::Kind::Noise, wxS("雑音"));
    addSource(SourceEditor::Kind::Phonation, wxS("発声"));
    pages->Bind(wxEVT_NOTEBOOK_PAGE_CHANGING, [this, pages](wxBookCtrlEvent& event) {
        CommitCells();
        history_.EndGroup();
        auto* source = dynamic_cast<SourceEditor*>(pages->GetCurrentPage());
        if (source && !source->CheckInput()) {
            event.Veto();
            return;
        }
        // On Windows, the native changing event may still report the old selection.
        if (pages->GetCurrentPage() == abstract_ && !abstract_->ConfirmDraft(true)) {
            event.Veto();
            return;
        }
        event.Skip();
    });
    pages->Bind(wxEVT_NOTEBOOK_PAGE_CHANGED, [this, pages](wxBookCtrlEvent& event) {
        if (pages->GetCurrentPage() == abstract_) abstract_->BeginEditing();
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

void VoiceEditor::RecordEdit(const void* group)
{
    if (history_.Record(data_, group)) changed_();
}

bool VoiceEditor::HasDraft() const
{
    return abstract_->HasDraft();
}

bool VoiceEditor::ConfirmDraft()
{
    return abstract_->ConfirmDraft();
}

const VoiceEditor::Json& VoiceEditor::PreviewVoice() const
{
    return HasDraft() ? abstract_->Draft() : data_;
}

bool VoiceEditor::StepHistory(bool redo)
{
    CommitCells();
    if (!redo)
        for (auto* source : sources_)
            if (source->RevertInvalidInput()) return true;
    if (abstract_->IsShown()) {
        if (abstract_->StepHistory(redo)) return true;
        if (redo && abstract_->HasDraft()) return false;
    }
    for (const auto& field : fields_) {
        double value;
        if (!redo && field.input->HasFocus() && field.numeric && !Number(field, value)) {
            ReloadBasicFields();
            history_.EndGroup();
            return true;
        }
    }
    if (!(redo ? history_.Redo(data_) : history_.Undo(data_))) return false;

    ReloadBasicFields();
    for (const auto& field : fields_)
        if (field.input->HasFocus()) field.input->SetInsertionPointEnd();
    formants_->RefreshValues();
    consonants_->RefreshValues();
    for (auto* source : sources_) source->Reload();
    if (abstract_->IsShown()) abstract_->ReloadAfterDocumentHistory();
    else abstract_->BeginEditing();
    changed_();
    return true;
}

void VoiceEditor::Reload()
{
    history_.Reset(data_);
    ReloadBasicFields();
    formants_->Reload();
    consonants_->Reload();
    for (auto* source : sources_) source->Reload(true);
    abstract_->BeginEditing(true);
}

void VoiceEditor::CommitCells()
{
    formants_->FinishEditing();
    consonants_->FinishEditing();
    for (auto* source : sources_) source->FinishDrag();
}

bool VoiceEditor::FinishEditing()
{
    CommitCells();
    for (auto* source : sources_)
        if (!source->CheckInput()) return false;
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
