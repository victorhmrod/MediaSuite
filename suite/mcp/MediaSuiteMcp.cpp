// MediaSuiteMcp.exe: the MCP server (stdio) that lets Claude Desktop and Claude Code use Media Suite.
//
// It answers the MCP handshake and the tool list by itself, so Claude can start it while Media Suite is
// closed. A tool call is passed to the running Media Suite over its control socket (see ControlServer.h);
// if Media Suite is not running, it is started first.
//
// stdout carries only JSON-RPC messages, one per line; diagnostics go to stderr.
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QSettings>
#include <QThread>

#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <iostream>
#include <string>
#include <windows.h>

namespace {

constexpr int kAppProtocol = 1;
const QStringList kProtocolVersions{QStringLiteral("2025-11-25"), QStringLiteral("2025-06-18"), QStringLiteral("2025-03-26"),
                                    QStringLiteral("2024-11-05")};

void log(const QString& message)
{
    std::fprintf(stderr, "[media-suite-mcp] %s\n", message.toUtf8().constData());
    std::fflush(stderr);
}

void send(const QJsonObject& message)
{
    const QByteArray line = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
    std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
    std::fflush(stdout);
}

QJsonObject schema(const QJsonObject& properties, const QStringList& required = {})
{
    QJsonObject result{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), properties}};
    if (!required.isEmpty()) result.insert(QStringLiteral("required"), QJsonArray::fromStringList(required));
    return result;
}

QJsonObject property(const QString& type, const QString& description)
{
    return {{QStringLiteral("type"), type}, {QStringLiteral("description"), description}};
}

QJsonObject tool(const QString& name, const QString& title, const QString& description, const QJsonObject& inputSchema, bool readOnly)
{
    return {{QStringLiteral("name"), name},
            {QStringLiteral("title"), title},
            {QStringLiteral("description"), description},
            {QStringLiteral("inputSchema"), inputSchema},
            {QStringLiteral("annotations"), QJsonObject{{QStringLiteral("title"), title}, {QStringLiteral("readOnlyHint"), readOnly},
                                                        {QStringLiteral("destructiveHint"), false}}}};
}

QJsonArray tools()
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
             schema({{QStringLiteral("path"), property(QStringLiteral("string"), QStringLiteral("Full path of the file on this computer, such as C:\\Users\\me\\Videos\\clip.mov."))},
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

QString serverName()
{
    const QString overridden = qEnvironmentVariable("MEDIA_SUITE_CONTROL_SERVER");
    return overridden.isEmpty() ? QStringLiteral("MediaSuite-control-") + qEnvironmentVariable("USERNAME") : overridden;
}

// True while a Media Suite of this Windows user runs: the first copy holds this mutex (see BrowserLink.cpp).
bool applicationRunning()
{
    const QString name = QStringLiteral("Local\\") + qEnvironmentVariable("MEDIA_SUITE_LINK_SERVER", QStringLiteral("MediaSuite-links-") + qEnvironmentVariable("USERNAME"));
    HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, reinterpret_cast<const wchar_t*>(name.utf16()));
    if (!mutex) return false;
    CloseHandle(mutex);
    return true;
}

// MediaSuite.exe next to this program (installed copy), else the Media Suite that last opened the connector
// socket (it records itself, see ControlServer.h), else the one registered for mediasuite:// links.
QString findApplication()
{
    const QString sibling = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("MediaSuite.exe"));
    if (QFileInfo(sibling).isFile()) return sibling;
    const QString recorded = QSettings(QStringLiteral("HKEY_CURRENT_USER\\Software\\MediaSuite\\Claude"), QSettings::NativeFormat)
                                 .value(QStringLiteral("Application")).toString();
    if (QFileInfo(recorded).isFile()) return recorded;
    const QString command = QSettings(QStringLiteral("HKEY_CLASSES_ROOT\\mediasuite\\shell\\open\\command"), QSettings::NativeFormat)
                                .value(QStringLiteral(".")).toString();
    const auto match = QRegularExpression(QStringLiteral("^\"([^\"]+)\"")).match(command);
    if (match.hasMatch() && QFileInfo(match.captured(1)).isFile()) return match.captured(1);
    return {};
}

// Starts Media Suite as a program of its own: it must not hold this connector's stdio pipes (Claude waits for
// them to close) and must keep running when Claude closes the connector, so it leaves Claude's job if allowed.
bool launchApplication(const QString& application)
{
    const std::wstring program = QDir::toNativeSeparators(application).toStdWString();
    const std::wstring folder = QDir::toNativeSeparators(QFileInfo(application).absolutePath()).toStdWString();
    for (const DWORD flags : {DWORD(CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB), DWORD(CREATE_NEW_PROCESS_GROUP)}) {
        std::wstring commandLine = L"\"" + program + L"\"";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (CreateProcessW(program.c_str(), commandLine.data(), nullptr, nullptr, FALSE, flags, nullptr, folder.c_str(), &startup, &process)) {
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            return true;
        }
    }
    return false;
}

