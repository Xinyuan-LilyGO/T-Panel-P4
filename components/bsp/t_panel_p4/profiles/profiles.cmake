# Shared by the top-level project and ESP-IDF's component discovery process.
if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    cmake_minimum_required(VERSION 3.16)
endif()
set(T_PANEL_P4_SUPPORTED_HARDWARE standard rect round)
if(NOT T_PANEL_P4_HARDWARE_VERSION IN_LIST T_PANEL_P4_SUPPORTED_HARDWARE)
    message(FATAL_ERROR
        "Unsupported T_PANEL_P4_HARDWARE_VERSION='${T_PANEL_P4_HARDWARE_VERSION}'. "
        "Choose one of: ${T_PANEL_P4_SUPPORTED_HARDWARE}")
endif()

set(T_PANEL_P4_BSP_PROFILE_DIR "${CMAKE_CURRENT_LIST_DIR}/${T_PANEL_P4_HARDWARE_VERSION}")
include("${T_PANEL_P4_BSP_PROFILE_DIR}/hardware.cmake")

# build.ps1 needs the example name before it can select a build directory.
if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "${T_PANEL_P4_DEFAULT_EXAMPLE}")
endif()
