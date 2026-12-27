// MediaSuiteMcp.exe: the MCP server (stdio) that lets Claude Desktop and Claude Code use Media Suite.
//
// It answers the MCP handshake and the tool list by itself, so Claude can start it while Media Suite is
// closed. A tool call is passed to the running Media Suite over its control socket (see ControlServer.h);
// if Media Suite is not running, it is started first.
//
// stdout carries only JSON-RPC messages, one per line; diagnostics go to stderr.
#include "McpProtocol.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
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

}  // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationVersion(QStringLiteral(MEDIA_SUITE_VERSION));
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);

    AppConnection connection;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromStdString(line), &parseError);
        if (!document.isObject()) {
            send(mcp::parseError(parseError.errorString()));
            continue;
        }
        const auto reply = mcp::answer(document.object(), [&connection](const QString& name, const QJsonObject& arguments, QString* error) {
            return connection.request(name, arguments, error);
        });
        if (reply) send(*reply);
    }
    return 0;
}
