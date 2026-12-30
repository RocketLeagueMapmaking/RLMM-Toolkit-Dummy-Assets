cmake_minimum_required(VERSION 3.21)
project(DummyAssetsCore LANGUAGES CXX)

# Reading packages and generating dummy assets, without Qt, so that other tools can use it as well
add_library(DummyAssetsCore STATIC
    BoxMesh.cpp
    BoxMesh.hpp
    Bytes.cpp
    Bytes.hpp
    Converter.cpp
    Converter.hpp
    Generator.cpp
    Generator.hpp
    Image.cpp
    Image.hpp
    Output.cpp
    Output.hpp
    Package.cpp
    Package.hpp
    PackageCheck.cpp
    PackageCheck.hpp
    Properties.cpp
    Properties.hpp
    Schema.cpp
    Schema.hpp
)
target_include_directories(DummyAssetsCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(DummyAssetsCore PUBLIC cxx_std_20)
set_target_properties(DummyAssetsCore PROPERTIES POSITION_INDEPENDENT_CODE ON)
