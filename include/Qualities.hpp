#pragma once

#include <QList>
#include <QString>

struct Quality {
    QString name;           // Also in the settings
    QString description;
    int maxVertices;        // See dummyassets::Options
    int maxTexture;
};

// In the order of their buttons. The last one is Custom, where users select the limits
const QList<Quality>& qualities();

struct QualityLimit {
    QString name;    // Such as 256 px
    int value;
};

// What users can select for Custom, from the least to the most detail
const QList<QualityLimit>& vertexLimits();
const QList<QualityLimit>& textureLimits();

// The position of the one with this name, or -1
int qualityIndex(const QString& name);
