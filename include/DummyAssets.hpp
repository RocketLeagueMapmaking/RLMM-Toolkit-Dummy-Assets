#pragma once

#include <QObject>
#include <QVariantMap>

#include <memory>

#include "RLMMInterface.hpp"

class AssetGeneration;
class DummyAssetsWidget;

// What RLMM Toolkit loads. RLMMInterface.hpp explains when it calls what.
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

private:
    // These only exist between start() and stop(). The widget uses the generation.
    std::unique_ptr<AssetGeneration> mGeneration;
    std::unique_ptr<DummyAssetsWidget> mWidget;
};
