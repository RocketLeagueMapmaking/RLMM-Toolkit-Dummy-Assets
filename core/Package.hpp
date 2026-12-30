// The tables of an Unreal Engine 3 package: names, imports and exports.
//
// Works for UDK and for Rocket League packages that are already decrypted. What Rocket League stores differently depends
// on the package's licensee version, 0 in UDK.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "Bytes.hpp"

namespace dummyassets {

enum : std::uint32_t { PACKAGE_COOKED = 0x8, PACKAGE_COMPRESSED = 0x02000000 };

enum : std::uint64_t {    // object flags
    ARCHETYPE = 0x400,
    CLASS_DEFAULT = 0x200,
    TRANSACTIONAL = 0x0000000100000000,
    PUBLIC = 0x0000000400000000,
    LOAD_ALWAYS = 0x0007000000000000,    // for the game, the server and the editor
    STANDALONE = 0x0008000000000000,
    HAS_STACK = 0x0200000000000000,
};

std::string lower(std::string text);

// ("Wall", 3) is shown as Wall_2, and ("Wall", 0) as Wall. The two parts are kept, because ("Wall_2", 0) is another name.
struct Name {
    std::string text = "None";
    std::int32_t number = 0;

    Name() = default;
    Name(const char* text) :
        text(text) {}
    Name(std::string text, std::int32_t number = 0) :
        text(std::move(text)),
        number(number) {}
    std::string str() const { return number ? text + "_" + std::to_string(number - 1) : text; }
    bool none() const { return !number && text == "None"; }
};

// An import or an export
struct Object {
    std::int32_t index = 0;    // below 0 for imports
    Name name;
    std::string className;
    std::string classPackage;    // only set for imports
    std::int32_t outer = 0;
    // Only set for exports
    std::int32_t cls = 0, super = 0, archetype = 0;    // cls is 0 for a class
    std::uint64_t flags = 0;
    std::size_t offset = 0, size = 0;
};

class Package {
public:
    Package(Bytes data, std::string title);
    Package(Package&&) = default;    // `guid` points into `data`, so no copies
    static Package load(const std::filesystem::path& path);
    static std::string titleOf(const std::filesystem::path& path);    // without _decrypted

    std::string title;
    Bytes data;
    int version = 0, licensee = 0;
    std::uint32_t flags = 0;
    View guid;
    std::vector<Name> names;
    std::vector<Object> imports, exports;
    std::size_t tablesEnd = 0;    // behind the last of the three tables

    bool cooked() const { return flags & PACKAGE_COOKED; }
    const Object* object(std::int32_t reference) const;    // null for 0
    std::string path(const Object& object, bool withPackage = true) const; // Engine.Actor.Location
    Reader reader(const Object& object) const { return { data, object.offset, object.offset + object.size }; }

    Name name(Reader& r) const;
    std::int32_t reference(Reader& r) const;    // checked

private:
    void decompress(std::size_t compressionAt, std::size_t chunksAt, std::int32_t chunks);
};

}
