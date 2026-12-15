# Select the hardware profile of the shared BSP and the example to build.
#
# This file is included by the project CMakeLists.txt before ESP-IDF's
# project.cmake. Keep all paths absolute: ESP-IDF evaluates generated
# component CMake files from a separate CMake process.

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    cmake_minimum_required(VERSION 3.16)
endif()
get_filename_component(T_PANEL_P4_PROJECT_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

set(T_PANEL_P4_BSP_DIR "${T_PANEL_P4_PROJECT_DIR}/components/bsp/t_panel_p4")

# Consume the legacy argument once. Only the canonical selection is cached.
if(DEFINED T_PANEL_P4_HARDWARE_VERSION)
    string(TOLOWER "${T_PANEL_P4_HARDWARE_VERSION}" T_PANEL_P4_HARDWARE_VERSION)
endif()
if(DEFINED T_PANEL_P4_BOARD)
    string(TOLOWER "${T_PANEL_P4_BOARD}" _legacy_board)
    unset(T_PANEL_P4_BOARD CACHE)
    if(DEFINED T_PANEL_P4_HARDWARE_VERSION AND
       NOT _legacy_board STREQUAL T_PANEL_P4_HARDWARE_VERSION)
        message(FATAL_ERROR
            "T_PANEL_P4_BOARD='${_legacy_board}' conflicts with "
            "T_PANEL_P4_HARDWARE_VERSION='${T_PANEL_P4_HARDWARE_VERSION}'.")
    endif()
    set(T_PANEL_P4_HARDWARE_VERSION "${_legacy_board}")
elseif(NOT DEFINED T_PANEL_P4_HARDWARE_VERSION)
    set(T_PANEL_P4_HARDWARE_VERSION "standard")
endif()
set(T_PANEL_P4_BOARD "${T_PANEL_P4_HARDWARE_VERSION}")

include("${T_PANEL_P4_BSP_DIR}/profiles/profiles.cmake")
set(T_PANEL_P4_HARDWARE_VERSION "${T_PANEL_P4_HARDWARE_VERSION}" CACHE STRING
    "T-Panel-P4 hardware version" FORCE)
set_property(CACHE T_PANEL_P4_HARDWARE_VERSION PROPERTY STRINGS
    ${T_PANEL_P4_SUPPORTED_HARDWARE})

# Read other profiles' numeric IDs without changing the active board.
function(t_panel_p4_compile_definitions)
    set(_definitions "T_PANEL_P4_HARDWARE_VERSION=${T_PANEL_P4_HARDWARE_VERSION_VALUE}")
    foreach(_board IN LISTS T_PANEL_P4_SUPPORTED_HARDWARE)
        include("${T_PANEL_P4_BSP_DIR}/profiles/${_board}/hardware.cmake")
        string(TOUPPER "${_board}" _symbol)
        list(APPEND _definitions
            "T_PANEL_P4_HARDWARE_VERSION_${_symbol}=${T_PANEL_P4_HARDWARE_VERSION_VALUE}")
    endforeach()
    set(T_PANEL_P4_HARDWARE_COMPILE_DEFINITIONS "${_definitions}" PARENT_SCOPE)
endfunction()
t_panel_p4_compile_definitions()

set(T_PANEL_P4_BSP_DEFAULTS "${T_PANEL_P4_BSP_PROFILE_DIR}/sdkconfig.defaults")
set(T_PANEL_P4_BSP_LVGL_DEFAULTS "${T_PANEL_P4_BSP_PROFILE_DIR}/sdkconfig.lvgl.defaults")

include("${CMAKE_CURRENT_LIST_DIR}/t_panel_p4_examples.cmake")
if(NOT DEFINED T_PANEL_P4_EXAMPLE)
    set(T_PANEL_P4_EXAMPLE "${T_PANEL_P4_DEFAULT_EXAMPLE}")
endif()
string(TOLOWER "${T_PANEL_P4_EXAMPLE}" T_PANEL_P4_EXAMPLE)
string(REPLACE "\\" "/" T_PANEL_P4_EXAMPLE
    "${T_PANEL_P4_EXAMPLE}")
if(NOT T_PANEL_P4_EXAMPLE MATCHES "${T_PANEL_P4_EXAMPLE_PATTERN}")
    message(FATAL_ERROR
        "Invalid T_PANEL_P4_EXAMPLE='${T_PANEL_P4_EXAMPLE}'")
endif()

set(T_PANEL_P4_EXAMPLE "${T_PANEL_P4_EXAMPLE}" CACHE STRING
    "Example directory under main/examples to build" FORCE)
set_property(CACHE T_PANEL_P4_EXAMPLE PROPERTY STRINGS ${T_PANEL_P4_EXAMPLES})
if(NOT T_PANEL_P4_EXAMPLE IN_LIST T_PANEL_P4_EXAMPLES)
    list(JOIN T_PANEL_P4_EXAMPLES ", " _available)
    message(FATAL_ERROR
        "Unknown example '${T_PANEL_P4_EXAMPLE}'. Available examples: ${_available}")
endif()

set(T_PANEL_P4_EXAMPLE_DIR
    "${T_PANEL_P4_PROJECT_DIR}/main/examples/${T_PANEL_P4_EXAMPLE}")
set(T_PANEL_P4_EXAMPLE_CMAKE
    "${T_PANEL_P4_EXAMPLE_DIR}/CMakeLists.txt")
set(T_PANEL_P4_EXAMPLE_MANIFEST
    "${T_PANEL_P4_EXAMPLE_DIR}/idf_component.yml")
set(T_PANEL_P4_EXAMPLE_DEFAULTS
    "${T_PANEL_P4_EXAMPLE_DIR}/sdkconfig.defaults")

# Examples without a hardware contract are available on all boards.
set(EXAMPLE_SUPPORTED_HARDWARE "")
set(EXAMPLE_REQUIRED_FEATURES "")
include("${T_PANEL_P4_EXAMPLE_DIR}/example.cmake" OPTIONAL)
if(EXAMPLE_SUPPORTED_HARDWARE AND
   NOT T_PANEL_P4_HARDWARE_VERSION IN_LIST EXAMPLE_SUPPORTED_HARDWARE)
    list(JOIN EXAMPLE_SUPPORTED_HARDWARE "' or '" _compatible_boards)
    message(FATAL_ERROR
        "Example '${T_PANEL_P4_EXAMPLE}' requires '${_compatible_boards}' hardware.")
endif()
foreach(_feature IN LISTS EXAMPLE_REQUIRED_FEATURES)
    if(NOT _feature IN_LIST T_PANEL_P4_FEATURES)
        message(FATAL_ERROR
            "Example '${T_PANEL_P4_EXAMPLE}' requires '${_feature}', which is "
            "unavailable on '${T_PANEL_P4_HARDWARE_VERSION}' hardware.")
    endif()
endforeach()

message(STATUS "T-Panel-P4 hardware version: ${T_PANEL_P4_HARDWARE_VERSION}")
message(STATUS "T-Panel-P4 BSP: ${T_PANEL_P4_BSP_DIR}")
message(STATUS "T-Panel-P4 example: ${T_PANEL_P4_EXAMPLE_DIR}")
