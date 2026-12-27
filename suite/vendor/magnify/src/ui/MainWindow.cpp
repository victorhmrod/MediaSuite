#include "MainWindow.h"

#include <algorithm>

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QClipboard>
#include <QCloseEvent>
#include <QGuiApplication>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QDesktopServices>
#include <QUrl>
#include <QSpinBox>
#include <QStatusBar>
#ifdef Q_OS_ANDROID
#include "../../../../src/AndroidSupport.h"
#endif
#include <QTableWidget>
#include <QVBoxLayout>
#include <QVector>
#include <QWidget>
#include <QtConcurrentRun>

#include "AudioEditorDialog.h"
#include "CompressDialog.h"
#include "ConvertDialog.h"
#include "Model3DEditorDialog.h"
#include "DocumentEditorDialog.h"
#include "ImageEditorDialog.h"
#include "PresetManagerDialog.h"
#include "VideoEditorDialog.h"
#include "WatchFoldersDialog.h"
#include "core/ConversionJob.h"
#include "core/FormatRegistry.h"
#include "core/JobManager.h"
#include "engines/archive/ArchiveEngine.h"
#include "engines/document/DocumentEngine.h"
#include "engines/ffmpeg/FFmpegMediaEngine.h"
#include "engines/ffmpeg/FFprobe.h"
#include "engines/ffmpeg/SizeTarget.h"
#include "engines/model3d/Model3DEngine.h"
#include "engines/pdf/PdfEngine.h"
#include "hardware/HardwareAccelerationManager.h"
#include "plugins/PluginManager.h"
#include "watch/WatchFolderManager.h"

using magnify::core::ConversionJob;
using magnify::core::FormatCategory;
using magnify::core::FormatRegistry;
using magnify::core::JobManager;
using magnify::core::JobStatus;
using magnify::hardware::HardwareAccelerationManager;
using magnify::hardware::HardwareVendor;
using magnify::hardware::hardwareVendorToString;
using magnify::watch::WatchFolderManager;
using magnify::watch::WatchRule;

namespace magnify::ui {

namespace {
constexpr int ColumnFile = 0;
constexpr int ColumnFormat = 1;
constexpr int ColumnStatus = 2;
constexpr int ColumnProgress = 3;
constexpr int ColumnEta = 4;

constexpr int RoleCategory = Qt::UserRole + 1;
constexpr int RoleJobId = Qt::UserRole + 2; // ConversionJob::id(), stored on the File column's item
constexpr int RoleInsertOrder = Qt::UserRole + 3; // stamped on enqueue, used by the "Order added" sort key

enum class QueueSortKey { InsertOrder, NameAsc, NameDesc, Status, Format };

QString categoryDisplayName(FormatCategory category) {
    switch (category) {
        case FormatCategory::Video: return QStringLiteral("Video");
        case FormatCategory::Audio: return QStringLiteral("Audio");
        case FormatCategory::Image: return QStringLiteral("Images");
        case FormatCategory::Pdf: return QStringLiteral("PDF");
        case FormatCategory::Document: return QStringLiteral("Documents");
        case FormatCategory::Archive: return QStringLiteral("Archive");
        case FormatCategory::Model3D: return QStringLiteral("3D Models");
        default: return QStringLiteral("Other");
    }
}

// Builds a QFileDialog name filter restricted to the extensions belonging to
// a category, so the sidebar selection actually narrows what the "click to
// browse" picker offers instead of always listing every file on disk.
QString fileDialogFilterForCategory(FormatCategory category) {
    QStringList patterns;
    for (const auto &format : FormatRegistry::instance().formatsInCategory(category)) {
        if (format.supportsInput) {
            patterns << QStringLiteral("*.%1").arg(format.extension);
        }
    }
    if (patterns.isEmpty()) {
        return QStringLiteral("All Files (*)");
    }
    return QStringLiteral("%1 Files (%2);;All Files (*)").arg(categoryDisplayName(category), patterns.join(' '));
}

QString statusColor(JobStatus status) {
    switch (status) {
        case JobStatus::Completed: return QStringLiteral("#3fb950");
        case JobStatus::Failed: return QStringLiteral("#f85149");
        case JobStatus::Cancelled: return QStringLiteral("#8b949e");
        case JobStatus::Running: return QStringLiteral("#58a6ff");
        default: return QStringLiteral("#c9d1d9");
    }
}
} // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
    m_ffmpegEngine = std::make_unique<magnify::engines::ffmpeg::FFmpegMediaEngine>();
    m_pdfEngine = std::make_unique<magnify::engines::pdf::PdfEngine>();
    m_archiveEngine = std::make_unique<magnify::engines::archive::ArchiveEngine>();
    m_documentEngine = std::make_unique<magnify::engines::document::DocumentEngine>();
    m_model3dEngine = std::make_unique<magnify::engines::model3d::Model3DEngine>();
    m_jobManager = std::make_unique<JobManager>();
    m_jobManager->registerEngine(m_ffmpegEngine.get());
    m_jobManager->registerEngine(m_pdfEngine.get());
    m_jobManager->registerEngine(m_archiveEngine.get());
    m_jobManager->registerEngine(m_documentEngine.get());
    m_jobManager->registerEngine(m_model3dEngine.get());
    m_watchFolderManager = std::make_unique<WatchFolderManager>();
    connect(m_watchFolderManager.get(), &WatchFolderManager::fileDetected, this, &MainWindow::onWatchedFileDetected);

    m_pluginManager = std::make_unique<magnify::plugins::PluginManager>();
    m_pluginManager->loadPluginsFrom(QCoreApplication::applicationDirPath() + QStringLiteral("/plugins"));

    setAcceptDrops(true);
    setWindowTitle(QStringLiteral("MagnifyFactory"));
    resize(980, 620);


    buildUi();

    connect(m_jobManager.get(), &JobManager::jobAdded, this, &MainWindow::appendRow);
    connect(m_jobManager.get(), &JobManager::jobRemoved, this, &MainWindow::removeRowForJob);
    connect(m_jobManager.get(), &JobManager::queueChanged, this, &MainWindow::updateStatusBar);

    loadSettings();
    updateStatusBar();
#ifdef Q_OS_ANDROID
    // Android ends apps in the background without closing their windows.
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive) saveSettings();
    });
#endif
}

MainWindow::~MainWindow() = default;

