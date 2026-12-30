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

// Halves an image until no side is longer than `limit`. DXT3 becomes DXT5
Image scaleDown(const std::string& format, int width, int height, View data, int limit);

// 4 x 4 pixels of gray, or of a flat normal map
Image plainImage(bool normal);

}
