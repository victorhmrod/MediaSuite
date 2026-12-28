#include "ControlServer.h"

#include "ApplicationController.h"
#include "DownloadsView.h"
#include "LibraryManager.h"
#include "MainWindow.h"
#include "core/ConversionJob.h"
#include "core/FormatRegistry.h"
#include "core/JobManager.h"
#include "ui/MainWindow.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QSettings>
#include <QTimer>

namespace control {

namespace {

using magnify::core::FormatCategory;
using magnify::core::FormatRegistry;

// A request that cannot be done; its message goes back to Claude as the tool error.
struct ToolError {
    QString message;
};

constexpr qsizetype kMaxRequestBytes = 64 * 1024;

QStringList outputsOf(FormatCategory category)
{
    QStringList extensions;
    for (const auto& format : FormatRegistry::instance().formatsInCategory(category))
        if (format.supportsOutput) extensions.append(format.extension);
    return extensions;
}

// The same targets the Convert dialog offers for a file of this type.
QStringList targetsFor(const QString& sourceExtension)
{
    switch (FormatRegistry::instance().categoryOf(sourceExtension)) {
    case FormatCategory::Video: return outputsOf(FormatCategory::Video) + outputsOf(FormatCategory::Audio);
    case FormatCategory::Audio: return outputsOf(FormatCategory::Audio);
    case FormatCategory::Image: return outputsOf(FormatCategory::Image) + QStringList{QStringLiteral("pdf")};
    case FormatCategory::Pdf: return {QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("pdf")};
    case FormatCategory::Document: return QStringList{QStringLiteral("pdf")} + outputsOf(FormatCategory::Document);
    case FormatCategory::Model3D: return outputsOf(FormatCategory::Model3D);
    default: return {};
    }
}

QString requireString(const QJsonObject& arguments, const QString& name)
{
    const QString value = arguments.value(name).toString().trimmed();
    if (value.isEmpty()) throw ToolError{QStringLiteral("Missing \"%1\".").arg(name)};
    return value;
}

QJsonObject jobSnapshot(const magnify::core::ConversionJob& job)
{
    return {
        {QStringLiteral("id"), job.id().toString(QUuid::WithoutBraces)},
        {QStringLiteral("input"), QDir::toNativeSeparators(job.inputPath())},
        {QStringLiteral("output"), QDir::toNativeSeparators(job.outputPath())},
        {QStringLiteral("status"), magnify::core::jobStatusToString(job.status()).toLower()},
        {QStringLiteral("progress"), job.progressPercent()},
        {QStringLiteral("error"), job.errorMessage()},
    };
}

}  // namespace

QString serverName()
{
    const QString overridden = qEnvironmentVariable("MEDIA_SUITE_CONTROL_SERVER");
    return overridden.isEmpty() ? QStringLiteral("MediaSuite-control-") + qEnvironmentVariable("USERNAME") : overridden;
}

void recordApplication(const QString& executable)
{
    if (qEnvironmentVariableIsSet("MEDIA_SUITE_CONTROL_SERVER")) return;
    QSettings(QStringLiteral("HKEY_CURRENT_USER\\Software\\MediaSuite\\Claude"), QSettings::NativeFormat)
        .setValue(QStringLiteral("Application"), QDir::toNativeSeparators(executable));
}

Server::Server(lf::ui::MainWindow& window, lf::ApplicationController& app, QObject* parent)
    : QObject(parent), m_window(window), m_app(app)
{
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (auto* socket = m_server.nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QLocalSocket::readyRead, this, [this, socket] {
                while (socket->canReadLine()) {
                    const QJsonDocument document = QJsonDocument::fromJson(socket->readLine());
                    const QJsonObject response = document.isObject()
                        ? handle(document.object())
                        : QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("The request is not a JSON object.")}};
                    socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact) + '\n');
                }
                // A line this long is not a request; drop the connection instead of buffering it.
                if (socket->bytesAvailable() > kMaxRequestBytes) socket->abort();
            });
        }
    });
}

bool Server::listen()
{
    return m_server.listen(serverName());
}

QJsonObject Server::handle(const QJsonObject& request)
{
    QJsonObject response{{QStringLiteral("id"), request.value(QStringLiteral("id"))}};
    try {
        response.insert(QStringLiteral("result"), call(request.value(QStringLiteral("tool")).toString(), request.value(QStringLiteral("arguments")).toObject()));
        response.insert(QStringLiteral("ok"), true);
    } catch (const ToolError& error) {
        response.insert(QStringLiteral("ok"), false);
        response.insert(QStringLiteral("error"), error.message);
    }
    return response;
}

