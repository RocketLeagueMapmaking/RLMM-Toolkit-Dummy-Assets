#include "DummyAssetsWidget.hpp"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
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
#include <iterator>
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

const int CATEGORIES_PER_ROW = 8;

struct Quality {
    const char *name, *description;
    int maxVertices, maxTexture;    // See dummyassets::Options
};
const Quality QUALITIES[] = {
    { "Name Only", "Invisible meshes with their materials, and textures without pixels", dummyassets::NO_FACES, dummyassets::NO_PIXELS },
    { "Bounding Box", "Meshes are boxes, and textures are one pixel of their average color", dummyassets::BOXES, 1 },
    { "Simplified", "Meshes have at most 256 vertices, and textures at most 64 pixels per side", 256, 64 },
    { "Full Quality", "Complete meshes and the largest textures available", dummyassets::UNLIMITED, dummyassets::UNLIMITED },
    { "Custom", "Select the limits", 256, 64 },
};
const int CUSTOM_QUALITY = int(std::size(QUALITIES)) - 1;
const int DEFAULT_QUALITY = 2;

const int VERTEX_LIMITS[] = { dummyassets::NO_FACES, dummyassets::BOXES, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, dummyassets::UNLIMITED };
const int TEXTURE_LIMITS[] = { dummyassets::NO_PIXELS, 1, 16, 32, 64, 128, 256, 512, 1024, 2048, dummyassets::UNLIMITED };
const int PACKAGE_TEXTURE_SIZE = 64;    // The game stores larger versions of most textures in .tfc files

const int INSPECTION_INTERVAL = 200;    // Milliseconds between updates of the progress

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

