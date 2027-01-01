#pragma once

#include "Converter.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dummyassets {

// The game's packages that declare the classes of assets. They are needed to read all other packages, because
// the type of a variable is only known from its class.
const std::vector<std::string>& corePackages();

// The files of those in a folder, in the same order. A path is empty if the package is not there. Their names
// can end in _decrypted, and such files are preferred.
std::vector<std::filesystem::path> findCorePackages(const std::filesystem::path& folder);
std::filesystem::path findPackage(const std::filesystem::path& folder, const std::string& title);

// Whether a package only has scripts, so that there are no assets to generate from it
bool isScriptPackage(const std::string& title);

// Whether a package has to be split: Startup and TAGame. They contain packages that have no file of their own, such as
// PhysicalMaterials, which maps refer to
bool isCombinedPackage(const std::string& title);

struct GeneratedPackage {
    std::string title;    // The name of the file, without extension
    Bytes data;           // Empty if the package has no assets
    Report report;
    std::uintmax_t sizeBefore = 0;

    std::size_t objectCount() const;
};

// Only for one thread at a time, because the declarations are read when they are needed.
class Generator {
public:
    // Compiled scripts of a UDK work as well as the game's packages. Without Startup, references to what is only in there
    // are lost. `useOf` gets the title of each package that split() can generate, in lower case. Without it, all are generated.
    // Throws a PackageError if one cannot be read.
    explicit Generator(const std::vector<std::filesystem::path>& scripts, const std::filesystem::path& startup = {},
        const std::function<PartUse(const std::string& title)>& useOf = {});

    // Declarations that could not be read
    const std::vector<std::string>& failures() const { return mFailures; }

    // Does not write anything to the disk. Throws a PackageError if the package cannot be read.
    GeneratedPackage generate(const std::filesystem::path& package, const Options& options);

    // For a combined package: one package for each one that it contains. Some are divided between Startup and script
    // packages, so all of them are searched. `done` returns whether to go on.
    void split(const std::string& title, const Options& options, const std::function<bool(const GeneratedPackage&)>& done);

private:
    std::vector<const Package*> combined() const;    // in the order in which split() searches them

    Schema mSchema;
    std::optional<Package> mStartup;
    PartUses mUses;
    KeySet mSplitOff;    // what is in the packages after a split, other than omitted ones
    std::vector<std::string> mFailures;
};

// Replaces an older one, but never a package of the game. With a subfolder, an older one directly in the folder is removed as
// well, because UDK finds packages by their names. Throws a PackageError if it cannot be saved.
void save(const GeneratedPackage& package, const std::filesystem::path& folder, const std::filesystem::path& subfolder = {});

// What was removed and why, and what could not be read. For report.txt
std::string describe(const GeneratedPackage& package);

}
