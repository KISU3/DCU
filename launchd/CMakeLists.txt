cmake_minimum_required(VERSION 3.16)

project(launchd LANGUAGES C)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "launchd currently supports Linux only")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

add_executable(launchd
    src/main.c
)

target_compile_options(launchd PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)
