// 音諳零号機四型
// Copyright (c) 2026 MucchoSP
// SPDX-License-Identifier: MIT
#pragma once
#include <wx/wxprec.h>
 
#ifndef WX_PRECOMP
    #include <wx/wx.h>
#endif

#include "NesoraLayout/NesoraMainFrame.h"
 
class NesoraFuruVoiceMaker : public wxApp {
public:
    bool OnInit() override;
    int OnRun() override;
};
