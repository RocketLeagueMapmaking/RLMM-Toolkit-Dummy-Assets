#include "DummyAssetsWidget.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QHBoxLayout>
#include <QLocale>
#include <QLoggingCategory>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <exception>
#include <filesystem>
#include <initializer_list>
#include <utility>
#include <vector>

#include "Generator.hpp"
#include "PluginManifest.hpp"

namespace {

// What is logged with this is in the toolkit's log (File > View Log)
Q_LOGGING_CATEGORY(pluginLog, PluginManifest::ID)

enum Column { PackageColumn, SizeColumn, ResultColumn };

const int FILE_ROLE = Qt::UserRole;    // In the package column: the name of the file

const int TEXTURE_SIZES[] = { 64, 128, 256, 512, 1024 };
const int DEFAULT_TEXTURE_SIZE = 128;

const char* const REPORT_FILE = "report.txt";
const char* const QUEUED = "Queued";
const char* const CANCELED = "Canceled";

// Not next to the DLL, because the toolkit deletes that folder when it updates the plugin.
QSettings settings() {
    return QSettings("RLMM", PluginManifest::ID);
}

// Where RLUPKTool saves decrypted packages, or an empty string if it was never used
QString decryptedPackagesFolder() {
    return QSettings("RLMM", "RLUPKTool").value("output").toString();
}

// The Core UPKs that the Dummy Classes plugin uses, or an empty string if it was never used
QString dummyClassesFolder() {
    return QSettings("RLMM", "DummyClasses").value("packages").toString();
}

// A folder that can be typed or browsed for
QHBoxLayout* createFolderRow(QLineEdit& edit, QPushButton& button) {
    auto* icon = new IconLabel("file/folder");
    icon->setToolTip("Folder");
    button.setText("Browse...");

    auto* row = new QHBoxLayout();
    row->addWidget(icon);
    row->addWidget(&edit, 1);
    row->addWidget(&button);
    return row;
}

// The icon and the tooltip for a package
std::pair<QString, QString> describe(CorePackages::State state) {
    switch (state) {
    case CorePackages::State::Ready:
        return { "shape/check-tick", "Ready" };
    case CorePackages::State::Encrypted:
        return { "action/lock", "Encrypted" };
    case CorePackages::State::Compressed:
        return { "misc/warning", "Compressed" };
    case CorePackages::State::Damaged:
        return { "misc/warning", "Invalid" };
    case CorePackages::State::Missing:
        break;
    }
    return { "action/close", "Missing" };
}

QString sentence(QString text) {
    return text.isEmpty() ? text : text.replace(0, 1, text[0].toUpper());
}

QString titleOf(const QString& file) {
    return QString::fromStdString(dummyassets::Package::titleOf(QFileInfo(file).filesystemFilePath()));
}

// For the result column
QString resultOf(const dummyassets::GeneratedPackage& package) {
    if (package.data.empty()) {
        return "No assets";
    }
    QString result = QString("%1, %L2 objects").arg(QLocale().formattedDataSize(qint64(package.data.size()), 1)).arg(package.objectCount());
    if (!package.report.problems.empty()) {
        result += QString(", %L1 read errors").arg(package.report.problems.size());
    }
    return result;
}

bool saveReport(const QString& folder, const QString& report) {
    QSaveFile file(QDir(folder).filePath(REPORT_FILE));
    return file.open(QIODevice::WriteOnly | QIODevice::Text) && file.write(report.toUtf8()) >= 0 && file.commit();
}

}

DummyAssetsWidget::DummyAssetsWidget(QWidget* parent) :
    QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(createCoreBox());
    layout->addWidget(createPackagesBox(), 1);
    layout->addWidget(createOutputBox());

    connect(this, &DummyAssetsWidget::packageStarted, this, &DummyAssetsWidget::onPackageStarted);
    connect(this, &DummyAssetsWidget::packageFinished, this, &DummyAssetsWidget::onPackageFinished);

    refresh();
}

// Uninstalling a plugin deletes its widget while the toolkit keeps running, so stop everything
// that still uses the widget here.
DummyAssetsWidget::~DummyAssetsWidget() {
    if (mWorker) {
        mWorker->requestInterruption();
        mWorker->wait();
    }
}