void MainWindow::buildUi() {
    auto *central = new QWidget(this);
    auto *rootLayout = new QHBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // --- Main content -------------------------------------------------------
    auto *content = new QWidget(central);
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(32, 28, 32, 20);
    auto* heading = new QLabel(QStringLiteral("Convert and edit"), content);
    heading->setObjectName(QStringLiteral("PageTitle"));
    contentLayout->addWidget(heading);
    auto* subtitle = new QLabel(QStringLiteral("Video, audio, images, PDFs, and documents. All your tools in one place."), content);
    subtitle->setProperty("muted", true);
    contentLayout->addWidget(subtitle);
    contentLayout->setSpacing(12);

    // Drop zone: dropping or picking one or more files immediately opens the
    // format picker popup (once per format category, so a batch of same-type
    // files only asks once) — there is no separate "convert to" combo anymore.
    m_dropZoneButton = new QPushButton(content);
    m_dropZoneButton->setObjectName(QStringLiteral("dropZone"));
    m_dropZoneButton->setFlat(true);
    m_dropZoneButton->setMinimumHeight(140);
    m_dropZoneButton->setCursor(Qt::PointingHandCursor);
    m_dropZoneButton->setText(
#ifdef Q_OS_ANDROID
        QStringLiteral("Tap to choose files")
#else
        QStringLiteral("Drag files here or click to browse")
#endif
    );
    connect(m_dropZoneButton, &QPushButton::clicked, this, [this]() {
        const QStringList paths = QFileDialog::getOpenFileNames(
            this, QStringLiteral("Select files"), QString(), fileDialogFilterForCategory(m_activeCategory));
        if (!paths.isEmpty()) {
            addInputFiles(paths);
        }
    });

    auto *dropRow = new QHBoxLayout();
    dropRow->addWidget(m_dropZoneButton, 1);
    auto *addFolderButton = new QPushButton(QStringLiteral("Add folder"), content);
    addFolderButton->setFixedWidth(120);
    connect(addFolderButton, &QPushButton::clicked, this, &MainWindow::addInputFolder);
    dropRow->addWidget(addFolderButton);
    contentLayout->addLayout(dropRow, 1);

    // --- Queue filter & sort -------------------------------------------------
    auto *filterSortRow = new QHBoxLayout();
    filterSortRow->addWidget(new QLabel(QStringLiteral("Filter:"), content));
    m_filterCombo = new QComboBox(content);
    auto addFilterItem = [this](const QString &label, FormatCategory category) {
#ifdef Q_OS_ANDROID
        // Qt leaves a gap for the pictures, which it cannot draw there.
        m_filterCombo->addItem(label.section(QStringLiteral("  "), -1), static_cast<int>(category));
#else
        m_filterCombo->addItem(label, static_cast<int>(category));
#endif
    };
    addFilterItem(QStringLiteral("All categories"), FormatCategory::Unknown);
    addFilterItem(QStringLiteral("🎬  Video"), FormatCategory::Video);
    addFilterItem(QStringLiteral("🎵  Audio"), FormatCategory::Audio);
    addFilterItem(QStringLiteral("🖼  Images"), FormatCategory::Image);
    addFilterItem(QStringLiteral("📄  PDF"), FormatCategory::Pdf);
    addFilterItem(QStringLiteral("📝  Documents"), FormatCategory::Document);
    addFilterItem(QStringLiteral("🗜  Archive"), FormatCategory::Archive);
    addFilterItem(QStringLiteral("🧊  3D Models"), FormatCategory::Model3D);
    connect(m_filterCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &MainWindow::onFilterCategoryChanged);
    filterSortRow->addWidget(m_filterCombo);

    filterSortRow->addSpacing(16);
    filterSortRow->addWidget(new QLabel(QStringLiteral("Sort by:"), content));
    m_sortCombo = new QComboBox(content);
    m_sortCombo->addItem(QStringLiteral("Order added"), static_cast<int>(QueueSortKey::InsertOrder));
    m_sortCombo->addItem(QStringLiteral("Name (A–Z)"), static_cast<int>(QueueSortKey::NameAsc));
    m_sortCombo->addItem(QStringLiteral("Name (Z–A)"), static_cast<int>(QueueSortKey::NameDesc));
    m_sortCombo->addItem(QStringLiteral("Status"), static_cast<int>(QueueSortKey::Status));
    m_sortCombo->addItem(QStringLiteral("Output format"), static_cast<int>(QueueSortKey::Format));
    connect(m_sortCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int) { applyQueueSort(); });
    filterSortRow->addWidget(m_sortCombo);
    filterSortRow->addStretch(1);
    contentLayout->addLayout(filterSortRow);

    // --- Queue table -------------------------------------------------------
    m_queueTable = new QTableWidget(0, 5, content);
    m_queueTable->setHorizontalHeaderLabels({"File", "Target", "Status", "Progress", "Time left"});
    m_queueTable->horizontalHeader()->setSectionResizeMode(ColumnFile, QHeaderView::Stretch);
    m_queueTable->horizontalHeader()->setSectionResizeMode(ColumnStatus, QHeaderView::ResizeToContents);
    m_queueTable->verticalHeader()->setVisible(false);
    m_queueTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_queueTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_queueTable->setShowGrid(false);
    m_queueTable->setAlternatingRowColors(false);
    m_queueTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_queueTable->setDragDropMode(QAbstractItemView::InternalMove);
    m_queueTable->setDragDropOverwriteMode(false);
    m_queueTable->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_queueTable, &QTableWidget::customContextMenuRequested, this, &MainWindow::showQueueContextMenu);
    connect(m_queueTable->model(), &QAbstractItemModel::rowsMoved, this, &MainWindow::onQueueRowsMoved);
    contentLayout->addWidget(m_queueTable, 2);

    // --- Queue controls -----------------------------------------------------
    auto *controlsRow = new QHBoxLayout();
    m_startButton = new QPushButton(QStringLiteral("Start queue"), content);
    connect(m_startButton, &QPushButton::clicked, this, [this]() { m_jobManager->startQueue(); });
    controlsRow->addWidget(m_startButton);

    auto *pauseButton = new QPushButton(QStringLiteral("Pause"), content);
    connect(pauseButton, &QPushButton::clicked, this, [this]() { m_jobManager->pauseQueue(); });
    controlsRow->addWidget(pauseButton);

    controlsRow->addSpacing(12);
    controlsRow->addWidget(new QLabel(QStringLiteral("Concurrent jobs:"), content));
    m_concurrencySpin = new QSpinBox(content);
    m_concurrencySpin->setRange(1, 16);
    m_concurrencySpin->setValue(2);
    connect(m_concurrencySpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int value) { m_jobManager->setMaxConcurrentJobs(value); });
    controlsRow->addWidget(m_concurrencySpin);

    controlsRow->addSpacing(12);
    controlsRow->addWidget(new QLabel(QStringLiteral("Hardware:"), content));
    m_hardwareCombo = new QComboBox(content);
    m_hardwareCombo->addItem(QStringLiteral("Auto"), hardwareVendorToString(HardwareVendor::Auto));
    m_hardwareCombo->addItem(QStringLiteral("CPU"), hardwareVendorToString(HardwareVendor::Cpu));
    m_hardwareCombo->setToolTip(QStringLiteral("Detecting GPU encoders in the background..."));
    controlsRow->addWidget(m_hardwareCombo);

    // GPU-vendor entries are added once background detection finishes (see
    // ctor); "Auto"/"CPU" already work correctly in the meantime since
    // HardwareAccelerationManager blocks and waits if a conversion needs an
    // answer before detection completes.
    connect(&m_hardwareDetectionWatcher, &QFutureWatcher<void>::finished, this,
            &MainWindow::onHardwareDetectionFinished);
    m_hardwareDetectionWatcher.setFuture(
        QtConcurrent::run([]() { HardwareAccelerationManager::instance().ensureDetected(); }));

    controlsRow->addStretch();
    contentLayout->addLayout(controlsRow);
    auto* editorRow = new QHBoxLayout;
    auto *compressButton = new QPushButton(QStringLiteral("Compress to size"), content);
    compressButton->setObjectName(QStringLiteral("openCompress"));
    compressButton->setToolTip(QStringLiteral("Make a video fit in 8 MB, 10 MB or any size you choose"));
    connect(compressButton, &QPushButton::clicked, this, [this]() {
        openCompressDialog(QFileDialog::getOpenFileNames(this, QStringLiteral("Select videos to compress"), QString(),
                                                           fileDialogFilterForCategory(FormatCategory::Video)));
    });
    editorRow->addWidget(compressButton);

    auto *watchFoldersButton = new QPushButton(QStringLiteral("Watch folders"), content);
    connect(watchFoldersButton, &QPushButton::clicked, this, &MainWindow::openWatchFoldersDialog);
    editorRow->addWidget(watchFoldersButton);

    auto *presetsButton = new QPushButton(QStringLiteral("Presets"), content);
    connect(presetsButton, &QPushButton::clicked, this, &MainWindow::openPresetManagerDialog);
    editorRow->addWidget(presetsButton);

    auto *videoEditorButton = new QPushButton(QStringLiteral("Video editor"), content);
    connect(videoEditorButton, &QPushButton::clicked, this, &MainWindow::openVideoEditorDialog);
    editorRow->addWidget(videoEditorButton);
    auto* extraEditors = new QMenu(QStringLiteral("More editors"), content);

    auto *audioEditorButton = new QPushButton(QStringLiteral("Audio Editor..."), content);
    connect(audioEditorButton, &QPushButton::clicked, this, &MainWindow::openAudioEditorDialog);
    extraEditors->addAction(QStringLiteral("Audio"), audioEditorButton, &QPushButton::click);
    audioEditorButton->hide();

    auto *imageEditorButton = new QPushButton(QStringLiteral("Image Editor..."), content);
    connect(imageEditorButton, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Select an image to edit"));
        if (!path.isEmpty()) {
            openImageEditorDialog(path);
        }
    });
    extraEditors->addAction(QStringLiteral("Image"), imageEditorButton, &QPushButton::click);
    imageEditorButton->hide();

    auto *documentEditorButton = new QPushButton(QStringLiteral("Document Editor..."), content);
    connect(documentEditorButton, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Select a PDF to edit"), QString(),
                                                            QStringLiteral("PDF files (*.pdf)"));
        if (!path.isEmpty()) {
            openDocumentEditorDialog(path);
        }
    });
    extraEditors->addAction(QStringLiteral("PDF"), documentEditorButton, &QPushButton::click);
    documentEditorButton->hide();

    auto *model3dEditorButton = new QPushButton(QStringLiteral("3D Model Editor..."), content);
    connect(model3dEditorButton, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Select a 3D model to edit"));
        if (!path.isEmpty()) {
            openModel3DEditorDialog(path);
        }
    });
    extraEditors->addAction(QStringLiteral("3D model"), model3dEditorButton, &QPushButton::click);
    model3dEditorButton->hide();

    auto* editorsButton = new QPushButton(QStringLiteral("More editors"), content);
    editorsButton->setMenu(extraEditors);
    editorRow->addWidget(editorsButton);
    editorRow->addStretch(1);
    contentLayout->addLayout(editorRow);

    rootLayout->addWidget(content, 1);
    setCentralWidget(central);

    m_statusJobsLabel = new QLabel(this);
    statusBar()->addWidget(m_statusJobsLabel);

    m_activeCategory = static_cast<FormatCategory>(m_filterCombo->currentData().toInt());
    applyQueueFilter();

    if (!m_pluginManager->loadedPlugins().isEmpty()) {
        QStringList names;
        for (const auto &loaded : m_pluginManager->loadedPlugins()) {
            names << loaded.plugin->name();
        }
        statusBar()->showMessage(QStringLiteral("Plugins loaded: %1").arg(names.join(QStringLiteral(", "))), 6000);
    }
}

