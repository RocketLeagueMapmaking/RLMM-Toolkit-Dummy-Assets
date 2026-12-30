#include "Bytes.hpp"

#include <array>

namespace dummyassets {

Reader::Reader(View data, std::size_t start, std::size_t end) :
    mData(data),
    mPos(start),
    mEnd(end)
{
    if (start > end || end > data.size()) {
        throw PackageError("a part of the file lies outside of it");
    }
}

void Reader::seek(std::size_t pos) {
    if (pos > mEnd) {
        throw PackageError("reading past the end");
    }
    mPos = pos;
}

void Reader::skip(std::int64_t size) {
    take(size);
}

View Reader::take(std::int64_t size) {
    if (size < 0 || static_cast<std::uint64_t>(size) > left()) {
        throw PackageError("reading past the end at " + std::to_string(mPos));
    }
    View out = mData.subspan(mPos, static_cast<std::size_t>(size));
    mPos += static_cast<std::size_t>(size);
    return out;
}

std::int32_t Reader::count(std::size_t elementSize) {
    const std::int32_t n = i32();
    if (n < 0 || static_cast<std::uint64_t>(n) * elementSize > left()) {
        throw PackageError("impossible count " + std::to_string(n) + " at " + std::to_string(mPos - 4));
    }
    return n;
}

View Reader::rawText() {
    const std::size_t start = mPos;
    const std::int64_t n = i32();
    skip(n >= 0 ? n : -2 * n);
    return mData.subspan(start, mPos - start);
}

std::string Reader::text() {
    const View raw = rawText();
    std::string out;
    auto add = [&](std::uint32_t c) {
        if (c < 0x80) {
            out += static_cast<char>(c);
        }
        else if (c < 0x800) {
            out += static_cast<char>(0xC0 | c >> 6);
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
        else {
            out += static_cast<char>(0xE0 | c >> 12);
            out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    };
    std::int32_t n;
    std::memcpy(&n, raw.data(), 4);
    if (n >= 0) {
        for (std::int32_t i = 0; i < n - 1; ++i) {
            add(raw[4 + i]);
        }
    }
    else {
        for (std::int32_t i = 0; i < -n - 1; ++i) {
            add(raw[4 + 2 * i] | raw[5 + 2 * i] << 8);
        }
    }
    return out;
}

void Writer::text(const std::string& utf8) {
    if (utf8.empty()) {
        return putAs<std::int32_t>(0);
    }
    bool ascii = true;
    for (char c : utf8) {
        ascii &= static_cast<unsigned char>(c) < 128;
    }
    if (ascii) {
        put(static_cast<std::int32_t>(utf8.size() + 1));
        return raw({ reinterpret_cast<const std::uint8_t*>(utf8.c_str()), utf8.size() + 1 });
    }
    std::vector<std::uint16_t> wide;    // a negative length means two bytes per character
    for (std::size_t i = 0; i < utf8.size();) {
        const auto at = [&](std::size_t k) { return static_cast<unsigned char>(utf8[i + k]); };
        const int size = at(0) < 0x80 ? 1 : at(0) < 0xE0 ? 2 : 3;
        wide.push_back(static_cast<std::uint16_t>(size == 1 ? at(0)
                : size == 2                                 ? (at(0) & 31) << 6 | (at(1) & 63)
                                                            : (at(0) & 15) << 12 | (at(1) & 63) << 6 | (at(2) & 63)));
        i += static_cast<std::size_t>(size);
    }
    wide.push_back(0);
    put(-static_cast<std::int32_t>(wide.size()));
    for (std::uint16_t c : wide) {
        put(c);
    }
}

// ---------------------------------------------------------------- zlib (RFC 1950 and 1951)

namespace {

struct Bits {
    View in;
    std::size_t pos = 0;
    std::uint32_t hold = 0;
    int have = 0;

    std::uint32_t get(int n) {
        while (have < n) {
            if (pos >= in.size()) {
                throw PackageError("compressed data ends too early");
            }
            hold |= static_cast<std::uint32_t>(in[pos++]) << have;
            have += 8;
        }
        const std::uint32_t out = hold & ((1u << n) - 1);
        hold >>= n;
        have -= n;
        return out;
    }
};

struct Huffman {
    std::array<std::uint16_t, 16> counts {};
    std::array<std::uint16_t, 288> symbols {};

    explicit Huffman(std::span<const std::uint8_t> lengths) {
        for (std::uint8_t l : lengths) {
            counts[l]++;
        }
        counts[0] = 0;
        std::array<std::uint16_t, 16> next {};
        for (int l = 1; l < 15; ++l) {
            next[l + 1] = static_cast<std::uint16_t>(next[l] + counts[l]);
        }
        for (std::size_t s = 0; s < lengths.size(); ++s) {
            if (lengths[s]) {
                symbols[next[lengths[s]]++] = static_cast<std::uint16_t>(s);
            }
        }
    }

    int decode(Bits& bits) const {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l < 16; ++l) {
            code |= static_cast<int>(bits.get(1));
            if (code - counts[l] < first) {
                return symbols[index + code - first];
            }
            index += counts[l];
            first = (first + counts[l]) << 1;
            code <<= 1;
        }
        throw PackageError("compressed data is damaged");
    }
};

}

Bytes zlibDecompress(View data, std::size_t size) {
    static constexpr std::uint16_t LENGTHS[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115,
        131, 163, 195, 227, 258 };
    static constexpr std::uint8_t LENGTH_BITS[] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static constexpr std::uint16_t DISTANCES[] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025,
        1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static constexpr std::uint8_t ORDER[] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

    if (data.size() < 6 || (data[0] & 15) != 8 || (data[0] << 8 | data[1]) % 31) {
        throw PackageError("not zlib data");
    }
    Bits bits { data.subspan(2) };
    Bytes out;
    out.reserve(size);
    for (bool last = false; !last;) {
        last = bits.get(1);
        const std::uint32_t kind = bits.get(2);
        if (kind == 0) {
            bits.hold = 0;
            bits.have = 0;
            Reader r(bits.in, bits.pos, bits.in.size());
            const std::uint16_t n = r.get<std::uint16_t>(), check = r.get<std::uint16_t>();
            if (n != static_cast<std::uint16_t>(~check)) {
                throw PackageError("compressed data is damaged");
            }
            const View plain = r.take(n);
            out.insert(out.end(), plain.begin(), plain.end());
            bits.pos = r.pos();
            continue;
        }
        if (kind == 3) {
            throw PackageError("compressed data is damaged");
        }
        std::array<std::uint8_t, 320> lengths {};
        std::size_t literals = 288, distances = 30;
        if (kind == 1) {
            for (std::size_t i = 0; i < 288; ++i) {
                lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            }
            for (std::size_t i = 0; i < 30; ++i) {
                lengths[288 + i] = 5;
            }
        }
        else {
            literals = bits.get(5) + 257;
            distances = bits.get(5) + 1;
            const std::uint32_t codes = bits.get(4) + 4;
            if (literals > 286 || distances > 30) {
                throw PackageError("compressed data is damaged");
            }
            std::array<std::uint8_t, 19> first {};
            for (std::uint32_t i = 0; i < codes; ++i) {
                first[ORDER[i]] = static_cast<std::uint8_t>(bits.get(3));
            }
            const Huffman table(first);
            for (std::size_t i = 0; i < literals + distances;) {
                const int symbol = table.decode(bits);
                if (symbol < 16) {
                    lengths[i++] = static_cast<std::uint8_t>(symbol);
                    continue;
                }
                if (symbol == 16 && !i) {
                    throw PackageError("compressed data is damaged");
                }
                const std::uint8_t value = symbol == 16 ? lengths[i - 1] : 0;
                std::size_t repeat = symbol == 16 ? 3 + bits.get(2) : symbol == 17 ? 3 + bits.get(3) : 11 + bits.get(7);
                if (i + repeat > literals + distances) {
                    throw PackageError("compressed data is damaged");
                }
                while (repeat--) {
                    lengths[i++] = value;
                }
            }
        }
        const Huffman literal({ lengths.data(), literals }), distance({ lengths.data() + literals, distances });
        for (int symbol; (symbol = literal.decode(bits)) != 256;) {
            if (symbol < 256) {
                out.push_back(static_cast<std::uint8_t>(symbol));
                continue;
            }
            symbol -= 257;
            if (symbol > 28) {
                throw PackageError("compressed data is damaged");
            }
            const std::size_t length = LENGTHS[symbol] + bits.get(LENGTH_BITS[symbol]);
            const int d = distance.decode(bits);
            const std::size_t back = DISTANCES[d] + bits.get(d < 4 ? 0 : d / 2 - 1);
            if (back > out.size() || out.size() + length > size) {
                throw PackageError("compressed data is damaged");
            }
            for (std::size_t i = 0; i < length; ++i) {
                out.push_back(out[out.size() - back]);
            }
        }
    }
    if (out.size() != size) {
        throw PackageError("compressed data has the wrong size");
    }
    return out;
}

Bytes readCompressed(Reader& r) {
    if (r.u32() != 0x9E2A83C1) {
        throw PackageError("a compressed part is damaged");
    }
    const std::int64_t block = r.i32();
    r.skip(4);
    const std::int64_t total = r.i32();
    if (block <= 0 || total < 0) {
        throw PackageError("a compressed part is damaged");
    }
    std::vector<std::pair<std::int32_t, std::int32_t>> blocks;
    for (std::int64_t i = 0; i < (total + block - 1) / block; ++i) {
        const std::int32_t stored = r.i32(), size = r.i32();
        if (size < 0 || size > block) {
            throw PackageError("a compressed part is damaged");
        }
        blocks.emplace_back(stored, size);
    }
    Bytes out;
    for (const auto& [stored, size] : blocks) {
        const Bytes plain = zlibDecompress(r.take(stored), static_cast<std::size_t>(size));
        out.insert(out.end(), plain.begin(), plain.end());
    }
    return out;
}

}
