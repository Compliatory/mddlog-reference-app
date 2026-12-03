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

add_library(pump)
target_sources(pump PUBLIC FILE_SET CXX_MODULES FILES src/Domain.cppm)

enable_testing()
add_executable(pump_tests tests/PumpTests.cpp)
target_link_libraries(pump_tests PRIVATE pump)
add_test(NAME pump.domain COMMAND pump_tests)