void MainWindow::onHardwareDetectionFinished() {
    populateHardwareCombo();
}

void MainWindow::openWatchFoldersDialog() {
    WatchFoldersDialog dialog(m_watchFolderManager.get(), this);
    dialog.exec();
    saveSettings();
}

void MainWindow::openPresetManagerDialog() {
    PresetManagerDialog dialog(this);
    dialog.exec();
}

void MainWindow::openVideoEditorDialog() {
    VideoEditorDialog dialog(m_jobManager.get(), this);
    dialog.exec();
}

void MainWindow::openCompressDialog(const QStringList &files) {
    if (files.isEmpty()) {
        return;
    }
    CompressDialog dialog(files, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    for (const QString &file : dialog.filesToCompress()) {
        enqueueFile(file, QStringLiteral("mp4"), dialog.parameters());
    }
    m_jobManager->startQueue();
}

void MainWindow::openAudioEditorDialog() {
    AudioEditorDialog dialog(m_jobManager.get(), this);
    dialog.exec();
}

void MainWindow::openModel3DEditorDialog(const QString &filePath) {
    Model3DEditorDialog dialog(filePath, m_jobManager.get(), this);
    dialog.exec();
}

void MainWindow::openImageEditorDialog(const QString &filePath) {
    ImageEditorDialog dialog(filePath, m_jobManager.get(), this);
    dialog.exec();
}

void MainWindow::openDocumentEditorDialog(const QString &filePath) {
    DocumentEditorDialog dialog(filePath, m_jobManager.get(), this);
    dialog.exec();
}

void MainWindow::onWatchedFileDetected(const QString &filePath, const WatchRule &rule) {
    // Results are written to the watched folder too. Converting them again would never end.
    for (const ConversionJob *job : m_jobManager->jobs()) {
        if (QFileInfo(job->outputPath()) == QFileInfo(filePath)) {
            return;
        }
    }
    statusBar()->showMessage(
        QStringLiteral("Watch folder: converting %1").arg(QFileInfo(filePath).fileName()), 4000);
    enqueueFile(filePath, rule.targetExt, rule.parameters);
    m_jobManager->startQueue();
}

void MainWindow::populateHardwareCombo() {
    const QString previousSelection =
        !m_pendingHardwareBackend.isEmpty() ? m_pendingHardwareBackend : m_hardwareCombo->currentData().toString();
    const QList<HardwareVendor> detected = HardwareAccelerationManager::instance().availableVendors();

    if (detected.contains(HardwareVendor::Nvidia)) {
        m_hardwareCombo->addItem(QStringLiteral("NVIDIA NVENC"), hardwareVendorToString(HardwareVendor::Nvidia));
    }
    if (detected.contains(HardwareVendor::Amd)) {
        m_hardwareCombo->addItem(QStringLiteral("AMD AMF"), hardwareVendorToString(HardwareVendor::Amd));
    }
    if (detected.contains(HardwareVendor::Intel)) {
        m_hardwareCombo->addItem(QStringLiteral("Intel Quick Sync"), hardwareVendorToString(HardwareVendor::Intel));
    }
    m_hardwareCombo->setToolTip(QString());

    const int restoredIndex = m_hardwareCombo->findData(previousSelection);
    if (restoredIndex >= 0) {
        m_hardwareCombo->setCurrentIndex(restoredIndex);
    }
    m_pendingHardwareBackend.clear();

    if (detected.size() > 1) {
        QStringList gpuNames;
        for (HardwareVendor vendor : detected) {
            if (vendor != HardwareVendor::Cpu) {
                gpuNames << hardwareVendorToString(vendor).toUpper();
            }
        }
        statusBar()->showMessage(
            QStringLiteral("GPU acceleration available: %1").arg(gpuNames.join(QStringLiteral(", "))), 5000);
    }
}

void MainWindow::onFilterCategoryChanged(int index) {
    Q_UNUSED(index);
    m_activeCategory = static_cast<FormatCategory>(m_filterCombo->currentData().toInt());
    applyQueueFilter();
}

void MainWindow::applyQueueFilter() {
    for (int row = 0; row < m_queueTable->rowCount(); ++row) {
        auto *fileItem = m_queueTable->item(row, ColumnFile);
        const auto rowCategory = static_cast<FormatCategory>(fileItem->data(RoleCategory).toInt());
        const bool matches = m_activeCategory == FormatCategory::Unknown || rowCategory == m_activeCategory;
        m_queueTable->setRowHidden(row, !matches);
    }
}

void MainWindow::applyQueueSort() {
    const int rowCount = m_queueTable->rowCount();
    if (rowCount < 2) {
        return;
    }
    const auto sortKey = static_cast<QueueSortKey>(m_sortCombo->currentData().toInt());

    QVector<int> order(rowCount);
    for (int i = 0; i < rowCount; ++i) {
        order[i] = i;
    }

    std::stable_sort(order.begin(), order.end(), [this, sortKey](int a, int b) {
        switch (sortKey) {
            case QueueSortKey::NameAsc:
                return m_queueTable->item(a, ColumnFile)->text().localeAwareCompare(
                           m_queueTable->item(b, ColumnFile)->text()) < 0;
            case QueueSortKey::NameDesc:
                return m_queueTable->item(a, ColumnFile)->text().localeAwareCompare(
                           m_queueTable->item(b, ColumnFile)->text()) > 0;
            case QueueSortKey::Status:
                return m_queueTable->item(a, ColumnStatus)->text() < m_queueTable->item(b, ColumnStatus)->text();
            case QueueSortKey::Format:
                return m_queueTable->item(a, ColumnFormat)->text() < m_queueTable->item(b, ColumnFormat)->text();
            case QueueSortKey::InsertOrder:
            default:
                return m_queueTable->item(a, ColumnFile)->data(RoleInsertOrder).toInt() <
                       m_queueTable->item(b, ColumnFile)->data(RoleInsertOrder).toInt();
        }
    });

    // Detach every cell (by original row) before reinserting, so moving a row
    // doesn't clobber items we haven't read yet.
    QVector<QVector<QTableWidgetItem *>> rows;
    rows.reserve(rowCount);
    for (int row = 0; row < rowCount; ++row) {
        QVector<QTableWidgetItem *> cells;
        for (int col = 0; col < m_queueTable->columnCount(); ++col) {
            cells << m_queueTable->takeItem(row, col);
        }
        rows << cells;
    }
    for (int newRow = 0; newRow < rowCount; ++newRow) {
        const QVector<QTableWidgetItem *> &cells = rows[order[newRow]];
        for (int col = 0; col < cells.size(); ++col) {
            m_queueTable->setItem(newRow, col, cells[col]);
        }
    }

    // The visual row order is also the JobManager processing order (see
    // onQueueRowsMoved, which normally runs after a manual drag).
    onQueueRowsMoved();
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void MainWindow::dropEvent(QDropEvent *event) {
    QStringList paths;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            paths << url.toLocalFile();
        }
    }
    if (!paths.isEmpty()) {
        addInputFiles(paths);
    }
}

