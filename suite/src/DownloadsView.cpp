#include "DownloadsView.h"
#include "Theme.h"
#include "MediaImportService.h"
#ifdef Q_OS_ANDROID
#include "AndroidSupport.h"
#endif
#include "ui/MainWindow.h"
#include "core/ConversionJob.h"
#include "core/JobManager.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkReply>
#include <QProgressBar>
#include <QRegularExpression>
#include <QPushButton>
#include <QScrollArea>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>

void populateConversionFormats(QComboBox* combo)
{
    using namespace magnify::core;
    combo->addItem(QStringLiteral("Keep downloaded format"), QString());
    for (const auto& format : FormatRegistry::instance().all()) {
        if (!format.supportsOutput) continue;
        QString category;
        if (format.category == FormatCategory::Video) category = QStringLiteral("Video");
        if (format.category == FormatCategory::Audio) category = QStringLiteral("Audio");
        if (format.category == FormatCategory::Image) category = QStringLiteral("Image (first frame)");
        if (category.isEmpty()) continue;
        combo->addItem(QStringLiteral("%1 · %2").arg(category, format.extension.toUpper()), format.extension);
    }
}

// Originals downloaded only to be converted live here, one folder per download.
QString downloadTempRoot()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath(QStringLiteral("MediaSuite downloads"));
}

// Moves a file into a folder without replacing anything already there.
QString moveWithoutOverwrite(const QString& source, const QString& directory)
{
    const QFileInfo info(source);
    QDir().mkpath(directory);
    QString target = QDir(directory).filePath(info.fileName());
    for (int suffix = 2; QFileInfo::exists(target); ++suffix)
        target = QDir(directory).filePath(QStringLiteral("%1 (%2).%3").arg(info.completeBaseName()).arg(suffix).arg(info.suffix()));
    // QFile::rename copies and deletes when the folders are on different drives.
    return QFile::rename(source, target) ? target : QString();
}

// Both metadata lookup and downloads use the original Python engine.
void startDownloadWorker(QProcess& process)
{
#ifdef Q_OS_ANDROID
    process.setProcessEnvironment(QProcessEnvironment::systemEnvironment());
    process.start(QStandardPaths::findExecutable(QStringLiteral("python")), {QStringLiteral("-u"), qEnvironmentVariable("MEDIA_SUITE_TOOLS") + QStringLiteral("/download_worker.py")});
#else
    const QString bundled = QCoreApplication::applicationDirPath() + QStringLiteral("/worker/download-worker.exe");
    process.setProcessEnvironment(QProcessEnvironment::systemEnvironment());
    if (QFileInfo::exists(bundled)) {
        process.start(bundled, {});
        return;
    }
    process.start(qEnvironmentVariable("MEDIA_SUITE_PYTHON", "python"),
                  {QStringLiteral("-u"), QStringLiteral(MEDIA_SUITE_SOURCE_DIR "/suite/download_worker.py")});
#endif
}

