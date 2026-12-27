cmake_minimum_required(VERSION 3.20)
project(PukeyTrainer LANGUAGES C CXX)
enable_language(ASM_MASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Embedded Lua 5.5.1 (user downloaded source: pukey-trainer/vendor/lua-5.5.1).
# Build the interpreter core + standard libraries as a static C library inside our DLL.
set(LUA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/lua-5.5.1/src")
file(GLOB LUA_SOURCES CONFIGURE_DEPENDS "${LUA_DIR}/*.c")
list(REMOVE_ITEM LUA_SOURCES "${LUA_DIR}/lua.c" "${LUA_DIR}/luac.c")
add_library(PukeyLua STATIC ${LUA_SOURCES})
target_include_directories(PukeyLua PUBLIC ${LUA_DIR})
target_compile_definitions(PukeyLua PRIVATE _CRT_SECURE_NO_WARNINGS)
target_compile_options(PukeyLua PRIVATE /W0)
set_target_properties(PukeyLua PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)

add_library(PukeyTrainer SHARED src/dllmain.cpp)
target_compile_definitions(PukeyTrainer PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(PukeyTrainer PRIVATE /W4 /permissive- /utf-8)
set_target_properties(PukeyTrainer PROPERTIES PREFIX "" OUTPUT_NAME "PukeyTrainer")

add_executable(PukeyInjector src/injector.cpp)
target_compile_definitions(PukeyInjector PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(PukeyInjector PRIVATE /W4 /permissive- /utf-8)
set_target_properties(PukeyInjector PROPERTIES OUTPUT_NAME "PukeyInjector")

add_executable(PGSTLauncher WIN32 src/launcher.cpp)
target_compile_definitions(PGSTLauncher PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_compile_options(PGSTLauncher PRIVATE /W4 /permissive- /utf-8)
target_link_libraries(PGSTLauncher PRIVATE comctl32 comdlg32 shell32 advapi32 ole32 user32 gdi32 psapi)
target_link_options(PGSTLauncher PRIVATE
    "/MANIFEST:EMBED"
    "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
set_target_properties(PGSTLauncher PROPERTIES OUTPUT_NAME "PGSTLauncher")

set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../imgui-1.93.1")
add_library(PukeyTrainerUI SHARED
    src/ui_main.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
)
target_include_directories(PukeyTrainerUI PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
)
target_compile_definitions(PukeyTrainerUI PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(PukeyTrainerUI PRIVATE /W4 /permissive- /utf-8)
target_link_libraries(PukeyTrainerUI PRIVATE d3d11 dxgi d3dcompiler dwmapi)
set_target_properties(PukeyTrainerUI PROPERTIES PREFIX "" OUTPUT_NAME "PukeyTrainerUI")

add_library(PukeyProbe SHARED src/probe.cpp)
target_compile_definitions(PukeyProbe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(PukeyProbe PRIVATE /W4 /permissive- /utf-8)
target_link_libraries(PukeyProbe PRIVATE d3d11 dxgi d3d12)
set_target_properties(PukeyProbe PROPERTIES PREFIX "" OUTPUT_NAME "PukeyProbe")

add_library(PukeyTrainerOverlay SHARED
    src/overlay_main.cpp
    src/drink_pre_thunk.asm
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
)
target_include_directories(PukeyTrainerOverlay PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${LUA_DIR}
)
target_compile_definitions(PukeyTrainerOverlay PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(PukeyTrainerOverlay PRIVATE /W4 /permissive- /utf-8)
target_link_libraries(PukeyTrainerOverlay PRIVATE d3d11 dxgi d3dcompiler dwmapi windowscodecs ole32 gdiplus mfplat mfreadwrite mfuuid mf winmm PukeyLua)
set_target_properties(PukeyTrainerOverlay PROPERTIES PREFIX "" OUTPUT_NAME "PukeyTrainerOverlay")
