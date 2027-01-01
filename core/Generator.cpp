#include "Generator.hpp"

#include "PackageCheck.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <system_error>
#include <utility>

namespace dummyassets {

namespace {

// Packages of the game and of UDK that only have scripts, besides those in corePackages()
const char* const OTHER_SCRIPT_PACKAGES[] = { "GameFramework", "IpDrv", "WinDrv", "XAudio2", "OnlineSubsystemPC",
    "OnlineSubsystemSteamworks", "OnlineSubsystemGameSpy", "OnlineSubsystemLive", "OnlineSubsystemEOS", "UnrealEd", "GFxUIEditor",
    "GuidCache" };
const char* const STARTUP = "Startup";

std::string sizeText(std::uintmax_t bytes) {
    char text[32];
    if (bytes < 1024 * 1024) {
        std::snprintf(text, sizeof text, "%.1f KiB", double(bytes) / 1024);
    }
    else {
        std::snprintf(text, sizeof text, "%.1f MiB", double(bytes) / (1024 * 1024));
    }
    return text;
}

// Whether a file is a package that Rocket League's own version of the engine has saved
bool isGamePackage(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    unsigned char header[8] = {};
    file.read(reinterpret_cast<char*>(header), sizeof header);
    return file && header[0] == 0xC1 && header[1] == 0x83 && header[2] == 0x2A && header[3] == 0x9E && (header[6] || header[7]);
}

}

const std::vector<std::string>& corePackages() {
    static const std::vector<std::string> names = { "AkAudio", "Core", "Engine", "GFxUI", "ProjectX", "TAGame" };
    return names;
}

std::vector<std::filesystem::path> findCorePackages(const std::filesystem::path& folder) {
    std::vector<std::filesystem::path> paths;
    for (const std::string& title : corePackages()) {
        paths.push_back(findPackage(folder, title));
    }
    return paths;
}

std::filesystem::path findPackage(const std::filesystem::path& folder, const std::string& title) {
    std::filesystem::path found;
    std::error_code error;
    for (std::filesystem::directory_iterator file(folder, error), end; !error && file != end; file.increment(error)) {
        const std::filesystem::path& path = file->path();
        // The longer name is the one with _decrypted
        if (lower(path.extension().string()) == ".upk" && lower(Package::titleOf(path)) == lower(title)
            && path.filename().native().size() > found.filename().native().size()) {
            found = path;
        }
    }
    return found;
}

bool isCombinedPackage(const std::string& title) {
    return lower(title) == lower(STARTUP) || lower(title) == "tagame";
}

bool isScriptPackage(const std::string& title) {
    const auto matches = [&title](const std::string& name) { return lower(name) == lower(title); };
    return std::any_of(corePackages().begin(), corePackages().end(), matches)
        || matches(STARTUP) || std::any_of(std::begin(OTHER_SCRIPT_PACKAGES), std::end(OTHER_SCRIPT_PACKAGES), matches);
}

std::size_t GeneratedPackage::objectCount() const {
    std::size_t count = 0;
    for (const auto& [name, kept] : report.kept) {
        count += kept.objects;
    }
    return count;
}

Generator::Generator(const std::vector<std::filesystem::path>& scripts, const std::filesystem::path& startup,
    const std::function<PartUse(const std::string&)>& useOf) {
    for (const std::filesystem::path& path : scripts) {
        try {
            mSchema.add(Package::load(path));
        }
        catch (const PackageError& e) {
            throw PackageError(Package::titleOf(path) + ": " + e.what());
        }
    }
    for (const char* needed : { "Core", "Engine" }) {
        if (!mSchema.hasPackage(needed)) {
            throw PackageError(std::string(needed) + " is missing");
        }
    }
    mSchema.check(mFailures);

    if (!startup.empty()) {
        try {
            mStartup.emplace(Package::load(startup));
        }
        catch (const PackageError& e) {
            mFailures.push_back(std::string(STARTUP) + ": " + e.what());
        }
    }
    for (const Package* package : combined()) {
        for (const Object& o : package->exports) {
            if (!isGrouped(*package, o)) {
                continue;
            }
            const auto [part, isNew] = mUses.try_emplace(groupTitle(*package, o), PartUse::Generate);
            if (isNew && useOf && isSplitOff(*package, o)) {
                part->second = useOf(part->first);
            }
            if (part->second != PartUse::Omit) {
                mSplitOff.insert(keyOf(*package, o));
            }
        }
    }
}

std::vector<const Package*> Generator::combined() const {
    std::vector<const Package*> out;
    if (mStartup) {
        out.push_back(&*mStartup);
    }
    for (const Package& package : mSchema.packages()) {
        out.push_back(&package);
    }
    return out;
}

void Generator::split(const std::string& title, const Options& options, const std::function<bool(const GeneratedPackage&)>& done) {
    std::vector<const Package*> packages = combined();
    const auto it = std::find_if(packages.begin(), packages.end(), [&](const Package* p) { return lower(p->title) == lower(title); });
    if (it == packages.end()) {
        throw PackageError("the package was not found");
    }
    dummyassets::split(packages, static_cast<std::size_t>(it - packages.begin()), mSchema, options, mUses,
        [&](const std::string& name, Bytes data, const Report& report) {
            GeneratedPackage result;
            result.title = name;
            result.data = std::move(data);
            result.report = report;
            for (const auto& [cls, kept] : report.kept) {
                result.sizeBefore += kept.bytesBefore;
            }
            return done(result);
        });
}

GeneratedPackage Generator::generate(const std::filesystem::path& path, const Options& options) {
    // This is much faster than loading it
    if (checkPackage(path) == PackageState::Encrypted) {
        throw PackageError("the package is encrypted");
    }
    const Package package = Package::load(path);
    GeneratedPackage result;
    result.title = package.title;
    std::error_code error;
    result.sizeBefore = std::filesystem::file_size(path, error);
    result.data = convert(package, mSchema, options, mSplitOff, mUses, result.report);
    return result;
}

void save(const GeneratedPackage& package, const std::filesystem::path& folder, const std::filesystem::path& subfolder) {
    std::filesystem::path name(std::u8string(package.title.begin(), package.title.end()));
    name += ".upk";
    const std::filesystem::path target = folder / subfolder / name;
    if (isGamePackage(target)) {
        throw PackageError("the output folder contains the game's package with the same name");
    }

    std::error_code error;
    std::filesystem::create_directories(target.parent_path(), error);
    std::filesystem::path temporary = target;
    temporary += ".tmp";    // An older one is only replaced once the new one is complete
    std::ofstream file(temporary, std::ios::binary);
    file.write(reinterpret_cast<const char*>(package.data.data()), std::streamsize(package.data.size()));
    file.close();
    if (file) {
        std::filesystem::rename(temporary, target, error);
    }
    if (!file || error) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        throw PackageError("the package could not be saved" + (error ? ": " + error.message() : std::string()));
    }