void MainWindow::openExternalFile(const QString &filePath) {
    openExternalFiles({filePath});
}

void MainWindow::openExternalFiles(const QStringList &filePaths, const QString &targetFormat) {
    if (!m_externalBatchTimer) {
        m_externalBatchTimer = new QTimer(this);
        m_externalBatchTimer->setSingleShot(true);
        m_externalBatchTimer->setInterval(600);
        connect(m_externalBatchTimer, &QTimer::timeout, this, &MainWindow::flushExternalRequests);
    }
    for (const QString &path : filePaths) {
        if (!m_pendingExternal[targetFormat].contains(path)) {
            m_pendingExternal[targetFormat] << path;
        }
    }
    // Restart so a slow multi-select launch still lands in a single batch.
    m_externalBatchTimer->start();
}

void MainWindow::flushExternalRequests() {
    show();
    if (isMinimized()) {
        showNormal();
    }
    raise();
    activateWindow();

    const auto pending = std::exchange(m_pendingExternal, {});
    for (auto it = pending.constBegin(); it != pending.constEnd(); ++it) {
        if (it.key().isEmpty()) {
            addInputFiles(it.value());
            continue;
        }
        for (const QString &file : it.value()) {
            const FormatCategory category = FormatRegistry::instance().categoryOf(QFileInfo(file).suffix().toLower());
            if (category == FormatCategory::Unknown) {
                continue;
            }
            enqueueFile(file, it.key());
        }
    }
}

