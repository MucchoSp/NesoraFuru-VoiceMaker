// SPDX-License-Identifier: MIT
#pragma once

#include <map>
#include <optional>
#include <string>

// Slider positions are relative to the voice being edited, before any formula
// or built-in operation is applied. IDs are stable across UI reorderings.
struct AbstractPreset {
    std::map<std::string, int> positions;
    std::optional<bool> matchVoiceF0;

    std::string Serialize() const;
    static AbstractPreset Parse(const std::string& text);
};
