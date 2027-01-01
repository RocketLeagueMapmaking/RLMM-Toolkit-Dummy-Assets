// Turns a package of the game into a small one for UDK: which objects stay, and what is left of them.
#pragma once

#include <climits>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <unordered_set>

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

// Identifies an object in all packages. Objects of different classes can have the same path
std::string keyOf(const Package& package, const Object& object);
using KeySet = std::unordered_set<std::string>;

// The game's packages have groups that stand for other packages. Whether an object is in one, and not always removed
bool isGrouped(const Package& package, const Object& object);

// The same, but not for packages that UDK has as well
bool isSplitOff(const Package& package, const Object& object);
std::string groupTitle(const Package& package, const Object& object);    // in lower case, or empty if it is in none

// What to do with a package that only exists after a split
enum class PartUse {
    Generate,
    Refer,    // It already exists, so only references to it stay
    Omit,
};
using PartUses = std::map<std::string, PartUse>;    // by title in lower case. All others are generated

// An empty result means that there is nothing in the package to keep. `elsewhere` are the objects of packages that only exist
// after a split, so that references to them stay
Bytes convert(const Package& package, Schema& schema, const Options& options, const KeySet& elsewhere, const PartUses& uses,
    Report& report);

// Turns each group of one of the packages into a package of its own, together with what the others have in the same group.
// If more than one has an object, the first one counts. `done` gets the title and the content of each new package, and
// returns whether to go on
void split(const std::vector<const Package*>& packages, std::size_t which, Schema& schema, const Options& options, const PartUses& uses,
    const std::function<bool(const std::string& title, Bytes data, const Report& report)>& done);

}