DownloadCard::DownloadCard(QJsonObject request, magnify::ui::MainWindow& converter, QWidget* parent)
    : QFrame(parent), m_converter(&converter), m_request(std::move(request)), m_id(QUuid::createUuid().toString(QUuid::WithoutBraces).left(8))
{
    if (!m_request.value(QStringLiteral("convertTo")).toString().isEmpty()) {
        m_tempDirectory = QDir(downloadTempRoot()).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
        QDir().mkpath(m_tempDirectory);
        m_request.insert(QStringLiteral("outputDirectory"), m_request.value(QStringLiteral("directory")));
        m_request.insert(QStringLiteral("directory"), m_tempDirectory);
    }
    setObjectName(QStringLiteral("Card"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 16, 18, 16);
    auto* title = new QLabel(m_request.value(QStringLiteral("title")).toString(), this);
    title->setWordWrap(true);
    title->setTextFormat(Qt::PlainText);
    title->setObjectName(QStringLiteral("SectionTitle"));
    layout->addWidget(title);
    m_status = new QLabel(QStringLiteral("Queued…"), this);
    m_status->setWordWrap(true);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setProperty("muted", true);
    layout->addWidget(m_status);
    m_progress = new QProgressBar(this);
    m_progress->setTextVisible(false);
    m_progress->setValue(0);
    layout->addWidget(m_progress);
    m_outputFormat = new QComboBox(this);
    m_outputFormat->setObjectName(QStringLiteral("conversionFormat"));
    populateConversionFormats(m_outputFormat);
    m_outputFormat->setCurrentIndex(qMax(0, m_outputFormat->findData(m_request.value(QStringLiteral("convertTo")).toString())));
    m_outputFormat->hide();
    layout->addWidget(m_outputFormat);
    auto* actions = new QHBoxLayout;
    m_cancel = new QPushButton(QStringLiteral("Cancel"), this);
    m_retry = new QPushButton(QStringLiteral("Retry"), this);
    m_retry->setObjectName(QStringLiteral("retryDownload"));
    m_open = new QPushButton(QStringLiteral("Open"), this);
    m_folder = new QPushButton(QStringLiteral("Show in folder"), this);
    m_import = new QPushButton(QStringLiteral("Add to library"), this);
    m_convert = new QPushButton(QStringLiteral("Convert"), this);
    m_convert->setObjectName(QStringLiteral("convertDownload"));
    for (auto* button : {m_cancel, m_retry, m_open, m_folder, m_import, m_convert}) {
        actions->addWidget(button);
        button->setVisible(button == m_cancel);
    }
    actions->addStretch();
    layout->addLayout(actions);
    connect(m_cancel, &QPushButton::clicked, this, &DownloadCard::cancel);
    connect(m_retry, &QPushButton::clicked, this, [this] {
        if (!m_conversions.isEmpty() && m_converter) {
            for (const auto& job : m_conversions) {
                if (job) continue;
                m_conversions.clear();
                m_state = QStringLiteral("done");
                OnConvertCallback();
                return;
            }
            m_conversionCancelled = false;
            m_state = QStringLiteral("converting");
            for (const auto& job : m_conversions)
                if (job) m_converter->jobManager().retryJob(job->id());
            m_converter->jobManager().startQueue();
            OnConversionChangedCallback();
            return;
        }
        m_state = QStringLiteral("queued");
        m_status->setText(QStringLiteral("Queued…"));
        m_retry->hide();
        m_cancel->show();
        m_progress->setRange(0, 100);
        m_progress->setValue(0);
        emit stateChanged();
    });
#ifdef Q_OS_ANDROID
    m_folder->setText(QStringLiteral("Share"));
    connect(m_open, &QPushButton::clicked, this, [this] { androidsupport::openFile(m_path); });
    connect(m_folder, &QPushButton::clicked, this, [this] { androidsupport::shareFile(m_path); });
#else
    connect(m_open, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(m_path)); });
    connect(m_folder, &QPushButton::clicked, this, [this] {
        QProcess::startDetached(QStringLiteral("explorer.exe"), {QStringLiteral("/select,"), QDir::toNativeSeparators(m_path)});
    });
#endif
    connect(m_import, &QPushButton::clicked, this, [this] { emit importRequested(m_path); });
    connect(m_convert, &QPushButton::clicked, this, &DownloadCard::OnConvertCallback);
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &DownloadCard::OnReadyReadCallback);
    connect(&m_process, &QProcess::started, this, [this] {
        m_process.write(QJsonDocument(m_request).toJson(QJsonDocument::Compact) + '\n');
    });
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        m_state = QStringLiteral("error");
        m_status->setText(QStringLiteral("Could not start the download engine: %1").arg(m_process.errorString()));
        m_cancel->hide();
        m_retry->show();
        emit stateChanged();
    });
    connect(&m_process, &QProcess::finished, this, [this] {
        OnReadyReadCallback();
        if (m_state == QStringLiteral("running")) {
            m_state = QStringLiteral("error");
            m_status->setText(QStringLiteral("The download engine stopped. %1").arg(QString::fromUtf8(m_process.readAllStandardError()).right(1200)));
        }
        updateActions();
        emit stateChanged();
    });
}

DownloadCard::~DownloadCard()
{
    if (m_converter) {
        for (const auto& job : m_conversions)
            if (job) m_converter->jobManager().cancelJob(job->id());
    }
    if (m_process.state() != QProcess::NotRunning) {
        m_process.disconnect(this);
#ifdef Q_OS_ANDROID
        m_process.kill();
#else
        QProcess::execute(QStringLiteral("taskkill.exe"), {QStringLiteral("/PID"), QString::number(m_process.processId()), QStringLiteral("/T"), QStringLiteral("/F")});
#endif
        m_process.waitForFinished(3000);
    }
    if (!m_tempDirectory.isEmpty()) QDir(m_tempDirectory).removeRecursively();
}

QJsonObject DownloadCard::snapshot() const
{
    QJsonArray files;
    for (const QString& path : m_downloadPaths.isEmpty() && !m_path.isEmpty() ? QStringList{m_path} : m_downloadPaths)
        files.append(QDir::toNativeSeparators(path));
    return {
        {QStringLiteral("id"), m_id},
        {QStringLiteral("url"), m_request.value(QStringLiteral("url"))},
        {QStringLiteral("title"), m_request.value(QStringLiteral("title"))},
        {QStringLiteral("format"), m_request.value(QStringLiteral("convertTo")).toString().isEmpty() ? QStringLiteral("original")
                                                                                                         : m_request.value(QStringLiteral("convertTo")).toString()},
        {QStringLiteral("state"), m_state},
        {QStringLiteral("status"), m_status->text()},
        {QStringLiteral("progress"), m_progress->value()},
        {QStringLiteral("files"), files},
    };
}

bool DownloadCard::active() const
{
    return m_state == QStringLiteral("queued") || m_state == QStringLiteral("converting") || downloading();
}

