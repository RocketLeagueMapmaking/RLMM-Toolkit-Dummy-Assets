#include "Image.hpp"

#include <algorithm>
#include <climits>
#include <array>
#include <cmath>

namespace dummyassets {

namespace {

using Pixel = std::array<std::uint8_t, 4>;    // red, green, blue, alpha

struct Pixels {
    int width, height;
    std::vector<Pixel> data;
    Pixel& at(int x, int y) { return data[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)]; }
    const Pixel& clamped(int x, int y) const {
        return data[static_cast<std::size_t>(std::min(y, height - 1)) * static_cast<std::size_t>(width)
            + static_cast<std::size_t>(std::min(x, width - 1))];
    }
};

struct Format {
    const char* name;
    int size;    // bytes per block of 4 x 4, or per pixel
    bool blocks;
};
constexpr Format FORMATS[] = { { "PF_DXT1", 8, true }, { "PF_DXT3", 16, true }, { "PF_DXT5", 16, true }, { "PF_BC5", 16, true },
    { "PF_A8R8G8B8", 4, false }, { "PF_G8", 1, false }, { "PF_V8U8", 2, false } };

const Format* formatOf(const std::string& name) {
    for (const Format& f : FORMATS) {
        if (name == f.name) {
            return &f;
        }
    }
    return nullptr;
}

using Block = std::array<Pixel, 16>;

std::array<Pixel, 4> palette(std::uint16_t a, std::uint16_t b, bool four) {
    auto rgb = [](std::uint16_t c) {
        const int r = c >> 11, g = c >> 5 & 63, b5 = c & 31;
        return Pixel { static_cast<std::uint8_t>(r << 3 | r >> 2), static_cast<std::uint8_t>(g << 2 | g >> 4),
            static_cast<std::uint8_t>(b5 << 3 | b5 >> 2), 255 };
    };
    std::array<Pixel, 4> out { rgb(a), rgb(b), Pixel { 0, 0, 0, 255 }, Pixel { 0, 0, 0, 0 } };
    for (std::size_t k = 0; k < 3; ++k) {
        const int x = out[0][k], y = out[1][k];
        out[2][k] = static_cast<std::uint8_t>(four ? (2 * x + y) / 3 : (x + y) / 2);
        if (four) {
            out[3][k] = static_cast<std::uint8_t>((x + 2 * y) / 3);
        }
    }
    if (four) {
        out[3][3] = 255;
    }
    return out;
}

void readColor(const std::uint8_t* in, Block& block, bool dxt1) {
    const auto a = static_cast<std::uint16_t>(in[0] | in[1] << 8), b = static_cast<std::uint16_t>(in[2] | in[3] << 8);
    const auto colors = palette(a, b, !dxt1 || a > b);
    for (std::size_t i = 0; i < 16; ++i) {
        const Pixel& c = colors[in[4 + i / 4] >> 2 * (i % 4) & 3];
        for (std::size_t k = 0; k < 3; ++k) {
            block[i][k] = c[k];
        }
        if (dxt1) {
            block[i][3] = c[3];
        }
    }
}

std::array<std::uint8_t, 8> ramp(int a, int b) {
    std::array<std::uint8_t, 8> out { static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(b) };
    for (int i = 1; i < 7; ++i) {
        out[static_cast<std::size_t>(i) + 1] = static_cast<std::uint8_t>(a > b ? ((7 - i) * a + i * b) / 7
                : i < 5                                                        ? ((5 - i) * a + i * b) / 5
                : i == 5                                                       ? 0
                                                                               : 255);
    }
    return out;
}

void readRamp(const std::uint8_t* in, Block& block, std::size_t channel) {
    const auto values = ramp(in[0], in[1]);
    std::uint64_t bits = 0;
    for (std::size_t i = 0; i < 6; ++i) {
        bits |= static_cast<std::uint64_t>(in[2 + i]) << 8 * i;
    }
    for (std::size_t i = 0; i < 16; ++i) {
        block[i][channel] = values[bits >> 3 * i & 7];
    }
}

void writeRamp(std::uint8_t* out, const Block& block, std::size_t channel) {
    int low = 255, high = 0;
    for (const Pixel& p : block) {
        low = std::min<int>(low, p[channel]);
        high = std::max<int>(high, p[channel]);
    }
    out[0] = static_cast<std::uint8_t>(high);
    out[1] = static_cast<std::uint8_t>(low);
    const auto values = ramp(high, low);
    std::uint64_t bits = 0;
    if (high > low) {
        for (std::size_t i = 0; i < 16; ++i) {
            std::size_t best = 0;
            for (std::size_t k = 1; k < 8; ++k) {
                if (std::abs(values[k] - block[i][channel]) < std::abs(values[best] - block[i][channel])) {
                    best = k;
                }
            }
            bits |= static_cast<std::uint64_t>(best) << 3 * i;
        }
    }
    for (std::size_t i = 0; i < 6; ++i) {
        out[2 + i] = static_cast<std::uint8_t>(bits >> 8 * i);
    }
}

// The two ends are the pixels furthest apart along the direction in which the colors vary most
void writeColor(std::uint8_t* out, const Block& block, bool dxt1) {
    const bool holes = dxt1 && std::any_of(block.begin(), block.end(), [](const Pixel& p) { return p[3] < 128; });
    auto solid = [&](const Pixel& p) { return !holes || p[3] >= 128; };
    float mean[3] {}, count = 0;
    for (const Pixel& p : block) {
        if (solid(p)) {
            count++;
            for (std::size_t k = 0; k < 3; ++k) {
                mean[k] += p[k];
            }
        }
    }
    std::uint16_t a = 0, b = 0;
    if (count > 0) {
        for (float& m : mean) {
            m /= count;
        }
        float spread[3][3] {}, axis[3] { 0.6f, 0.7f, 0.4f };
        for (const Pixel& p : block) {
            if (solid(p)) {
                for (std::size_t i = 0; i < 3; ++i) {
                    for (std::size_t j = 0; j < 3; ++j) {
                        spread[i][j] += (p[i] - mean[i]) * (p[j] - mean[j]);
                    }
                }
            }
        }
        for (int pass = 0; pass < 8; ++pass) {
            float next[3] {}, longest = 0;
            for (std::size_t i = 0; i < 3; ++i) {
                for (std::size_t j = 0; j < 3; ++j) {
                    next[i] += spread[i][j] * axis[j];
                }
                longest = std::max(longest, std::abs(next[i]));
            }
            if (longest < 1e-6f) {
                break;
            }
            for (std::size_t i = 0; i < 3; ++i) {
                axis[i] = next[i] / longest;
            }
        }
        const Pixel *first = nullptr, *last = nullptr;
        float low = 0, high = 0;
        for (const Pixel& p : block) {
            if (!solid(p)) {
                continue;
            }
            const float t = p[0] * axis[0] + p[1] * axis[1] + p[2] * axis[2];
            if (!first || t < low) {
                first = &p;
                low = t;
            }
            if (!last || t > high) {
                last = &p;
                high = t;
            }
        }
        auto pack = [](const Pixel& p) {
            return static_cast<std::uint16_t>((p[0] * 31 + 127) / 255 << 11 | (p[1] * 63 + 127) / 255 << 5 | (p[2] * 31 + 127) / 255);
        };
        a = pack(*last);
        b = pack(*first);
    }
    if (holes ? a > b : a < b) {
        std::swap(a, b);    // the order tells whether there is a transparent color
    }
    const bool four = !dxt1 || a > b;
    const auto colors = palette(a, b, four);
    std::uint32_t bits = 0;
    for (std::size_t i = 0; i < 16; ++i) {
        std::size_t best = 0;
        if (holes && !solid(block[i])) {
            best = 3;
        }
        else {
            int nearest = INT32_MAX;
            for (std::size_t c = 0; c < (four ? 4u : 3u); ++c) {
                int d = 0;
                for (std::size_t k = 0; k < 3; ++k) {
                    d += (colors[c][k] - block[i][k]) * (colors[c][k] - block[i][k]);
                }
                if (d < nearest) {
                    nearest = d;
                    best = c;
                }
            }
        }
        bits |= static_cast<std::uint32_t>(best) << 2 * i;
    }
    out[0] = static_cast<std::uint8_t>(a);
    out[1] = static_cast<std::uint8_t>(a >> 8);
    out[2] = static_cast<std::uint8_t>(b);
    out[3] = static_cast<std::uint8_t>(b >> 8);
    std::memcpy(out + 4, &bits, 4);
}

Pixels decode(const std::string& format, int width, int height, View data) {
    Pixels out { width, height,
        std::vector<Pixel>(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), Pixel { 0, 0, 0, 255 }) };
    const std::uint8_t* in = data.data();
    if (!formatOf(format)->blocks) {
        for (Pixel& p : out.data) {
            if (format == "PF_G8") {
                p = { in[0], in[0], in[0], 255 };
                in += 1;
            }
            else if (format == "PF_V8U8") {
                // signed
                p = { static_cast<std::uint8_t>(in[0] ^ 128), static_cast<std::uint8_t>(in[1] ^ 128), 0, 255 };
                in += 2;
            }
            else {
                p = { in[2], in[1], in[0], in[3] };
                in += 4;
            }
        }
        return out;
    }
    for (int y = 0; y < height; y += 4) {
        for (int x = 0; x < width; x += 4) {
            Block block;
            block.fill({ 0, 0, 0, 255 });
            if (format == "PF_DXT1") {
                readColor(in, block, true);
                in += 8;
            }
            else {
                if (format == "PF_BC5") {
                    readRamp(in, block, 0);
                    readRamp(in + 8, block, 1);
                }
                else {
                    if (format == "PF_DXT5") {
                        readRamp(in, block, 3);
                    }
                    else {
                        for (std::size_t i = 0; i < 16; ++i) {
                            block[i][3] = static_cast<std::uint8_t>((in[i / 2] >> 4 * (i % 2) & 15) * 17);
                        }
                    }
                    readColor(in + 8, block, false);
                }
                in += 16;
            }
            for (int i = 0; i < 16; ++i) {
                if (x + i % 4 < width && y + i / 4 < height) {
                    out.at(x + i % 4, y + i / 4) = block[static_cast<std::size_t>(i)];
                }
            }
        }
    }
    return out;
}

