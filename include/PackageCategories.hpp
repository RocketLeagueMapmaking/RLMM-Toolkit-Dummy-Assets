#pragma once

#include <QList>
#include <QRegularExpression>
#include <QString>

struct PackageCategory {
    QString name;
    QString icon;                  // For toolkitIcon()
    QRegularExpression pattern;    // Matches the names of its packages
};

// In the order of their buttons
const QList<PackageCategory>& packageCategories();

// One bit for each category that the package belongs to, in the same order. A package can be in
// several, such as the sounds of a map, or in none. The name is that of the file, without .upk.
quint32 categoriesOf(const QString& package);

// Thumbnails, and unreleased items with random names. They are of no use in maps
bool isIgnored(const QString& package);

// Where the package belongs in the output folder, such as "Boosts" or "Maps/BeckwithPark". The folders have the names of
// the categories without spaces
QString folderOf(const QString& package);