bool DownloadCard::queued() const
{
    return m_state == QStringLiteral("queued");
}

bool DownloadCard::downloading() const
{
    return m_process.state() != QProcess::NotRunning;
}

void DownloadCard::start()
{
    m_state = QStringLiteral("running");
    m_buffer.clear();
    m_status->setText(QStringLiteral("Connecting…"));
    startDownloadWorker(m_process);
}

void DownloadCard::cancel()
{
    if (!active()) return;
    if (m_state == QStringLiteral("converting") && m_converter) {
        m_conversionCancelled = true;
        for (const auto& job : m_conversions)
            if (job) m_converter->jobManager().cancelJob(job->id());
        OnConversionChangedCallback();
        return;
    }
    m_state = QStringLiteral("cancelled");
    m_status->setText(QStringLiteral("Cancelled"));
    m_cancel->hide();
    m_retry->setVisible(m_process.state() == QProcess::NotRunning);
    if (m_process.state() != QProcess::NotRunning) {
        m_process.write("cancel\n");
        QTimer::singleShot(3000, this, [this] {
            if (m_state != QStringLiteral("cancelled") || m_process.state() == QProcess::NotRunning) return;
#ifdef Q_OS_ANDROID
            m_process.kill();
#else
            QProcess::startDetached(QStringLiteral("taskkill.exe"), {QStringLiteral("/PID"), QString::number(m_process.processId()), QStringLiteral("/T"), QStringLiteral("/F")});
#endif
        });
    }
    emit stateChanged();
}

void DownloadCard::OnReadyReadCallback()
{
    m_buffer += m_process.readAllStandardOutput();
    while (m_buffer.contains('\n')) {
        const int end = int(m_buffer.indexOf('\n'));
        const auto event = QJsonDocument::fromJson(m_buffer.left(end)).object();
        m_buffer.remove(0, end + 1);
        if (event.isEmpty() || m_state == QStringLiteral("cancelled")) continue;
        m_status->setText(event.value(QStringLiteral("message")).toString());
        if (event.value(QStringLiteral("type")) == QStringLiteral("progress")) {
            const double percent = event.value(QStringLiteral("percent")).toDouble(-1);
            m_progress->setRange(0, percent < 0 ? 0 : 100);
            m_progress->setValue(int(percent));
            continue;
        }
        m_state = event.value(QStringLiteral("state")).toString();
        if (m_state != QStringLiteral("done")) continue;
        m_path = event.value(QStringLiteral("path")).toString();
        m_progress->setRange(0, 100);
        m_progress->setValue(100);
        m_downloadPaths.clear();
        for (const auto path : event.value(QStringLiteral("paths")).toArray())
            if (QFileInfo(path.toString()).isFile()) m_downloadPaths.append(path.toString());
        if (m_downloadPaths.isEmpty() && QFileInfo(m_path).isFile()) m_downloadPaths.append(m_path);
        updateActions();
        if (!m_request.value(QStringLiteral("convertTo")).toString().isEmpty()) {
            OnConvertCallback();
            continue;
        }
        const bool video = QFileInfo::exists(m_path) && (QFileInfo(m_path).isDir() || lf::MediaImportService::isVideoFile(m_path));
        if (video && m_request.value(QStringLiteral("autoImport")).toBool())
            emit importRequested(m_path);
    }
}

void DownloadCard::updateActions()
{
    const bool busy = active();
    const bool exists = QFileInfo::exists(m_path);
    m_cancel->setVisible(busy);
    m_retry->setVisible(!busy && (m_state == QStringLiteral("error") || m_state == QStringLiteral("cancelled")));
#ifdef Q_OS_ANDROID
    const bool sendable = QFileInfo(m_path).isFile();  // other apps take files, not folders
#else
    const bool sendable = exists;
#endif
    m_open->setVisible(sendable);
    m_folder->setVisible(sendable);
    m_import->setVisible(!busy && exists && (QFileInfo(m_path).isDir() || lf::MediaImportService::isVideoFile(m_path)));
    m_outputFormat->setVisible(!m_downloadPaths.isEmpty());
    m_outputFormat->setEnabled(!busy);
    m_convert->setVisible(!m_downloadPaths.isEmpty());
    m_convert->setEnabled(!busy);
}

