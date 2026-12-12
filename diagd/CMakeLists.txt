cmake_minimum_required(VERSION 3.16)

project(diagd LANGUAGES C)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "diagd currently supports Linux only")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

add_executable(diagd
    src/main.c
)

target_compile_options(diagd PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

set_target_properties(diagd PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../launchd/build"
)
