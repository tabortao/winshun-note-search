cmake_minimum_required(VERSION 3.20)
project(tabortao_note_search VERSION 0.5.1 LANGUAGES CXX RC)

set(PROJECT_AUTHOR "tabortao")
set(PROJECT_HOMEPAGE "https://github.com/tabortao/winshun-note-search")
set(CMAKE_PROJECT_HOMEPAGE_URL "${PROJECT_HOMEPAGE}")

# One resident C++17 Windows x64 program that speaks the Win顺 protocol on
# stdin/stdout. third_party/winshun.h is the official single-header SDK; the
# only other dependencies are WinHTTP and ws2_32, which ship with Windows, so
# the exe needs no VC++ redistributable and no third-party library at all.

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT MSVC)
    message(FATAL_ERROR "Build with MSVC (Visual Studio 2022 / Build Tools, x64).")
endif()

# Static CRT: the plugin folder then needs no VC++ redistributable at all.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_compile_options(/utf-8 /W4 /permissive- /EHsc /MP)
add_link_options(/DYNAMICBASE /NXCOMPAT)

set(OUTPUT_DIR "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${OUTPUT_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${OUTPUT_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG "${OUTPUT_DIR}")

# Everything but the protocol entry point lives here, so protocol-test links
# the very same code the exe runs.
add_library(note_core STATIC
    src/common.cpp
    src/merge.cpp
    src/settings.cpp
    src/sources/siyuan.cpp
    src/sources/obsidian.cpp
    src/sources/dinox.cpp
    src/sources/arcmd.cpp
    src/sources/content.cpp
    src/sources/memos.cpp)
target_include_directories(note_core PUBLIC src src/sources third_party)
target_link_libraries(note_core PUBLIC winhttp ws2_32)

add_executable(note-search src/main.cpp src/version.rc)
target_link_libraries(note-search PRIVATE note_core)

# protocol-test drives the exe over the same pipes Win顺 uses; stub-cli stands
# in for siyuan.exe / Obsidian.com / dino so the offline half needs no note app.
add_executable(protocol-test tools/protocol-test.cpp)
target_link_libraries(protocol-test PRIVATE note_core version) # version: reads the exe's VS_VERSION_INFO

add_executable(stub-cli tools/stub-cli.cpp)
target_link_libraries(stub-cli PRIVATE note_core)

# Build lands both in bin/ and, for the plugin, next to its plugin.json.
add_custom_command(TARGET note-search POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:note-search>"
            "${CMAKE_SOURCE_DIR}/tabortao.note-search/note-search.exe"
    COMMENT "Copying note-search.exe into the plugin folder")