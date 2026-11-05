cmake_minimum_required(VERSION 3.25)
project(MaxVideoRepair LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra -Wno-unused-parameter)
# No external DLLs: the program runs on any Windows without installing components.
add_link_options(-static -municode)
# The libraries the programs depend on load only from the system folder, never from the folder of the program.
# A portable program often sits in a downloads folder, where a planted DLL could otherwise be picked up.
add_link_options(-Wl,--dependent-load-flag=0x800)
add_compile_definitions(UNICODE _UNICODE NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)

# The core: reading files, matching samples, repairing
option(MR_TEST_HOOKS "Let tests redirect the update check to a local server. Never for releases." OFF)
add_library(mr_core STATIC
    src/core/common.cpp
    src/core/aac.cpp
    src/core/framing.cpp
    src/core/video_codec.cpp
    src/core/mp4.cpp
    src/core/scan.cpp
    src/core/mux.cpp
    src/core/tools.cpp
    src/core/repair.cpp
    src/core/i18n.cpp
    src/core/update.cpp
)
target_link_libraries(mr_core PUBLIC winhttp bcrypt wintrust crypt32 version)
if(MR_TEST_HOOKS)
    target_compile_definitions(mr_core PUBLIC MR_TEST_HOOKS)
endif()

# windres does not report the files it reads, so name them by hand:
# otherwise a new author, version or icon never reaches the program.
set_source_files_properties(src/version.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/version.h")
set_source_files_properties(src/app/resources.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/app/icon.ico;${CMAKE_CURRENT_SOURCE_DIR}/src/app/app.manifest")

add_executable(maxvideorepair-cli src/cli/main.cpp src/version.rc)
target_link_libraries(maxvideorepair-cli PRIVATE mr_core)

# The program window
add_library(imgui STATIC
    third_party/imgui/imgui.cpp
    third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp
    third_party/imgui/backends/imgui_impl_dx11.cpp
    third_party/imgui/backends/imgui_impl_win32.cpp
)
target_include_directories(imgui PUBLIC third_party/imgui third_party/imgui/backends)
target_compile_options(imgui PRIVATE -w)

add_executable(MaxVideoRepair WIN32
    src/app/main.cpp
    src/app/app_state.cpp
    src/app/ui.cpp
    src/app/report.cpp
    src/app/resources.rc
    src/version.rc
)
target_link_libraries(MaxVideoRepair PRIVATE mr_core imgui d3dcompiler dwmapi ole32 uuid shell32 comdlg32 gdi32)

# The finished program goes to the bin folder with ffmpeg, so it can be run and moved as a whole.
# Release only: a debug build lives in build/debug and must not replace the working program and its shortcut.
if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT MR_TEST_HOOKS)
    set(MR_BIN_DIR "${CMAKE_SOURCE_DIR}/bin")
    add_custom_command(TARGET MaxVideoRepair POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${MR_BIN_DIR}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:MaxVideoRepair>" "${MR_BIN_DIR}/"
        COMMENT "Copying the program to the bin folder"
    )
    # ffmpeg is built separately (tools/build-ffmpeg.sh) and the program also works without it, so it is optional here.
    if(EXISTS "${CMAKE_SOURCE_DIR}/.tools/ffmpeg/ffmpeg.exe")
        add_custom_command(TARGET MaxVideoRepair POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/.tools/ffmpeg/ffmpeg.exe" "${MR_BIN_DIR}/"
        )
    endif()
endif()
