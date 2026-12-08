cmake_minimum_required(VERSION 3.20)
project(punger LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(punger
    src/main.cpp
    src/console.cpp
    src/menu_screen.cpp
)
