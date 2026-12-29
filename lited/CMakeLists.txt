cmake_minimum_required(VERSION 3.24)
# Top-level CMake for Lited.exe, the LiteShell supervisor.
file(STRINGS ../installer/version.h SUITE_VERSION REGEX "VERSION_STR")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" SUITE_VERSION "${SUITE_VERSION}")
project(Lited VERSION ${SUITE_VERSION} LANGUAGES CXX RC)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Lited builds for x64 only.")
endif()
if(NOT MSVC)
    message(FATAL_ERROR "Lited builds with MSVC only.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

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

set(CMAKE_CXX_FLAGS_RELEASE "/O1 /Os /GL /Gy /DNDEBUG")
set(CMAKE_EXE_LINKER_FLAGS_RELEASE "/LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO")

set(GEN_DIR ${CMAKE_BINARY_DIR}/generated)
set(LITELIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../libs/litelib)
set(SNIP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../apps/litesnip)
set(SNIP_SRC ${SNIP_DIR}/src)
set(SNIP_RES ${SNIP_DIR}/res)

configure_file(version.h.in ${GEN_DIR}/version.h @ONLY)
configure_file(Lited.manifest.in ${GEN_DIR}/Lited.manifest @ONLY)

# Lited does not link notify.cpp or runtimeobject.lib (no WinRT at idle), and delay-loads
# dwmapi.dll + shcore.dll so they only map when the tray context menu opens.
add_executable(Lited WIN32
    main.cpp
    apps.cpp
    hotkey.cpp
    tray.cpp
    startup.cpp
    ${LITELIB_DIR}/ini.cpp
    ${SNIP_SRC}/common/settings.cpp
    ${SNIP_SRC}/common/hotkey_spec.cpp
    ${SNIP_SRC}/common/paths.cpp
    ${SNIP_SRC}/common/log.cpp
    lited.rc
    ${GEN_DIR}/Lited.manifest
)
target_include_directories(Lited PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${LITELIB_DIR} ${SNIP_SRC} ${SNIP_RES} ${GEN_DIR})
set_source_files_properties(lited.rc PROPERTIES OBJECT_DEPENDS
    "${SNIP_RES}/LiteShell.ico;${SNIP_RES}/LiteShell-tray-dark.ico;${SNIP_RES}/LiteShell-tray-light.ico;${SNIP_RES}/settings.default.ini")
target_link_libraries(Lited PRIVATE user32 gdi32 shell32 ole32 advapi32 dwmapi shcore delayimp)
target_link_options(Lited PRIVATE /DELAYLOAD:dwmapi.dll /DELAYLOAD:shcore.dll)

add_executable(lited_tests tests/lited_test.cpp)

enable_testing()
add_test(NAME lited COMMAND lited_tests)
