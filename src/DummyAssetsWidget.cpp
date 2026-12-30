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

#include <algorithm>
#include <exception>
#include <filesystem>
#include <initializer_list>
#include <utility>
#include <vector>

#include "Generator.hpp"
#include "icons.hpp"
#include "PackageCategories.hpp"
#include "PackageCheck.hpp"
#include "PluginManifest.hpp"

namespace {

// What is logged with this is in the toolkit's log (File > View Log)
Q_LOGGING_CATEGORY(pluginLog, PluginManifest::ID)

enum Column { PackageColumn, SizeColumn, ResultColumn };

// In the package column
const int FILE_ROLE = Qt::UserRole;
const int CATEGORIES_ROLE = Qt::UserRole + 1;

const int CATEGORIES_PER_ROW = 7;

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

// Where the Dummy Classes plugin has its Core UPKs, or an empty string if it was never used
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

// The Core UPKs in a folder, or nothing if they are not all decrypted and decompressed
std::vector<std::filesystem::path> findReadyCorePackages(const QString& folder) {
    if (folder.isEmpty()) {
        return {};    // That would be the current folder
    }
    const std::vector<std::filesystem::path> paths = dummyassets::findCorePackages(QFileInfo(folder).filesystemFilePath());
    const bool isReady = std::all_of(paths.begin(), paths.end(), [](const std::filesystem::path& path) {
        return !path.empty() && dummyassets::checkPackage(path) == dummyassets::PackageState::Ready;
        });
    return isReady ? paths : std::vector<std::filesystem::path>();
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

    listPackages();
    findDeclarations();
    updateState();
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
    layout->addLayout(createCategoryButtons());
    layout->addWidget(&mPackages, 1);
    return box;
}

// Any number of them can be on. Without any, all categories are shown.
QVBoxLayout* DummyAssetsWidget::createCategoryButtons() {
    auto* rows = new QVBoxLayout();
    rows->setSpacing(0);
    QHBoxLayout* row = nullptr;
    for (const PackageCategory& category : packageCategories()) {
        if (mCategoryButtons.size() % CATEGORIES_PER_ROW == 0) {
            row = new QHBoxLayout();
            row->setSpacing(0);
            row->setAlignment(Qt::AlignLeft);
            rows->addLayout(row);
        }
        auto* button = new QPushButton(toolkitIcon(category.icon), category.name);
        button->setCheckable(true);
        connect(button, &QPushButton::toggled, this, [this, button](bool on) {
            button->setDefault(on);    // The toolkit makes these green
            applyFilter();
            });
        row->addWidget(button);
        mCategoryButtons.append(button);
    }
    return rows;
}

// Packages do not contain the types of their arrays, so the generator needs the game's class declarations. They are
// in the Core UPKs, which are usually decrypted already.
void DummyAssetsWidget::findDeclarations() {
    mDeclarations.clear();
    for (const QString& folder : { mFolderEdit.text(), decryptedPackagesFolder(), dummyClassesFolder() }) {
        mDeclarations = findReadyCorePackages(folder);
        if (!mDeclarations.empty()) {
            return;
        }
    }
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
        item->setData(PackageColumn, CATEGORIES_ROLE, categoriesOf(title));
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
    quint32 categories = 0;
    for (int i = 0; i < mCategoryButtons.size(); ++i) {
        if (mCategoryButtons[i]->isChecked()) {
            categories |= 1u << i;
        }
    }

    for (int i = 0; i < mPackages.topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = mPackages.topLevelItem(i);
        const bool nameMatches = item->text(PackageColumn).contains(mFilterEdit.text(), Qt::CaseInsensitive);
        const bool categoryMatches = categories == 0 || (item->data(PackageColumn, CATEGORIES_ROLE).toUInt() & categories);
        item->setHidden(!nameMatches || !categoryMatches);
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
    mStatus.setText("Reading class declarations...");

    if (mWorker) {
        mWorker->wait();    // It can need a moment after its last signal
    }
    const std::vector<std::filesystem::path> declarations = mDeclarations;
    const QString output = mOutputEdit.text();
    dummyassets::Options options;
    options.maxTexture = mTextureSize.currentData().toInt();
    auto result = std::make_shared<QString>();
    // Must not touch widgets
    mWorker.reset(QThread::create([this, declarations, files, output, options, result]() {
        try {
            dummyassets::Generator generator(declarations);
            qCInfo(pluginLog).noquote() << "Class declarations read from"
                << QDir::toNativeSeparators(QString::fromStdWString(declarations.front().parent_path().wstring()));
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
            *result = "Failed to read the class declarations: " + QString::fromUtf8(e.what());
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
    for (QWidget* widget : std::initializer_list<QWidget*>{ &mFolderEdit, &mFolderButton, &mCheckButton, &mUncheckButton,
        &mOutputEdit, &mOutputButton, &mTextureSize }) {
        widget->setEnabled(!running);
    }
    mCancelButton.setEnabled(running);
    if (running) {
        mGenerateButton.setEnabled(false);
        return;
    }

    const int count = int(checkedPackages().size());
    QString missing;
    if (mPackages.topLevelItemCount() == 0) {
        missing = "Select a folder containing packages";
    }
    else if (mDeclarations.empty()) {
        missing = "Class declarations not found. Decrypt the packages in the Core category of RLUPKTool";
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
