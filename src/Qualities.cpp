#include "Qualities.hpp"

#include "Converter.hpp"

const QList<Quality>& qualities() {
    static const QList<Quality> instance = {
        { "Name Only", "Invisible meshes with their materials, and textures without pixels", dummyassets::NO_FACES, dummyassets::NO_PIXELS },
        { "Bounding Box", "Meshes are boxes, and textures are one pixel of their average color", dummyassets::BOXES, 1 },
        { "Simplified", "Meshes have at most 256 vertices, and textures at most 64 pixels per side", 256, 64 },
        { "Full Quality", "Complete meshes and the largest textures available", dummyassets::UNLIMITED, dummyassets::UNLIMITED },
        { "Custom", "Select the limits", 256, 64 },
    };
    return instance;
}

int qualityIndex(const QString& name) {
    for (int i = 0; i < qualities().size(); ++i) {
        if (qualities()[i].name == name) {
            return i;
        }
    }
    return -1;
}