void MainWindow::addInputFile(const QString &filePath) {
    addInputFiles({filePath});
}

void MainWindow::addInputFiles(const QStringList &paths) {
    QHash<FormatCategory, QStringList> byCategory;
    QStringList unrecognized;
    for (const QString &path : paths) {
        const QString ext = QFileInfo(path).suffix().toLower();
        const FormatCategory category = FormatRegistry::instance().categoryOf(ext);
        if (category == FormatCategory::Unknown) {
            unrecognized << QFileInfo(path).fileName();
        } else {
            byCategory[category] << path;
        }
    }

    if (!unrecognized.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("MagnifyFactory"),
                              QStringLiteral("Skipped unrecognized file(s):\n%1").arg(unrecognized.join('\n')));
    }

    // A drop containing both PDFs and images is offered as a single merge
    // spanning both categories, before the regular per-category loop below
    // (which only ever sees one category at a time). Declining here just
    // falls through to the normal per-category handling for each.
    if (byCategory.contains(FormatCategory::Pdf) && byCategory.contains(FormatCategory::Image)) {
        const QStringList pdfAndImageFiles = byCategory.value(FormatCategory::Pdf) + byCategory.value(FormatCategory::Image);
        const auto reply = QMessageBox::question(
            this, QStringLiteral("MagnifyFactory"),
            QStringLiteral("Merge %1 PDFs and images into one PDF?").arg(pdfAndImageFiles.size()));
        if (reply == QMessageBox::Yes) {
            mergeIntoPdf(pdfAndImageFiles);
            byCategory.remove(FormatCategory::Pdf);
            byCategory.remove(FormatCategory::Image);
        }
    }

    // One popup per category, not per file, so dropping a folder full of the
    // same file type only asks the user once.
    for (auto it = byCategory.constBegin(); it != byCategory.constEnd(); ++it) {
        const FormatCategory category = it.key();
        const QStringList &files = it.value();

        for (int i = 0; i < m_filterCombo->count(); ++i) {
            if (static_cast<FormatCategory>(m_filterCombo->itemData(i).toInt()) == category) {
                m_filterCombo->setCurrentIndex(i);
                break;
            }
        }

        if (category == FormatCategory::Archive) {
            // Archives are always "extract here" — there's no meaningful
            // convert-to-another-format flow for them.
            const auto reply = QMessageBox::question(
                this, QStringLiteral("MagnifyFactory"),
                QStringLiteral("Extract %1 archive(s) here?").arg(files.size()));
            if (reply == QMessageBox::Yes) {
                for (const QString &file : files) {
                    extractArchive(file);
                }
            }
            continue;
        }

        if (files.size() > 1) {
            const bool offerMerge = category == FormatCategory::Pdf || category == FormatCategory::Image;
            const bool offerVideoEditor = category == FormatCategory::Video;
            const bool offerAudioEditor = category == FormatCategory::Audio;
            QMessageBox box(this);
            box.setWindowTitle(QStringLiteral("MagnifyFactory"));
            box.setText(QStringLiteral("You selected %1 files. What would you like to do?").arg(files.size()));
            QPushButton *mergeButton =
                offerMerge ? box.addButton(QStringLiteral("Merge into one PDF"), QMessageBox::ActionRole) : nullptr;
            QPushButton *videoEditButton =
                offerVideoEditor ? box.addButton(QStringLiteral("Open in Video Editor"), QMessageBox::ActionRole)
                                  : nullptr;
            QPushButton *audioEditButton =
                offerAudioEditor ? box.addButton(QStringLiteral("Open in Audio Editor"), QMessageBox::ActionRole)
                                  : nullptr;
            QPushButton *zipButton = box.addButton(QStringLiteral("Compress into ZIP"), QMessageBox::ActionRole);
            box.addButton(QStringLiteral("Handle Individually"), QMessageBox::RejectRole);
            box.exec();

            if (mergeButton && box.clickedButton() == mergeButton) {
                mergeIntoPdf(files);
                continue;
            }
            if (videoEditButton && box.clickedButton() == videoEditButton) {
                VideoEditorDialog editorDialog(m_jobManager.get(), this);
                editorDialog.addClips(files);
                editorDialog.exec();
                continue;
            }
            if (audioEditButton && box.clickedButton() == audioEditButton) {
                AudioEditorDialog editorDialog(m_jobManager.get(), this);
                editorDialog.addClips(files);
                editorDialog.exec();
                continue;
            }
            if (box.clickedButton() == zipButton) {
                compressToZip(files);
                continue;
            }
        }

        const bool isSingleFile = files.size() == 1;
        const QString label = isSingleFile ? files.first() : QStringLiteral("%1 files").arg(files.size());
        ConvertDialog dialog(label, category, this, isSingleFile, m_jobManager.get());
        const bool accepted = dialog.exec() == QDialog::Accepted;
        if (accepted && dialog.compressRequested()) {
            openCompressDialog(files);
        } else if (accepted && !dialog.selectedFormat().isEmpty()) {
            for (const QString &file : files) {
                enqueueFile(file, dialog.selectedFormat(), dialog.selectedParameters());
            }
        }
    }
}

void MainWindow::mergeIntoPdf(const QStringList &files) {
    const QFileInfo firstInfo(files.first());
    const QDir outDir = firstInfo.absoluteDir();
    QString outputPath = outDir.filePath(QStringLiteral("Merged (%1 files).pdf").arg(files.size()));
    int suffix = 2;
    while (QFileInfo::exists(outputPath)) {
        outputPath = outDir.filePath(QStringLiteral("Merged (%1 files) %2.pdf").arg(files.size()).arg(suffix++));
    }

    auto job = std::make_unique<ConversionJob>(files.first(), outputPath);
    job->setExtraInputPaths(files.mid(1));
    job->setSourceFormat(QStringLiteral("pdf"));
    job->setTargetFormat(QStringLiteral("pdf"));
    job->setEngineName(QStringLiteral("PDF Tools"));
    job->setParameters({{QStringLiteral("operation"), QStringLiteral("merge")}});

    m_jobManager->addJob(std::move(job));
    statusBar()->showMessage(QStringLiteral("Queued: merge %1 files into one PDF").arg(files.size()), 4000);
}

