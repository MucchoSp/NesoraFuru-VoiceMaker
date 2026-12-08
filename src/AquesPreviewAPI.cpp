// SPDX-License-Identifier: MIT
#include <NesoraFuru.h>
#include <cstdio>
#include <exception>

// Keep C++ objects and exceptions inside the bundled engine DLL.
extern "C" const char* nesora_synthesize_aques_wav(
    const char* dictionary, const char* model, const char* json,
    const char* kana, const char* wav) noexcept
{
    if (!dictionary || !*dictionary || !model || !*model || !json || !*json ||
        !kana || !*kana || !wav || !*wav)
        return "A path or the input text is empty.";

    try {
        nesora::NesoraFuru engine;
        engine.SetAnalyzer(new nesora::NesoraAnalyzer(dictionary, model));
        if (engine.LoadVoice(json))
            return "Could not load voice parameters from JSON.";
        const auto samples = engine.SynthesizeAques(kana);
        if (samples.empty())
            return "読み上げる音がありません。";
        if (!writeWavFile(std::filesystem::u8path(wav), samples, 48000))
            return "Could not write the WAV file.";
        return nullptr;
    } catch (const std::invalid_argument& error) {
        static thread_local char detail[1024];
        std::snprintf(detail, sizeof(detail), "AquesTalk 記法を確認してください。%s", error.what());
        return detail;
    } catch (const std::exception& error) {
        static thread_local char detail[1024];
        std::snprintf(detail, sizeof(detail), "%s", error.what());
        return detail;
    } catch (...) {
        return "Unknown native error.";
    }
}