void DownloadCard::OnConvertCallback()
{
    if (!m_converter || m_state == QStringLiteral("converting")) return;
    const QString target = m_outputFormat->currentData().toString();
    if (target.isEmpty()) {
        m_status->setText(QStringLiteral("Choose an output format to convert the downloaded file."));
        return;
    }
    if (m_downloadPaths.isEmpty()) {
        m_state = QStringLiteral("error");
        m_status->setText(QStringLiteral("No downloaded files were reported for conversion."));
        updateActions();
        return;
    }
    for (const auto& job : m_conversions)
        if (job) disconnect(job, nullptr, this, nullptr);
    m_conversions.clear();
    m_readyResults.clear();
    m_conversionCancelled = false;
    m_state = QStringLiteral("converting");
    for (auto& path : m_downloadPaths) {
        const QString outputDirectory = outputDirectoryFor(path);
        if (QFileInfo(path).suffix().compare(target, Qt::CaseInsensitive) == 0) {
            // Already in the requested format: converting would only write a second copy.
            if (!outputDirectory.isEmpty()) {
                const QString moved = moveWithoutOverwrite(path, outputDirectory);
                if (moved.isEmpty()) {
                    m_state = QStringLiteral("error");
                    m_status->setText(QStringLiteral("Could not move %1 to the download folder.").arg(QFileInfo(path).fileName()));
                    updateActions();
                    emit stateChanged();
                    return;
                }
                path = moved;
            }
            m_readyResults.append(path);
            continue;
        }
        if (!outputDirectory.isEmpty()) QDir().mkpath(outputDirectory);
        auto* job = m_converter->enqueueFile(path, target, {{QStringLiteral("downloadConversion"), true}}, outputDirectory);
        m_conversions.append(job);
        connect(job, &magnify::core::ConversionJob::statusChanged, this, &DownloadCard::OnConversionChangedCallback);
        connect(job, &magnify::core::ConversionJob::progressChanged, this, &DownloadCard::OnConversionChangedCallback);
        connect(job, &QObject::destroyed, this, &DownloadCard::OnConversionChangedCallback);
    }
    if (m_conversions.isEmpty()) {
        finishConversion(m_readyResults);
        return;
    }
    updateActions();
    m_converter->jobManager().startQueue();
    OnConversionChangedCallback();
}

void DownloadCard::OnConversionChangedCallback()
{
    using magnify::core::JobStatus;
    if (m_conversions.isEmpty()) return;
    int progress = 0;
    bool busy = false;
    QString error;
    QStringList results = m_readyResults;
    for (const auto& job : m_conversions) {
        if (!job) {
            error = QStringLiteral("A conversion was removed from the queue.");
            continue;
        }
        progress += job->progressPercent();
        if (job->status() == JobStatus::Queued || job->status() == JobStatus::Preparing || job->status() == JobStatus::Running || job->status() == JobStatus::Paused) busy = true;
        if (job->status() == JobStatus::Failed || job->status() == JobStatus::Cancelled)
            error = job->errorMessage().isEmpty() ? QStringLiteral("Conversion cancelled.") : job->errorMessage();
        if (job->status() == JobStatus::Completed) results.append(job->outputPath());
    }
    m_progress->setRange(0, 100);
    m_progress->setValue(progress / int(m_conversions.size()));
    if (busy) {
        m_state = QStringLiteral("converting");
        m_status->setText(QStringLiteral("Converting to %1 · %2%").arg(m_outputFormat->currentData().toString().toUpper()).arg(m_progress->value()));
        updateActions();
        emit stateChanged();
        return;
    }
    if (!error.isEmpty() || m_conversionCancelled) {
        m_state = m_conversionCancelled ? QStringLiteral("cancelled") : QStringLiteral("error");
        m_status->setText(m_conversionCancelled ? QStringLiteral("Conversion cancelled. The downloaded file is available.") : QStringLiteral("Conversion failed. The downloaded file is available.\n%1").arg(error));
        updateActions();
        emit stateChanged();
        return;
    }
    if (m_state == QStringLiteral("done")) return;
    finishConversion(results);
}

void DownloadCard::finishConversion(const QStringList& results)
{
    m_state = QStringLiteral("done");
    const bool complete = std::all_of(results.cbegin(), results.cend(), [](const QString& path) { return QFileInfo(path).size() > 0; });
    if (!m_tempDirectory.isEmpty() && complete) {
        // The download was only an intermediate step; keep just the converted files.
        QDir(m_tempDirectory).removeRecursively();
        m_tempDirectory.clear();
        m_downloadPaths = results;
    }
    m_path = results.size() == 1 ? results.first() : QFileInfo(results.first()).absolutePath();
    m_status->setText(QStringLiteral("Converted · %1 file(s) · %2").arg(results.size()).arg(m_outputFormat->currentData().toString().toUpper()));
    if (m_request.value(QStringLiteral("autoImport")).toBool()) {
        for (const auto& path : results)
            if (lf::MediaImportService::isVideoFile(path)) emit importRequested(path);
    }
    updateActions();
    emit stateChanged();
}

QString DownloadCard::outputDirectoryFor(const QString& source) const
{
    if (m_tempDirectory.isEmpty()) return {};
    const QString relative = QDir(m_tempDirectory).relativeFilePath(QFileInfo(source).absolutePath());
    if (relative.startsWith(QStringLiteral(".."))) return {};
    // Keep the playlist subfolder the download created.
    return QDir::cleanPath(QDir(m_request.value(QStringLiteral("outputDirectory")).toString()).filePath(relative));
}

