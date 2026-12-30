#include "PackageFiles.hpp"

#include <QDir>
#include <QSet>
#include <QSettings>

#include <algorithm>

#include "Generator.hpp"
#include "PackageCategories.hpp"
#include "PackageCheck.hpp"

namespace {

// Where Rocket League has its packages and textures: as selected in RLUPKTool, and in the toolkit
QStringList gameFolders() {
    QStringList folders = { QSettings("RLMM", "RLUPKTool").value("folder").toString() };
    if (const QString game = QSettings("RLMM", "RLMMToolkit").value("rocketLeaguePath").toString(); !game.isEmpty()) {
        folders.append(QDir(game).filePath("TAGame/CookedPCConsole"));
    }
    return folders;
}

}

QString PackageFiles::titleOf(const QString& file) {
    return QString::fromStdString(dummyassets::Package::titleOf(QFileInfo(file).filesystemFilePath()));
}

bool PackageFiles::isReady(const std::filesystem::path& path) {
    return !path.empty() && dummyassets::checkPackage(path) == dummyassets::PackageState::Ready;
}

QFileInfoList PackageFiles::assetPackagesIn(const QString& folder) {
    if (folder.isEmpty()) {
        return {};
    }
    const QFileInfoList files = QDir(folder).entryInfoList({ "*.upk" }, QDir::Files, QDir::Name);
    QSet<QString> decrypted;    // The titles of files that end in _decrypted, which are preferred
    for (const QFileInfo& file : files) {
        const QString title = titleOf(file.fileName());
        if (title != file.completeBaseName()) {
            decrypted.insert(title.toLower());
        }
    }

    QFileInfoList packages;
    for (const QFileInfo& file : files) {
        const QString title = titleOf(file.fileName());
        // The shader cache is not a normal package
        const bool hasNoAssets = dummyassets::isScriptPackage(title.toStdString()) && !dummyassets::isCombinedPackage(title.toStdString());
        if (hasNoAssets || isIgnored(title) || title.contains("RefShaderCache")
            || (title == file.completeBaseName() && decrypted.contains(title.toLower()))) {
            continue;
        }
        packages.append(file);
    }
    return packages;
}

std::vector<std::filesystem::path> PackageFiles::readyCorePackagesIn(const QString& folder) {
    if (folder.isEmpty()) {
        return {};
    }
    const std::vector<std::filesystem::path> paths = dummyassets::findCorePackages(QFileInfo(folder).filesystemFilePath());
    return std::all_of(paths.begin(), paths.end(), isReady) ? paths : std::vector<std::filesystem::path>();
}

std::filesystem::path PackageFiles::readyStartupIn(const QString& folder) {
    if (folder.isEmpty()) {
        return {};
    }
    const std::filesystem::path startup = dummyassets::findPackage(QFileInfo(folder).filesystemFilePath(), "Startup");
    return isReady(startup) ? startup : std::filesystem::path();
}

std::vector<std::filesystem::path> PackageFiles::textureCachesIn(const QStringList& folders) {
    std::vector<std::filesystem::path> caches;
    for (const QString& folder : folders + gameFolders()) {
        if (!folder.isEmpty() && !QDir(folder).entryList({ "*.tfc" }, QDir::Files).isEmpty()) {
            caches.push_back(QFileInfo(folder).filesystemFilePath());
        }
    }
    return caches;
}