QJsonObject Server::call(const QString& tool, const QJsonObject& arguments)
{
    if (tool == QStringLiteral("hello"))
        return {{QStringLiteral("protocol"), kProtocolVersion}, {QStringLiteral("version"), QCoreApplication::applicationVersion()}};
    if (tool == QStringLiteral("download_media")) return downloadMedia(arguments);
    if (tool == QStringLiteral("list_downloads")) return listDownloads();
    if (tool == QStringLiteral("convert_file")) return convertFile(arguments);
    if (tool == QStringLiteral("list_conversions")) return listConversions();
    if (tool == QStringLiteral("list_formats")) return listFormats();
    if (tool == QStringLiteral("search_library")) return searchLibrary(arguments);
    if (tool == QStringLiteral("play_media")) return playMedia(arguments);
    throw ToolError{QStringLiteral("Unknown tool \"%1\". This Media Suite may be older than the connector; update it.").arg(tool)};
}

QJsonObject Server::downloadMedia(const QJsonObject& arguments)
{
    auto* downloads = m_window.findChild<DownloadsView*>();
    if (!downloads) throw ToolError{QStringLiteral("The Downloads page is not available.")};
    QString error;
    const QString id = downloads->enqueueControlledDownload(requireString(arguments, QStringLiteral("url")),
                                                            arguments.value(QStringLiteral("format")).toString(), &error);
    if (id.isEmpty()) throw ToolError{error};
    for (const auto& value : downloads->downloadsSnapshot())
        if (value.toObject().value(QStringLiteral("id")).toString() == id) return value.toObject();
    return {{QStringLiteral("id"), id}};
}

QJsonObject Server::listDownloads()
{
    auto* downloads = m_window.findChild<DownloadsView*>();
    if (!downloads) throw ToolError{QStringLiteral("The Downloads page is not available.")};
    return {{QStringLiteral("downloads"), downloads->downloadsSnapshot()}};
}

QJsonObject Server::convertFile(const QJsonObject& arguments)
{
    auto* converter = m_window.findChild<magnify::ui::MainWindow*>();
    if (!converter) throw ToolError{QStringLiteral("The converter is not available.")};
    const QFileInfo input(requireString(arguments, QStringLiteral("path")));
    if (!input.isAbsolute()) throw ToolError{QStringLiteral("Give the full path of the file, such as C:\\Videos\\clip.mov.")};
    if (!input.isFile()) throw ToolError{QStringLiteral("There is no file at %1.").arg(QDir::toNativeSeparators(input.filePath()))};
    const QString format = requireString(arguments, QStringLiteral("format")).toLower().remove(QLatin1Char('.'));
    const QStringList targets = targetsFor(input.suffix().toLower());
    if (targets.isEmpty()) throw ToolError{QStringLiteral("Media Suite cannot convert .%1 files.").arg(input.suffix())};
    if (!targets.contains(format))
        throw ToolError{QStringLiteral("A .%1 file cannot be converted to %2. Possible formats: %3.").arg(input.suffix(), format, targets.join(QStringLiteral(", ")))};
    QString outputDirectory = arguments.value(QStringLiteral("output_directory")).toString().trimmed();
    if (!outputDirectory.isEmpty() && (!QDir::isAbsolutePath(outputDirectory) || !QDir().mkpath(outputDirectory)))
        throw ToolError{QStringLiteral("The output folder %1 cannot be used.").arg(outputDirectory)};
    auto* job = converter->enqueueFile(input.absoluteFilePath(), format, {}, outputDirectory);
    if (!job) throw ToolError{QStringLiteral("The conversion could not be queued.")};
    converter->jobManager().startQueue();
    return jobSnapshot(*job);
}

QJsonObject Server::listConversions()
{
    auto* converter = m_window.findChild<magnify::ui::MainWindow*>();
    if (!converter) throw ToolError{QStringLiteral("The converter is not available.")};
    QJsonArray jobs;
    for (const auto* job : converter->jobManager().jobs()) jobs.append(jobSnapshot(*job));
    return {{QStringLiteral("conversions"), jobs}};
}

