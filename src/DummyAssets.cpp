#include "DummyAssets.hpp"

#include <QFileInfo>

#include "AssetGeneration.hpp"
#include "DummyAssetsWidget.hpp"
#include "PackageCategories.hpp"
#include "PackageFiles.hpp"
#include "PluginManifest.hpp"
#include "Qualities.hpp"

namespace {

QVariantList toVariants(const QList<QualityLimit>& limits) {
    QVariantList variants;
    for (const QualityLimit& limit : limits) {
        variants.append(QVariantMap{ { "name", limit.name }, { "value", limit.value } });
    }
    return variants;
}

}

DummyAssets::DummyAssets() = default;
DummyAssets::~DummyAssets() = default;

// Edit PluginManifest.hpp instead of this
QVariantMap DummyAssets::manifest() const {
    return {
        { "id", PluginManifest::ID },
        { "title", PluginManifest::TITLE },
        { "author", PluginManifest::AUTHOR },
        { "version", PluginManifest::VERSION },
        { "description", PluginManifest::DESCRIPTION },
        { "website", PluginManifest::WEBSITE },
        { "toolkitVersionMin", PluginManifest::TOOLKIT_VERSION_MIN },
        { "icon", PluginManifest::ICON },
    };
}

QWidget* DummyAssets::start() {
    mGeneration = std::make_unique<AssetGeneration>();
    mWidget = std::make_unique<DummyAssetsWidget>(*mGeneration);

    // After those of the widget, so that it is up to date if another plugin starts the next run right away
    connect(mGeneration.get(), &AssetGeneration::packageFinished, this, [this](int index, const QString& result, bool isFailed) {
        if (!mIsRunning) {
            return;    // The tab's
        }
        if (isFailed) {
            mFailures.append(PackageFiles::titleOf(mPackages[index]) + ": " + result);
        }
        emit generationProgress(index + 1, int(mPackages.size()));
        });
    connect(mGeneration.get(), &AssetGeneration::finished, this, &DummyAssets::finishRun);
    return mWidget.get();
}

void DummyAssets::tabOpened() {
    mWidget->refresh();
}

void DummyAssets::stop() {
    mWidget.reset();
    mGeneration.reset();    // Waits for its thread, but does not report the end of the run
    finishRun(0, "Dummy Assets was closed", true);
}

// ---------- for other plugins ----------

QStringList DummyAssets::categoryNames() const {
    QStringList names;
    for (const PackageCategory& category : packageCategories()) {
        names.append(category.name);
    }
    return names;
}

QStringList DummyAssets::qualityNames() const {
    QStringList names;
    for (const Quality& quality : qualities()) {
        names.append(quality.name);
    }
    names.removeLast();    // Custom
    return names;
}

QVariantMap DummyAssets::qualityLimits(const QString& quality) const {
    if (!qualityNames().contains(quality)) {
        return {};
    }
    const Quality& preset = qualities()[qualityIndex(quality)];
    return { { "maxVertices", preset.maxVertices }, { "maxTexture", preset.maxTexture } };
}

QVariantList DummyAssets::vertexLimits() const {
    return toVariants(::vertexLimits());
}

QVariantList DummyAssets::textureLimits() const {
    return toVariants(::textureLimits());
}

QStringList DummyAssets::packagesIn(const QString& folder, const QStringList& categories) const {
    quint32 wanted = 0;
    for (int i = 0; i < packageCategories().size(); ++i) {
        wanted |= categories.contains(packageCategories()[i].name) ? 1u << i : 0;
    }
    QStringList packages;
    for (const QFileInfo& file : PackageFiles::assetPackagesIn(folder)) {
        if (categoriesOf(PackageFiles::titleOf(file.fileName())) & wanted) {
            packages.append(file.absoluteFilePath());
        }
    }
    return packages;
}

QString DummyAssets::generatePackages(const QStringList& packages, const QString& corePackagesFolder, const QString& outputFolder,
    const QString& quality)
{
    if (!qualityNames().contains(quality)) {
        return "Unknown quality: " + quality;
    }
    const Quality& preset = qualities()[qualityIndex(quality)];
    return generateCustomPackages(packages, corePackagesFolder, outputFolder, preset.maxVertices, preset.maxTexture);
}

QString DummyAssets::generateCustomPackages(const QStringList& packages, const QString& corePackagesFolder, const QString& outputFolder,
    int maxVertices, int maxTexture)
{
    if (!mGeneration) {
        return "Dummy Assets is not running";
    }
    if (mGeneration->isRunning()) {
        return "Dummy Assets is already generating packages";
    }
    if (packages.isEmpty()) {
        return "No packages to generate Dummy Assets from";
    }
    if (outputFolder.isEmpty()) {
        return "An output folder is required";
    }
    if (maxVertices < dummyassets::BOXES || maxTexture < dummyassets::NO_PIXELS) {
        return "Invalid limits";
    }
    AssetGeneration::Input input;
    input.declarations = PackageFiles::readyCorePackagesIn(corePackagesFolder);
    if (input.declarations.empty()) {
        return "Decrypted and decompressed Core UPKs are required";
    }
    input.startup = PackageFiles::readyStartupIn(corePackagesFolder);
    input.packages = packages;
    input.output = outputFolder;
    input.options.maxVertices = maxVertices;
    input.options.maxTexture = maxTexture;
    input.options.textureCaches = PackageFiles::textureCachesIn({ corePackagesFolder });

    mIsRunning = true;
    mPackages = packages;
    mFailures.clear();
    mGeneration->start(input);
    return {};
}

void DummyAssets::cancelGeneration() {
    if (mIsRunning) {
        mGeneration->cancel();
    }
}

void DummyAssets::finishRun(int generatedCount, const QString& summary, bool isCanceled) {
    if (!mIsRunning) {
        return;
    }
    mIsRunning = false;
    const QStringList failures = mFailures;    // A copy, because generatePackages() can be called in response
    emit generationFinished(generatedCount, failures, summary, isCanceled);
}