Image encode(const std::string& format, const Pixels& pixels) {
    Image out { format, pixels.width, pixels.height, Bytes(imageSize(format, pixels.width, pixels.height)) };
    std::uint8_t* to = out.data.data();
    if (!formatOf(format)->blocks) {
        for (const Pixel& p : pixels.data) {
            if (format == "PF_G8") {
                *to++ = p[0];
            }
            else if (format == "PF_V8U8") {
                *to++ = p[0] ^ 128;
                *to++ = p[1] ^ 128;
            }
            else {
                *to++ = p[2];
                *to++ = p[1];
                *to++ = p[0];
                *to++ = p[3];
            }
        }
        return out;
    }
    for (int y = 0; y < pixels.height; y += 4) {
        for (int x = 0; x < pixels.width; x += 4) {
            Block block;
            for (int i = 0; i < 16; ++i) {
                block[static_cast<std::size_t>(i)] = pixels.clamped(x + i % 4, y + i / 4);
            }
            if (format == "PF_DXT1") {
                writeColor(to, block, true);
                to += 8;
            }
            else if (format == "PF_BC5") {
                writeRamp(to, block, 0);
                writeRamp(to + 8, block, 1);
                to += 16;
            }
            else {
                writeRamp(to, block, 3);
                writeColor(to + 8, block, false);
                to += 16;
            }
        }
    }
    return out;
}

