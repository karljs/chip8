cmake_minimum_required(VERSION 3.20)
project(chip8 CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(chip8 src/main.cpp)

target_compile_options(chip8 PRIVATE -Wall -Wextra -Wpedantic)
