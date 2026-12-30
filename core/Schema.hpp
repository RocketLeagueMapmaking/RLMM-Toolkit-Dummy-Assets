// What the script packages (Core, Engine, TAGame, ...) declare: classes, structs and the types of their variables.
//
// Assets cannot be read without this. An array of objects and an array of numbers look the same in a package.
// Functions are skipped, their code included.
#pragma once

#include <deque>
#include <filesystem>
#include <memory>
#include <unordered_map>
#include <unordered_set>

#include "Package.hpp"

namespace dummyassets {

enum class Kind { Array, Bool, Byte, Class, Component, Delegate, Float, Int, Interface, Map, Name, Object, QWord, Str, Struct, Unknown };

Kind kindOf(const std::string& type);    // "IntProperty" and so on
const char* typeName(Kind kind);
inline bool isReference(Kind k) {
    return k == Kind::Object || k == Kind::Component || k == Kind::Class || k == Kind::Interface;
}

struct Struct;

struct Variable {
    std::string name;
    Kind kind = Kind::Unknown;
    int size = 1;    // of a static array
    std::string refersTo;    // the path of its struct or enum
    std::shared_ptr<Variable> inner;    // of an array
};

struct Struct {    // or a class
    static constexpr std::uint32_t PACKED = 0x20, PACKED_COOKED = 0x80;

    std::string name, path;
    std::string super;    // a path
    std::uint32_t flags = 0;    // only for structs
    std::vector<Variable> variables;    // without inherited ones
};

class Schema {
public:
    void add(Package package);
    bool hasPackage(const std::string& title) const;
    const std::deque<Package>& packages() const { return mPackages; }

    const Struct* find(const std::string& path);    // Engine.StaticMesh, in any case. Null if unknown. Also knows classes without a declaration
    const Struct* findStruct(const std::string& name);    // by its name alone
    std::vector<const Struct*> chain(const Struct* s);    // itself first, then what it is based on
    const Variable* variable(const Struct* s, const std::string& name);    // inherited ones included
    bool isA(const Struct* s, const std::string& name);
    std::size_t check(std::vector<std::string>& errors);    // decodes everything, returns how many

private:
    struct Place {
        const Package* package;
        const Object* object;
    };
    std::deque<Package> mPackages;
    std::unordered_map<std::string, Place> mPlaces;    // classes and structs by path in lower case
    std::unordered_map<std::string, std::string> mStructs;    // paths of structs by name
    std::unordered_map<std::string, std::unique_ptr<Struct>> mDecoded;
    std::unordered_map<const Struct*, std::unordered_set<std::string>> mBases;    // names of what each one is based on
};

}
