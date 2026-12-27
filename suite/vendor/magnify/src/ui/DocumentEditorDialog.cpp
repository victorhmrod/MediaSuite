#include "DocumentEditorDialog.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHash>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QSize>
#include <QTemporaryDir>
#include <QTimer>
#include <QTransform>
#include <QVBoxLayout>

#include "core/ConversionJob.h"
#include "core/HostProcess.h"
#include "core/JobManager.h"
#include "engines/pdf/PdfEngine.h"

#include <algorithm>
#include <memory>

using magnify::core::ConversionJob;
using magnify::core::JobManager;
using magnify::engines::pdf::PdfEngine;

namespace magnify::ui {

namespace {
constexpr int RoleSourceIndex = Qt::UserRole + 1;
constexpr int RolePageNumber = Qt::UserRole + 2;
constexpr int RoleRotation = Qt::UserRole + 3;
constexpr QSize kThumbnailSize(120, 160);

QPixmap rotatePixmap(const QPixmap &pixmap, int degrees) {
    if (degrees == 0 || pixmap.isNull()) {
        return pixmap;
    }
    return pixmap.transformed(QTransform().rotate(degrees), Qt::SmoothTransformation);
}
} // namespace

DocumentEditorDialog::DocumentEditorDialog(const QString &filePath, JobManager *jobManager, QWidget *parent)
    : QDialog(parent), m_jobManager(jobManager) {
    setWindowTitle(QStringLiteral("Document Editor"));
    setMinimumSize(760, 560);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel(
#ifdef Q_OS_ANDROID
        QStringLiteral("Tap pages to select them, then move, rotate or delete them."), this));
#else
        QStringLiteral("Drag pages to reorder. Select one or more to delete or rotate."), this));
#endif

    m_pageGrid = new QListWidget(this);
    m_pageGrid->setViewMode(QListWidget::IconMode);
    m_pageGrid->setIconSize(kThumbnailSize);
    m_pageGrid->setGridSize(QSize(kThumbnailSize.width() + 24, kThumbnailSize.height() + 40));
    m_pageGrid->setResizeMode(QListWidget::Adjust);
    m_pageGrid->setMovement(QListWidget::Snap);
    m_pageGrid->setDragDropMode(QAbstractItemView::InternalMove);
    m_pageGrid->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_pageGrid->setSpacing(8);
    layout->addWidget(m_pageGrid, 1);

    auto *pageButtons = new QHBoxLayout();
    auto *insertButton = new QPushButton(QStringLiteral("Insert Pages From PDF..."), this);
    connect(insertButton, &QPushButton::clicked, this, &DocumentEditorDialog::insertPdf);
    pageButtons->addWidget(insertButton);
    auto *rotateLeftButton = new QPushButton(QStringLiteral("Rotate Left"), this);
    connect(rotateLeftButton, &QPushButton::clicked, this, [this]() { rotateSelectedPages(-90); });
    pageButtons->addWidget(rotateLeftButton);
    auto *rotateRightButton = new QPushButton(QStringLiteral("Rotate Right"), this);
    connect(rotateRightButton, &QPushButton::clicked, this, [this]() { rotateSelectedPages(90); });
    pageButtons->addWidget(rotateRightButton);
    auto *deleteButton = new QPushButton(QStringLiteral("Delete Selected"), this);
    connect(deleteButton, &QPushButton::clicked, this, &DocumentEditorDialog::deleteSelectedPages);
    pageButtons->addWidget(deleteButton);
#ifdef Q_OS_ANDROID
    // A finger scrolls the pages instead of dragging them.
    auto *moveButton = new QPushButton(QStringLiteral("Move To..."), this);
    connect(moveButton, &QPushButton::clicked, this, &DocumentEditorDialog::moveSelectedPages);
    pageButtons->addWidget(moveButton);