void MainWindow::compressToZip(const QStringList &files) {
    const QFileInfo firstInfo(files.first());
    const QDir outDir = firstInfo.absoluteDir();
    QString outputPath = outDir.filePath(QStringLiteral("Archive (%1 files).zip").arg(files.size()));
    int suffix = 2;
    while (QFileInfo::exists(outputPath)) {
        outputPath = outDir.filePath(QStringLiteral("Archive (%1 files) %2.zip").arg(files.size()).arg(suffix++));
    }

    auto job = std::make_unique<ConversionJob>(files.first(), outputPath);
    job->setExtraInputPaths(files.mid(1));
    job->setSourceFormat(firstInfo.suffix().toLower());
    job->setTargetFormat(QStringLiteral("zip"));
    job->setEngineName(QStringLiteral("Archive Tools"));
    job->setParameters({{QStringLiteral("operation"), QStringLiteral("create")}});

    m_jobManager->addJob(std::move(job));
    statusBar()->showMessage(QStringLiteral("Queued: compress %1 files into ZIP").arg(files.size()), 4000);
}

void MainWindow::extractArchive(const QString &archivePath) {
    const QFileInfo info(archivePath);
    const QString outputDir = info.absoluteDir().filePath(info.completeBaseName());

    auto job = std::make_unique<ConversionJob>(archivePath, outputDir);
    job->setSourceFormat(info.suffix().toLower());
    job->setTargetFormat(QStringLiteral("folder"));
    job->setEngineName(QStringLiteral("Archive Tools"));
    job->setParameters({{QStringLiteral("operation"), QStringLiteral("extract")}});

    m_jobManager->addJob(std::move(job));
    statusBar()->showMessage(QStringLiteral("Queued: extract %1").arg(info.fileName()), 4000);
}

void MainWindow::addInputFolder() {
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Select folder"));
    if (dir.isEmpty()) {
        return;
    }

    const bool recursive = QMessageBox::question(this, QStringLiteral("MagnifyFactory"),
                                                   QStringLiteral("Include files in subfolders too?")) ==
                            QMessageBox::Yes;

    QStringList files;
    QDirIterator it(dir, QDir::Files,
                     recursive ? QDirIterator::Subdirectories : QDirIterator::IteratorFlag::NoIteratorFlags);
    while (it.hasNext()) {
        files << it.next();
    }

    if (files.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("MagnifyFactory"), QStringLiteral("No files found in that folder."));
        return;
    }
    addInputFiles(files);
}

magnify::core::ConversionJob* MainWindow::enqueueFile(const QString &inputPath, const QString &targetExt, const QVariantMap &presetParameters,
                                                     const QString &outputDirectory) {
    // Export next to the source file unless the caller names another folder.
    const QFileInfo inputInfo(inputPath);
    const QDir outDir = outputDirectory.isEmpty() ? inputInfo.absoluteDir() : QDir(outputDirectory);

    if (presetParameters.value(QStringLiteral("operation")).toString() == QStringLiteral("split")) {
        // One PDF -> many; qpdf --split-pages fills in "%d" per output file.
        const QString outputPath = outDir.filePath(inputInfo.completeBaseName() + QStringLiteral("-page-%d.pdf"));
        auto job = std::make_unique<ConversionJob>(inputPath, outputPath);
        job->setSourceFormat(QStringLiteral("pdf"));
        job->setTargetFormat(QStringLiteral("pdf"));
        job->setEngineName(QStringLiteral("PDF Tools"));
        job->setParameters(presetParameters);
        auto* added = m_jobManager->addJob(std::move(job));
        statusBar()->showMessage(QStringLiteral("Queued: split %1").arg(inputInfo.fileName()), 4000);
        return added;
    }

    // "clip (8 MB).mp4" tells the small copy from the original.
    const bool sizeTarget = magnify::engines::ffmpeg::isSizeTargetJob(presetParameters);
    const QString baseName = sizeTarget
        ? QStringLiteral("%1 (%2)").arg(inputInfo.completeBaseName(), magnify::engines::ffmpeg::sizeLabel(
              presetParameters.value(QStringLiteral("targetSizeBytes")).toLongLong()))
        : inputInfo.completeBaseName();
    QString outputPath = outDir.filePath(baseName + QStringLiteral(".") + targetExt);

    // Never let the output overwrite the input file it comes from.
    if (QFileInfo(outputPath).absoluteFilePath().compare(inputInfo.absoluteFilePath(), Qt::CaseInsensitive) == 0) {
        outputPath = outDir.filePath(baseName + QStringLiteral(" (converted).") + targetExt);
    }
    int suffix = 2;
    while (QFileInfo::exists(outputPath) || std::any_of(m_jobManager->jobs().cbegin(), m_jobManager->jobs().cend(), [&outputPath](const ConversionJob* job) {
        return job->outputPath().compare(outputPath, Qt::CaseInsensitive) == 0;
    })) {
        outputPath = outDir.filePath((sizeTarget ? QStringLiteral("%1 %2.%3") : QStringLiteral("%1 (converted %2).%3")).arg(baseName, QString::number(suffix++), targetExt));
    }

    const QString sourceExt = inputInfo.suffix().toLower();
    const bool isPdfJob = sourceExt == QStringLiteral("pdf") || targetExt == QStringLiteral("pdf");
    const bool isDocumentJob = FormatRegistry::instance().categoryOf(sourceExt) == FormatCategory::Document ||
                                FormatRegistry::instance().categoryOf(targetExt) == FormatCategory::Document;

    QString engineName = QStringLiteral("FFmpeg");
    if (isDocumentJob) {
        engineName = QStringLiteral("Document Tools");
    } else if (isPdfJob) {
        engineName = QStringLiteral("PDF Tools");
    } else if (FormatRegistry::instance().categoryOf(sourceExt) == FormatCategory::Model3D) {
        engineName = QStringLiteral("3D Model Tools");
    }

    // The Hardware combo picks a default; a preset's own parameters (if any)
    // take priority since it was chosen specifically for this conversion.
    QVariantMap parameters{{QStringLiteral("hardwareBackend"), m_hardwareCombo->currentData()}};
    for (auto it = presetParameters.constBegin(); it != presetParameters.constEnd(); ++it) {
        parameters.insert(it.key(), it.value());
    }

    auto job = std::make_unique<ConversionJob>(inputPath, outputPath);
    job->setSourceFormat(sourceExt);
    job->setTargetFormat(targetExt);
    job->setEngineName(engineName);
    job->setParameters(parameters);

    auto* added = m_jobManager->addJob(std::move(job));
    statusBar()->showMessage(QStringLiteral("Queued: %1 → %2").arg(inputInfo.fileName(), targetExt.toUpper()), 4000);
    return added;
}

