cmake_minimum_required(VERSION 3.21)

project(traybar LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "traybar: build on Windows with MSVC (x64).")
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "traybar: only x64 builds are supported (use -A x64 with the Visual Studio generator).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static MSVC runtime: the .exe then depends only on Windows system DLLs.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(traybar WIN32 traybar.cpp)

target_compile_definitions(traybar PRIVATE
    UNICODE
    _UNICODE
    _WIN32_WINNT=0x0A00
    WINVER=0x0A00
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_compile_options(traybar PRIVATE
    /W4
    /permissive-
    /utf-8
    /EHsc
)

target_link_libraries(traybar PRIVATE
    user32
    gdi32
    shell32
    kernel32
    iphlpapi
)