#endif
    pageButtons->addStretch(1);
    layout->addLayout(pageButtons);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *exportButton = buttons->addButton(QStringLiteral("Export"), QDialogButtonBox::AcceptRole);
    exportButton->setDefault(true);
    connect(exportButton, &QPushButton::clicked, this, &DocumentEditorDialog::exportEdit);
    layout->addWidget(buttons);

    if (!appendSourcePages(filePath)) {
        // appendSourcePages already showed the error; nothing usable to edit.
        QTimer::singleShot(0, this, &QDialog::reject);
    }
}

bool DocumentEditorDialog::appendSourcePages(const QString &path) {
    const int pageCount = PdfEngine::pageCount(path);
    if (pageCount <= 0) {
        QMessageBox::warning(this, QStringLiteral("Document Editor"),
                              QStringLiteral("Could not read \"%1\" as a PDF (is qpdf installed?).")
                                  .arg(QFileInfo(path).fileName()));
        return false;
    }

    const int sourceIndex = m_sources.size();
    m_sources << path;

    // Keeps the room of the picture that comes later.
    QPixmap blank(kThumbnailSize);
    blank.fill(Qt::transparent);
    for (int page = 1; page <= pageCount; ++page) {
        auto *item = new QListWidgetItem(QIcon(blank), QStringLiteral("Page %1").arg(page));
        item->setData(RoleSourceIndex, sourceIndex);
        item->setData(RolePageNumber, page);
        item->setData(RoleRotation, 0);
        item->setFlags(item->flags() & ~Qt::ItemIsEditable);
        m_pageGrid->addItem(item);
    }
    renderThumbnails(path, sourceIndex);
    return true;
}

void DocumentEditorDialog::renderThumbnails(const QString &path, int sourceIndex) {
    auto folder = std::make_shared<QTemporaryDir>(
        QDir(magnify::core::HostProcess::sharedTempDir()).filePath(QStringLiteral("magnify_docthumb_XXXXXX")));
    if (!folder->isValid()) {
        return; // the pages stay usable without pictures
    }
    auto *process = new QProcess(this);
    auto *timer = new QTimer(process);
    const auto show = [this, folder, sourceIndex](bool finished) {
        // Pages are written in order as <prefix>-<number>.png; until the end, the last one may be incomplete.
        QStringList files = QDir(folder->path()).entryList({QStringLiteral("page-*.png")}, QDir::Files, QDir::Name);
        if (!finished && !files.isEmpty()) {
            files.removeLast();
        }
        QHash<int, QPixmap> thumbnails;
        for (const QString &file : std::as_const(files)) {
            const QString filePath = folder->filePath(file);
            thumbnails.insert(QFileInfo(file).completeBaseName().section(QLatin1Char('-'), -1).toInt(), QPixmap(filePath));
            QFile::remove(filePath);
        }
        for (int row = 0; !thumbnails.isEmpty() && row < m_pageGrid->count(); ++row) {
            QListWidgetItem *item = m_pageGrid->item(row);
            if (item->data(RoleSourceIndex).toInt() != sourceIndex) {
                continue;
            }
            const QPixmap thumbnail = thumbnails.take(item->data(RolePageNumber).toInt());
            if (!thumbnail.isNull()) {
                item->setIcon(QIcon(rotatePixmap(thumbnail.scaled(kThumbnailSize, Qt::KeepAspectRatio, Qt::SmoothTransformation),
                                                 item->data(RoleRotation).toInt())));
            }
        }
    };
    connect(timer, &QTimer::timeout, this, [show] { show(false); });
    connect(process, &QProcess::finished, this, [show, process] {
        show(true);
        process->deleteLater();
    });
    timer->start(200);
    // A low resolution: thumbnails only need to be recognizable.
    magnify::core::HostProcess::start(process, QStringLiteral("pdftoppm"),
                                       {QStringLiteral("-png"), QStringLiteral("-r"), QStringLiteral("50"), path,
                                        folder->filePath(QStringLiteral("page"))});
}

void DocumentEditorDialog::insertPdf() {
    const QString path =
        QFileDialog::getOpenFileName(this, QStringLiteral("Insert pages from PDF"), QString(), QStringLiteral("PDF files (*.pdf)"));
    if (!path.isEmpty()) {
        appendSourcePages(path);
    }
}

