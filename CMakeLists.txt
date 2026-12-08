# 音諳零号機四型
# Copyright (c) 2026 MucchoSP
# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.15)
project(NesoraFuruVoiceMaker VERSION 0.1.0 LANGUAGES C CXX)

set(wxBUILD_SHARED OFF CACHE BOOL "Build wxWidgets as a static library")
set(wxUSE_WEBVIEW OFF CACHE BOOL "Build wxWidgets web view support")
if(MSVC)
    set(wxBUILD_USE_STATIC_RUNTIME ON CACHE BOOL "Use the static MSVC runtime")
    if(wxBUILD_USE_STATIC_RUNTIME)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endif()
add_subdirectory(lib/wxWidgets)

add_executable(NesoraFuruVoiceMaker WIN32
    src/NesoraFuru.cpp
    src/VoiceDocument.cpp
    src/VoicePreview.cpp
    src/NesoraLayout/CurveEditor.cpp
    src/NesoraLayout/VoiceEditor.cpp
    src/NesoraLayout/NesoraMainFrame.cpp)
target_include_directories(NesoraFuruVoiceMaker PRIVATE lib)
target_compile_features(NesoraFuruVoiceMaker PRIVATE cxx_std_17)
target_link_libraries(NesoraFuruVoiceMaker PRIVATE wx::core wx::base)

# An installed engine is found at runtime. Optionally bundle a development build.
set(NESORA_PREVIEW_LIBRARY "" CACHE FILEPATH "NesoraFuruLib shared library to bundle with VoiceMaker")
if(NESORA_PREVIEW_LIBRARY)
    add_custom_command(TARGET NesoraFuruVoiceMaker POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NESORA_PREVIEW_LIBRARY}"
                "$<TARGET_FILE_DIR:NesoraFuruVoiceMaker>" VERBATIM)
endif()
if(WIN32)
    target_sources(NesoraFuruVoiceMaker PRIVATE lib/wxWidgets/include/wx/msw/wx.rc)
endif()
if(MSVC)
    target_compile_options(NesoraFuruVoiceMaker PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
endif()