void MainWindow::appendRow(ConversionJob *job) {
    const int row = m_queueTable->rowCount();
    m_queueTable->insertRow(row);
    auto *fileItem = new QTableWidgetItem(QFileInfo(job->inputPath()).fileName());
    fileItem->setData(RoleJobId, job->id());
    fileItem->setData(RoleCategory, static_cast<int>(FormatRegistry::instance().categoryOf(job->sourceFormat())));
    fileItem->setData(RoleInsertOrder, m_nextQueueOrder++);
    m_queueTable->setItem(row, ColumnFile, fileItem);
    QString target = job->targetFormat().toUpper();
    if (magnify::engines::ffmpeg::isSizeTargetJob(job->parameters())) {
        target += QStringLiteral(", ") + magnify::engines::ffmpeg::sizeLabel(job->parameters().value(QStringLiteral("targetSizeBytes")).toLongLong());
    }
    m_queueTable->setItem(row, ColumnFormat, new QTableWidgetItem(target));
    m_queueTable->setItem(row, ColumnStatus, new QTableWidgetItem(magnify::core::jobStatusToString(job->status())));
    m_queueTable->setItem(row, ColumnProgress, new QTableWidgetItem(QStringLiteral("0%")));
    m_queueTable->setItem(row, ColumnEta, new QTableWidgetItem(QStringLiteral("-")));

    connect(job, &ConversionJob::statusChanged, this, [this, job](magnify::core::JobStatus) { refreshRow(job); });
    connect(job, &ConversionJob::progressChanged, this, [this, job](int) { refreshRow(job); });

    applyQueueSort();
    applyQueueFilter();
}

void MainWindow::refreshRow(ConversionJob *job) {
    for (int row = 0; row < m_queueTable->rowCount(); ++row) {
        if (m_queueTable->item(row, ColumnFile)->data(RoleJobId).toUuid() == job->id()) {
            auto *statusItem = m_queueTable->item(row, ColumnStatus);
            statusItem->setText(magnify::core::jobStatusToString(job->status()));
            statusItem->setForeground(QColor(statusColor(job->status())));
            m_queueTable->item(row, ColumnProgress)->setText(QStringLiteral("%1%").arg(job->progressPercent()));
            m_queueTable->item(row, ColumnEta)
                ->setText(job->etaSeconds() >= 0 ? QStringLiteral("%1s").arg(job->etaSeconds())
                                                  : QStringLiteral("-"));
            if (job->status() == JobStatus::Completed && magnify::engines::ffmpeg::isSizeTargetJob(job->parameters())) {
                const QFileInfo result(job->outputPath());
                statusItem->setText(QStringLiteral("Completed, %1 MB").arg(result.size() / 1e6, 0, 'f', 1));
            }
            if (job->status() == JobStatus::Failed && !job->errorMessage().isEmpty() && !job->parameters().value(QStringLiteral("downloadConversion")).toBool()) {
                // Without waiting for an answer: the rest of the queue goes on meanwhile.
                auto *box = new QMessageBox(QMessageBox::Warning, QStringLiteral("Conversion failed"),
                                            QStringLiteral("%1\n\nDetails:\n%2")
                                                .arg(QFileInfo(job->inputPath()).fileName(),
                                                     // The reason comes last; the whole log would not fit on the screen.
                                                     job->errorMessage().trimmed().split(QLatin1Char('\n')).mid(-8).join(QLatin1Char('\n')).right(700)),
                                            QMessageBox::Ok, this);
                box->setAttribute(Qt::WA_DeleteOnClose);
                box->open();
            }
            return;
        }
    }
}

void MainWindow::loadSettings() {
    QSettings settings(QStringLiteral("MediaSuite"), QCoreApplication::applicationName());

    if (isWindow()) restoreGeometry(settings.value(QStringLiteral("window/geometry")).toByteArray());

    m_concurrencySpin->setValue(settings.value(QStringLiteral("queue/concurrency"), 2).toInt());

    m_pendingHardwareBackend = settings.value(QStringLiteral("queue/hardwareBackend")).toString();
    if (!m_pendingHardwareBackend.isEmpty()) {
        const int index = m_hardwareCombo->findData(m_pendingHardwareBackend);
        if (index >= 0) {
            m_hardwareCombo->setCurrentIndex(index);
            m_pendingHardwareBackend.clear();
        }
        // If the vendor isn't in the combo yet (GPU detection still running),
        // populateHardwareCombo() picks up m_pendingHardwareBackend once it finishes.
    }

    const int ruleCount = settings.beginReadArray(QStringLiteral("watchFolders/rules"));
    for (int i = 0; i < ruleCount; ++i) {
        settings.setArrayIndex(i);
        watch::WatchRule rule;
        rule.folderPath = settings.value(QStringLiteral("folderPath")).toString();
        rule.targetExt = settings.value(QStringLiteral("targetExt")).toString();
        rule.parameters = settings.value(QStringLiteral("parameters")).toMap();
        rule.enabled = settings.value(QStringLiteral("enabled"), true).toBool();
        if (!rule.folderPath.isEmpty() && QDir(rule.folderPath).exists()) {
            m_watchFolderManager->addRule(rule);
        }
    }
    settings.endArray();
}

void MainWindow::saveSettings() {
    QSettings settings(QStringLiteral("MediaSuite"), QCoreApplication::applicationName());

    if (isWindow()) settings.setValue(QStringLiteral("window/geometry"), saveGeometry());
    settings.setValue(QStringLiteral("queue/concurrency"), m_concurrencySpin->value());
    settings.setValue(QStringLiteral("queue/hardwareBackend"), m_hardwareCombo->currentData().toString());

    const QVector<WatchRule> &rules = m_watchFolderManager->rules();
    settings.beginWriteArray(QStringLiteral("watchFolders/rules"));
    for (int i = 0; i < rules.size(); ++i) {
        settings.setArrayIndex(i);
        settings.setValue(QStringLiteral("folderPath"), rules.at(i).folderPath);
        settings.setValue(QStringLiteral("targetExt"), rules.at(i).targetExt);
        settings.setValue(QStringLiteral("parameters"), rules.at(i).parameters);
        settings.setValue(QStringLiteral("enabled"), rules.at(i).enabled);
    }
    settings.endArray();
}

void MainWindow::closeEvent(QCloseEvent *event) {
    saveSettings();
    QMainWindow::closeEvent(event);
}

void MainWindow::removeRowForJob(const QUuid &jobId) {
    for (int row = 0; row < m_queueTable->rowCount(); ++row) {
        if (m_queueTable->item(row, ColumnFile)->data(RoleJobId).toUuid() == jobId) {
            m_queueTable->removeRow(row);
            return;
        }
    }
}

