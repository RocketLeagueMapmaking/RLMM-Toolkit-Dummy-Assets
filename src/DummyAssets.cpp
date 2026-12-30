#include "DummyAssets.hpp"

#include "AssetGeneration.hpp"
#include "DummyAssetsWidget.hpp"
#include "PluginManifest.hpp"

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
    return mWidget.get();
}

void DummyAssets::tabOpened() {
    mWidget->refresh();
}

void DummyAssets::stop() {
    mWidget.reset();
    mGeneration.reset();    // Waits for its thread
}
