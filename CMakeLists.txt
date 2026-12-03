# Reference consumer of mddlog (mddlog#122). Simulation only: not a medical device.
cmake_minimum_required(VERSION 4.0.0)

# Settings a consumer of mddlog from source owns, before project() (mddlog#152).
if(CMAKE_VERSION VERSION_GREATER_EQUAL "4.4")
    message(FATAL_ERROR "CMake ${CMAKE_VERSION}'s import std gate has not been qualified here.")
endif()
if(CMAKE_VERSION VERSION_GREATER_EQUAL "4.3")
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "451f2fe2-a8a2-47c3-bc32-94786d8fc91b")
else()
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "d0edc3af-4c50-42ea-a356-e2862fe7a444")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

project(mddlog_reference_app LANGUAGES CXX)
set(CMAKE_CXX_MODULE_STD ON)
set(CMAKE_CXX_SCAN_FOR_MODULES ON)

# mddlog, frozen at an exact commit: from source (default) or from an installed package.
set(PUMP_MDDLOG_MODE "source" CACHE STRING "source or installed")
set(PUMP_MDDLOG_REVISION "e7425329c2433aaa1bfbd28a368fe0018fbf49ca")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(PUMP_DEVICE ON)
else()
    set(PUMP_DEVICE OFF)  # mddlog's file, witness and CLI adapters are Linux only.
endif()
if(PUMP_MDDLOG_MODE STREQUAL "installed")
    set(components core full)
    if(PUMP_DEVICE)
        list(APPEND components file_storage audit_tool)
    endif()
    find_package(mddlog 0.3 CONFIG REQUIRED COMPONENTS ${components})
else()
    include(FetchContent)
    set(MDDLOG_BUILD_TESTS OFF CACHE BOOL "")
    # The witness service is an example executable of mddlog.
    set(MDDLOG_BUILD_EXAMPLES ${PUMP_DEVICE} CACHE BOOL "")
    set(MDDLOG_BUILD_FILE_STORAGE ${PUMP_DEVICE} CACHE BOOL "")
    set(MDDLOG_BUILD_AUDIT_TOOLS ${PUMP_DEVICE} CACHE BOOL "")
    FetchContent_Declare(mddlog
        GIT_REPOSITORY https://github.com/Compliatory/mddlog.git
        GIT_TAG ${PUMP_MDDLOG_REVISION})
    FetchContent_MakeAvailable(mddlog)
endif()

add_library(pump)
target_sources(pump PUBLIC FILE_SET CXX_MODULES FILES src/Clock.cppm src/Trail.cppm src/Domain.cppm)
target_link_libraries(pump PUBLIC mddlog::core)

enable_testing()
add_executable(pump_tests tests/PumpTests.cpp)
target_link_libraries(pump_tests PRIVATE pump)
add_test(NAME pump.domain COMMAND pump_tests)

if(PUMP_DEVICE)
    add_executable(pumpd src/Pumpd.cpp)
    target_link_libraries(pumpd PRIVATE pump mddlog::mddlog)
endif()
