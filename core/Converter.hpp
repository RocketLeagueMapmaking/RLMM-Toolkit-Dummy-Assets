// Turns a package of the game into a small one for UDK: which objects stay, and what is left of them.
#pragma once

#include <climits>
#include <filesystem>
#include <map>
#include <set>

#include "Properties.hpp"

namespace dummyassets {

// Special limits
constexpr int NO_FACES = 0, NO_PIXELS = 0;    // only the name and the settings
constexpr int BOXES = -1;    // a box in place of each mesh
constexpr int UNLIMITED = INT_MAX;

struct Options {
    int maxVertices = BOXES;    // of each mesh
    int maxTexture = 128;    // Longest side, in pixels. 1 is the average color
    std::vector<std::filesystem::path> textureCaches;    // The folders with the game's .tfc files, for textures larger than in the packages
    std::set<std::string> drop;    // More classes to leave out, in lower case
};

struct Report {
    struct Count {
        std::size_t objects = 0, bytesBefore = 0, bytesAfter = 0;
    };
    std::map<std::string, Count> kept;    // by class
    std::map<std::string, std::map<std::string, std::size_t>> dropped;    // by reason, then class
    std::map<std::string, std::size_t> notes;    // and how often
    std::vector<std::string> problems;    // what could not be read, by object
};

// Whether an object is left out in any case, as far as the names of its class and of those that contain it can tell
bool isAlwaysRemoved(const Package& package, const Object& object);

// An empty result means that there is nothing in the package to keep
Bytes convert(const Package& package, Schema& schema, const Options& options, Report& report);

}
