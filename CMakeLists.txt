# CMakeLists.txt — CMake 3.20+, Windows 10/11 x64, builds Snapback WIN32 app, SnapbackSetup, and snapback_tests.
cmake_minimum_required(VERSION 3.20)
project(Snapback LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(SNAPBACK_CORE_SRCS
    settings.cpp
    startup.cpp
    game_catalog.cpp
    game_libraries.cpp
    window_enum.cpp
    clip_ring.cpp
    disk_ring.cpp
    gpu_nv12.cpp
    mf_codec_select.cpp
    mf_encode.cpp
    mf_audio_encode.cpp
    mf_mux.cpp
    mf_trim.cpp
    mf_share.cpp
    dxgi_dup.cpp
    wgc_capture.cpp
    audio_loopback.cpp
    audio_tools.cpp
    audio_waveform.cpp
    thumb_strip.cpp
    clip_engine.cpp
    clip_worker.cpp
    clip_library.cpp
    clip_player.cpp
)

set(SNAPBACK_UI_SRCS
    scene_bg.cpp
    gfx_d2d.cpp
    gfx_icons.cpp
    icon_cache.cpp
    widgets.cpp
    widgets_extra.cpp
    ui_capture.cpp
    ui_clips.cpp
    ui_clip_editor.cpp
    ui_settings.cpp
    ui.cpp
    overlay_toast.cpp
    main.cpp
    resource.rc
    snapback.ico
    app.manifest
)

set(SNAPBACK_HDRS
    app_state.hpp
    paths.hpp
    theme.hpp
    ui_anim.hpp
    settings.hpp
    startup.hpp
    game_catalog.hpp
    game_catalog_data.hpp
    game_libraries.hpp
    icon_cache.hpp
    window_enum.hpp
    clip_ring.hpp
    disk_ring.hpp
    gpu_nv12.hpp
    mf_encode.hpp
    mf_mux.hpp
    mf_trim.hpp
    dxgi_dup.hpp
    wgc_capture.hpp
    audio_loopback.hpp
    audio_waveform.hpp
    thumb_strip.hpp
    clip_engine.hpp
    clip_library.hpp
    clip_player.hpp
    scene_bg.hpp
    gfx_d2d.hpp
    widgets.hpp
    ui_tabs.hpp
    overlay_toast.hpp
)

add_executable(Snapback WIN32 ${SNAPBACK_CORE_SRCS} ${SNAPBACK_UI_SRCS} ${SNAPBACK_HDRS})
set_source_files_properties(app.manifest PROPERTIES HEADER_FILE_ONLY TRUE)
add_executable(snapback_tests tests_main.cpp ${SNAPBACK_CORE_SRCS} ${SNAPBACK_HDRS})

foreach(tgt Snapback snapback_tests)
    set_property(TARGET ${tgt} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_definitions(${tgt} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    if(MSVC)
        target_compile_options(${tgt} PRIVATE /W4 /permissive- /EHsc /MP /utf-8 /bigobj)
    else()
        target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

set(SNAPBACK_LIBS
    d3d11 dxgi d3dcompiler d2d1 dwrite dwmapi dcomp
    mfplat mf mfreadwrite mfuuid wmcodecdspuuid propsys
    ole32 shell32 shlwapi user32 gdi32 winmm runtimeobject mmdevapi avrt psapi
)

target_link_libraries(Snapback PRIVATE ${SNAPBACK_LIBS})
target_link_libraries(snapback_tests PRIVATE ${SNAPBACK_LIBS})
if(MSVC)
    target_link_options(Snapback PRIVATE /MANIFEST:NO $<$<CONFIG:Release>:/OPT:REF /OPT:ICF>)
endif()

enable_testing()
add_test(NAME snapback_unit COMMAND snapback_tests)

option(SNAPBACK_BUILD_INSTALLER "Build standalone SnapbackSetup.exe installer" ON)
if(SNAPBACK_BUILD_INSTALLER AND WIN32)
    set(SNAPBACK_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/snapback.ico")
    set(SNAPBACK_MANIFEST_PATH "${CMAKE_CURRENT_SOURCE_DIR}/app.manifest")
    set(SNAPBACK_PAYLOAD_PATH "$<TARGET_FILE:Snapback>")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/installer/installer.rc.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/installer_tmp.rc" @ONLY)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/installer_$<CONFIG>.rc"
         INPUT "${CMAKE_CURRENT_BINARY_DIR}/installer_tmp.rc")
    add_executable(SnapbackSetup WIN32
        installer/installer_ops.hpp
        installer/installer_ops.cpp
        installer/installer_main.cpp
        settings.cpp
        scene_bg.cpp
        gfx_d2d.cpp
        gfx_icons.cpp
        widgets.cpp
        widgets_extra.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/installer_$<CONFIG>.rc"
    )
    add_dependencies(SnapbackSetup Snapback)
    set_property(TARGET SnapbackSetup PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_include_directories(SnapbackSetup PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/installer")
    target_compile_definitions(SnapbackSetup PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    if(MSVC)
        target_compile_options(SnapbackSetup PRIVATE /W4 /permissive- /EHsc /MP /utf-8)
        target_link_options(SnapbackSetup PRIVATE /MANIFEST:NO $<$<CONFIG:Release>:/OPT:REF /OPT:ICF>)
    endif()
    target_link_libraries(SnapbackSetup PRIVATE d3d11 dxgi d2d1 dwrite dwmapi dcomp ole32 shell32 shlwapi user32 gdi32 advapi32)
endif()
