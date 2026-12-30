cmake_minimum_required(VERSION 3.21)
project(DummyAssetsTests LANGUAGES CXX)

# Runs the generator without the toolkit. Needs neither Qt nor the plugin:
#
#   cmake -S tests -B build/tests
#   cmake --build build/tests --config Release
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_subdirectory(../core core)
add_executable(generate generate.cpp)
target_link_libraries(generate PRIVATE DummyAssetsCore)
