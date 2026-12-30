cmake_minimum_required(VERSION 3.21)
project(DummyAssetsCore LANGUAGES CXX)

# The simplification of meshes. See LICENSES.txt
set(MESHOPT_INSTALL OFF)
add_subdirectory(../external/meshoptimizer meshoptimizer EXCLUDE_FROM_ALL)
set_target_properties(meshoptimizer PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Reading packages and generating dummy assets, without Qt, so that other tools can use it as well
add_library(DummyAssetsCore STATIC
    Assets.cpp
    Assets.hpp
    Bytes.cpp
    Bytes.hpp
    Converter.cpp
    Converter.hpp
    Estimate.cpp
    Estimate.hpp
    Generator.cpp
    Generator.hpp
    Image.cpp
    Image.hpp
    Mesh.cpp
    Mesh.hpp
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
    SkeletalMesh.cpp
    SkeletalMesh.hpp
)
target_include_directories(DummyAssetsCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(DummyAssetsCore PRIVATE meshoptimizer)
target_compile_features(DummyAssetsCore PUBLIC cxx_std_20)
set_target_properties(DummyAssetsCore PROPERTIES POSITION_INDEPENDENT_CODE ON)
