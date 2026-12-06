if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.20)
    if(CMAKE_HOST_APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
        set(CMAKE_OSX_DEPLOYMENT_TARGET 15.0 CACHE STRING "Minimum macOS deployment version")
    endif()
    project(AutoExposure LANGUAGES CXX)
    include(CTest)
endif()

include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(openfx
    URL https://codeload.github.com/AcademySoftwareFoundation/openfx/tar.gz/ab779510b2655b4d11a7e01e5c521f9aa8c88976
    URL_HASH SHA256=66b6edc85e266f63074a18f7adae25438ee28c29aae3296fe81e727579c0d03c
    SOURCE_SUBDIR include)
FetchContent_MakeAvailable(openfx)

add_library(auto_exposure_core STATIC src/Processing.cpp)
target_compile_features(auto_exposure_core PUBLIC cxx_std_17)
target_include_directories(auto_exposure_core PUBLIC src)
set_target_properties(auto_exposure_core PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden)

add_library(AutoExposure MODULE src/Plugin.cpp)
target_link_libraries(AutoExposure PRIVATE auto_exposure_core)
target_include_directories(AutoExposure SYSTEM PRIVATE "${openfx_SOURCE_DIR}/include")

if(APPLE)
    set(ofx_platform MacOS)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    set(ofx_platform Linux-x86-64)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    set(ofx_platform Linux-aarch64)
else()
    message(FATAL_ERROR "Unsupported OFX bundle platform")
endif()

set(bundle "$<1:${CMAKE_BINARY_DIR}/AutoExposure.ofx.bundle>")
set_target_properties(AutoExposure PROPERTIES
    PREFIX "" SUFFIX ".ofx"
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
    LIBRARY_OUTPUT_DIRECTORY "${bundle}/Contents/${ofx_platform}")
if(APPLE)
    configure_file(Info.plist "${CMAKE_BINARY_DIR}/AutoExposure.ofx.bundle/Contents/Info.plist" COPYONLY)
endif()
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/AutoExposure.ofx.bundle/Contents/Resources/OpenFX-LICENSE.md"
    INPUT "${openfx_SOURCE_DIR}/LICENSE.md")

if(BUILD_TESTING)
    find_package(Threads REQUIRED)
    add_executable(auto_exposure_numerical tests/Numerical.cpp)
    target_link_libraries(auto_exposure_numerical PRIVATE auto_exposure_core)
    add_test(NAME auto_exposure_numerical COMMAND auto_exposure_numerical)
    add_executable(auto_exposure_host tests/Host.cpp)
    target_include_directories(auto_exposure_host SYSTEM PRIVATE "${openfx_SOURCE_DIR}/include")
    target_compile_features(auto_exposure_host PRIVATE cxx_std_17)
    target_link_libraries(auto_exposure_host PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
    add_dependencies(auto_exposure_host AutoExposure)
    add_test(NAME auto_exposure_host COMMAND auto_exposure_host "$<TARGET_FILE:AutoExposure>")
endif()

option(AUTO_EXPOSURE_BENCHMARK "Build the opt-in CPU benchmark" OFF)
if(AUTO_EXPOSURE_BENCHMARK)
    add_executable(auto_exposure_benchmark tests/Benchmark.cpp)
    target_link_libraries(auto_exposure_benchmark PRIVATE auto_exposure_core)
endif()
