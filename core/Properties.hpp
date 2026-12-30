// The properties that an object stores: names, types and values, with references that can still be changed.
#pragma once

#include <functional>
#include <memory>
#include <variant>

#include "Schema.hpp"

namespace dummyassets {

struct Property;
using Properties = std::vector<Property>;    // also a struct that is stored with names

struct Reference {
    std::int32_t index = 0;
};    // in the package it was read from
struct Array;
struct Packed;    // a struct that is stored without names

struct Value {
    // Bytes: numbers, text and everything else that means the same in any package
    std::variant<Bytes, Name, Reference, Properties, std::shared_ptr<Array>, std::shared_ptr<Packed>> data;
};
struct Array {
    std::int32_t count = 0;
    std::vector<Value> items;
};    // plain numbers are all in one item
struct Packed {
    std::vector<Value> members;
};

struct Property {
    Name name;
    Kind kind = Kind::Unknown;
    std::int32_t index = 0;    // in a static array
    Name tag;    // the type of a struct or enum
    Value value;
};

Property makeInt(const char* name, std::int32_t value);
Property makeReference(const char* name, std::int32_t reference);
Property makeEnum(const char* name, const char* type, const char* value);
Property makeStruct(const char* name, const char* type, Value value);
Property makeArray(const char* name, std::vector<Value> items);

Property* find(Properties& list, std::string_view name);
std::int32_t intOf(Properties& list, std::string_view name, std::int32_t otherwise = 0);
std::string nameOf(Properties& list, std::string_view name);    // of a name or enum, empty if there is none
std::int32_t referenceOf(Properties& list, std::string_view name);
template <class Test>
void removeIf(Properties& list, Test test) {
    std::erase_if(list, test);
}

// Reads properties until the name None. What cannot be read is left out and reported.
class PropertyReader {
public:
    using Report = std::function<void(const std::string& what)>;
    PropertyReader(const Package& package, Schema& schema, Report report) :
        mPackage(package),
        mSchema(schema),
        mReport(std::move(report)) {}
    Properties read(Reader& r, const Struct* owner);

private:
    const Struct* structOf(const Variable* v, const std::string* tag);    // the tag is only known for named values
    bool packed(const Struct* s, std::uint32_t flag = Struct::PACKED);
    Value value(Reader& r, const Variable* v, Kind kind, std::int64_t size, const std::string* tag);    // size is -1 when packed
    Value readStruct(Reader& r, const Variable* v, const std::string* tag);
    Value readArray(Reader& r, const Variable* v);

    const Package& mPackage;
    Schema& mSchema;
    Report mReport;
};

}