    if (!subfolder.empty() && !isGamePackage(folder / name)) {
        std::filesystem::remove(folder / name, error);
    }
}

std::string describe(const GeneratedPackage& package) {
    std::string text = package.title + "\n";
    if (package.data.empty()) {
        text += "  No assets\n";
    }
    else {
        text += "  Objects: " + std::to_string(package.objectCount()) + "\n";
        text += "  Size: " + sizeText(package.sizeBefore) + " to " + sizeText(package.data.size()) + "\n";
    }
    for (const auto& [note, count] : package.report.notes) {
        text += "  " + note + ": " + std::to_string(count) + "\n";
    }
    if (!package.report.dropped.empty()) {
        text += "  Removed\n";
    }
    for (const auto& [reason, classes] : package.report.dropped) {
        std::vector<std::pair<std::size_t, std::string>> sorted;
        for (const auto& [name, count] : classes) {
            sorted.emplace_back(count, name);
        }
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
        text += "    " + reason + ": ";
        for (std::size_t i = 0; i < sorted.size(); ++i) {
            text += (i ? ", " : "") + std::to_string(sorted[i].first) + " " + sorted[i].second;
        }
        text += "\n";
    }
    if (!package.report.problems.empty()) {
        text += "  Could not be read\n";
    }
    for (const std::string& problem : package.report.problems) {
        text += "    " + problem + "\n";
    }
    return text;
}

}