DownloadsView::DownloadsView(magnify::ui::MainWindow& converter, QWidget* parent) : QWidget(parent), m_converter(&converter)
{
    // Remove originals left behind if the app closed before their conversion finished.
    for (const auto& stale : QDir(downloadTempRoot()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (stale.lastModified().secsTo(QDateTime::currentDateTime()) > 24 * 60 * 60) QDir(stale.absoluteFilePath()).removeRecursively();
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    auto* body = new QWidget(scroll);
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(32, 28, 32, 28);
    layout->setSpacing(18);
    auto* heading = new QLabel(QStringLiteral("Download videos"), body);
    heading->setObjectName(QStringLiteral("PageTitle"));
    layout->addWidget(heading);
    auto* subtitle = new QLabel(QStringLiteral("From link to library. Download, convert, and watch in one place."), body);
    subtitle->setProperty("muted", true);
    layout->addWidget(subtitle);
    auto* link = new QHBoxLayout;
    m_url = new QLineEdit(body);
    m_url->setObjectName(QStringLiteral("downloadUrl"));
    m_url->setPlaceholderText(QStringLiteral("Paste a link: YouTube, Google Drive, another website, or a direct video file"));
    auto* paste = new QPushButton(QStringLiteral("Paste"), body);
    m_search = new QPushButton(QStringLiteral("Look up"), body);
    m_search->setObjectName(QStringLiteral("searchDownload"));
    m_search->setProperty("variant", QStringLiteral("primary"));
    link->addWidget(m_url, 1);
    link->addWidget(paste);
    link->addWidget(m_search);
    layout->addLayout(link);
    auto* preview = new QFrame(body);
    preview->setObjectName(QStringLiteral("Card"));
    auto* previewLayout = new QHBoxLayout(preview);
    previewLayout->setContentsMargins(18, 18, 18, 18);
    m_thumbnail = new QLabel(preview);
    m_thumbnail->setFixedSize(240, 135);
    m_thumbnail->setAlignment(Qt::AlignCenter);
    m_thumbnail->setPixmap(lf::ui::Theme::iconPixmap(lf::ui::Icon::Movie, lf::ui::Colors::accent, 60));
    previewLayout->addWidget(m_thumbnail);
    auto* description = new QVBoxLayout;
    m_title = new QLabel(QStringLiteral("Your next videos start here"), preview);
    m_title->setObjectName(QStringLiteral("SectionTitle"));
    m_title->setTextFormat(Qt::PlainText);
    m_title->setWordWrap(true);
    m_details = new QLabel(QStringLiteral("Look up a link to preview the video and available quality options."), preview);
    m_details->setProperty("muted", true);
    m_details->setTextFormat(Qt::PlainText);
    m_details->setWordWrap(true);
    description->addWidget(m_title);
    description->addWidget(m_details);
    description->addStretch();
    previewLayout->addLayout(description, 1);
    layout->addWidget(preview);
    auto* options = new QHBoxLayout;
    m_format = new QComboBox(body);
    m_format->setObjectName(QStringLiteral("downloadOutputFormat"));
    populateConversionFormats(m_format);
    const QString preferredFormat = m_settings.value(QStringLiteral("suite/conversionFormat"),
        m_settings.value(QStringLiteral("suite/format"), 0).toInt() == 1 ? QStringLiteral("mp3") : QString()).toString();
    m_format->setCurrentIndex(qMax(0, m_format->findData(preferredFormat)));
    m_quality = new QComboBox(body);
    m_quality->addItem(QStringLiteral("Best quality"), 0);
    m_playlist = new QCheckBox(QStringLiteral("Download the entire playlist"), body);
    options->addWidget(new QLabel(QStringLiteral("Convert to"), body));
    options->addWidget(m_format);
    options->addWidget(m_quality);
    options->addWidget(m_playlist);
    options->addStretch();
    layout->addLayout(options);
    auto* conversionHint = new QLabel(QStringLiteral("Output format: the original downloads to a temporary folder and only the converted file is saved here. Audio formats download just the audio; images use the first frame."), body);
    conversionHint->setWordWrap(true);
    conversionHint->setProperty("muted", true);
    layout->addWidget(conversionHint);
    auto* destination = new QHBoxLayout;
#ifdef Q_OS_ANDROID
    const QString defaultDirectory = androidsupport::downloadDirectory();
#else
    const QString defaultDirectory = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
#endif
    m_directory = new QLineEdit(m_settings.value(QStringLiteral("out_dir"), defaultDirectory).toString(), body);
    m_directory->setObjectName(QStringLiteral("downloadDirectory"));
    auto* browse = new QPushButton(QStringLiteral("Choose folder"), body);
    destination->addWidget(new QLabel(QStringLiteral("Save to"), body));
    destination->addWidget(m_directory, 1);
    destination->addWidget(browse);
    layout->addLayout(destination);
    auto* access = new QHBoxLayout;
    m_cookies = new QLineEdit(body);
    m_cookies->setObjectName(QStringLiteral("downloadCookies"));
    m_cookies->setPlaceholderText(QStringLiteral("Optional: cookies.txt for content that requires sign-in"));
    auto* chooseCookies = new QPushButton(QStringLiteral("Choose cookies"), body);
    access->addWidget(m_cookies, 1);
    access->addWidget(chooseCookies);
    layout->addLayout(access);
    connect(chooseCookies, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Cookies from an account with access to the content"), {}, QStringLiteral("Netscape cookies (*.txt);;All files (*)"));
        if (!path.isEmpty()) m_cookies->setText(path);
    });
    auto* downloadRow = new QHBoxLayout;
    m_autoImport = new QCheckBox(QStringLiteral("Add videos to the library when finished"), body);
    m_autoImport->setObjectName(QStringLiteral("autoImportDownload"));
    m_autoImport->setChecked(m_settings.value(QStringLiteral("suite/autoImport"), true).toBool());
    m_download = new QPushButton(QStringLiteral("Download"), body);
    m_download->setObjectName(QStringLiteral("startDownload"));
    m_download->setProperty("variant", QStringLiteral("primary"));
    m_download->setEnabled(false);
    downloadRow->addWidget(m_autoImport);
    downloadRow->addStretch();
    downloadRow->addWidget(m_download);
    layout->addLayout(downloadRow);
    m_message = new QLabel(body);
    m_message->setWordWrap(true);
    m_message->setTextFormat(Qt::PlainText);
    m_message->setProperty("muted", true);
    layout->addWidget(m_message);
    auto* queueHeader = new QHBoxLayout;
    m_count = new QLabel(QStringLiteral("Downloads"), body);
    m_count->setObjectName(QStringLiteral("SectionTitle"));
    auto* clear = new QPushButton(QStringLiteral("Clear finished"), body);
    queueHeader->addWidget(m_count);
    queueHeader->addStretch();
    queueHeader->addWidget(clear);
    layout->addLayout(queueHeader);
    m_jobs = new QVBoxLayout;
    m_jobs->setSpacing(12);
    layout->addLayout(m_jobs);
    layout->addStretch();
    scroll->setWidget(body);
    outer->addWidget(scroll);
    connect(paste, &QPushButton::clicked, this, [this] { m_url->setText(QGuiApplication::clipboard()->text().trimmed()); });
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, QStringLiteral("Download folder"), m_directory->text());
        if (!path.isEmpty()) m_directory->setText(path);
    });
    connect(m_format, &QComboBox::currentIndexChanged, this, [this] {
        m_download->setText(m_format->currentData().toString().isEmpty() ? QStringLiteral("Download") : QStringLiteral("Download and convert"));
    });
    m_download->setText(m_format->currentData().toString().isEmpty() ? QStringLiteral("Download") : QStringLiteral("Download and convert"));
    connect(m_url, &QLineEdit::textChanged, this, [this] { m_download->setEnabled(!m_searchedUrl.isEmpty() && m_url->text().trimmed() == m_searchedUrl); });
    connect(m_search, &QPushButton::clicked, this, &DownloadsView::OnSearchCallback);
    connect(m_url, &QLineEdit::returnPressed, this, &DownloadsView::OnSearchCallback);
    connect(m_download, &QPushButton::clicked, this, &DownloadsView::OnDownloadCallback);
    connect(clear, &QPushButton::clicked, this, [this] {
        for (int i = int(m_cards.size()) - 1; i >= 0; --i) {
            if (m_cards[i]->active()) continue;
            delete m_cards.takeAt(i);
        }
        OnQueueChangedCallback();
    });
    connect(&m_probe, &QProcess::started, this, [this] {
        m_probe.write(QJsonDocument(QJsonObject{{QStringLiteral("action"), QStringLiteral("info")}, {QStringLiteral("url"), m_url->text().trimmed()},
            {QStringLiteral("cookies"), m_cookies->text().trimmed()}}).toJson(QJsonDocument::Compact) + '\n');
    });
    connect(&m_probe, &QProcess::readyReadStandardOutput, this, &DownloadsView::OnInfoReadyReadCallback);
    connect(&m_probe, &QProcess::finished, this, [this](int code) {
        OnInfoReadyReadCallback();
        m_search->setEnabled(true);
        if (code != 0 && m_searchedUrl.isEmpty() && m_message->text() == QStringLiteral("Looking up video…"))
            m_message->setText(QStringLiteral("Lookup failed. %1").arg(QString::fromUtf8(m_probe.readAllStandardError()).right(1000)));
    });
    connect(&m_probe, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        m_search->setEnabled(true);
        m_url->setReadOnly(false);
        m_message->setText(QStringLiteral("Could not start the download engine: %1").arg(m_probe.errorString()));
    });
}

