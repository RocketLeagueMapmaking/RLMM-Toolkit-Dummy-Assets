#pragma once

#include <QComboBox>
#include <QGroupBox>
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

private:
    QGroupBox* createPackagesBox();
    QVBoxLayout* createCategoryButtons();
    QGroupBox* createOutputBox();

    void findDeclarations();

    void listPackages();
    void applyFilter();
    void setAllChecked(bool checked);
    QList<QTreeWidgetItem*> checkedPackages() const;

    void onGenerateClicked();
    void onPackageStarted(int index);
    void onPackageFinished(int index, const QString& result);
    void onGenerationFinished(const QString& result);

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

    // Output
    QLineEdit mOutputEdit;
    QPushButton mOutputButton;
    QComboBox mTextureSize;
    QPushButton mGenerateButton;
    QPushButton mCancelButton;
    QProgressBar mProgress;
    QLabel mStatus;

    // Work in the background
    std::unique_ptr<QThread> mWorker;
    QList<QTreeWidgetItem*> mRunning;    // The packages that are generated. Empty when nothing runs
    QString mSummary;                    // What came out of the last run
};
