cmake_minimum_required(VERSION 3.21)
project(DummyAssets LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# For PluginManifest.hpp. The release workflow sets it to the tag.
set(PLUGIN_VERSION "0.0.0-dev" CACHE STRING "Version of the plugin")

add_subdirectory(core)

set(CMAKE_AUTOMOC ON)

# More modules, such as Network, go here and in target_link_libraries
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

add_library(DummyAssets MODULE
    include/AssetGeneration.hpp
    include/DummyAssets.hpp
    include/DummyAssetsWidget.hpp
    include/icons.hpp
    include/PackageCategories.hpp
    include/PackageFiles.hpp
    include/PluginManifest.hpp
    include/Qualities.hpp
    include/RLMMInterface.hpp
    src/AssetGeneration.cpp
    src/DummyAssets.cpp
    src/DummyAssetsWidget.cpp
    src/icons.cpp
    src/PackageCategories.cpp
    src/PackageFiles.cpp
    src/Qualities.cpp
)
target_include_directories(DummyAssets PRIVATE include)
target_compile_definitions(DummyAssets PRIVATE PLUGIN_VERSION="${PLUGIN_VERSION}")
target_link_libraries(DummyAssets PRIVATE DummyAssetsCore Qt6::Core Qt6::Gui Qt6::Widgets)

install(TARGETS DummyAssets DESTINATION .)
install(FILES LICENSES.txt DESTINATION .)
