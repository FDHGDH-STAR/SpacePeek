cmake_minimum_required(VERSION 3.20)
project(SpacePeek LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(SpacePeek WIN32
    src/main.cpp
    src/config.cpp
    src/shell_picker.cpp
    src/input_hook.cpp
    src/image_loader.cpp
    src/preview_window.cpp
    src/control_window.cpp
    res/app.rc
)

target_compile_definitions(SpacePeek PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00
    WINVER=0x0A00
)

target_link_libraries(SpacePeek PRIVATE
    d2d1
    dwrite
    windowscodecs
    dwmapi
    ole32
    oleaut32
    oleacc
    shell32
    shlwapi
    uuid
    comctl32
    gdi32
    user32
    advapi32
)

if (MINGW)
    target_compile_options(SpacePeek PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
    target_link_options(SpacePeek PRIVATE -municode -mwindows -static -static-libgcc -static-libstdc++ -s)
elseif (MSVC)
    target_compile_options(SpacePeek PRIVATE /O2 /W4 /utf-8)
    target_link_options(SpacePeek PRIVATE /SUBSYSTEM:WINDOWS)
endif()
