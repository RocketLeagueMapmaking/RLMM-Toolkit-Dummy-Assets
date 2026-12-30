// Writes a package the way UDK 2015 saves them: version 868, uncompressed, not cooked.
#pragma once

#include <deque>
#include <functional>
#include <map>
#include <tuple>
#include <unordered_map>

#include "Properties.hpp"

namespace dummyassets {

class Output {
public:
    // Turns a reference in the package that was read into one in this one, 0 if the object is not kept
    using Resolve = std::function<std::int32_t(std::int32_t)>;

    struct Export {
        std::int32_t cls = 0, outer = 0, archetype = 0;
        Name name;
        std::uint64_t flags = 0;
        Writer body;
        std::vector<std::size_t> bulk;    // where the body has the file offset of what follows it
    };

    std::int32_t importObject(const std::string& classPackage, const std::string& className, std::int32_t outer, const Name& name);
    std::int32_t importClass(const std::string& package, const std::string& name);
    std::int32_t reserve();    // an export, so that others can refer to it before it is written
    Export& at(std::int32_t reference) { return mExports.at(static_cast<std::size_t>(reference) - 1); }
    std::size_t exportCount() const { return mExports.size(); }

    void name(Writer& w, const Name& name);
    void properties(Writer& w, const Properties& list, const Resolve& resolve);
    static void bulk(Export& e, View data);    // a header without flags, then the data

    Bytes finish(View guid);

private:
    void value(Writer& w, const Value& v, const Resolve& resolve);
    Writer summary(std::int32_t size, const std::int32_t (&offsets)[4], View guid) const;

    struct Import {
        std::string classPackage, className;
        std::int32_t outer;
        Name name;
    };
    std::vector<std::string> mNames;
    std::unordered_map<std::string, std::int32_t> mNameIndex;
    std::vector<Import> mImports;
    std::map<std::tuple<std::int32_t, std::string, std::string>, std::int32_t> mImportIndex;
    std::deque<Export> mExports;    // a deque, so that references to exports stay valid
};

}