Pixels halve(const Pixels& in) {
    Pixels out { std::max(1, in.width / 2), std::max(1, in.height / 2), {} };
    out.data.resize(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height));
    for (int y = 0; y < out.height; ++y) {
        for (int x = 0; x < out.width; ++x) {
            for (std::size_t k = 0; k < 4; ++k) {
                out.at(x, y)[k] = static_cast<std::uint8_t>((in.clamped(2 * x, 2 * y)[k] + in.clamped(2 * x + 1, 2 * y)[k]
                                                                + in.clamped(2 * x, 2 * y + 1)[k] + in.clamped(2 * x + 1, 2 * y + 1)[k] + 2)
                    / 4);
            }
        }
    }
    return out;
}

}

std::size_t imageSize(const std::string& format, int width, int height) {
    const Format* f = formatOf(format);
    if (!f || width <= 0 || height <= 0) {
        return 0;
    }
    if (f->blocks) {
        width = (width + 3) / 4;
        height = (height + 3) / 4;
    }
    return static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * static_cast<std::size_t>(f->size);
}

bool isBlockFormat(const std::string& format) {
    const Format* f = formatOf(format);
    return f && f->blocks;
}

Image scaleDown(const std::string& format, int width, int height, View data, int limit) {
    if (data.size() < imageSize(format, width, height)) {
        throw PackageError("the picture is smaller than its size says");
    }
    Pixels pixels = decode(format, width, height, data);
    while (std::max(pixels.width, pixels.height) > limit) {
        pixels = halve(pixels);
    }
    if (isBlockFormat(format) && std::min(pixels.width, pixels.height) < BLOCK_SIZE) {
        return encode("PF_A8R8G8B8", pixels);
    }
    return encode(format == "PF_DXT3" ? "PF_DXT5" : format, pixels);
}

Image plainImage(bool normal, int limit) {
    const int side = std::min(limit, BLOCK_SIZE);
    return encode(side < BLOCK_SIZE ? "PF_A8R8G8B8" : "PF_DXT1", { side, side, std::vector<Pixel>(static_cast<std::size_t>(side * side), normal ? Pixel { 128, 128, 255, 255 } : Pixel { 128, 128, 128, 255 }) });
}

}
