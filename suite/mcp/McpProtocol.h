#pragma once

// The Model Context Protocol as Media Suite speaks it: over stdio in MediaSuiteMcp.exe on Windows, over HTTP in
// the application itself on Android (NetworkConnector.h). The tools themselves are in ControlServer.h.
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <functional>
#include <optional>

namespace mcp {

inline const QStringList kProtocolVersions{QStringLiteral("2025-11-25"), QStringLiteral("2025-06-18"), QStringLiteral("2025-03-26"),
                                    QStringLiteral("2024-11-05")};

#ifdef Q_OS_ANDROID
inline const QString kExamplePath = QStringLiteral("/storage/emulated/0/Movies/clip.mov");
inline const QString kInstructions = QStringLiteral("Media Suite is an app for downloading, converting and playing media, running on the user's Android device. "
                                                    "Paths are paths on that device. ");
#else
inline const QString kExamplePath = QStringLiteral("C:\\Users\\me\\Videos\\clip.mov");
inline const QString kInstructions = QStringLiteral("Media Suite is a Windows app for downloading, converting and playing media. Tools run in the user's Media Suite window "
                                                    "(it is started when needed). ");
#endif

inline QJsonObject schema(const QJsonObject& properties, const QStringList& required = {})
{
    QJsonObject result{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), properties}};
    if (!required.isEmpty()) result.insert(QStringLiteral("required"), QJsonArray::fromStringList(required));
    return result;
}

inline QJsonObject property(const QString& type, const QString& description)
{
    return {{QStringLiteral("type"), type}, {QStringLiteral("description"), description}};
}

inline QJsonObject tool(const QString& name, const QString& title, const QString& description, const QJsonObject& inputSchema, bool readOnly)
{
    return {{QStringLiteral("name"), name},
            {QStringLiteral("title"), title},
            {QStringLiteral("description"), description},
            {QStringLiteral("inputSchema"), inputSchema},
            {QStringLiteral("annotations"), QJsonObject{{QStringLiteral("title"), title}, {QStringLiteral("readOnlyHint"), readOnly},
                                                        {QStringLiteral("destructiveHint"), false}}}};
}

inline QJsonArray tools()
{
    QJsonObject kind = property(QStringLiteral("string"), QStringLiteral("movie or show, as search_library returned it."));
    kind.insert(QStringLiteral("enum"), QJsonArray{QStringLiteral("movie"), QStringLiteral("show")});
    QJsonObject searchKind = property(QStringLiteral("string"), QStringLiteral("Only movies, only shows, or both (default)."));
    searchKind.insert(QStringLiteral("enum"), QJsonArray{QStringLiteral("any"), QStringLiteral("movie"), QStringLiteral("show")});
    return {
        tool(QStringLiteral("download_media"), QStringLiteral("Download video or audio"),
             QStringLiteral("Adds a video or audio link (YouTube and most video sites) to Media Suite's download queue and returns at once. "
                            "Files go to the download folder set in Media Suite. With a format, only the converted file is kept. "
                            "Check progress with list_downloads."),
             schema({{QStringLiteral("url"), property(QStringLiteral("string"), QStringLiteral("http or https link of the video, audio or playlist item."))},
                     {QStringLiteral("format"), property(QStringLiteral("string"), QStringLiteral("Optional output format: mp4, mkv, webm, mov for video, or mp3, m4a, flac, wav, ogg for audio only. Omit to keep the site's format. list_formats has the full list."))}},
                    {QStringLiteral("url")}),
             false),
        tool(QStringLiteral("list_downloads"), QStringLiteral("List downloads"),
             QStringLiteral("Lists the downloads of this Media Suite session with their state (queued, running, converting, done, error, cancelled), progress in percent and saved files."),
             schema({}), true),
        tool(QStringLiteral("convert_file"), QStringLiteral("Convert a file"),
             QStringLiteral("Queues a local file for conversion in Media Suite's converter and returns at once. The original file is kept; the result is written next to it, "
                            "or in output_directory, without overwriting existing files. Video, audio, images, PDF, documents and 3D models are supported. "
                            "Check progress with list_conversions."),
             schema({{QStringLiteral("path"), property(QStringLiteral("string"), QStringLiteral("Full path of the file, such as ") + kExamplePath + QStringLiteral("."))},
                     {QStringLiteral("format"), property(QStringLiteral("string"), QStringLiteral("Target format extension, such as mp4, mp3, png or pdf."))},
                     {QStringLiteral("output_directory"), property(QStringLiteral("string"), QStringLiteral("Optional full path of the folder for the result."))}},
                    {QStringLiteral("path"), QStringLiteral("format")}),
             false),
        tool(QStringLiteral("list_conversions"), QStringLiteral("List conversions"),
             QStringLiteral("Lists the conversions in Media Suite's queue with status (queued, running, completed, failed, cancelled), progress and output path."),
             schema({}), true),
        tool(QStringLiteral("list_formats"), QStringLiteral("List formats"),
             QStringLiteral("Lists the formats downloads can be saved as, and, for each kind of file, which formats it can be converted to."),
             schema({}), true),
        tool(QStringLiteral("search_library"), QStringLiteral("Search the library"),
             QStringLiteral("Searches the movies and shows in the Media Suite library by title (case-insensitive, part of the title is enough). "
                            "An empty query lists everything up to the limit. Returns ids for play_media."),
             schema({{QStringLiteral("query"), property(QStringLiteral("string"), QStringLiteral("Words from the title. Empty for all."))},
                     {QStringLiteral("kind"), searchKind},
                     {QStringLiteral("limit"), property(QStringLiteral("integer"), QStringLiteral("Maximum results, 1 to 100 (default 25)."))}}),
             true),
        tool(QStringLiteral("play_media"), QStringLiteral("Play in Media Suite"),
             QStringLiteral("Opens Media Suite's player on a movie, or on a show from the episode where it was left. Use search_library first to get the id."),
             schema({{QStringLiteral("kind"), kind},
                     {QStringLiteral("id"), property(QStringLiteral("integer"), QStringLiteral("The id search_library returned."))}},
                    {QStringLiteral("kind"), QStringLiteral("id")}),
             false),
    };
}

