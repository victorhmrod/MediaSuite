#pragma once

#include <QJsonObject>
#include <QLocalServer>
#include <QObject>

namespace lf { class ApplicationController; }
namespace lf::ui { class MainWindow; }

// Requests from MediaSuiteMcp.exe, the bridge that connects Claude (MCP) to the running Media Suite.
// One JSON object per line each way, on a local socket only this Windows user can open:
//   {"id": 1, "tool": "download_media", "arguments": {...}}
//   {"id": 1, "ok": true, "result": {...}}   or   {"id": 1, "ok": false, "error": "..."}
// Separate from the browser-link socket: web pages can trigger those links, but nothing here.
namespace control {

constexpr int kProtocolVersion = 1;

// MEDIA_SUITE_CONTROL_SERVER overrides the name (tests); otherwise one per Windows user.
QString serverName();

// Where the connector finds the Media Suite to start: HKCU\Software\MediaSuite\Claude, value Application.
// The Media Suite that holds the socket records itself there, unless the socket name is overridden (tests).
void recordApplication(const QString& executable);

class Server : public QObject {
    Q_OBJECT
public:
    Server(lf::ui::MainWindow& window, lf::ApplicationController& app, QObject* parent = nullptr);
    bool listen();
    // Runs one request; public for tests.
    QJsonObject handle(const QJsonObject& request);

private:
    QJsonObject call(const QString& tool, const QJsonObject& arguments);
    QJsonObject downloadMedia(const QJsonObject& arguments);
    QJsonObject listDownloads();
    QJsonObject convertFile(const QJsonObject& arguments);
    QJsonObject listConversions();
    QJsonObject listFormats();
    QJsonObject searchLibrary(const QJsonObject& arguments);
    QJsonObject playMedia(const QJsonObject& arguments);

    lf::ui::MainWindow& m_window;
    lf::ApplicationController& m_app;
    QLocalServer m_server;
};

}  // namespace control
