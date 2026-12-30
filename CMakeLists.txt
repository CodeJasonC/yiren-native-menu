cmake_minimum_required(VERSION 3.20)
project(nebula_menu LANGUAGES C CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "This project requires Windows x64")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(NEBULA_DIR ${CMAKE_CURRENT_SOURCE_DIR}/ui)
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)
set(MINHOOK_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/minhook)

add_library(nebula_menu SHARED
    dll_main.cpp
    menu_main.cpp
    ${NEBULA_DIR}/theme.cpp
    ${NEBULA_DIR}/widgets.cpp
    ${NEBULA_DIR}/menu/shell.cpp
    ${NEBULA_DIR}/menu/stats.cpp
    page_esp.cpp
    page_helper.cpp
    page_set.cpp
    settings.cpp
    esp_overlay.cpp
    d3d12_overlay.cpp
    imgui_shared.cpp
    ${MINHOOK_DIR}/src/hook.c
    ${MINHOOK_DIR}/src/buffer.c
    ${MINHOOK_DIR}/src/trampoline.c
    ${MINHOOK_DIR}/src/hde/hde32.c
    ${MINHOOK_DIR}/src/hde/hde64.c
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx9.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx12.cpp
)

set_target_properties(nebula_menu PROPERTIES
    PREFIX ""
    OUTPUT_NAME "function"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)


target_include_directories(nebula_menu PRIVATE
    ${NEBULA_DIR}
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${MINHOOK_DIR}/include
    ${MINHOOK_DIR}/src
)

target_compile_definitions(nebula_menu PRIVATE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00 WINVER=0x0A00 PSAPI_VERSION=2
    IMGUI_DEFINE_MATH_OPERATORS
)

set(SHADER_COMPILER_LIBRARY d3dcompiler)
if(NOT MSVC)
    set(SHADER_COMPILER_LIBRARY d3dcompiler_47)
endif()

target_link_libraries(nebula_menu PRIVATE
    d3d9 d3d12 dxgi dwmapi shell32 psapi windowscodecs ole32 uuid advapi32
    user32 gdi32
    ${SHADER_COMPILER_LIBRARY}
)

if(MSVC)
    target_compile_options(nebula_menu PRIVATE /utf-8)
else()
    target_compile_options(nebula_menu PRIVATE
        -Wno-error=date-time
        -Wno-macro-redefined
    )
endif()
