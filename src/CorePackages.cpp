#include "CorePackages.hpp"

#include <QFileInfo>

#include <algorithm>

#include "Generator.hpp"
#include "PackageCheck.hpp"

namespace {

CorePackages::State toState(dummyassets::PackageState state) {
    switch (state) {
    case dummyassets::PackageState::Ready:
        return CorePackages::State::Ready;
    case dummyassets::PackageState::Encrypted:
        return CorePackages::State::Encrypted;
    case dummyassets::PackageState::Compressed:
        return CorePackages::State::Compressed;
    case dummyassets::PackageState::Damaged:
        break;
    }
    return CorePackages::State::Damaged;
}

}

void CorePackages::scan(const QString& folder) {
    std::vector<std::filesystem::path> paths(dummyassets::corePackages().size());
    if (!folder.isEmpty()) {    // That would be the current folder
        paths = dummyassets::findCorePackages(QFileInfo(folder).filesystemFilePath());
    }

    mPackages.clear();
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const State state = paths[i].empty() ? State::Missing : toState(dummyassets::checkPackage(paths[i]));
        mPackages.append({ QString::fromStdString(dummyassets::corePackages()[i]), paths[i], state });
    }
}

std::vector<std::filesystem::path> CorePackages::paths() const {
    std::vector<std::filesystem::path> paths;
    for (const Package& package : mPackages) {
        paths.push_back(package.path);
    }
    return paths;
}

bool CorePackages::isReady() const {
    return !mPackages.isEmpty() && std::all_of(mPackages.begin(), mPackages.end(), [](const Package& package) {
        return package.state == State::Ready;
        });
}
