// 音諳零号機四型
// Copyright (c) 2026 MucchoSP
// SPDX-License-Identifier: MIT

#include "NesoraMainFrame.h"
#include "VoiceEditor.h"
#include "../VoiceDocument.h"

#include <wx/anybutton.h>
#include <wx/dirdlg.h>
#include <wx/file.h>
#include <wx/filename.h>
#include <wx/notebook.h>
#include <wx/sound.h>
#include <wx/stdpaths.h>

namespace {
const wxString appTitle = wxS("音諳ふる 声制作器");
}

NesoraFuruMainFrame::NesoraFuruMainFrame()
    : wxFrame(nullptr, wxID_ANY, appTitle)
{
    auto* file = new wxMenu;
    file->Append(wxID_OPEN, wxS("声のフォルダーを開く…\tCtrl+O"));
    file->Append(wxID_SAVE, wxS("声を保存\tCtrl+S"));
    file->Append(wxID_SAVEAS, wxS("名前を付けて保存…\tCtrl+Shift+S"));
    file->AppendSeparator();
    file->Append(wxID_EXIT, wxS("終了"));
    auto* menus = new wxMenuBar;
    menus->Append(file, wxS("ファイル(&F)"));
    auto* edit = new wxMenu;
    edit->Append(wxID_UNDO, wxS("元に戻す\tCtrl+Z"));
    edit->Append(wxID_REDO, wxS("やり直す\tCtrl+Y"));
    menus->Append(edit, wxS("編集(&E)"));
    SetMenuBar(menus);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { StepHistory(false); }, wxID_UNDO);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { StepHistory(true); }, wxID_REDO);
    Bind(wxEVT_CHAR_HOOK, &NesoraFuruMainFrame::OnShortcut, this);
    file->Enable(wxID_SAVE, false);
    file->Enable(wxID_SAVEAS, false);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Close(); }, wxID_EXIT);

    auto* panel = new wxPanel(this);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* header = new wxBoxSizer(wxHORIZONTAL);
    heading_ = new wxStaticText(panel, wxID_ANY, wxS("声の情報"), wxDefaultPosition,
                                wxDefaultSize, wxST_ELLIPSIZE_END);
    heading_->SetFont(heading_->GetFont().Larger().Bold());
    header->Add(heading_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(12));
    layout->Add(header, 0, wxEXPAND | wxALL, FromDIP(12));

    tabs_ = new wxNotebook(panel, wxID_ANY);
    overview_ = new wxTextCtrl(tabs_, wxID_ANY,
        wxS("voice.json が入っているフォルダーを選んでください。"),
        wxDefaultPosition, wxDefaultSize, wxTE_MULTILINE | wxTE_READONLY | wxTE_RICH2);
    json_ = new wxTextCtrl(tabs_, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                           wxTE_MULTILINE | wxTE_READONLY | wxHSCROLL | wxTE_RICH2);
    json_->SetFont(wxFontInfo(GetFont().GetPointSize()).Family(wxFONTFAMILY_TELETYPE));
    tabs_->AddPage(overview_, wxS("概要"));
    editor_ = new VoiceEditor(tabs_, data_, [this] { MarkEdited(); },
                              [this](const auto& voice) { Preview(voice); });
    editor_->Disable();
    tabs_->AddPage(editor_, wxS("声を作る"));
    tabs_->AddPage(json_, wxS("voice.json"));
    layout->Add(tabs_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12));
    auto* preview = new wxStaticBoxSizer(wxVERTICAL, panel, wxS("声の試聴"));
    auto* row = new wxBoxSizer(wxHORIZONTAL);
    aquesInput_ = new wxCheckBox(preview->GetStaticBox(), wxID_ANY, wxS("AquesTalk 記法"));
    preview->Add(aquesInput_, 0, wxLEFT | wxTOP, FromDIP(6));
    previewText_ = new wxTextCtrl(preview->GetStaticBox(), wxID_ANY, wxS("こんにちは。音諳です。"),
                                  wxDefaultPosition, FromDIP(wxSize(-1, 58)), wxTE_MULTILINE | wxTE_RICH2);
    previewText_->SetName(wxS("試聴する文章"));
    row->Add(previewText_, 1, wxEXPAND | wxRIGHT, FromDIP(8));
    previewButton_ = new wxButton(preview->GetStaticBox(), wxID_ANY, wxS("読み上げ"));
    previewButton_->SetToolTip(wxS("入力欄の外ではスペースキーでも試聴できます。"));
    row->Add(previewButton_, 0, wxALIGN_CENTER_VERTICAL);
    preview->Add(row, 1, wxEXPAND | wxALL, FromDIP(6));
    layout->Add(preview, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12));
    previewButton_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Preview(editor_->PreviewVoice()); });
    previewText_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { UpdatePreviewButton(); });
    aquesInput_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        auto previous = previewText_->GetValue();
        previewText_->SetValue(alternatePreviewText_);
        alternatePreviewText_ = previous;
    });
    UpdatePreviewButton();
    panel->SetSizer(layout);
    CreateStatusBar();
    SetStatusText(wxS("声のフォルダーを選択してください"));
    SetClientSize(FromDIP(wxSize(880, 680)));
    Centre();

    Bind(wxEVT_MENU, &NesoraFuruMainFrame::OnOpen, this, wxID_OPEN);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { SaveVoice(true); }, wxID_SAVEAS);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { SaveVoice(); }, wxID_SAVE);
    tabs_->Bind(wxEVT_NOTEBOOK_PAGE_CHANGED, [this](wxBookCtrlEvent& e) {
        if (e.GetEventObject() == tabs_ && !directory_.empty() && tabs_->GetCurrentPage() != editor_) {
            editor_->CommitCells();
            DisplayVoice(DescribeVoice(data_, std::filesystem::u8path(directory_.utf8_string())));
        }
        e.Skip();
    });
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& e) {
        if (e.CanVeto() && !ConfirmChanges()) e.Veto();
        else e.Skip();
    });
}

