cmake_minimum_required(VERSION 3.24)
# The suite's version without its suffix (1.0.0-beta.1 is 1.0.0 here): the manifests take only numbers.
file(STRINGS ../../installer/version.h SUITE_VERSION REGEX "VERSION_STR")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" SUITE_VERSION "${SUITE_VERSION}")
project(LiteSnip VERSION ${SUITE_VERSION} LANGUAGES CXX RC)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "LiteSnip builds for x64 only.")
endif()
if(NOT MSVC)
    message(FATAL_ERROR "LiteSnip builds with MSVC only.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # static CRT

# No exceptions and no RTTI anywhere.
string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
string(REPLACE "/GR" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
add_compile_options(
    $<$<COMPILE_LANGUAGE:CXX>:/W4>
    $<$<COMPILE_LANGUAGE:CXX>:/permissive->
    $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
    $<$<COMPILE_LANGUAGE:CXX>:/GR->
    $<$<COMPILE_LANGUAGE:CXX>:/EHs-c->
)
add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _HAS_EXCEPTIONS=0
                        _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00 WINVER=0x0A00)

# Size first. /GS stays on: it costs a few bytes and guards every stack buffer.
set(CMAKE_CXX_FLAGS_RELEASE "/O1 /Os /GL /Gy /DNDEBUG")
set(CMAKE_EXE_LINKER_FLAGS_RELEASE "/LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO")
set(CMAKE_STATIC_LINKER_FLAGS_RELEASE "/LTCG")

set(GEN_DIR ${CMAKE_BINARY_DIR}/generated)
set(LITELIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/litelib)   # shared LiteShell code
configure_file(src/common/version.h.in ${GEN_DIR}/version.h @ONLY)
configure_file(res/LiteSnip.manifest.in ${GEN_DIR}/LiteSnip.manifest @ONLY)

# Shared code: settings parser, paths, hotkey strings, logging. No UI.
add_library(litesnip_common STATIC
    ${LITELIB_DIR}/ini.cpp
    src/common/settings.cpp
    src/common/hotkey_spec.cpp
    src/common/paths.cpp
    src/common/log.cpp
    src/common/notify.cpp
)
target_include_directories(litesnip_common PUBLIC src ${GEN_DIR} ${LITELIB_DIR})
target_link_libraries(litesnip_common PUBLIC shell32 ole32 advapi32 shlwapi runtimeobject)

# Lited.exe, the LiteShell supervisor: one tray icon, the capture hotkey, LiteStart as a child,
# LiteBar re-applied after Explorer restarts.
# shortcut: Lited builds in LiteSnip's project because it reuses litesnip_common; give it a root CMake when the Hub needs one.
set(LITED_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../lited)
configure_file(${LITED_DIR}/Lited.manifest.in ${GEN_DIR}/Lited.manifest @ONLY)
add_executable(Lited WIN32
    ${LITED_DIR}/main.cpp
    ${LITED_DIR}/apps.cpp
    ${LITED_DIR}/hotkey.cpp
    ${LITED_DIR}/tray.cpp
    ${LITED_DIR}/startup.cpp
    ${LITED_DIR}/lited.rc
    ${GEN_DIR}/Lited.manifest
)
target_include_directories(Lited PRIVATE res ${LITED_DIR})
# The resource compiler's dependency scan misses ICON and RCDATA files: list them so a
# changed icon or default settings file rebuilds the exe.
set_source_files_properties(${LITED_DIR}/lited.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/res/LiteShell.ico;${CMAKE_CURRENT_SOURCE_DIR}/res/LiteShell-tray-dark.ico;${CMAKE_CURRENT_SOURCE_DIR}/res/LiteShell-tray-light.ico;${CMAKE_CURRENT_SOURCE_DIR}/res/settings.default.ini")
target_link_libraries(Lited PRIVATE litesnip_common user32 gdi32 dwmapi shcore)
add_executable(lited_tests ${LITED_DIR}/tests/lited_test.cpp)

# Capture core: grab, crop, encode, clipboard, file names. No UI, so other tools can reuse it.
add_library(litesnip_core STATIC
    src/core/capture.cpp
    src/core/export.cpp
    src/core/filename.cpp
    src/core/finish.cpp
    src/core/hdr.cpp
    src/core/winlist.cpp
)
target_link_libraries(litesnip_core PUBLIC litesnip_common gdi32 user32 ole32 oleaut32 windowscodecs shcore dwmapi d3d11 dxgi)

# Annotation: the canvas, the shapes, the tools and their registry, the document with undo.
add_library(litesnip_tools STATIC
    src/tools/canvas.cpp
    src/tools/shape.cpp
    src/tools/doc.cpp
    src/tools/render.cpp
    src/tools/registry.cpp
    src/tools/pen.cpp
    src/tools/rect.cpp
    src/tools/arrow.cpp
    src/tools/text.cpp
    src/tools/textedit.cpp
    src/tools/blur.cpp
    src/tools/effect.cpp
)
target_link_libraries(litesnip_tools PUBLIC litesnip_core dwrite)

# Speed over size for the per-pixel loops only.
set_source_files_properties(src/core/capture.cpp src/core/export.cpp src/core/hdr.cpp src/tools/canvas.cpp src/tools/effect.cpp
    src/tools/render.cpp PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:/O2>")

# Capture process. Delay-loaded: WIC maps only when a capture is encoded, Direct3D only when an HDR
# monitor is grabbed, DirectWrite with the first text.
add_executable(LiteSnip WIN32
    src/app/main.cpp
    src/app/access.cpp
    src/app/overlay.cpp
    src/app/panel.cpp
    src/app/toolbar.cpp
    src/app/saveas.cpp
    res/app.rc
    ${GEN_DIR}/LiteSnip.manifest
)
target_include_directories(LiteSnip PRIVATE res)
set_source_files_properties(res/app.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/res/LiteShell-small.ico")
target_link_libraries(LiteSnip PRIVATE litesnip_tools dwmapi delayimp)
target_link_options(LiteSnip PRIVATE /DELAYLOAD:windowscodecs.dll /DELAYLOAD:d3d11.dll /DELAYLOAD:dxgi.dll /DELAYLOAD:dwrite.dll)

# Unit tests (console).
add_executable(litesnip_tests tests/unit_tests.cpp)
target_link_libraries(litesnip_tests PRIVATE litesnip_tools)
target_compile_definitions(litesnip_tests PRIVATE LITESNIP_SOURCE_DIR=L"${CMAKE_SOURCE_DIR}")

# The overlay on made-up screens, without a visible window. Includes overlay.cpp itself.
add_executable(litesnip_overlay_tests
    tests/overlay_tests.cpp
    src/app/access.cpp
    src/app/panel.cpp
    src/app/toolbar.cpp
)
target_link_libraries(litesnip_overlay_tests PRIVATE litesnip_tools dwmapi)

enable_testing()
add_test(NAME unit COMMAND litesnip_tests)
add_test(NAME overlay COMMAND litesnip_overlay_tests)
add_test(NAME lited COMMAND lited_tests)
