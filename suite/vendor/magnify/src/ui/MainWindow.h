#pragma once

#include <QFutureWatcher>
#include <QMainWindow>
#include <QMap>
#include <QTimer>
#include <QVariantMap>
#include <memory>

#include "core/FormatRegistry.h"

QT_BEGIN_NAMESPACE
class QTableWidget;
class QComboBox;
class QLineEdit;
class QPushButton;
class QLabel;
class QSpinBox;
class QStackedWidget;
class QCloseEvent;
QT_END_NAMESPACE

namespace magnify::engines::ffmpeg { class FFmpegMediaEngine; }
namespace magnify::engines::pdf { class PdfEngine; }
namespace magnify::engines::archive { class ArchiveEngine; }
namespace magnify::engines::document { class DocumentEngine; }
namespace magnify::engines::model3d { class Model3DEngine; }
namespace magnify::core { class JobManager; class ConversionJob; }
namespace magnify::watch { class WatchFolderManager; struct WatchRule; }
namespace magnify::plugins { class PluginManager; }

namespace magnify::ui {

// Top-level window. Contains no conversion logic itself — it only translates
// user actions (drag-and-drop, popup format selection, filter/sort controls)
// into JobManager calls, and reflects ConversionJob state back into the
// queue table.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Entry point for files handed in from outside the UI (CLI argument from
    // the Windows "Convert with MagnifyFactory" context menu integration).
    void openExternalFile(const QString &filePath);
    // Files handed in by the context menu (possibly from several processes,
    // one per selected file). Requests arriving within a short window are
    // batched so they all share one dialog / one set of jobs. A non-empty
    // targetFormat skips the dialog and converts straight to that format.
    void openExternalFiles(const QStringList &filePaths, const QString &targetFormat = {});
    // outputDirectory defaults to the input file's folder.
    magnify::core::ConversionJob* enqueueFile(const QString &inputPath, const QString &targetExt, const QVariantMap &presetParameters = {},
                                              const QString &outputDirectory = {});
    magnify::core::JobManager& jobManager() { return *m_jobManager; }

signals:
    void importRequested(QString path);

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    void flushExternalRequests();
    QMap<QString, QStringList> m_pendingExternal; // target format ("" = ask) -> files
    QTimer *m_externalBatchTimer = nullptr;

    void buildUi();
    void addInputFile(const QString &filePath);
    // Groups files by format category and shows one ConvertDialog per group
    // (not one per file) so batch drops/folder adds pick a format once and
    // apply it to every matching file.
    void addInputFiles(const QStringList &paths);
    void addInputFolder();
    // Merges PDFs and/or images (any mix) into one PDF — each image becomes
    // a page, via PdfEngine's merge operation.
    void mergeIntoPdf(const QStringList &files);
    void compressToZip(const QStringList &files);
    void extractArchive(const QString &archivePath);
    void refreshRow(magnify::core::ConversionJob *job);
    void appendRow(magnify::core::ConversionJob *job);
    void onFilterCategoryChanged(int index);
    // Hides queue rows whose job category doesn't match m_activeCategory.
    void applyQueueFilter();
    // Reorders queue rows according to m_sortCombo's current key, then syncs
    // the new visual order back into JobManager's processing order.
    void applyQueueSort();
    void updateStatusBar();
    void populateHardwareCombo();
    void onHardwareDetectionFinished();
    void openWatchFoldersDialog();
    void openPresetManagerDialog();
    void openVideoEditorDialog();
    void openCompressDialog(const QStringList &files);
    void openAudioEditorDialog();
    void openModel3DEditorDialog(const QString &filePath);
    void openImageEditorDialog(const QString &filePath);
    void openDocumentEditorDialog(const QString &filePath);
    void onWatchedFileDetected(const QString &filePath, const magnify::watch::WatchRule &rule);
    void loadSettings();
    void saveSettings();
    void showQueueContextMenu(const QPoint &pos);
    void showMediaInfo(const QUuid &jobId);
    void onQueueRowsMoved();
    void moveQueueRow(const QUuid &jobId, int step);
    void removeRowForJob(const QUuid &jobId);

    std::unique_ptr<magnify::engines::ffmpeg::FFmpegMediaEngine> m_ffmpegEngine;
    std::unique_ptr<magnify::engines::pdf::PdfEngine> m_pdfEngine;
    std::unique_ptr<magnify::engines::archive::ArchiveEngine> m_archiveEngine;
    std::unique_ptr<magnify::engines::document::DocumentEngine> m_documentEngine;
    std::unique_ptr<magnify::engines::model3d::Model3DEngine> m_model3dEngine;
    std::unique_ptr<magnify::core::JobManager> m_jobManager;
    std::unique_ptr<magnify::watch::WatchFolderManager> m_watchFolderManager;
    std::unique_ptr<magnify::plugins::PluginManager> m_pluginManager;

    QComboBox *m_filterCombo = nullptr;
    QComboBox *m_sortCombo = nullptr;
    QTableWidget *m_queueTable = nullptr;
    QPushButton *m_startButton = nullptr;
    QPushButton *m_dropZoneButton = nullptr;
    QSpinBox *m_concurrencySpin = nullptr;
    QComboBox *m_hardwareCombo = nullptr;
    QLabel *m_statusJobsLabel = nullptr;
    QFutureWatcher<void> m_hardwareDetectionWatcher;

    // FormatCategory::Unknown doubles as "All Categories" for the filter
    // combo — real queue rows never carry that category (unrecognized files
    // are rejected before they can be enqueued).
    magnify::core::FormatCategory m_activeCategory = magnify::core::FormatCategory::Unknown;
    int m_nextQueueOrder = 0; // monotonic counter stamped on each row for the "Order added" sort key
    QString m_pendingHardwareBackend; // restored from settings, applied once the combo is fully populated
};

} // namespace magnify::ui
