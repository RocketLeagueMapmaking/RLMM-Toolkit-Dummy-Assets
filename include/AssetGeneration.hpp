#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThread>

#include <filesystem>
#include <memory>
#include <vector>

#include "Converter.hpp"

// Generates packages in the background, and writes report.txt. It does not use widgets, so it also works without the tab.
//
// Use it on one thread that has an event loop, such as the UI thread. The signals come from the worker, except for the first
// and the last one. The index is that of the package in the list given to start().
class AssetGeneration : public QObject {
    Q_OBJECT
public:
    struct Input {
        std::vector<std::filesystem::path> declarations;    // The Core UPKs, decrypted and decompressed
        std::filesystem::path startup;                      // Can be empty
        QStringList packages;
        QString output;
        dummyassets::Options options;
    };

    explicit AssetGeneration(QObject* parent = nullptr);
    ~AssetGeneration();    // Cancels, and waits for the thread to end

    void start(const Input& input);    // finished() follows
    void cancel();                     // Does not wait, finished() still follows
    bool isRunning() const { return mIsRunning; }

signals:
    void started(int count);
    void packageStarted(int index, const QString& title);
    void packageFinished(int index, const QString& result, bool isFailed);
    void finished(int generatedCount, const QString& summary, bool isCanceled);

private:
    struct Result {
        int generatedCount = 0;
        QString summary;
        bool isCanceled = false;
    };

    void generate(const Input& input, Result& result);

    bool mIsRunning = false;
    std::unique_ptr<QThread> mWorker;
};