QJsonObject Server::listFormats()
{
    QJsonObject conversions;
    const QList<QPair<QString, FormatCategory>> categories{
        {QStringLiteral("video"), FormatCategory::Video}, {QStringLiteral("audio"), FormatCategory::Audio},
        {QStringLiteral("image"), FormatCategory::Image}, {QStringLiteral("document"), FormatCategory::Document},
        {QStringLiteral("model3d"), FormatCategory::Model3D}};
    for (const auto& [name, category] : categories) {
        QJsonArray inputs;
        for (const auto& format : FormatRegistry::instance().formatsInCategory(category))
            if (format.supportsInput) inputs.append(format.extension);
        const auto first = FormatRegistry::instance().formatsInCategory(category);
        conversions.insert(name, QJsonObject{
            {QStringLiteral("inputs"), inputs},
            {QStringLiteral("targets"), QJsonArray::fromStringList(first.isEmpty() ? QStringList() : targetsFor(first.first().extension))}});
    }
    conversions.insert(QStringLiteral("pdf"), QJsonObject{{QStringLiteral("inputs"), QJsonArray{QStringLiteral("pdf")}},
                                                          {QStringLiteral("targets"), QJsonArray::fromStringList(targetsFor(QStringLiteral("pdf")))}});
    QStringList downloadFormats;
    if (auto* downloads = m_window.findChild<DownloadsView*>())
        for (const QString& format : downloads->outputFormats())
            if (!format.isEmpty()) downloadFormats.append(format);
    return {{QStringLiteral("download"), QJsonArray::fromStringList(downloadFormats)}, {QStringLiteral("conversion"), conversions}};
}

QJsonObject Server::searchLibrary(const QJsonObject& arguments)
{
    const QString query = arguments.value(QStringLiteral("query")).toString().trimmed();
    const QString kind = arguments.value(QStringLiteral("kind")).toString(QStringLiteral("any"));
    const int limit = qBound(1, arguments.value(QStringLiteral("limit")).toInt(25), 100);
    const auto matches = [&query](const QString& title) { return query.isEmpty() || title.contains(query, Qt::CaseInsensitive); };
    QJsonArray items;
    if (kind == QStringLiteral("any") || kind == QStringLiteral("movie")) {
        for (const auto& movie : m_app.library().movies()) {
            if (items.size() >= limit) break;
            if (!matches(movie.title)) continue;
            items.append(QJsonObject{
                {QStringLiteral("kind"), QStringLiteral("movie")}, {QStringLiteral("id"), qint64(movie.id)},
                {QStringLiteral("title"), movie.title}, {QStringLiteral("path"), QDir::toNativeSeparators(movie.file.path)},
                {QStringLiteral("minutes"), int(movie.file.durationMs / 60000)}, {QStringLiteral("watched"), movie.progress.completed},
                {QStringLiteral("missing"), movie.file.missing}});
        }
    }
    if (kind == QStringLiteral("any") || kind == QStringLiteral("show")) {
        for (const auto& summary : m_app.library().showSummaries()) {
            if (items.size() >= limit) break;
            if (!matches(summary.show.title)) continue;
            items.append(QJsonObject{
                {QStringLiteral("kind"), QStringLiteral("show")}, {QStringLiteral("id"), qint64(summary.show.id)},
                {QStringLiteral("title"), summary.show.title}, {QStringLiteral("seasons"), summary.seasonCount},
                {QStringLiteral("episodes"), summary.episodeCount}, {QStringLiteral("watchedEpisodes"), summary.completedCount}});
        }
    }
    if (kind != QStringLiteral("any") && kind != QStringLiteral("movie") && kind != QStringLiteral("show"))
        throw ToolError{QStringLiteral("\"kind\" must be movie, show or any.")};
    return {{QStringLiteral("items"), items}};
}

QJsonObject Server::playMedia(const QJsonObject& arguments)
{
    const QString kind = requireString(arguments, QStringLiteral("kind"));
    const lf::Id id = arguments.value(QStringLiteral("id")).toInteger(lf::kInvalidId);
    QString title;
    if (kind == QStringLiteral("movie")) {
        const auto movie = m_app.library().movie(id);
        if (!movie) throw ToolError{QStringLiteral("No movie has id %1. Use search_library to find it.").arg(id)};
        if (movie->file.missing) throw ToolError{QStringLiteral("The file of \"%1\" is missing: %2").arg(movie->title, QDir::toNativeSeparators(movie->file.path))};
        title = movie->title;
    } else if (kind == QStringLiteral("show")) {
        const auto show = m_app.library().show(id);
        if (!show) throw ToolError{QStringLiteral("No show has id %1. Use search_library to find it.").arg(id)};
        title = show->title;
    } else {
        throw ToolError{QStringLiteral("\"kind\" must be movie or show.")};
    }
    // After the reply: starting playback can ask whether to resume, in a dialog that waits for the user.
    QTimer::singleShot(0, &m_window, [this, kind, id] {
        if (m_window.isMinimized()) m_window.showNormal();
        else m_window.show();
        m_window.raise();
        m_window.activateWindow();
        kind == QStringLiteral("movie") ? m_window.playMovie(id) : m_window.playShow(id);
    });
    return {{QStringLiteral("playing"), title}, {QStringLiteral("kind"), kind}, {QStringLiteral("id"), qint64(id)}};
}

}  // namespace control
