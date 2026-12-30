// Scales down textures in the formats that the game uses.
#pragma once

#include <string>

#include "Bytes.hpp"

namespace dummyassets {

struct Image {
    std::string format;    // PF_DXT1, ...
    int width = 0, height = 0;
    Bytes data;
};

// How many bytes an image takes, 0 if the format is not known
std::size_t imageSize(const std::string& format, int width, int height);

// Whether pixels are stored in blocks
bool isBlockFormat(const std::string& format);
constexpr int BLOCK_SIZE = 4;

// Halves an image until no side is longer than `limit`. DXT3 becomes DXT5. If a side gets smaller than a block, formats
// with blocks become A8R8G8B8
Image scaleDown(const std::string& format, int width, int height, View data, int limit);

// Gray, or a flat normal map. 4 x 4 pixels, or less if that is above the limit
Image plainImage(bool normal, int limit);

}