void DocumentEditorDialog::deleteSelectedPages() {
    const QList<QListWidgetItem *> selected = m_pageGrid->selectedItems();
    if (selected.isEmpty()) {
        return;
    }
    if (selected.size() >= m_pageGrid->count()) {
        QMessageBox::warning(this, QStringLiteral("Document Editor"),
                              QStringLiteral("The document needs at least one page."));
        return;
    }
    for (QListWidgetItem *item : selected) {
        delete m_pageGrid->takeItem(m_pageGrid->row(item));
    }
}

void DocumentEditorDialog::moveSelectedPages() {
    QList<int> rows;
    for (QListWidgetItem *item : m_pageGrid->selectedItems()) {
        rows << m_pageGrid->row(item);
    }
    if (rows.isEmpty()) {
        return;
    }
    std::sort(rows.begin(), rows.end());
    const int last = int(m_pageGrid->count() - rows.size() + 1);
    bool ok = false;
    const int position = QInputDialog::getInt(this, QStringLiteral("Move pages"), QStringLiteral("New position in the document (1 to %1):").arg(last),
                                              qMin(rows.first() + 1, last), 1, last, 1, &ok);
    if (!ok) {
        return;
    }
    QList<QListWidgetItem *> moving;
    for (int i = int(rows.size()) - 1; i >= 0; --i) {
        moving.prepend(m_pageGrid->takeItem(rows.at(i)));
    }
    for (int i = 0; i < moving.size(); ++i) {
        m_pageGrid->insertItem(position - 1 + i, moving.at(i));
        moving.at(i)->setSelected(true);
    }
    m_pageGrid->scrollToItem(moving.first());
}

void DocumentEditorDialog::rotateSelectedPages(int deltaDegrees) {
    const QList<QListWidgetItem *> selected = m_pageGrid->selectedItems();
    for (QListWidgetItem *item : selected) {
        const int newRotation = ((item->data(RoleRotation).toInt() + deltaDegrees) % 360 + 360) % 360;
        item->setData(RoleRotation, newRotation);
        item->setIcon(QIcon(rotatePixmap(item->icon().pixmap(kThumbnailSize), deltaDegrees)));
    }
}

void DocumentEditorDialog::exportEdit() {
    const int pageTotal = m_pageGrid->count();
    if (pageTotal == 0) {
        QMessageBox::warning(this, QStringLiteral("Document Editor"), QStringLiteral("Nothing to export."));
        return;
    }

    QVariantList pages;
    QVariantMap rotations;
    for (int row = 0; row < pageTotal; ++row) {
        QListWidgetItem *item = m_pageGrid->item(row);
        pages << QVariantMap{{QStringLiteral("source"), item->data(RoleSourceIndex)},
                              {QStringLiteral("page"), item->data(RolePageNumber)}};
        const int rotation = item->data(RoleRotation).toInt();
        if (rotation != 0) {
            rotations.insert(QString::number(row + 1), rotation);
        }
    }

    const QFileInfo firstInfo(m_sources.first());
    QString outputPath = firstInfo.absoluteDir().filePath(QStringLiteral("Edited document.pdf"));
    int suffix = 2;
    while (QFileInfo::exists(outputPath)) {
        outputPath = firstInfo.absoluteDir().filePath(QStringLiteral("Edited document %1.pdf").arg(suffix++));
    }

    auto job = std::make_unique<ConversionJob>(m_sources.first(), outputPath);
    job->setExtraInputPaths(m_sources.mid(1));
    job->setSourceFormat(QStringLiteral("pdf"));
    job->setTargetFormat(QStringLiteral("pdf"));
    job->setEngineName(QStringLiteral("PDF Tools"));
    job->setParameters({
        {QStringLiteral("operation"), QStringLiteral("documentEdit")},
        {QStringLiteral("pages"), pages},
        {QStringLiteral("rotations"), rotations},
    });

    m_jobManager->addJob(std::move(job));
    m_jobManager->startQueue();
    accept();
}

} // namespace magnify::ui