void NesoraFuruMainFrame::OnOpen(wxCommandEvent&)
{
    wxDirDialog dialog(this, wxS("voice.json があるフォルダーを選択"), directory_,
                       wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK)
        return;
    if (!ConfirmChanges()) return;

    VoiceDocument voice;
    try {
        voice = ReadVoiceDirectory(std::filesystem::u8path(dialog.GetPath().ToStdString(wxConvUTF8)));
    } catch (const std::exception& error) {
        wxMessageBox(wxString::FromUTF8(error.what()) + "\n\n" + dialog.GetPath(),
                     wxS("声を読み込めません"), wxOK | wxICON_ERROR, this);
        return;
    }

    StopPreview();
    directory_ = dialog.GetPath();
    data_ = nlohmann::ordered_json::parse(voice.json);
    savedJson_ = voice.json;
    dirty_ = false;
    GetMenuBar()->Enable(wxID_SAVE, true);
    GetMenuBar()->Enable(wxID_SAVEAS, true);
    editor_->Reload();
    editor_->Enable();
    UpdatePreviewButton();
    DisplayVoice(voice);
    tabs_->SetSelection(tabs_->FindPage(overview_));
    SetStatusText(directory_);
}

void NesoraFuruMainFrame::DisplayVoice(const VoiceDocument& voice)
{
    const auto name = wxString::FromUTF8(voice.name);
    heading_->SetLabelText(name);
    SetTitle(name + (dirty_ ? wxS(" * — ") : wxS(" — ")) + appTitle);

    overview_->Freeze();
    overview_->Clear();
    wxTextAttr label;
    label.SetFontWeight(wxFONTWEIGHT_BOLD);
    wxTextAttr value;
    value.SetFontWeight(wxFONTWEIGHT_NORMAL);
    for (const auto& field : voice.fields) {
        overview_->SetDefaultStyle(label);
        overview_->AppendText(wxString::FromUTF8(field.label) + "\n");
        overview_->SetDefaultStyle(value);
        overview_->AppendText((field.value.empty() ? wxString(wxS("未指定"))
                                                  : wxString::FromUTF8(field.value)) + "\n\n");
    }
    overview_->SetInsertionPoint(0);
    overview_->ShowPosition(0);
    overview_->Thaw();
    json_->ChangeValue(wxString::FromUTF8(voice.json));
    json_->SetInsertionPoint(0);
    json_->ShowPosition(0);
    heading_->GetParent()->Layout();
}