inline QJsonObject toolResult(const QJsonObject& reply, const QString& error)
{
    if (!error.isEmpty() || !reply.value(QStringLiteral("ok")).toBool()) {
        const QString text = error.isEmpty() ? reply.value(QStringLiteral("error")).toString() : error;
        return {{QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), text}}}},
                {QStringLiteral("isError"), true}};
    }
    const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
    return {{QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                                               {QStringLiteral("text"), QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Indented))}}}},
            {QStringLiteral("structuredContent"), result},
            {QStringLiteral("isError"), false}};
}

inline QJsonObject errorReply(const QJsonValue& id, int code, const QString& message)
{
    return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id},
            {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}}}};
}

// Runs a tool: returns the reply of control::Server::handle, or sets an error text.
using CallTool = std::function<QJsonObject(const QString& name, const QJsonObject& arguments, QString* error)>;

inline QJsonObject parseError(const QString& reason)
{
    return errorReply(QJsonValue::Null, -32700, QStringLiteral("Parse error: %1").arg(reason));
}

// The answer to one message; none for notifications (initialized, cancelled).
inline std::optional<QJsonObject> answer(const QJsonObject& message, const CallTool& callTool)
{
    const QString method = message.value(QStringLiteral("method")).toString();
    if (!message.contains(QStringLiteral("id")) || method.isEmpty()) return std::nullopt;
    const QJsonValue id = message.value(QStringLiteral("id"));
    const QJsonObject params = message.value(QStringLiteral("params")).toObject();
    QJsonObject result;
    if (method == QStringLiteral("initialize")) {
        const QString requested = params.value(QStringLiteral("protocolVersion")).toString();
        result = {{QStringLiteral("protocolVersion"), kProtocolVersions.contains(requested) ? requested : kProtocolVersions.at(1)},
                  {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"), QJsonObject{}}}},
                  {QStringLiteral("serverInfo"), QJsonObject{{QStringLiteral("name"), QStringLiteral("media-suite")},
                                                            {QStringLiteral("title"), QStringLiteral("Media Suite")},
                                                            {QStringLiteral("version"), QCoreApplication::applicationVersion()}}},
                  {QStringLiteral("instructions"), kInstructions + QStringLiteral("Downloads and conversions return at once; poll list_downloads or list_conversions "
                                                                                 "for progress instead of waiting.")}};
    } else if (method == QStringLiteral("tools/list")) {
        result = {{QStringLiteral("tools"), tools()}};
    } else if (method == QStringLiteral("tools/call")) {
        const QString name = params.value(QStringLiteral("name")).toString();
        bool known = false;
        for (const auto& value : tools()) known = known || value.toObject().value(QStringLiteral("name")).toString() == name;
        if (!known) return errorReply(id, -32602, QStringLiteral("Unknown tool: %1").arg(name));
        QString error;
        const QJsonObject reply = callTool(name, params.value(QStringLiteral("arguments")).toObject(), &error);
        result = toolResult(reply, error);
    } else if (method != QStringLiteral("ping")) {
        return errorReply(id, -32601, QStringLiteral("Method not found: %1").arg(method));
    }
    return QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}};
}

}  // namespace mcp
