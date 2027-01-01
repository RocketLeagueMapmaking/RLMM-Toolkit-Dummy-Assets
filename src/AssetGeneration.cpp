#include "AssetGeneration.hpp"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QLoggingCategory>
#include <QSaveFile>

#include <algorithm>
#include <exception>
#include <utility>

#include "Generator.hpp"
#include "PackageCategories.hpp"
#include "PackageFiles.hpp"
#include "PluginManifest.hpp"

namespace {

// What is logged with this is in the toolkit's log (File > View Log)
Q_LOGGING_CATEGORY(pluginLog, PluginManifest::ID)

const char* const REPORT_FILE = "report.txt";

QString sentence(QString text) {
    return text.isEmpty() ? text : text.replace(0, 1, text[0].toUpper());
}

// What was generated from a package. More than one package if it had to be split
struct Total {
    qsizetype packages = 0, objects = 0, problems = 0;
    qint64 size = 0;

    void add(const dummyassets::GeneratedPackage& package) {
        ++packages;
        objects += qsizetype(package.objectCount());
        size += qint64(package.data.size());
    }

    // For the result column
    QString text() const {
        if (packages == 0) {
            return "No assets";
        }
        QString text = QString("%1, %L2 objects").arg(QLocale().formattedDataSize(size, 1)).arg(objects);
        if (packages > 1) {
            text += QString(" in %L1 packages").arg(packages);
        }
        if (problems > 0) {
            text += QString(", %L1 read errors").arg(problems);
        }
        return text;
    }
};

// Packages below the folder by name in lower case
QMultiHash<QString, QString> findPackages(const QString& folder) {
    QMultiHash<QString, QString> files;
    for (QDirIterator it(folder, { "*.upk", "*.udk" }, QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
        const QFileInfo file(it.next());
        files.insert(file.completeBaseName().toLower(), file.absoluteFilePath());
    }
    return files;
}

bool saveReport(const QString& folder, const QString& report) {
    QSaveFile file(QDir(folder).filePath(REPORT_FILE));
    return file.open(QIODevice::WriteOnly | QIODevice::Text) && file.write(report.toUtf8()) >= 0 && file.commit();
}

}

AssetGeneration::AssetGeneration(QObject* parent) :
    QObject(parent)
{
}

AssetGeneration::~AssetGeneration() {
    cancel();
    if (mWorker) {
        mWorker->wait();
    }
}

void AssetGeneration::start(const Input& input) {
    if (mWorker) {
        mWorker->wait();    // It can need a moment after its last signal
    }
    mIsRunning = true;
    auto result = std::make_shared<Result>();
    mWorker.reset(QThread::create([this, input, result]() { generate(input, *result); }));
    connect(mWorker.get(), &QThread::finished, this, [this, result]() {
        mIsRunning = false;
        emit finished(result->generatedCount, result->summary, result->isCanceled);
        });
    emit started(int(input.packages.size()));
    mWorker->start();
}

void AssetGeneration::cancel() {
    if (mWorker) {
        mWorker->requestInterruption();
    }
}

// Runs in the worker.
void AssetGeneration::generate(const Input& input, Result& result) {
    const QStringList& files = input.packages;
    const QString& output = input.output;
    try {
        QStringList titles;
        for (const QString& file : files) {
            titles.append(PackageFiles::titleOf(file));
        }
        const quint32 categories = selectedCategories(titles);
        const QMultiHash<QString, QString> existing = findPackages(output);
        QStringList omitted;
        dummyassets::Generator generator(input.declarations, input.startup, [&](const std::string& title) {
            const QString name = QString::fromStdString(title);
            if (isPartIncluded(name, categories)) {
                return dummyassets::PartUse::Generate;
            }
            omitted.append(name);
            return existing.contains(name) ? dummyassets::PartUse::Refer : dummyassets::PartUse::Omit;
            });
        qCInfo(pluginLog).noquote() << "Class declarations read from"
            << QDir::toNativeSeparators(QString::fromStdWString(input.declarations.front().parent_path().wstring()));
        for (const std::string& failure : generator.failures()) {
            qCWarning(pluginLog).noquote() << "Failed to read:" << QString::fromStdString(failure);
        }

        QString report = QString("Dummy Assets %1, %2\n\n").arg(PluginManifest::VERSION, QDateTime::currentDateTime().toString(Qt::ISODate));
        const bool hasCombined = std::any_of(titles.begin(), titles.end(),
            [](const QString& title) { return dummyassets::isCombinedPackage(title.toStdString()); });
        if (hasCombined && !omitted.isEmpty()) {
            omitted.sort();
            report += "Not generated from Startup and TAGame, because their categories are not selected\n  " + omitted.join(", ") + "\n\n";
        }
        QStringList saved;    // Names in lower case
        bool hasProblems = !generator.failures().empty();
        for (int i = 0; i < files.size() && !QThread::currentThread()->isInterruptionRequested(); ++i) {
            emit packageStarted(i, PackageFiles::titleOf(files[i]));
            try {
                const std::filesystem::path file = QFileInfo(files[i]).filesystemFilePath();
                // If it is not ready, generate() says why
                const std::string title = PackageFiles::titleOf(files[i]).toStdString();
                const bool isSplit = dummyassets::isCombinedPackage(title) && PackageFiles::isReady(file);
                Total total;
                const auto onPackage = [&](const dummyassets::GeneratedPackage& package) {
                    if (!package.data.empty()) {
                        const QString folder = isSplit ? folderOfPart(QString::fromStdString(package.title)) : folderOf(PackageFiles::titleOf(files[i]));
                        dummyassets::save(package, QFileInfo(output).filesystemFilePath(), QFileInfo(folder).filesystemFilePath());
                        saved.append(QString::fromStdString(package.title).toLower());
                        total.add(package);
                    }
                    for (const std::string& problem : package.report.problems) {
                        qCWarning(pluginLog).noquote() << "Failed to read:" << QString::fromStdString(package.title + ", " + problem);
                        hasProblems = true;
                        ++total.problems;
                    }
                    report += QString::fromStdString(dummyassets::describe(package)) + "\n";
                    return !QThread::currentThread()->isInterruptionRequested();
                };
                if (isSplit) {
                    generator.split(title, input.options, onPackage);
                }
                else {
                    onPackage(generator.generate(file, input.options));
                }
                result.generatedCount += total.packages > 0;
                emit packageFinished(i, total.text(), false);
            }
            catch (const std::exception& e) {
                const QString error = sentence(QString::fromUtf8(e.what()));
                qCWarning(pluginLog).noquote() << "Failed to generate" << PackageFiles::titleOf(files[i]) + ":" << error;
                report += PackageFiles::titleOf(files[i]) + "\n  Error: " + error + "\n\n";
                hasProblems = true;
                emit packageFinished(i, error, true);
            }
        }

        result.summary = QString("Generated %L1 of %L2 packages").arg(result.generatedCount).arg(files.size());
        result.isCanceled = QThread::currentThread()->isInterruptionRequested();
        if (result.isCanceled) {
            result.summary = "Canceled. " + result.summary;
        }
        qCInfo(pluginLog).noquote() << result.summary << "in" << QDir::toNativeSeparators(output);

        const QMultiHash<QString, QString> packages = findPackages(output);
        QStringList duplicates;
        for (const QString& name : std::as_const(saved)) {
            const QStringList paths = packages.values(name);
            for (int i = 0; paths.size() > 1 && i < paths.size(); ++i) {
                duplicates.append(QDir::toNativeSeparators(QDir(output).relativeFilePath(paths[i])));
            }
        }
        if (!duplicates.isEmpty()) {
            report.insert(report.indexOf("\n\n") + 2, "Packages in more than one folder. UDK only finds one with each name\n  "
                + duplicates.join("\n  ") + "\n\n");
            qCWarning(pluginLog).noquote() << "Packages in more than one folder:" << duplicates.join(", ");
        }
        if (QDir().mkpath(output) && saveReport(output, report)) {
            result.summary += "\nRemoved objects shown in " + QDir::toNativeSeparators(QDir(output).filePath(REPORT_FILE));
        }
        if (!duplicates.isEmpty()) {
            result.summary += "\nSome packages exist in more than one folder and are listed in " + QString(REPORT_FILE);
        }
        if (hasProblems) {
            result.summary += "\nNot everything could be read, see File > View Log";
        }
    }
    catch (const std::exception& e) {
        result.summary = "Failed to read the class declarations: " + QString::fromUtf8(e.what());
        qCWarning(pluginLog).noquote() << result.summary;
    }
}
