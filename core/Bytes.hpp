// Little-endian reading and writing with bounds checks, and zlib decompression.
#pragma once

#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace dummyassets {

static_assert(std::endian::native == std::endian::little, "Packages are read and written as they are in memory");

using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;

struct PackageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// A cursor over part of a file. Positions are those in the file, because bulk data refers to them.
class Reader {
public:
    Reader(View data, std::size_t start, std::size_t end);

    std::size_t pos() const { return mPos; }
    std::size_t end() const { return mEnd; }
    std::size_t left() const { return mEnd - mPos; }
    void seek(std::size_t pos);
    void skip(std::int64_t size);
    View take(std::int64_t size);

    template <class T>
    T get() {
        static_assert(std::is_trivially_copyable_v<T>);
        T value;
        std::memcpy(&value, take(sizeof(T)).data(), sizeof(T));
        return value;
    }
    std::int32_t i32() { return get<std::int32_t>(); }
    std::uint32_t u32() { return get<std::uint32_t>(); }

    // The length of an array. Checked, so that a wrong layout fails here instead of in a huge loop.
    std::int32_t count(std::size_t elementSize = 1);
    std::string text();    // UTF-8
    View rawText();    // with its length, as it is stored

private:
    View mData;
    std::size_t mPos, mEnd;
};

class Writer {
public:
    Bytes bytes;

    std::size_t size() const { return bytes.size(); }
    void raw(View data) { bytes.insert(bytes.end(), data.begin(), data.end()); }
    void zeros(std::size_t count) { bytes.resize(bytes.size() + count); }
    void text(const std::string& utf8);

    template <class... T>
    void put(T... values) {
        (putOne(values), ...);
    }    // each in its own size
    template <class T, class... From>
    void putAs(From... values) {
        (putOne(static_cast<T>(values)), ...);
    }
    template <class T>
    void patch(std::size_t at, T value) {
        std::memcpy(bytes.data() + at, &value, sizeof(T));
    }

private:
    template <class T>
    void putOne(T value) {
        static_assert(std::is_arithmetic_v<T>);
        const auto* start = reinterpret_cast<const std::uint8_t*>(&value);
        bytes.insert(bytes.end(), start, start + sizeof(T));
    }
};

Bytes zlibDecompress(View data, std::size_t size);

// Data that the engine has compressed in blocks
Bytes readCompressed(Reader& r);

}
