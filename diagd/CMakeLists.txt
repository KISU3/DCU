cmake_minimum_required(VERSION 3.16)
project(diagd LANGUAGES C)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "diagd currently supports Linux only")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

option(DIAGD_ENABLE_REAL_REBOOT "Compile the explicit Linux reboot syscall path" ON)
option(DIAGD_HELPER_ENABLE_REAL_REBOOT "Compile the helper's explicit reboot syscall path" OFF)
set(DIAGD_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../launchd/build" CACHE PATH
    "Directory for diagd and helper runtime binaries")
set(DIAGD_HELPER_PATH "/usr/libexec/dcu-diagd-reboot-helper" CACHE FILEPATH
    "Absolute path to the privileged reboot helper")
set(DIAGD_SECRET_FILE "/etc/dcu/diagd.key" CACHE FILEPATH
    "Root-owned HMAC secret path")
set(DIAGD_REPLAY_DIR "/var/lib/dcu-diagd" CACHE PATH
    "Root-owned replay protection state directory")
set(DIAGD_RESET_REASON_DIR "/var/lib/dcu-resetreason" CACHE PATH
    "Root-owned reset-reason state directory")

find_package(OpenSSL REQUIRED COMPONENTS Crypto)

add_executable(diagd src/main.c)
target_compile_definitions(diagd PRIVATE HELPER_PATH="${DIAGD_HELPER_PATH}")
if(DIAGD_ENABLE_REAL_REBOOT)
    target_compile_definitions(diagd PRIVATE DIAGD_ENABLE_REAL_REBOOT=1)
endif()
target_compile_options(diagd PRIVATE -Wall -Wextra -Wpedantic)
set_target_properties(diagd PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${DIAGD_OUTPUT_DIRECTORY}"
)

add_executable(dcu-diagd-reboot-helper src/reboot_helper.c)
target_link_libraries(dcu-diagd-reboot-helper PRIVATE OpenSSL::Crypto)
target_compile_definitions(dcu-diagd-reboot-helper PRIVATE
    SECRET_FILE="${DIAGD_SECRET_FILE}"
    REPLAY_DIR="${DIAGD_REPLAY_DIR}"
    DCU_RESET_REASON_DIR="${DIAGD_RESET_REASON_DIR}"
)
if(DIAGD_HELPER_ENABLE_REAL_REBOOT)
    target_compile_definitions(dcu-diagd-reboot-helper PRIVATE DCU_ENABLE_REAL_REBOOT=1)
endif()
target_compile_options(dcu-diagd-reboot-helper PRIVATE -Wall -Wextra -Wpedantic)
set_target_properties(dcu-diagd-reboot-helper PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${DIAGD_OUTPUT_DIRECTORY}"
)

include(CTest)
if(BUILD_TESTING)
    add_executable(dcu-diagd-reboot-helper-test src/reboot_helper.c)
    target_link_libraries(dcu-diagd-reboot-helper-test PRIVATE OpenSSL::Crypto)
    target_compile_definitions(dcu-diagd-reboot-helper-test PRIVATE
        DCU_RESET_REASON_DIR="${CMAKE_CURRENT_BINARY_DIR}/resetreason-helper-test"
    )
    target_compile_options(dcu-diagd-reboot-helper-test PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME diagd_resetreason_helper
        COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_resetreason_helper.sh"
                "$<TARGET_FILE:dcu-diagd-reboot-helper-test>"
                "${CMAKE_CURRENT_BINARY_DIR}/resetreason-helper-test"
    )
    set_tests_properties(diagd_resetreason_helper PROPERTIES SKIP_RETURN_CODE 77)

    add_executable(diagd-resetreason-startup-test src/main.c)
    target_compile_definitions(diagd-resetreason-startup-test PRIVATE
        HELPER_PATH="$<TARGET_FILE:dcu-diagd-reboot-helper-test>"
    )
    target_compile_options(diagd-resetreason-startup-test PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME diagd_resetreason_startup
        COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_resetreason_startup.sh"
                "$<TARGET_FILE:diagd-resetreason-startup-test>"
                "${CMAKE_CURRENT_BINARY_DIR}/resetreason-helper-test"
    )
    set_tests_properties(diagd_resetreason_startup PROPERTIES
        SKIP_RETURN_CODE 77
        DEPENDS diagd_resetreason_helper
        RESOURCE_LOCK resetreason-helper-test
    )
endif()
