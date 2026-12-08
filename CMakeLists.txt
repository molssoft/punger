cmake_minimum_required(VERSION 3.20)
project(punger LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(punger
    src/main.cpp
    src/console.cpp
    src/menu_view.cpp
    src/table_view.cpp
    src/drives.cpp
    src/drive_picker.cpp
    src/file_browser.cpp
    src/file_info.cpp
    src/ini_file.cpp
    src/settings.cpp
)