void DummyAssetsWidget::refresh() {
    if (!mRunning.isEmpty()) {
        return;
    }

    updateCorePackages();
    listPackages();
    updateState();
}

// ---------- Core UPKs ----------

QGroupBox* DummyAssetsWidget::createCoreBox() {
    mCoreEdit.setPlaceholderText("Folder containing the decrypted and decompressed Core UPKs");
    mCoreEdit.setText(settings().value("corePackages").toString());
    connect(&mCoreEdit, &QLineEdit::editingFinished, this, [this]() {
        settings().setValue("corePackages", mCoreEdit.text());
        refresh();
        });
    connect(&mCoreButton, &QPushButton::clicked, this, [this]() {
        const QString folder = QFileDialog::getExistingDirectory(this, "Select Core UPK Folder", mCoreEdit.text());
        if (!folder.isEmpty()) {
            mCoreEdit.setText(QDir::toNativeSeparators(folder));
            settings().setValue("corePackages", mCoreEdit.text());
            refresh();
        }
        });

    auto* packages = new QHBoxLayout();
    for (int i = 0; i < int(dummyassets::corePackages().size()); ++i) {
        auto* icon = new IconLabel(describe(CorePackages::State::Missing).first);
        auto* label = new QLabel(QString::fromStdString(dummyassets::corePackages()[i]));
        auto* package = new QHBoxLayout();
        package->addWidget(icon);
        package->addWidget(label, 1);
        packages->addLayout(package, 1);
        mCoreIcons.append(icon);
        mCoreLabels.append(label);
    }

    auto* box = new QGroupBox("Core UPKs");
    auto* layout = new QVBoxLayout(box);
    layout->addLayout(createFolderRow(mCoreEdit, mCoreButton));
    layout->addLayout(packages);
    return box;
}

// Shows which of the packages are there, and if they are decrypted and decompressed.
void DummyAssetsWidget::updateCorePackages() {
    for (const QString& folder : { dummyClassesFolder(), decryptedPackagesFolder() }) {
        if (mCoreEdit.text().isEmpty()) {
            mCoreEdit.setText(folder);
        }
    }
    mCorePackages.scan(mCoreEdit.text());
    for (int i = 0; i < mCorePackages.packages().size(); ++i) {
        const CorePackages::Package& package = mCorePackages.packages()[i];
        const auto [icon, text] = describe(package.state);
        const QString path = QDir::toNativeSeparators(QString::fromStdWString(package.path.wstring()));
        const QString tip = path.isEmpty() ? text : text + "\n" + path;
        mCoreIcons[i]->setIcon(icon);
        mCoreIcons[i]->setToolTip(tip);
        mCoreLabels[i]->setToolTip(tip);
    }
}

// ---------- packages ----------

QGroupBox* DummyAssetsWidget::createPackagesBox() {
    mFolderEdit.setPlaceholderText("Folder containing decrypted and decompressed packages");
    mFolderEdit.setText(settings().value("folder").toString());
    connect(&mFolderEdit, &QLineEdit::editingFinished, this, [this]() {
        settings().setValue("folder", mFolderEdit.text());
        refresh();
        });
    connect(&mFolderButton, &QPushButton::clicked, this, [this]() {
        const QString folder = QFileDialog::getExistingDirectory(this, "Select Package Folder", mFolderEdit.text());
        if (!folder.isEmpty()) {
            mFolderEdit.setText(QDir::toNativeSeparators(folder));
            settings().setValue("folder", mFolderEdit.text());
            refresh();
        }
        });

    mFilterEdit.setPlaceholderText("Filter by name");
    mFilterEdit.setClearButtonEnabled(true);
    mCheckButton.setText("Check all");
    mCheckButton.setToolTip("Check all displayed packages");
    mUncheckButton.setText("Uncheck all");
    mUncheckButton.setToolTip("Uncheck all displayed packages");
    connect(&mFilterEdit, &QLineEdit::textChanged, this, &DummyAssetsWidget::applyFilter);
    connect(&mCheckButton, &QPushButton::clicked, this, [this]() { setAllChecked(true); });
    connect(&mUncheckButton, &QPushButton::clicked, this, [this]() { setAllChecked(false); });

    mPackages.setHeaderLabels({ "Package", "Size", "Result" });
    mPackages.setRootIsDecorated(false);
    mPackages.setUniformRowHeights(true);
    mPackages.setColumnWidth(PackageColumn, 320);
    mPackages.setColumnWidth(SizeColumn, 100);
    connect(&mPackages, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem*, int column) {
        if (column == PackageColumn) {
            updateState();
        }
        });

    auto* filter = new QHBoxLayout();
    filter->addWidget(&mFilterEdit, 1);
    filter->addWidget(&mCheckButton);
    filter->addWidget(&mUncheckButton);

    auto* box = new QGroupBox("Packages");
    auto* layout = new QVBoxLayout(box);
    layout->addLayout(createFolderRow(mFolderEdit, mFolderButton));
    layout->addLayout(filter);
    layout->addWidget(&mPackages, 1);
    return box;
}

