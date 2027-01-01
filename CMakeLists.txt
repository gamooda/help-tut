cmake_minimum_required(VERSION 3.24)
project(SynergyOverlay LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "SynergyOverlay 0.3.2 requires Win32/x86. Configure with cmake -A Win32.")
endif()

add_library(SynergyShared STATIC
    src/config.cpp
    src/process.cpp
)

target_compile_definitions(SynergyShared PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(SynergyShared PRIVATE /W4 /permissive- /utf-8 /EHsc)
set_property(TARGET SynergyShared PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(SynergyOverlay WIN32
    src/main.cpp
    src/overlay.cpp
    src/injector.cpp
    src/app.rc
)

target_compile_definitions(SynergyOverlay PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(SynergyOverlay PRIVATE /W4 /permissive- /utf-8 /EHsc)
target_link_libraries(SynergyOverlay PRIVATE SynergyShared user32 gdi32 comctl32 winmm gdiplus dwmapi)
target_link_options(SynergyOverlay PRIVATE /MANIFEST:NO)
set_property(TARGET SynergyOverlay PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(SynergyInternal SHARED
    src/internal.cpp
    src/internal_exports.def
)

target_compile_definitions(SynergyInternal PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(SynergyInternal PRIVATE /W4 /permissive- /utf-8 /EHsc)
target_link_libraries(SynergyInternal PRIVATE SynergyShared d3d9 user32)
set_property(TARGET SynergyInternal PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set_target_properties(SynergyOverlay SynergyInternal PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>"
)
set_target_properties(SynergyInternal PROPERTIES PREFIX "" OUTPUT_NAME "SynergyInternal")
