// SPDX-License-Identifier: MIT
#pragma once

#include <wx/string.h>

// The preview worker runs in a separate process and reports engine errors to the editor.
int SynthesizePreview(const wxString& voiceDir, const wxString& input, const wxString& wave,
                      const wxString& snapshot, bool aques);