// Packages that were already listed stay checked and keep their results.
void DummyAssetsWidget::listPackages() {
    if (mFolderEdit.text().isEmpty()) {
        mFolderEdit.setText(decryptedPackagesFolder());
    }
    const QDir folder(mFolderEdit.text());

    QHash<QString, std::pair<Qt::CheckState, QString>> previous;    // By path
    for (int i = 0; i < mPackages.topLevelItemCount(); ++i) {
        const QTreeWidgetItem* item = mPackages.topLevelItem(i);
        previous.insert(item->toolTip(PackageColumn), { item->checkState(PackageColumn), item->text(ResultColumn) });
    }

    // An empty path would be the current folder
    const QFileInfoList files = mFolderEdit.text().isEmpty() ? QFileInfoList() : folder.entryInfoList({ "*.upk" }, QDir::Files, QDir::Name);
    QSet<QString> decrypted;    // The titles of files that end in _decrypted, which are preferred
    for (const QFileInfo& file : files) {
        const QString title = titleOf(file.fileName());
        if (title != file.completeBaseName()) {
            decrypted.insert(title.toLower());
        }
    }

    QList<QTreeWidgetItem*> items;
    for (const QFileInfo& file : files) {
        const QString title = titleOf(file.fileName());
        // The shader cache is not a normal package
        if (dummyassets::isScriptPackage(title.toStdString()) || title.contains("RefShaderCache")
            || (title == file.completeBaseName() && decrypted.contains(title.toLower()))) {
            continue;
        }
        const QString path = QDir::toNativeSeparators(file.absoluteFilePath());
        const auto [checked, result] = previous.value(path, { Qt::Unchecked, QString() });
        auto* item = new QTreeWidgetItem({ title, QLocale().formattedDataSize(file.size(), 1), result });
        item->setCheckState(PackageColumn, checked);
        item->setData(PackageColumn, FILE_ROLE, file.absoluteFilePath());
        item->setToolTip(PackageColumn, path);
        item->setTextAlignment(SizeColumn, Qt::AlignRight | Qt::AlignVCenter);
        items.append(item);
    }

    {
        const QSignalBlocker blocker(mPackages);
        mPackages.clear();
        mPackages.addTopLevelItems(items);
    }
    applyFilter();
}

void DummyAssetsWidget::applyFilter() {
    for (int i = 0; i < mPackages.topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = mPackages.topLevelItem(i);
        item->setHidden(!item->text(PackageColumn).contains(mFilterEdit.text(), Qt::CaseInsensitive));
    }
}

void DummyAssetsWidget::setAllChecked(bool checked) {
    {
        // Otherwise, the state would be updated after every package
        const QSignalBlocker blocker(mPackages);
        for (int i = 0; i < mPackages.topLevelItemCount(); ++i) {
            QTreeWidgetItem* item = mPackages.topLevelItem(i);
            if (!item->isHidden()) {
                item->setCheckState(PackageColumn, checked ? Qt::Checked : Qt::Unchecked);
            }
        }
    }
    mPackages.viewport()->update();
    updateState();
}

