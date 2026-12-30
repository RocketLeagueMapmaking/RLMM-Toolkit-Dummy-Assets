#pragma once

#include <QFileInfo>
#include <QString>
#include <QStringList>

#include <filesystem>
#include <vector>

// Finds the game's packages and textures. An empty folder has none, although it would be the current one for Qt.
namespace PackageFiles {

// The name of a package, without _decrypted
QString titleOf(const QString& file);

// Whether a package is decrypted and decompressed
bool isReady(const std::filesystem::path& path);

// All packages in a folder that can have assets, by name. If one is there twice, only the decrypted file
QFileInfoList assetPackagesIn(const QString& folder);

// The Core UPKs in a folder, or nothing if they are not all decrypted and decompressed
std::vector<std::filesystem::path> readyCorePackagesIn(const QString& folder);

// Startup in a folder, or an empty path if it is not decrypted and decompressed
std::filesystem::path readyStartupIn(const QString& folder);

// Those of the folders that have .tfc files, and the game's
std::vector<std::filesystem::path> textureCachesIn(const QStringList& folders);

}
