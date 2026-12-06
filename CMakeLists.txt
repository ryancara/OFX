cmake_minimum_required(VERSION 3.20)
if(CMAKE_HOST_APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 15.0 CACHE STRING "Minimum macOS deployment version")
endif()
project(OFXPlugins LANGUAGES CXX)

include(CTest)
add_subdirectory(plugins/AutoExposure)
