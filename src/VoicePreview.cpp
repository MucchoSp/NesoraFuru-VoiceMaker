// SPDX-License-Identifier: MIT
#include "VoicePreview.h"

#include <filesystem>
#include <stdexcept>
#include <wx/dynlib.h>
#include <wx/file.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <wx/stdpaths.h>
#include <wx/utils.h>
#ifdef __WXMSW__
#include <wx/msw/registry.h>
#endif

namespace fs = std::filesystem;

namespace {
fs::path RegisteredRoot()
{
    wxString root;
    for (auto name : {wxS("NESORA_FURU_PATH"), wxS("NESORA_FURU_ROOT")}) {
        wxGetEnv(name, &root);
        if (root.empty()) {
#ifdef __WXMSW__
            wxRegKey env(wxRegKey::HKCU, wxS("Environment"));
            if (env.HasValue(name))
                env.QueryValue(name, root);
#endif
        }
        auto path = fs::u8path(root.utf8_string());
        if (path.is_absolute())
            return path;
        root.clear();
    }
    return {};
}
}

int SynthesizePreview(const wxString& voiceDir, const wxString& input, const wxString& wave,
                      const wxString& snapshot, bool aques)
{
    // Suppress GUI log dialogs in the worker. The parent displays the error.
    wxLogNull quiet;
    try {
        wxString text;
        {
            wxFile script(input, wxFile::read);
            if (!script.IsOpened() || !script.ReadAll(&text, wxConvUTF8) || text.empty())
                throw std::runtime_error("試聴する文章を読み込めません。");
        }
        const auto utf8 = text.utf8_string();
        if (utf8.size() > 1023)
            throw std::runtime_error("音諳が一度に読める長さを超えています。文章を短くして試してください。");

        const auto voice = fs::u8path(voiceDir.utf8_string());
        const auto registered = RegisteredRoot();
        auto root = registered;
        if (root.empty() && voice.parent_path().filename() == "voices")
            root = voice.parent_path().parent_path();
        const auto dictionaries = root / "dictionaries";
        const auto dictionary = dictionaries / "open_jtalk_dic_utf_8-1.11";
        const auto model = dictionaries / "MMDAgent_Example-1.8/Voice/mei/mei_normal.htsvoice";
        if (root.empty() || !fs::is_regular_file(dictionary / "sys.dic") || !fs::is_regular_file(model))
            throw std::runtime_error("音諳の辞書または mei_normal.htsvoice が見つかりません。音諳のインストール先でマネージャーを起動してください。");

        const auto libraryName = wxDynamicLibrary::CanonicalizeName("NesoraFuruLib");
        const auto filename = fs::u8path(libraryName.utf8_string());
        auto library = fs::u8path(wxStandardPaths::Get().GetExecutablePath().utf8_string()).parent_path() / filename;
        if (!fs::is_regular_file(library) && !registered.empty())
            library = registered / "nesora" / filename;
        wxDynamicLibrary engine;
        if (!fs::is_regular_file(library) ||
            !engine.Load(wxString::FromUTF8(library.u8string()), wxDL_VERBATIM | wxDL_NOW))
            throw std::runtime_error("音諳の合成ライブラリを開けません。声制作器と同じフォルダー、または音諳の nesora フォルダーを確認してください。");
        using Synthesize = const char* (*)(const char*, const char*, const char*, const char*, const char*);
        auto synthesize = reinterpret_cast<Synthesize>(engine.GetSymbol(aques ? "nesora_synthesize_aques_wav" : "nesora_synthesize_wav"));
        if (!synthesize)
            throw std::runtime_error(aques ? "この音諳ライブラリは AquesTalk 記法に対応していません。声制作器に同梱の合成ライブラリを使用してください。" : "この音諳ライブラリは WAV 合成に対応していません。");

        // LoadVoice opens a narrow path. A relative name also works in Unicode voice folders.
        const auto parameters = snapshot.empty() ? voice / "voice.json" : fs::u8path(snapshot.utf8_string());
        fs::current_path(parameters.parent_path());
        if (auto error = synthesize(dictionary.string().c_str(), model.string().c_str(),
                                    parameters.filename().string().c_str(), utf8.c_str(), wave.utf8_string().c_str()))
            throw std::runtime_error(error);
        if (fs::file_size(fs::u8path(wave.utf8_string())) <= 44)
            throw std::runtime_error("読み上げる音がありません。文章を確認してください。");
        return 0;
    } catch (const std::exception& e) {
        // The caller owns this private temporary file and has finished writing the text.
        wxFile diagnostic(input, wxFile::write);
        if (diagnostic.IsOpened() && diagnostic.Write(wxString::FromUTF8(e.what()), wxConvUTF8))
            return 2;
        return 1;
    }
}