void MainWindow::onQueueRowsMoved() {
    QList<QUuid> order;
    order.reserve(m_queueTable->rowCount());
    for (int row = 0; row < m_queueTable->rowCount(); ++row) {
        order << m_queueTable->item(row, ColumnFile)->data(RoleJobId).toUuid();
    }
    m_jobManager->setJobOrder(order);
}

void MainWindow::moveQueueRow(const QUuid &jobId, int step) {
    int row = 0;
    while (row < m_queueTable->rowCount() && m_queueTable->item(row, ColumnFile)->data(RoleJobId).toUuid() != jobId) {
        ++row;
    }
    int target = row + step;
    while (target >= 0 && target < m_queueTable->rowCount() && m_queueTable->isRowHidden(target)) {
        target += step; // rows left out by the filter
    }
    if (row >= m_queueTable->rowCount() || target < 0 || target >= m_queueTable->rowCount()) {
        return;
    }
    for (int column = 0; column < m_queueTable->columnCount(); ++column) {
        QTableWidgetItem *moved = m_queueTable->takeItem(row, column);
        QTableWidgetItem *other = m_queueTable->takeItem(target, column);
        m_queueTable->setItem(target, column, moved);
        m_queueTable->setItem(row, column, other);
    }
    m_queueTable->selectRow(target);
    onQueueRowsMoved();
}

void MainWindow::showQueueContextMenu(const QPoint &pos) {
    QTableWidgetItem *item = m_queueTable->itemAt(pos);
    if (!item) {
        return;
    }
    const QUuid jobId = m_queueTable->item(item->row(), ColumnFile)->data(RoleJobId).toUuid();
    ConversionJob *job = m_jobManager->findJob(jobId);
    if (!job) {
        return;
    }

    QMenu menu(this);
    const JobStatus status = job->status();

    if (status == JobStatus::Failed || status == JobStatus::Cancelled) {
        menu.addAction(QStringLiteral("Retry"), this, [this, jobId]() {
            m_jobManager->retryJob(jobId);
            m_jobManager->startQueue();
        });
    }
    if (status == JobStatus::Queued) {
        menu.addAction(QStringLiteral("Pause"), this, [this, jobId]() { m_jobManager->pauseJob(jobId); });
    }
    if (status == JobStatus::Paused) {
        menu.addAction(QStringLiteral("Resume"), this, [this, jobId]() { m_jobManager->resumeJob(jobId); });
    }
    if (status == JobStatus::Running || status == JobStatus::Queued || status == JobStatus::Paused) {
        menu.addAction(QStringLiteral("Cancel"), this, [this, jobId]() { m_jobManager->cancelJob(jobId); });
    }
    if (status == JobStatus::Completed && QFileInfo::exists(job->outputPath())) {
        const QString path = job->outputPath();
        menu.addAction(QStringLiteral("Copy file"), this, [path] {
            auto *data = new QMimeData;
            data->setUrls({QUrl::fromLocalFile(path)}); // paste it straight into a chat
            QGuiApplication::clipboard()->setMimeData(data);
        });
#ifdef Q_OS_ANDROID
        menu.addAction(QStringLiteral("Open file"), this, [path] { androidsupport::openFile(path); });
        menu.addAction(QStringLiteral("Share file"), this, [path] { androidsupport::shareFile(path); });
#else
        menu.addAction(QStringLiteral("Open file"), this, [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); });
#endif
        if (FormatRegistry::instance().categoryOf(QFileInfo(path).suffix()) == FormatCategory::Video)
            menu.addAction(QStringLiteral("Add to library"), this, [this, path] { emit importRequested(path); });
    }
    menu.addAction(QStringLiteral("Media Info..."), this, [this, jobId]() { showMediaInfo(jobId); });
    menu.addSeparator();
    // The same as dragging the row, which a finger cannot do.
    menu.addAction(QStringLiteral("Move up"), this, [this, jobId]() { moveQueueRow(jobId, -1); });
    menu.addAction(QStringLiteral("Move down"), this, [this, jobId]() { moveQueueRow(jobId, 1); });
    menu.addAction(QStringLiteral("Remove from queue"), this, [this, jobId]() { m_jobManager->removeJob(jobId); });

    menu.exec(m_queueTable->viewport()->mapToGlobal(pos));
}

void MainWindow::showMediaInfo(const QUuid &jobId) {
    ConversionJob *job = m_jobManager->findJob(jobId);
    if (!job) {
        return;
    }

    const QFileInfo info(job->inputPath());
    QString text = QStringLiteral("File: %1\nSize: %2 MB\n")
                       .arg(info.fileName())
                       .arg(info.size() / 1024.0 / 1024.0, 0, 'f', 2);

    const FormatCategory category = FormatRegistry::instance().categoryOf(info.suffix().toLower());
    if (category == FormatCategory::Video || category == FormatCategory::Audio) {
        const auto probe = magnify::engines::ffmpeg::FFprobe::probe(job->inputPath());
        if (probe.valid) {
            text += QStringLiteral("Duration: %1 s\n").arg(probe.durationSeconds, 0, 'f', 1);
            if (category == FormatCategory::Video) {
                text += QStringLiteral("Resolution: %1x%2\n").arg(probe.width).arg(probe.height);
                text += QStringLiteral("Frame rate: %1 fps\n").arg(probe.frameRate, 0, 'f', 2);
                text += QStringLiteral("Video codec: %1\n").arg(probe.videoCodec);
            }
            if (!probe.audioCodec.isEmpty()) {
                text += QStringLiteral("Audio codec: %1\n").arg(probe.audioCodec);
                text += QStringLiteral("Sample rate: %1 Hz\n").arg(probe.audioSampleRate);
                text += QStringLiteral("Channels: %1\n").arg(probe.audioChannels);
            }
            if (probe.bitrateBps > 0) {
                text += QStringLiteral("Bitrate: %1 kbps\n").arg(probe.bitrateBps / 1000);
            }
        } else {
            text += QStringLiteral("\n(Could not probe media info: %1)").arg(probe.errorMessage);
        }
    }

    QMessageBox::information(this, QStringLiteral("Media Info"), text);
}

void MainWindow::updateStatusBar() {
    int running = 0, queued = 0;
    for (ConversionJob *job : m_jobManager->jobs()) {
        if (job->status() == JobStatus::Running || job->status() == JobStatus::Preparing) {
            ++running;
        } else if (job->status() == JobStatus::Queued) {
            ++queued;
        }
    }
    m_statusJobsLabel->setText(QStringLiteral("Active jobs: %1    Queued: %2    Total: %3")
                                    .arg(running)
                                    .arg(queued)
                                    .arg(m_jobManager->jobs().size()));
}

} // namespace magnify::ui