class AppConnection {
public:
    // Sends one request to Media Suite, starting it if needed. Returns the reply, or an error text.
    QJsonObject request(const QString& toolName, const QJsonObject& arguments, QString* error)
    {
        if (!ensureConnected(error)) return {};
        const QJsonObject message{{QStringLiteral("id"), ++m_nextId}, {QStringLiteral("tool"), toolName}, {QStringLiteral("arguments"), arguments}};
        m_socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
        if (!m_socket.waitForBytesWritten(5000)) {
            *error = QStringLiteral("Media Suite did not accept the request.");
            m_socket.abort();
            return {};
        }
        QElapsedTimer timer;
        timer.start();
        while (!m_socket.canReadLine()) {
            if (timer.elapsed() > 30000 || m_socket.state() != QLocalSocket::ConnectedState) {
                *error = QStringLiteral("Media Suite did not answer. It may be busy or showing a dialog; check its window.");
                m_socket.abort();
                return {};
            }
            m_socket.waitForReadyRead(1000);
        }
        const QJsonObject reply = QJsonDocument::fromJson(m_socket.readLine()).object();
        if (reply.isEmpty()) *error = QStringLiteral("Media Suite sent an unreadable reply.");
        return reply;
    }

private:
    bool connectOnce()
    {
        m_socket.connectToServer(serverName());
        return m_socket.waitForConnected(1000);
    }

    bool ensureConnected(QString* error)
    {
        if (m_socket.state() == QLocalSocket::ConnectedState) return true;
        if (!connectOnce() && applicationRunning()) {
            // Media Suite is open, but may still be starting.
            QElapsedTimer timer;
            timer.start();
            bool connected = false;
            while (!connected && timer.elapsed() < 15000) {
                QThread::msleep(500);
                connected = connectOnce();
            }
            if (!connected) {
                *error = QStringLiteral("The Media Suite that is open has no Claude connector, or is not responding. Update it to version 1.7.0 or later, then close and reopen it.");
                return false;
            }
        }
        if (m_socket.state() != QLocalSocket::ConnectedState) {
            const QString application = findApplication();
            if (application.isEmpty()) {
                *error = QStringLiteral("Media Suite is not installed, or it was never opened. Install it from https://github.com/victorhmrod/MediaSuite/releases and open it once.");
                return false;
            }
            log(QStringLiteral("Starting %1").arg(application));
            if (!launchApplication(application)) {
                *error = QStringLiteral("Media Suite could not be started from %1.").arg(QDir::toNativeSeparators(application));
                return false;
            }
            QElapsedTimer timer;
            timer.start();
            bool connected = false;
            while (!connected && timer.elapsed() < 30000) {
                QThread::msleep(500);
                connected = connectOnce();
            }
            if (!connected) {
                *error = QStringLiteral("Media Suite was started but did not answer within 30 seconds.");
                return false;
            }
        }
        // Check that this Media Suite speaks the same protocol.
        const QJsonObject hello{{QStringLiteral("id"), 0}, {QStringLiteral("tool"), QStringLiteral("hello")}};
        m_socket.write(QJsonDocument(hello).toJson(QJsonDocument::Compact) + '\n');
        m_socket.waitForBytesWritten(2000);
        QElapsedTimer timer;
        timer.start();
        while (!m_socket.canReadLine() && timer.elapsed() < 5000) m_socket.waitForReadyRead(500);
        const QJsonObject reply = QJsonDocument::fromJson(m_socket.readLine()).object();
        const int protocol = reply.value(QStringLiteral("result")).toObject().value(QStringLiteral("protocol")).toInt();
        if (protocol != kAppProtocol) {
            m_socket.abort();
            *error = reply.isEmpty() ? QStringLiteral("Media Suite did not answer the connector. Update Media Suite to version 1.7.0 or later.")
                                     : QStringLiteral("This connector and Media Suite are different versions. Update both from the same release.");
            return false;
        }
        return true;
    }

    QLocalSocket m_socket;
    int m_nextId = 0;
};

QJsonObject toolResult(const QJsonObject& reply, const QString& error)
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

QJsonObject errorReply(const QJsonValue& id, int code, const QString& message)
{
    return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id},
            {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}}}};
}

}  // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationVersion(QStringLiteral(MEDIA_SUITE_VERSION));
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);

    QStringList toolNames;
    for (const auto& value : tools()) toolNames.append(value.toObject().value(QStringLiteral("name")).toString());
    AppConnection connection;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromStdString(line), &parseError);
        if (!document.isObject()) {
            send(errorReply(QJsonValue::Null, -32700, QStringLiteral("Parse error: %1").arg(parseError.errorString())));
            continue;
        }
        const QJsonObject message = document.object();
        const QString method = message.value(QStringLiteral("method")).toString();
        if (!message.contains(QStringLiteral("id"))) continue;  // notifications (initialized, cancelled) need no answer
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
                      {QStringLiteral("instructions"),
                       QStringLiteral("Media Suite is a Windows app for downloading, converting and playing media. Tools run in the user's Media Suite window "
                                      "(it is started when needed). Downloads and conversions return at once; poll list_downloads or list_conversions "
                                      "for progress instead of waiting.")}};
        } else if (method == QStringLiteral("ping")) {
            result = {};
        } else if (method == QStringLiteral("tools/list")) {
            result = {{QStringLiteral("tools"), tools()}};
        } else if (method == QStringLiteral("tools/call")) {
            const QString name = params.value(QStringLiteral("name")).toString();
            if (!toolNames.contains(name)) {
                send(errorReply(id, -32602, QStringLiteral("Unknown tool: %1").arg(name)));
                continue;
            }
            QString error;
            const QJsonObject reply = connection.request(name, params.value(QStringLiteral("arguments")).toObject(), &error);
            result = toolResult(reply, error);
        } else {
            send(errorReply(id, -32601, QStringLiteral("Method not found: %1").arg(method)));
            continue;
        }
        send({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}});
    }
    return 0;
}
