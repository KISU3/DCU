cmake_minimum_required(VERSION 3.16)

project(diagd LANGUAGES C)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "diagd currently supports Linux only")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

option(DIAGD_ENABLE_REAL_REBOOT
    "Allow diagd to request the fixed dcu-reboot.service helper (default OFF)"
    OFF
)

set(DIAGD_OUTPUT_DIRECTORY
    "${CMAKE_CURRENT_SOURCE_DIR}/../launchd/build"
    CACHE PATH "Directory for the diagd executable"
)

find_package(OpenSSL REQUIRED COMPONENTS Crypto)

add_executable(diagd
    src/main.c
)

target_link_libraries(diagd PRIVATE OpenSSL::Crypto)

if(DIAGD_ENABLE_REAL_REBOOT)
    target_compile_definitions(diagd PRIVATE DIAGD_ENABLE_REAL_REBOOT=1)
endif()

target_compile_options(diagd PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

set_target_properties(diagd PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${DIAGD_OUTPUT_DIRECTORY}"
)
