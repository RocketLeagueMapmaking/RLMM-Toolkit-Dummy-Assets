// Turns a package of the game into a small one for UDK: which objects stay, and what is left of them.
#pragma once

#include <map>
#include <set>

#include "Properties.hpp"

namespace dummyassets {

struct Options {
    int maxTexture = 128;    // Longest side, in pixels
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

// An empty result means that there is nothing in the package to keep
Bytes convert(const Package& package, Schema& schema, const Options& options, Report& report);

}
