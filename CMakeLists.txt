cmake_minimum_required(VERSION 3.24)
project(SynergyOverlay LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(SynergyShared STATIC
    src/config.cpp
    src/process.cpp
)

target_compile_definitions(SynergyShared PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(SynergyShared PRIVATE /W4 /permissive- /utf-8 /EHsc)
set_property(TARGET SynergyShared PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_executable(SynergyOverlay WIN32
        src/main.cpp
        src/overlay.cpp
        src/app.rc
    )

    target_compile_definitions(SynergyOverlay PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(SynergyOverlay PRIVATE /W4 /permissive- /utf-8 /EHsc)
    target_link_libraries(SynergyOverlay PRIVATE SynergyShared user32 gdi32 comctl32 winmm gdiplus dwmapi)
    target_link_options(SynergyOverlay PRIVATE /MANIFEST:NO)

    set_target_properties(SynergyOverlay PROPERTIES
        OUTPUT_NAME SynergyOverlay
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>"
    )
elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
    add_library(SynergyInternal SHARED
        src/internal.cpp
    )

    target_compile_definitions(SynergyInternal PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(SynergyInternal PRIVATE /W4 /permissive- /utf-8 /EHsc)
    target_link_libraries(SynergyInternal PRIVATE SynergyShared d3d9 user32)
    set_property(TARGET SynergyInternal PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

    add_executable(SynergyInjector
        src/injector.cpp
    )

    target_compile_definitions(SynergyInjector PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(SynergyInjector PRIVATE /W4 /permissive- /utf-8 /EHsc)
    target_link_libraries(SynergyInjector PRIVATE user32)
    set_property(TARGET SynergyInjector PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

    set_target_properties(SynergyInternal SynergyInjector PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>"
    )
else()
    message(FATAL_ERROR "SynergyOverlay supports x64 external and Win32 internal builds.")
endif()
