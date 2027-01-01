cmake_minimum_required(VERSION 3.24)
project(SynergyOverlay LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(SynergyOverlay WIN32
    src/main.cpp
    src/config.cpp
    src/process.cpp
    src/overlay.cpp
    src/app.rc
)

target_compile_definitions(SynergyOverlay PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
set_property(TARGET SynergyOverlay PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_options(SynergyOverlay PRIVATE /W4 /permissive- /utf-8 /EHsc)
target_link_libraries(SynergyOverlay PRIVATE user32 gdi32 comctl32 winmm gdiplus dwmapi)
target_link_options(SynergyOverlay PRIVATE /MANIFEST:NO)

set_target_properties(SynergyOverlay PROPERTIES
    OUTPUT_NAME SynergyOverlay
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>"
)
