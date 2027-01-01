#pragma once

#include <QList>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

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

// The categories that a selection of packages is about. Those that are in several, such as the sounds of maps, only count if
// none of their categories is selected otherwise
quint32 selectedCategories(const QStringList& packages);

// Thumbnails, item packs, which are empty, and unreleased items with random names. They are of no use in maps
bool isIgnored(const QString& package);

// Where the package belongs in the output folder, such as "Boosts" or "Maps/BeckwithPark". The folders have the names of
// the categories without spaces
QString folderOf(const QString& package);

// The same for a package from inside Startup or TAGame. Their names have no _SF and follow other rules. Only the packages
// that the whole game depends on are in "Core", and those that are not known are in "Misc"
QString folderOfPart(const QString& package);

// Whether to generate a package from inside Startup or TAGame. Those of a category are only of use together with its other
// packages. What is not about a category is always included
bool isPartIncluded(const QString& package, quint32 categories);
