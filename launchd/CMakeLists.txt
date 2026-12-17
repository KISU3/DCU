cmake_minimum_required(VERSION 3.16)
project(launchd LANGUAGES C)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
 message(FATAL_ERROR "launchd currently supports Linux only")
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

set(LAUNCHD_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" CACHE PATH
    "Directory for the launchd runtime binary")
add_executable(launchd src/main.c src/child.c src/proc_scan.c src/supervisor.c)
target_compile_options(launchd PRIVATE -Wall -Wextra -Wpedantic)
set_target_properties(launchd PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${LAUNCHD_OUTPUT_DIRECTORY}"
)
include(CTest)
if(BUILD_TESTING)
 add_executable(launchd-test-child tests/fake_diagd.c)
 target_compile_options(launchd-test-child PRIVATE -Wall -Wextra -Wpedantic)
 add_test(NAME launchd_supervisor_lifecycle COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_supervisor.sh" "$<TARGET_FILE:launchd>" "$<TARGET_FILE:launchd-test-child>")
 set_tests_properties(launchd_supervisor_lifecycle PROPERTIES TIMEOUT 15)
endif()