QList<QTreeWidgetItem*> DummyAssetsWidget::checkedPackages() const {
    QList<QTreeWidgetItem*> items;
    for (int i = 0; i < mPackages.topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = mPackages.topLevelItem(i);
        if (item->checkState(PackageColumn) == Qt::Checked) {
            items.append(item);
        }
    }
    return items;
}

// ---------- output ----------

QGroupBox* DummyAssetsWidget::createOutputBox() {
    mOutputEdit.setPlaceholderText("Output folder for the generated packages");
    mOutputEdit.setText(settings().value("output").toString());
    connect(&mOutputEdit, &QLineEdit::textChanged, this, [this]() {
        settings().setValue("output", mOutputEdit.text());
        updateState();
        });
    connect(&mOutputButton, &QPushButton::clicked, this, [this]() {
        const QString folder = QFileDialog::getExistingDirectory(this, "Select Output Folder", mOutputEdit.text());
        if (!folder.isEmpty()) {
            mOutputEdit.setText(QDir::toNativeSeparators(folder));
        }
        });

    const int savedSize = settings().value("maxTextureSize", DEFAULT_TEXTURE_SIZE).toInt();
    for (const int size : TEXTURE_SIZES) {
        mTextureSize.addItem(QString("%1 px").arg(size), size);
    }
    mTextureSize.setCurrentIndex(qMax(0, mTextureSize.findData(savedSize)));
    mTextureSize.setToolTip("Longest side of generated textures. Most textures are stored at 64 px in the game's packages, and are not enlarged");
    connect(&mTextureSize, &QComboBox::currentIndexChanged, this, [this]() {
        settings().setValue("maxTextureSize", mTextureSize.currentData());
        });

    mGenerateButton.setText("Generate");
    mGenerateButton.setDefault(true);
    mCancelButton.setText("Cancel");
    mProgress.setFormat("%v / %m");
    connect(&mGenerateButton, &QPushButton::clicked, this, &DummyAssetsWidget::onGenerateClicked);
    connect(&mCancelButton, &QPushButton::clicked, this, [this]() {
        mWorker->requestInterruption();
        mCancelButton.setEnabled(false);
        });

    auto* work = new QHBoxLayout();
    work->addWidget(&mGenerateButton);
    work->addWidget(&mCancelButton);
    work->addWidget(&mProgress, 1);
    work->addWidget(new QLabel("Maximum texture size"));
    work->addWidget(&mTextureSize);

    mStatus.setWordWrap(true);
    auto* box = new QGroupBox("Output");
    auto* layout = new QVBoxLayout(box);
    layout->addLayout(createFolderRow(mOutputEdit, mOutputButton));
    layout->addLayout(work);
    layout->addWidget(&mStatus);
    return box;
}

