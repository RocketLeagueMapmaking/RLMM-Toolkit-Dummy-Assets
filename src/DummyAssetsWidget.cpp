#include "DummyAssetsWidget.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLocale>
#include <QSettings>
#include <QSignalBlocker>

#include <exception>
#include <initializer_list>
#include <utility>

#include "Generator.hpp"
#include "icons.hpp"
#include "PackageCategories.hpp"
#include "PackageFiles.hpp"
#include "PluginManifest.hpp"
#include "Qualities.hpp"

namespace {

enum Column { PackageColumn, SizeColumn, ResultColumn };

// In the package column
const int FILE_ROLE = Qt::UserRole;
const int CATEGORIES_ROLE = Qt::UserRole + 1;

const int CATEGORIES_PER_ROW = 8;

const char* const CUSTOM_QUALITY = "Custom";
const char* const DEFAULT_QUALITY = "Simplified";

const int VERTEX_LIMITS[] = { dummyassets::NO_FACES, dummyassets::BOXES, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, dummyassets::UNLIMITED };
const int TEXTURE_LIMITS[] = { dummyassets::NO_PIXELS, 1, 16, 32, 64, 128, 256, 512, 1024, 2048, dummyassets::UNLIMITED };
const int PACKAGE_TEXTURE_SIZE = 64;    // The game stores larger versions of most textures in .tfc files

const int INSPECTION_INTERVAL = 200;    // Milliseconds between updates of the progress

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

}

DummyAssetsWidget::DummyAssetsWidget(AssetGeneration& generation, QWidget* parent) :
    QWidget(parent),
    mGeneration(generation)
{
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(createPackagesBox(), 1);
    layout->addWidget(createOutputBox());

    connect(&mGeneration, &AssetGeneration::started, this, &DummyAssetsWidget::onGenerationStarted);
    connect(&mGeneration, &AssetGeneration::packageStarted, this, &DummyAssetsWidget::onPackageStarted);
    connect(&mGeneration, &AssetGeneration::packageFinished, this, &DummyAssetsWidget::onPackageFinished);
    connect(&mGeneration, &AssetGeneration::finished, this, [this](int, const QString& summary) { onGenerationFinished(summary); });
    connect(this, &DummyAssetsWidget::packagesInspected, this, [this](int count, int total) {
        if (mInspection && !mGeneration.isRunning()) {
            mEstimate.setText(QString("Estimating output size... %L1 of %L2").arg(count).arg(total));
        }
        });

    refresh();
}

// Uninstalling a plugin deletes its widget while the toolkit keeps running, so stop everything
// that still uses the widget here.
DummyAssetsWidget::~DummyAssetsWidget() {
    if (mInspector) {
        mInspector->requestInterruption();
        mInspector->wait();
    }
}

void DummyAssetsWidget::refresh() {
    if (mGeneration.isRunning()) {
        return;
    }

    listPackages();
    findDeclarations();
    mTextureCaches = PackageFiles::textureCachesIn({ mFolderEdit.text() });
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
            mDeclarations = PackageFiles::readyCorePackagesIn(folder);
        }
        if (mStartup.empty()) {
            mStartup = PackageFiles::readyStartupIn(folder);
        }
    }
}

// Packages that were already listed stay checked and keep their results.
void DummyAssetsWidget::listPackages() {
    if (mFolderEdit.text().isEmpty()) {
        mFolderEdit.setText(decryptedPackagesFolder());
    }

    QHash<QString, std::pair<Qt::CheckState, QString>> previous;    // By path
    for (int i = 0; i < mPackages.topLevelItemCount(); ++i) {
        const QTreeWidgetItem* item = mPackages.topLevelItem(i);
        previous.insert(item->toolTip(PackageColumn), { item->checkState(PackageColumn), item->text(ResultColumn) });
    }

    QList<QTreeWidgetItem*> items;
    for (const QFileInfo& file : PackageFiles::assetPackagesIn(mFolderEdit.text())) {
        const QString title = PackageFiles::titleOf(file.fileName());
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
        mGeneration.cancel();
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
    for (const Quality& quality : qualities()) {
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
    const int saved = qualityIndex(settings().value("quality").toString());
    selectQuality(saved >= 0 ? saved : qualityIndex(DEFAULT_QUALITY));
    return row;
}

void DummyAssetsWidget::selectQuality(int index) {
    if (index != mQuality) {
        mSummary.clear();    // It is about the quality before
    }
    mQuality = index;
    settings().setValue("quality", qualities()[index].name);
    for (int i = 0; i < mQualityButtons.size(); ++i) {
        mQualityButtons[i]->setChecked(i == index);
        mQualityButtons[i]->setDefault(i == index);    // The toolkit makes these green
    }

    // The limits of the preset are displayed, but can only be changed for Custom
    int maxVertices = qualities()[index].maxVertices, maxTexture = qualities()[index].maxTexture;
    if (isCustomQuality()) {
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

bool DummyAssetsWidget::isCustomQuality() const {
    return qualities()[mQuality].name == CUSTOM_QUALITY;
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

    AssetGeneration::Input input;
    input.declarations = mDeclarations;
    input.startup = mStartup;
    input.packages = files;
    input.output = mOutputEdit.text();
    input.options = options();
    mGeneration.start(input);
}

// Other plugins can also generate packages. Then the list does not show which ones.
void DummyAssetsWidget::onGenerationStarted(int count) {
    mProgress.setRange(0, count);
    mProgress.setValue(0);
    updateState();
    mStatus.setText("Reading class declarations...");
}

void DummyAssetsWidget::onPackageStarted(int index, const QString& title) {
    if (!mRunning.isEmpty()) {
        mRunning[index]->setText(ResultColumn, "Generating...");
    }
    mStatus.setText("Generating " + title + "...");
}

void DummyAssetsWidget::onPackageFinished(int index, const QString& result) {
    if (!mRunning.isEmpty()) {
        mRunning[index]->setText(ResultColumn, result);
    }
    mProgress.setValue(index + 1);
}

void DummyAssetsWidget::onGenerationFinished(const QString& summary) {
    for (QTreeWidgetItem* item : mRunning) {
        if (item->text(ResultColumn) == QUEUED) {
            item->setText(ResultColumn, CANCELED);
        }
    }
    mRunning.clear();
    mSummary = summary;
    updateState();
}

// ---------- estimated size ----------

// Packages are inspected in the background once they are checked. After that, changes of the quality only take a moment.
void DummyAssetsWidget::updateEstimate() {
    if (mGeneration.isRunning()) {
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
                const std::string title = PackageFiles::titleOf(file).toStdString();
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
    const bool running = mGeneration.isRunning();
    for (QWidget* widget : std::initializer_list<QWidget*>{ &mFolderEdit, &mFolderButton, &mCheckButton, &mUncheckButton,
        &mOutputEdit, &mOutputButton }) {
        widget->setEnabled(!running);
    }
    for (QPushButton* button : std::as_const(mQualityButtons)) {
        button->setEnabled(!running);
    }
    mMaxVertices.setEnabled(!running && isCustomQuality());
    mMaxTexture.setEnabled(!running && isCustomQuality());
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
