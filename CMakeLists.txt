cmake_minimum_required(VERSION 3.20)
project(FolderLauncher CXX)
enable_language(RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(FolderLauncher WIN32 src/main.cpp app.rc)

target_compile_definitions(FolderLauncher PRIVATE
    UNICODE _UNICODE NOMINMAX)

target_include_directories(FolderLauncher PRIVATE third_party)

target_link_libraries(FolderLauncher PRIVATE
    gdiplus windowscodecs d2d1 dwrite shell32 shlwapi ole32 comctl32 dwmapi user32 gdi32 advapi32 uuid bcrypt winhttp wtsapi32)

target_link_options(FolderLauncher PRIVATE
    -municode -static -static-libgcc -static-libstdc++)
