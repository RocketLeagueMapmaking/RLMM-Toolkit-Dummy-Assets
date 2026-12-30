#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <memory>

#include "RLMMInterface.hpp"

class AssetGeneration;
class DummyAssetsWidget;

// What RLMM Toolkit loads. RLMMInterface.hpp explains when it calls what.
//
// Other plugins can use everything that is Q_INVOKABLE and the signals, on the UI thread. They only know this as a
// QObject, and find these by name. So do not rename them, and do not change their parameters.
class DummyAssets : public QObject, public RLMMInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID RLMMInterface_iid)
    Q_INTERFACES(RLMMInterface)

public:
    DummyAssets();
    ~DummyAssets();

    QVariantMap manifest() const override;
    QWidget* start() override;
    void tabOpened() override;
    void stop() override;

    // The categories of the filter, such as Maps
    Q_INVOKABLE QStringList categoryNames() const;

    // The quality presets, without Custom
    Q_INVOKABLE QStringList qualityNames() const;

    // The files in a folder that belong to at least one of the categories and can have assets. This also works for the game's
    // own folder, to determine which packages need to be decrypted.
    Q_INVOKABLE QStringList packagesIn(const QString& folder, const QStringList& categories) const;

    // Generates packages in the background, sorted into subfolders of the output folder. The Core UPKs and Startup are read from
    // their own folder, and all packages have to be decrypted and decompressed. Returns why it cannot start, or an empty
    // string. In that case, generationFinished() follows. There is only one run at a time, including that of the tab.
    Q_INVOKABLE QString generatePackages(const QStringList& packages, const QString& corePackagesFolder, const QString& outputFolder,
        const QString& quality);

    // Does not wait, generationFinished() still follows. Does not cancel what the tab generates.
    Q_INVOKABLE void cancelGeneration();

signals:
    // Only for generatePackages(), not for the tab
    void generationProgress(int finishedCount, int count);

    // The failures have the name of the package and the reason. The summary has more than one line
    void generationFinished(int generatedCount, const QStringList& failures, const QString& summary, bool isCanceled);

private:
    void finishRun(int generatedCount, const QString& summary, bool isCanceled);

    // These only exist between start() and stop(). The widget uses the generation.
    std::unique_ptr<AssetGeneration> mGeneration;
    std::unique_ptr<DummyAssetsWidget> mWidget;

    // The run that generatePackages() started
    bool mIsRunning = false;
    QStringList mPackages;
    QStringList mFailures;
};
