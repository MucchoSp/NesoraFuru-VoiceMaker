// 音諳零号機四型
// Copyright (c) 2026 MucchoSP
// SPDX-License-Identifier: MIT
 
#include "NesoraFuru.h"
#include "VoicePreview.h"
 
wxIMPLEMENT_APP(NesoraFuruVoiceMaker);

static bool IsPreviewCommand(int count, const wxString& command) {
    return (count == 5 || count == 6) &&
           (command == wxS("--synthesize-preview") || command == wxS("--synthesize-aques-preview"));
}
 
bool NesoraFuruVoiceMaker::OnInit() {
    if (argc > 1 && IsPreviewCommand(argc, argv[1]))
        return true;
    NesoraFuruMainFrame *frame = new NesoraFuruMainFrame();
    frame->Show(true);
    return true;
}

int NesoraFuruVoiceMaker::OnRun() {
    if (argc > 1 && IsPreviewCommand(argc, argv[1]))
        return SynthesizePreview(argv[2], argv[3], argv[4], argc == 6 ? wxString(argv[5]) : wxString{},
                                 argv[1] == wxS("--synthesize-aques-preview"));
    return wxApp::OnRun();
}