void DummyAssetsWidget::onGenerateClicked() {
    // Files can have changed since the tab was opened
    refresh();
    if (!mGenerateButton.isEnabled()) {
        return;
    }

    mRunning = checkedPackages();
    QStringList files;
    for (QTreeWidgetItem* item : mRunning) {
        item->setText(ResultColumn, QUEUED);
        files.append(item->data(PackageColumn, FILE_ROLE).toString());
    }
    mProgress.setRange(0, int(files.size()));
    mProgress.setValue(0);
    updateState();
    mStatus.setText("Reading Core UPKs...");

    if (mWorker) {
        mWorker->wait();    // It can need a moment after its last signal
    }
    const std::vector<std::filesystem::path> scripts = mCorePackages.paths();
    const QString output = mOutputEdit.text();
    dummyassets::Options options;
    options.maxTexture = mTextureSize.currentData().toInt();
    auto result = std::make_shared<QString>();
    // Must not touch widgets
    mWorker.reset(QThread::create([this, scripts, files, output, options, result]() {
        try {
            dummyassets::Generator generator(scripts);
            for (const std::string& failure : generator.failures()) {
                qCWarning(pluginLog).noquote() << "Failed to read:" << QString::fromStdString(failure);
            }

            QString report = QString("Dummy Assets %1, %2\n\n").arg(PluginManifest::VERSION, QDateTime::currentDateTime().toString(Qt::ISODate));
            int generated = 0;
            bool hasProblems = !generator.failures().empty();
            for (int i = 0; i < files.size() && !QThread::currentThread()->isInterruptionRequested(); ++i) {
                emit packageStarted(i);
                try {
                    const dummyassets::GeneratedPackage package = generator.generate(QFileInfo(files[i]).filesystemFilePath(), options);
                    if (!package.data.empty()) {
                        dummyassets::save(package, QFileInfo(output).filesystemFilePath());
                        ++generated;
                    }
                    for (const std::string& problem : package.report.problems) {
                        qCWarning(pluginLog).noquote() << "Failed to read:" << QString::fromStdString(package.title + ", " + problem);
                        hasProblems = true;
                    }
                    report += QString::fromStdString(dummyassets::describe(package)) + "\n";
                    emit packageFinished(i, resultOf(package));
                }
                catch (const std::exception& e) {
                    const QString error = sentence(QString::fromUtf8(e.what()));
                    qCWarning(pluginLog).noquote() << "Failed to generate" << titleOf(files[i]) + ":" << error;
                    report += titleOf(files[i]) + "\n  Error: " + error + "\n\n";
                    hasProblems = true;
                    emit packageFinished(i, error);
                }
            }

            *result = QString("Generated %L1 of %L2 packages").arg(generated).arg(files.size());
            if (QThread::currentThread()->isInterruptionRequested()) {
                *result = "Canceled. " + *result;
            }
            qCInfo(pluginLog).noquote() << *result << "in" << QDir::toNativeSeparators(output);
            if (QDir().mkpath(output) && saveReport(output, report)) {
                *result += "\nRemoved objects shown in " + QDir::toNativeSeparators(QDir(output).filePath(REPORT_FILE));
            }
            if (hasProblems) {
                *result += "\nNot everything could be read, see File > View Log";
            }
        }
        catch (const std::exception& e) {
            *result = "Failed to read the Core UPKs: " + QString::fromUtf8(e.what());
            qCWarning(pluginLog).noquote() << *result;
        }
        }));
    connect(mWorker.get(), &QThread::finished, this, [this, result]() { onGenerationFinished(*result); });
    mWorker->start();
}

void DummyAssetsWidget::onPackageStarted(int index) {
    mRunning[index]->setText(ResultColumn, "Generating...");
    mStatus.setText("Generating " + mRunning[index]->text(PackageColumn) + "...");
}

void DummyAssetsWidget::onPackageFinished(int index, const QString& result) {
    mRunning[index]->setText(ResultColumn, result);
    mProgress.setValue(index + 1);
}

void DummyAssetsWidget::onGenerationFinished(const QString& result) {
    for (QTreeWidgetItem* item : mRunning) {
        if (item->text(ResultColumn) == QUEUED) {
            item->setText(ResultColumn, CANCELED);
        }
    }
    mRunning.clear();
    mSummary = result;
    updateState();
}

// ---------- state ----------

// Enables what can be used, and says what is missing.
void DummyAssetsWidget::updateState() {
    const bool running = !mRunning.isEmpty();
    for (QWidget* widget : std::initializer_list<QWidget*>{ &mCoreEdit, &mCoreButton, &mFolderEdit, &mFolderButton, &mCheckButton,
        &mUncheckButton, &mOutputEdit, &mOutputButton, &mTextureSize }) {
        widget->setEnabled(!running);
    }
    mCancelButton.setEnabled(running);
    if (running) {
        mGenerateButton.setEnabled(false);
        return;
    }

    const int count = int(checkedPackages().size());
    QString missing;
    if (!mCorePackages.isReady()) {
        missing = "Decrypted and decompressed Core UPKs are required";
    }
    else if (mPackages.topLevelItemCount() == 0) {
        missing = "Select a folder containing packages";
    }
    else if (count == 0) {
        missing = "Check the packages to generate Dummy Assets from";
    }
    else if (mOutputEdit.text().isEmpty()) {
        missing = "Select an output folder";
    }

    mGenerateButton.setText(count > 0 ? QString("Generate (%L1)").arg(count) : QString("Generate"));
    mGenerateButton.setEnabled(missing.isEmpty());
    mStatus.setText(missing.isEmpty() ? mSummary : missing);
}