void NesoraFuruMainFrame::OnShortcut(wxKeyEvent& event)
{
    const int key = event.GetKeyCode();
    const int modifiers = event.GetModifiers();
    if (key == 'Z' && modifiers == wxMOD_CONTROL) {
        StepHistory(false);
        return;
    }
    if ((key == 'Y' && modifiers == wxMOD_CONTROL) ||
        (key == 'Z' && modifiers == (wxMOD_CONTROL | wxMOD_SHIFT))) {
        StepHistory(true);
        return;
    }
    if (key == WXK_SPACE && modifiers == wxMOD_NONE && previewButton_->IsEnabled()) {
        auto* focus = wxWindow::FindFocus();
        const auto* text = dynamic_cast<wxTextEntryBase*>(focus);
        // Keep Space available for typing and for keyboard activation of other controls.
        if (!(text && text->IsEditable()) &&
            (focus == previewButton_ || !(dynamic_cast<wxAnyButton*>(focus) || dynamic_cast<wxCheckBox*>(focus) ||
                                          dynamic_cast<wxRadioButton*>(focus) || dynamic_cast<wxChoice*>(focus)))) {
            if (!event.IsAutoRepeat()) Preview(editor_->PreviewVoice());
            return;
        }
    }
    event.Skip();
}

void NesoraFuruMainFrame::StepHistory(bool redo)
{
    if (previewText_->HasFocus()) {
        if (redo && previewText_->CanRedo()) previewText_->Redo();
        if (!redo && previewText_->CanUndo()) previewText_->Undo();
        return;
    }
    if (!directory_.empty() && editor_->StepHistory(redo) && tabs_->GetCurrentPage() != editor_)
        DisplayVoice(DescribeVoice(data_, std::filesystem::u8path(directory_.utf8_string())));
}

void NesoraFuruMainFrame::MarkEdited()
{
    auto name = heading_->GetLabelText();
    if (data_.contains("name") && data_["name"].is_string())
        name = wxString::FromUTF8(data_["name"].get_ref<const std::string&>());
    if (name.empty()) name = wxFileName(directory_).GetFullName();
    const bool dirty = data_.dump(2) != savedJson_;
    if (dirty_ == dirty && name == heading_->GetLabelText()) return;
    dirty_ = dirty;
    heading_->SetLabelText(name);
    heading_->GetParent()->Layout();
    SetTitle(name + (dirty_ ? wxS(" * — ") : wxS(" — ")) + appTitle);
}

bool NesoraFuruMainFrame::SaveVoice(bool saveAs)
{
    if (directory_.empty() || !editor_->FinishEditing()) return false;
    wxString destination = directory_;
    if (saveAs) {
        wxDirDialog dialog(this, wxS("voice.json の保存先フォルダーを選択または作成"), directory_);
        if (dialog.ShowModal() != wxID_OK) return false;
        destination = dialog.GetPath();
    }
    const wxFileName target(destination, "voice.json");
    const bool sameFile = target.SameAs(wxFileName(directory_, "voice.json"));
    if (!sameFile && target.FileExists() &&
        wxMessageBox(target.GetFullPath() + wxS(" を上書きしますか？"), wxS("名前を付けて保存"),
                     wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) != wxYES)
        return false;
    if (!editor_->ConfirmDraft()) return false;
    if (sameFile && !dirty_) return true;
    const auto dir = std::filesystem::u8path(destination.utf8_string());
    try {
        if (sameFile && ReadVoiceDirectory(dir).json != savedJson_)
            throw std::runtime_error("編集中に voice.json が外部で変更されました。フォルダーを開き直して内容を確認してください。");
        const auto voice = DescribeVoice(data_, dir);
        wxTempFile file(target.GetFullPath());
        if (!file.IsOpened() || !file.Write(wxString::FromUTF8(voice.json) + "\n", wxConvUTF8) || !file.Commit())
            throw std::runtime_error("voice.json に書き込めません。フォルダーの書き込み権限を確認してください。");
        directory_ = destination;
        savedJson_ = voice.json;
        dirty_ = false;
        DisplayVoice(voice);
        SetStatusText(wxS("保存しました　") + directory_);
        return true;
    } catch (const std::exception& e) {
        wxMessageBox(wxString::FromUTF8(e.what()), wxS("保存できません"), wxOK | wxICON_ERROR, this);
        return false;
    }
}