// Where Rocket League has its packages and textures: as selected in RLUPKTool, and in the toolkit
QStringList gameFolders() {
    QStringList folders = { QSettings("RLMM", "RLUPKTool").value("folder").toString() };
    if (const QString game = QSettings("RLMM", "RLMMToolkit").value("rocketLeaguePath").toString(); !game.isEmpty()) {
        folders.append(QDir(game).filePath("TAGame/CookedPCConsole"));
    }
    return folders;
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

bool isReady(const std::filesystem::path& path) {
    return !path.empty() && dummyassets::checkPackage(path) == dummyassets::PackageState::Ready;
}

// The Core UPKs in a folder, or nothing if they are not all decrypted and decompressed
std::vector<std::filesystem::path> findReadyCorePackages(const QString& folder) {
    if (folder.isEmpty()) {
        return {};    // That would be the current folder
    }
    const std::vector<std::filesystem::path> paths = dummyassets::findCorePackages(QFileInfo(folder).filesystemFilePath());
    return std::all_of(paths.begin(), paths.end(), isReady) ? paths : std::vector<std::filesystem::path>();
}

QString sentence(QString text) {
    return text.isEmpty() ? text : text.replace(0, 1, text[0].toUpper());
}

QString titleOf(const QString& file) {
    return QString::fromStdString(dummyassets::Package::titleOf(QFileInfo(file).filesystemFilePath()));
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

DummyAssetsWidget::DummyAssetsWidget(QWidget* parent) :
    QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(createPackagesBox(), 1);
    layout->addWidget(createOutputBox());

    connect(this, &DummyAssetsWidget::packageStarted, this, &DummyAssetsWidget::onPackageStarted);
    connect(this, &DummyAssetsWidget::packageFinished, this, &DummyAssetsWidget::onPackageFinished);
    connect(this, &DummyAssetsWidget::packagesInspected, this, [this](int count, int total) {
        if (mInspection && mRunning.isEmpty()) {
            mEstimate.setText(QString("Estimating output size... %L1 of %L2").arg(count).arg(total));
        }
        });

    refresh();
}

// Uninstalling a plugin deletes its widget while the toolkit keeps running, so stop everything
// that still uses the widget here.
DummyAssetsWidget::~DummyAssetsWidget() {
    for (QThread* thread : { mWorker.get(), mInspector.get() }) {
        if (thread) {
            thread->requestInterruption();
            thread->wait();
        }
    }
}

void DummyAssetsWidget::refresh() {
    if (!mRunning.isEmpty()) {
        return;
    }

    listPackages();
    findDeclarations();
    findTextureCaches();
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
    mStartup.clear();
    for (const QString& folder : { mFolderEdit.text(), decryptedPackagesFolder(), dummyClassesFolder() }) {
        if (mDeclarations.empty()) {
            mDeclarations = findReadyCorePackages(folder);
        }
        if (mStartup.empty() && !folder.isEmpty()) {
            const std::filesystem::path startup = dummyassets::findPackage(QFileInfo(folder).filesystemFilePath(), "Startup");
            mStartup = isReady(startup) ? startup : std::filesystem::path();
        }
    }
}

// Packages that were already listed stay checked and keep their results.
void DummyAssetsWidget::findTextureCaches() {
    mTextureCaches.clear();
    for (const QString& folder : QStringList(mFolderEdit.text()) + gameFolders()) {
        if (!folder.isEmpty() && !QDir(folder).entryList({ "*.tfc" }, QDir::Files).isEmpty()) {
            mTextureCaches.push_back(QFileInfo(folder).filesystemFilePath());
        }
    }
}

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
        const bool hasNoAssets = dummyassets::isScriptPackage(title.toStdString()) && !dummyassets::isCombinedPackage(title.toStdString());
        if (hasNoAssets || isIgnored(title) || title.contains("RefShaderCache")
            || (title == file.completeBaseName() && decrypted.contains(title.toLower()))) {
            continue;
        }
        if (const auto it = mInspected.constFind(file.absoluteFilePath());
            it != mInspected.constEnd() && (it->size != file.size() || it->modified != file.lastModified())) {
            mInspected.erase(it);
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

    mStatus.setWordWrap(true);
    mEstimate.setToolTip("Usually too high, to be on the safe side");
    auto* state = new QHBoxLayout();
    state->addWidget(&mStatus, 1);
    state->addWidget(&mEstimate);

    auto* box = new QGroupBox("Output");
    auto* layout = new QVBoxLayout(box);
    layout->addLayout(createFolderRow(mOutputEdit, mOutputButton));
    layout->addLayout(createQualityRow());
    layout->addLayout(work);
    layout->addLayout(state);
    return box;
}

QHBoxLayout* DummyAssetsWidget::createQualityRow() {
    auto* presets = new QHBoxLayout();
    presets->setSpacing(0);
    for (const Quality& quality : QUALITIES) {
        auto* button = new QPushButton(quality.name);
        button->setCheckable(true);
        button->setToolTip(quality.description);
        connect(button, &QPushButton::clicked, this, [this, index = int(mQualityButtons.size())]() { selectQuality(index); });
        presets->addWidget(button);
        mQualityButtons.append(button);
    }
    presets->addStretch(1);

    for (const int limit : VERTEX_LIMITS) {
        mMaxVertices.addItem(limit == dummyassets::NO_FACES ? QString("None")
            : limit == dummyassets::BOXES ? QString("Box")
            : limit == dummyassets::UNLIMITED ? QString("All") : QString::number(limit), limit);
    }
    for (const int limit : TEXTURE_LIMITS) {
        mMaxTexture.addItem(limit == dummyassets::NO_PIXELS ? QString("None")
            : limit == dummyassets::UNLIMITED ? QString("All") : QString("%1 px").arg(limit), limit);
    }
    mMaxVertices.setToolTip("Maximum number of vertices per mesh. Meshes with more are simplified");
    mMaxTexture.setToolTip("Maximum length of the longer side of a texture. Textures are never enlarged");
    // Only the user can change them for Custom, because presets are set without signals
    connect(&mMaxVertices, &QComboBox::currentIndexChanged, this, [this]() {
        settings().setValue("maxVertices", mMaxVertices.currentData());
        mSummary.clear();
        updateState();
        });
    connect(&mMaxTexture, &QComboBox::currentIndexChanged, this, [this]() {
        settings().setValue("maxTextureSize", mMaxTexture.currentData());
        mSummary.clear();
        updateState();
        });

    auto* row = new QHBoxLayout();
    row->setSpacing(3);    // Fits into the toolkit's default width
    row->addLayout(presets, 1);
    row->addWidget(new QLabel("Max vertices"));
    row->addWidget(&mMaxVertices);
    row->addWidget(new QLabel("Max texture"));
    row->addWidget(&mMaxTexture);

    // By name, so that presets can be added later
    const QString saved = settings().value("quality").toString();
    int index = DEFAULT_QUALITY;
    for (int i = 0; i < mQualityButtons.size(); ++i) {
        if (saved == QUALITIES[i].name) {
            index = i;
        }
    }
    selectQuality(index);
    return row;
}

void DummyAssetsWidget::selectQuality(int index) {
    if (index != mQuality) {
        mSummary.clear();    // It is about the quality before
    }
    mQuality = index;
    settings().setValue("quality", QUALITIES[index].name);
    for (int i = 0; i < mQualityButtons.size(); ++i) {
        mQualityButtons[i]->setChecked(i == index);
        mQualityButtons[i]->setDefault(i == index);    // The toolkit makes these green
    }

    // The limits of the preset are displayed, but can only be changed for Custom
    int maxVertices = QUALITIES[index].maxVertices, maxTexture = QUALITIES[index].maxTexture;
    if (index == CUSTOM_QUALITY) {
        maxVertices = settings().value("maxVertices", maxVertices).toInt();
        maxTexture = settings().value("maxTextureSize", maxTexture).toInt();
    }
    {
        const QSignalBlocker vertices(mMaxVertices), texture(mMaxTexture);
        mMaxVertices.setCurrentIndex(qMax(0, mMaxVertices.findData(maxVertices)));
        mMaxTexture.setCurrentIndex(qMax(0, mMaxTexture.findData(maxTexture)));
    }
    updateState();
}

dummyassets::Options DummyAssetsWidget::options() const {
    dummyassets::Options options;
    options.maxVertices = mMaxVertices.currentData().toInt();
    options.maxTexture = mMaxTexture.currentData().toInt();
    options.textureCaches = mTextureCaches;
    return options;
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
    const std::filesystem::path startup = mStartup;
    const QString output = mOutputEdit.text();
    const dummyassets::Options options = this->options();
    auto result = std::make_shared<QString>();
    // Must not touch widgets
    mWorker.reset(QThread::create([this, declarations, startup, files, output, options, result]() {
        try {
            dummyassets::Generator generator(declarations, startup);
            qCInfo(pluginLog).noquote() << "Class declarations read from"
                << QDir::toNativeSeparators(QString::fromStdWString(declarations.front().parent_path().wstring()));
            for (const std::string& failure : generator.failures()) {
                qCWarning(pluginLog).noquote() << "Failed to read:" << QString::fromStdString(failure);
            }

            QString report = QString("Dummy Assets %1, %2\n\n").arg(PluginManifest::VERSION, QDateTime::currentDateTime().toString(Qt::ISODate));
            int generated = 0;
            QStringList saved;    // Names in lower case
            bool hasProblems = !generator.failures().empty();
            for (int i = 0; i < files.size() && !QThread::currentThread()->isInterruptionRequested(); ++i) {
                emit packageStarted(i);
                try {
                    const std::filesystem::path file = QFileInfo(files[i]).filesystemFilePath();
                    // If it is not ready, generate() says why
                    const std::string title = titleOf(files[i]).toStdString();
                    const bool isSplit = dummyassets::isCombinedPackage(title) && isReady(file);
                    Total total;
                    const auto onPackage = [&](const dummyassets::GeneratedPackage& package) {
                        if (!package.data.empty()) {
                            const QString folder = isSplit ? folderOfPart(QString::fromStdString(package.title)) : folderOf(titleOf(files[i]));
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
                        generator.split(title, options, onPackage);
                    }
                    else {
                        onPackage(generator.generate(file, options));
                    }
                    generated += total.packages > 0;
                    emit packageFinished(i, total.text());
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
                *result += "\nRemoved objects shown in " + QDir::toNativeSeparators(QDir(output).filePath(REPORT_FILE));
            }
            if (!duplicates.isEmpty()) {
                *result += "\nSome packages exist in more than one folder and are listed in " + QString(REPORT_FILE);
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

// ---------- estimated size ----------

// Packages are inspected in the background once they are checked. After that, changes of the quality only take a moment.
void DummyAssetsWidget::updateEstimate() {
    if (!mRunning.isEmpty()) {
        return;
    }
    const dummyassets::Options options = this->options();
    dummyassets::TextureCaches caches(options.textureCaches);
    std::uint64_t size = 0;
    QStringList missing;
    const QList<QTreeWidgetItem*> items = checkedPackages();
    for (const QTreeWidgetItem* item : items) {
        const QString file = item->data(PackageColumn, FILE_ROLE).toString();
        if (const auto it = mInspected.constFind(file); it != mInspected.constEnd()) {
            size += dummyassets::estimateSize(it->content, options, caches);
        }
        else {
            missing.append(file);
        }
    }

    if (mInspection) {
        mInspector->requestInterruption();    // What to inspect can have changed. Continues when the thread has finished
    }
    if (missing.isEmpty()) {
        mEstimate.setText(items.isEmpty() ? QString() : "Estimated output size: " + QLocale().formattedDataSize(qint64(size), 1));
    }
    else if (!mInspection) {
        startInspection(missing, int(items.size()));
    }
}

void DummyAssetsWidget::startInspection(const QStringList& files, int total) {
    if (mInspector) {
        mInspector->wait();    // It can need a moment after its last signal
    }
    else {
        mEstimate.setText("Estimating output size...");
    }
    mInspection = std::make_shared<QHash<QString, Inspected>>();
    // Must not touch widgets
    std::vector<std::filesystem::path> combined = mDeclarations;    // In the order of the generator
    if (!mStartup.empty()) {
        combined.insert(combined.begin(), mStartup);
    }
    mInspector.reset(QThread::create([this, files, total, combined, results = mInspection]() {
        QElapsedTimer timer;
        timer.start();
        for (const QString& file : files) {
            if (QThread::currentThread()->isInterruptionRequested()) {
                return;
            }
            const QFileInfo info(file);
            Inspected inspected{ info.size(), info.lastModified(), {} };
            try {
                const std::string title = titleOf(file).toStdString();
                inspected.content = dummyassets::isCombinedPackage(title) ? dummyassets::inspectSplit(combined, title)
                    : dummyassets::inspect(info.filesystemFilePath());
            }
            catch (const std::exception&) {
                // Nothing can be generated from it either
            }
            results->insert(file, std::move(inspected));
            if (timer.elapsed() > INSPECTION_INTERVAL) {
                timer.restart();
                emit packagesInspected(total - int(files.size()) + int(results->size()), total);
            }
        }
        }));
    connect(mInspector.get(), &QThread::finished, this, &DummyAssetsWidget::onInspectionFinished);
    mInspector->start(QThread::LowPriority);
}

void DummyAssetsWidget::onInspectionFinished() {
    mInspected.insert(*mInspection);
    mInspection.reset();
    updateEstimate();
}

// ---------- state ----------

// Enables what can be used, and says what is missing.
void DummyAssetsWidget::updateState() {
    const bool running = !mRunning.isEmpty();
    for (QWidget* widget : std::initializer_list<QWidget*>{ &mFolderEdit, &mFolderButton, &mCheckButton, &mUncheckButton,
        &mOutputEdit, &mOutputButton }) {
        widget->setEnabled(!running);
    }
    for (QPushButton* button : std::as_const(mQualityButtons)) {
        button->setEnabled(!running);
    }
    mMaxVertices.setEnabled(!running && mQuality == CUSTOM_QUALITY);
    mMaxTexture.setEnabled(!running && mQuality == CUSTOM_QUALITY);
    mCancelButton.setEnabled(running);
    if (running) {
        mGenerateButton.setEnabled(false);
        if (mInspection) {
            mInspector->requestInterruption();    // Do not slow down the generation
            mEstimate.clear();
        }
        return;
    }
    updateEstimate();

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
    QString status = missing.isEmpty() ? mSummary : missing;
    if (status.isEmpty() && mTextureCaches.empty() && mMaxTexture.currentData().toInt() > PACKAGE_TEXTURE_SIZE) {
        status = "Rocket League's .tfc files not found, most textures limited to 64 px. Select the game folder in RLUPKTool";
    }
    mStatus.setText(status);
}
