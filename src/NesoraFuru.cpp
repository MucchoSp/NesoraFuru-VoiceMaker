// 音諳零号機四型
// Copyright (c) 2026 MucchoSP
// SPDX-License-Identifier: MIT
 
#include "NesoraFuru.h"
#include "VoicePreview.h"
 
wxIMPLEMENT_APP(NesoraFuruVoiceMaker);
 
bool NesoraFuruVoiceMaker::OnInit() {
    if ((argc == 5 || argc == 6) && argv[1] == wxS("--synthesize-preview"))
        return true;
    NesoraFuruMainFrame *frame = new NesoraFuruMainFrame();
    frame->Show(true);
    return true;
}

int NesoraFuruVoiceMaker::OnRun() {
    if ((argc == 5 || argc == 6) && argv[1] == wxS("--synthesize-preview"))
        return SynthesizePreview(argv[2], argv[3], argv[4], argc == 6 ? wxString(argv[5]) : wxString{});
    return wxApp::OnRun();
}