bool NesoraFuruMainFrame::ConfirmChanges()
{
    editor_->CommitCells();
    if (!dirty_ && !editor_->HasDraft()) return true;
    wxMessageDialog dialog(this, wxS("編集した声を保存しますか？"), wxS("未保存の変更"),
                           wxYES_NO | wxCANCEL | wxICON_QUESTION);
    dialog.SetYesNoLabels(wxS("保存"), wxS("変更を破棄"));
    const int answer = dialog.ShowModal();
    return answer == wxID_NO || (answer == wxID_YES && SaveVoice());
}

NesoraFuruMainFrame::~NesoraFuruMainFrame()
{
    StopPreview();
}

void NesoraFuruMainFrame::StopPreview()
{
    if (!previewWave_.empty()) {
        wxSound::Stop();
        wxRemoveFile(previewWave_);
        previewWave_.clear();
    }
}

void NesoraFuruMainFrame::UpdatePreviewButton()
{
    previewButton_->Enable(!directory_.empty() && !previewText_->GetValue().Trim().Trim(false).empty());
}

void NesoraFuruMainFrame::Preview(const nlohmann::ordered_json& voice)
{
    auto text = previewText_->GetValue().Trim().Trim(false);
    if (directory_.empty()) return;
    if (text.empty()) {
        previewText_->SetFocus();
        return;
    }
    if (!editor_->FinishEditing()) return;
    StopPreview();
    wxString error;
    wxFile script;
    const wxString input = wxFileName::CreateTempFileName("nesora-text-", &script);
    wxFile draft;
    const wxString snapshot = wxFileName::CreateTempFileName("nesora-voice-", &draft);
    previewWave_ = wxFileName::CreateTempFileName("nesora-wave-");
    if (input.empty() || previewWave_.empty() || snapshot.empty() ||
        !draft.Write(wxString::FromUTF8(voice.dump()), wxConvUTF8) || !draft.Close() ||
        !script.Write(text, wxConvUTF8) || !script.Close()) {
        error = wxS("試聴用の一時ファイルを用意できません。");
    } else {
        const wxString exe = wxStandardPaths::Get().GetExecutablePath();
        const wchar_t* args[] = {exe.wc_str(), aquesInput_->IsChecked() ? L"--synthesize-aques-preview" : L"--synthesize-preview", directory_.wc_str(),
                                 input.wc_str(), previewWave_.wc_str(), snapshot.wc_str(), nullptr};
        SetStatusText(wxS("音声を合成しています…"));
        GetStatusBar()->Update();
        const long status = wxExecute(args, wxEXEC_SYNC | wxEXEC_HIDE_CONSOLE);
        if (status != 0) {
            error = wxS("音諳で音声を合成できませんでした。");
            if (status == 2) {
                wxFile diagnostic(input);
                wxString detail;
                if (diagnostic.IsOpened() && diagnostic.ReadAll(&detail, wxConvUTF8) && !detail.empty())
                    error += "\n" + detail;
            }
        } else if (!wxSound::Play(previewWave_, wxSOUND_ASYNC)) {
            error = wxS("音声を再生できません。音声出力デバイスを確認してください。");
        }
    }
    if (script.IsOpened())
        script.Close();
    if (!input.empty())
        wxRemoveFile(input);
    if (draft.IsOpened()) draft.Close();
    if (!snapshot.empty()) wxRemoveFile(snapshot);
    SetStatusText(directory_);
    if (!error.empty()) {
        StopPreview();
        wxMessageBox(error, wxS("試聴できません"), wxOK | wxICON_ERROR, this);
    }
}
