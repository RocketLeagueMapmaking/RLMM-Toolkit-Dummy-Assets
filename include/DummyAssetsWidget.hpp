#pragma once

#include <QComboBox>
#include <QDateTime>
#include <QGroupBox>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QStringList>
#include <QThread>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>

#include <filesystem>
#include <memory>
#include <vector>

#include "Estimate.hpp"

// The content of the plugin's tab: choose packages, and generate dummy assets from them in the background.
class DummyAssetsWidget : public QWidget {
    Q_OBJECT
public:
    explicit DummyAssetsWidget(QWidget* parent = nullptr);
    ~DummyAssetsWidget();

    // Looks for what has changed outside of the plugin. Called every time that the tab is opened
    void refresh();

signals:
    // From the worker. The index is the position in mRunning
    void packageStarted(int index);
    void packageFinished(int index, const QString& result);
    void packagesInspected(int count, int total);

private:
    QGroupBox* createPackagesBox();
    QVBoxLayout* createCategoryButtons();
    QGroupBox* createOutputBox();
    QHBoxLayout* createQualityRow();

    void findDeclarations();
    void findTextureCaches();

    void listPackages();
    void applyFilter();
    void setAllChecked(bool checked);
    QList<QTreeWidgetItem*> checkedPackages() const;

    void onGenerateClicked();
    void onPackageStarted(int index);
    void onPackageFinished(int index, const QString& result);
    void onGenerationFinished(const QString& result);

    void selectQuality(int index);
    dummyassets::Options options() const;

    void updateEstimate();
    void startInspection(const QStringList& files, int total);
    void onInspectionFinished();

    void updateState();

    // Packages
    QLineEdit mFolderEdit;
    QPushButton mFolderButton;
    QLineEdit mFilterEdit;
    QPushButton mCheckButton;
    QPushButton mUncheckButton;
    QList<QPushButton*> mCategoryButtons;
    QTreeWidget mPackages;
    std::vector<std::filesystem::path> mDeclarations;    // The Core UPKs. Empty if they were not found
    std::filesystem::path mStartup;    // Contains packages without a file of their own. Empty if it was not found
    std::vector<std::filesystem::path> mTextureCaches;    // The folders with .tfc files

    // Output
    QLineEdit mOutputEdit;
    QPushButton mOutputButton;
    QList<QPushButton*> mQualityButtons;
    int mQuality = -1;    // The position in QUALITIES
    QComboBox mMaxVertices;
    QComboBox mMaxTexture;
    QPushButton mGenerateButton;
    QPushButton mCancelButton;
    QProgressBar mProgress;
    QLabel mStatus;
    QLabel mEstimate;

    // Work in the background
    std::unique_ptr<QThread> mWorker;
    QList<QTreeWidgetItem*> mRunning;    // The packages that are generated. Empty when nothing runs
    QString mSummary;                    // What came out of the last run

    // The contents of packages for the estimated size, by path. They stay the same until the file changes
    struct Inspected {
        qint64 size = 0;
        QDateTime modified;
        dummyassets::PackageContent content;    // Empty if the package cannot be read
    };
    QHash<QString, Inspected> mInspected;
    std::unique_ptr<QThread> mInspector;
    std::shared_ptr<QHash<QString, Inspected>> mInspection;    // The results of the thread. Null when it does not run
};