DownloadsView::~DownloadsView()
{
    m_probe.disconnect(this);
    m_probe.kill();
    m_probe.waitForFinished(3000);
    for (auto* card : m_cards) card->disconnect(this);
    qDeleteAll(m_cards);
}

bool DownloadsView::hasActiveDownloads() const
{
    for (auto* card : m_cards)
        if (card->active()) return true;
    return false;
}

void DownloadsView::cancelAll()
{
    // Disconnect scheduling before cancelling queued jobs.
    for (auto* card : m_cards) card->disconnect(this);
    for (auto* card : m_cards) card->cancel();
}

void DownloadsView::OnSearchCallback()
{
    if (m_probe.state() != QProcess::NotRunning) return;
    const QUrl url(m_url->text().trimmed());
    if (!url.isValid() || url.host().isEmpty() ||
        (url.scheme() != QStringLiteral("https") && url.scheme() != QStringLiteral("http"))) {
        m_message->setText(QStringLiteral("Paste a valid link starting with https:// or http://."));
        return;
    }
    if (!m_cookies->text().trimmed().isEmpty() && !QFileInfo(m_cookies->text().trimmed()).isFile()) {
        m_message->setText(QStringLiteral("The cookies file was not found."));
        return;
    }
    m_probeBuffer.clear();
    m_searchedUrl.clear();
    m_download->setEnabled(false);
    m_search->setEnabled(false);
    m_url->setReadOnly(true);
    m_message->setText(QStringLiteral("Looking up video…"));
    connect(&m_probe, &QProcess::finished, m_url, [this] { m_url->setReadOnly(false); }, Qt::SingleShotConnection);
    startDownloadWorker(m_probe);
}

