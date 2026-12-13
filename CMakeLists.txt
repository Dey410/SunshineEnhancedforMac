cmake_minimum_required(VERSION 3.20)

project(SunshineEnhanced VERSION 0.0.0
        DESCRIPTION "Self-hosted game stream host for macOS"
        HOMEPAGE_URL "https://github.com/Dey410/SunshineEnhancedforMac")

if(NOT APPLE)
    message(FATAL_ERROR "Sunshine Enhanced for Mac only supports building on macOS.")
endif()
if(NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64"
        OR (CMAKE_OSX_ARCHITECTURES AND NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64"))
    message(FATAL_ERROR "Sunshine Enhanced for Mac only supports Apple silicon (arm64).")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(PROJECT_LICENSE "GPL-3.0-only")

set(PROJECT_FQDN "io.github.Dey410.sunshine-enhanced")

set(PROJECT_BRIEF_DESCRIPTION "macOS GameStream host for Moonlight")  # must be <= 35 characters

set(PROJECT_LONG_DESCRIPTION "Offering low latency game and desktop streaming for macOS with hardware \
encoding via VideoToolbox, virtual display management, virtual audio routing, and native SwiftUI \
management for Moonlight and VoidLink clients.")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    message(STATUS "Setting build type to 'Release' as none was specified.")
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Choose the type of build." FORCE)
endif()

# set the module path, used for includes
set(CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

# export compile_commands.json
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# set version info for this build
include(${CMAKE_MODULE_PATH}/prep/build_version.cmake)

# cmake build flags
include(${CMAKE_MODULE_PATH}/prep/options.cmake)

# initial prep
include(${CMAKE_MODULE_PATH}/prep/init.cmake)

# project constants
include(${CMAKE_MODULE_PATH}/prep/constants.cmake)

# load macros
include(${CMAKE_MODULE_PATH}/macros/common.cmake)

# load dependencies
include(${CMAKE_MODULE_PATH}/dependencies/common.cmake)

# setup compile definitions
include(${CMAKE_MODULE_PATH}/compile_definitions/common.cmake)

# target definitions
include(${CMAKE_MODULE_PATH}/targets/common.cmake)

# packaging
include(${CMAKE_MODULE_PATH}/packaging/common.cmake)

# Unit tests are part of every project build.
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