void DownloadsView::OnInfoReadyReadCallback()
{
    m_probeBuffer += m_probe.readAllStandardOutput();
    while (m_probeBuffer.contains('\n')) {
        const int end = int(m_probeBuffer.indexOf('\n'));
        const auto event = QJsonDocument::fromJson(m_probeBuffer.left(end)).object();
        m_probeBuffer.remove(0, end + 1);
        if (event.value(QStringLiteral("type")) != QStringLiteral("info")) {
            if (event.contains(QStringLiteral("message"))) m_message->setText(event.value(QStringLiteral("message")).toString());
            continue;
        }
        m_searchedUrl = m_url->text().trimmed();
        m_title->setText(event.value(QStringLiteral("title")).toString());
        QStringList details{event.value(QStringLiteral("source")).toString()};
        if (!event.value(QStringLiteral("channel")).toString().isEmpty()) details.append(event.value(QStringLiteral("channel")).toString());
        if (event.value(QStringLiteral("duration")).toDouble() > 0) {
            const int duration = event.value(QStringLiteral("duration")).toInt();
            details.append(QStringLiteral("%1:%2").arg(duration / 60).arg(duration % 60, 2, 10, QLatin1Char('0')));
        }
        const bool playlist = event.value(QStringLiteral("playlist")).toBool();
        m_playlist->setChecked(playlist);
        m_playlist->setEnabled(!playlist);
        if (playlist) details.append(event.value(QStringLiteral("count")).toInt() > 0
            ? QStringLiteral("%1 items").arg(event.value(QStringLiteral("count")).toInt()) : QStringLiteral("Playlist / folder"));
        m_details->setText(details.join(QStringLiteral(" · ")));
        m_quality->clear();
        m_quality->addItem(QStringLiteral("Best quality"), 0);
        for (const auto height : event.value(QStringLiteral("heights")).toArray())
            m_quality->addItem(QStringLiteral("%1p").arg(height.toInt()), height.toInt());
        const int saved = m_quality->findData(m_settings.value(QStringLiteral("suite/height"), 0).toInt());
        if (saved >= 0) m_quality->setCurrentIndex(saved);
        m_download->setEnabled(true);
        m_message->clear();
        m_thumbnail->clear();
        m_thumbnail->setPixmap(lf::ui::Theme::iconPixmap(lf::ui::Icon::Movie, lf::ui::Colors::accent, 60));
        const QUrl thumbnail(event.value(QStringLiteral("thumbnail")).toString());
        if (thumbnail.scheme() != QStringLiteral("https") && thumbnail.scheme() != QStringLiteral("http")) continue;
        const QString requestedUrl = m_searchedUrl;
        auto* reply = m_network.get(QNetworkRequest(thumbnail));
        connect(reply, &QNetworkReply::finished, this, [this, reply, requestedUrl] {
            QPixmap image;
            if (requestedUrl == m_searchedUrl && image.loadFromData(reply->readAll()))
                m_thumbnail->setPixmap(image.scaled(m_thumbnail->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
            reply->deleteLater();
        });
    }
}

void DownloadsView::OnDownloadCallback()
{
    if (m_searchedUrl.isEmpty() || m_url->text().trimmed() != m_searchedUrl) return;
    const QString directory = m_directory->text().trimmed();
    if (directory.isEmpty() || !QDir::isAbsolutePath(directory) || !QDir().mkpath(directory)) {
        m_message->setText(QStringLiteral("Choose a valid download folder."));
        return;
    }
    m_settings.setValue(QStringLiteral("out_dir"), directory);
    m_settings.setValue(QStringLiteral("suite/conversionFormat"), m_format->currentData());
    m_settings.setValue(QStringLiteral("suite/height"), m_quality->currentData());
    m_settings.setValue(QStringLiteral("suite/autoImport"), m_autoImport->isChecked());
    addDownload(m_searchedUrl, m_title->text(), m_format->currentData().toString(), m_quality->currentData().toInt(), m_playlist->isChecked());
}

void DownloadsView::lookUp(const QString& url)
{
    if (m_probe.state() != QProcess::NotRunning) return;
    m_url->setText(url);
    OnSearchCallback();
}

void DownloadsView::enqueueBrowserDownload(const QUrl& url, const QString& title, const QString& format)
{
    if (!url.isValid() || (url.scheme() != QStringLiteral("https") && url.scheme() != QStringLiteral("http"))) return;
    const QString directory = m_directory->text().trimmed();
    if (directory.isEmpty() || !QDir::isAbsolutePath(directory) || !QDir().mkpath(directory)) {
        m_message->setText(QStringLiteral("A download from the browser was not started: choose a valid download folder."));
        return;
    }
    // Only formats this page offers; anything else keeps the downloaded format.
    const QString target = m_format->findData(format) >= 0 ? format : QString();
    addDownload(url.toString(QUrl::FullyEncoded), title.isEmpty() ? url.host() : title, target, 0, false);
    m_message->setText(QStringLiteral("Download added from the browser."));
}

DownloadCard* DownloadsView::addDownload(const QString& url, const QString& title, const QString& format, int height, bool playlist)
{
    auto* card = new DownloadCard({
        {QStringLiteral("action"), QStringLiteral("download")}, {QStringLiteral("url"), url},
        {QStringLiteral("title"), title}, {QStringLiteral("directory"), m_directory->text().trimmed()},
        {QStringLiteral("audio"), false}, {QStringLiteral("height"), height},
        {QStringLiteral("convertTo"), format},
        {QStringLiteral("audioOnly"), magnify::core::FormatRegistry::instance().categoryOf(format) == magnify::core::FormatCategory::Audio},
        {QStringLiteral("cookies"), m_cookies->text().trimmed()},
        {QStringLiteral("playlist"), playlist}, {QStringLiteral("autoImport"), m_autoImport->isChecked()}}, *m_converter, this);
    m_cards.append(card);
    m_jobs->addWidget(card);
    connect(card, &DownloadCard::stateChanged, this, &DownloadsView::OnQueueChangedCallback);
    connect(card, &DownloadCard::importRequested, this, &DownloadsView::importRequested);
    OnQueueChangedCallback();
    return card;
}

QString DownloadsView::enqueueControlledDownload(const QString& url, const QString& format, QString* error)
{
    const QUrl parsed(url.trimmed(), QUrl::StrictMode);
    if (!parsed.isValid() || parsed.host().isEmpty() || (parsed.scheme() != QStringLiteral("https") && parsed.scheme() != QStringLiteral("http"))) {
        *error = QStringLiteral("The URL must be an http or https link.");
        return {};
    }
    const QString target = format.trimmed().toLower();
    if (!target.isEmpty() && m_format->findData(target) < 0) {
        *error = QStringLiteral("Unsupported format \"%1\". Use one of: %2.").arg(target, outputFormats().join(QStringLiteral(", ")).remove(QRegularExpression(QStringLiteral("^, "))));
        return {};
    }
    const QString directory = m_directory->text().trimmed();
    if (directory.isEmpty() || !QDir::isAbsolutePath(directory) || !QDir().mkpath(directory)) {
        *error = QStringLiteral("No valid download folder is set in Media Suite's Downloads page.");
        return {};
    }
    auto* card = addDownload(parsed.toString(QUrl::FullyEncoded), parsed.host(), target, 0, false);
    m_message->setText(QStringLiteral("Download added by Claude."));
    return card->id();
}

QJsonArray DownloadsView::downloadsSnapshot() const
{
    QJsonArray result;
    for (const auto* card : m_cards) result.append(card->snapshot());
    return result;
}

QStringList DownloadsView::outputFormats() const
{
    QStringList formats;
    for (int i = 0; i < m_format->count(); ++i) formats.append(m_format->itemData(i).toString());
    return formats;
}

void DownloadsView::OnQueueChangedCallback()
{
    int running = 0;
    int active = 0;
    for (auto* card : m_cards) {
        if (card->active()) ++active;
        if (card->downloading()) ++running;
    }
    for (auto* card : m_cards) {
        if (running >= 3) break;
        if (!card->queued()) continue;
        card->start();
        ++running;
    }
    m_count->setText(active ? QStringLiteral("Downloads · %1 active").arg(active) : QStringLiteral("Downloads"));
}
