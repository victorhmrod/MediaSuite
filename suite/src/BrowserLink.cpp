#include "BrowserLink.h"
#include "DownloadsView.h"

#include <QDir>
#include <QFileInfo>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QSettings>
#include <QToolButton>
#include <QUrlQuery>
#include <QWidget>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>

namespace browserlink {
namespace {

QString serverName()
{
    // Tests use their own name so they never reach a Media Suite the user has open.
    return qEnvironmentVariable("MEDIA_SUITE_LINK_SERVER", QStringLiteral("MediaSuite-links-") + qEnvironmentVariable("USERNAME"));
}

}  // namespace

std::optional<Request> parse(const QString& link)
{
    if (link.size() > 8192) return std::nullopt;
    const QUrl url(link);
    if (url.scheme() != QStringLiteral("mediasuite") || url.host() != QStringLiteral("download")) return std::nullopt;
    const QUrlQuery query(url);
    Request request;
    request.url = QUrl(query.queryItemValue(QStringLiteral("url"), QUrl::FullyDecoded), QUrl::StrictMode);
    if (!request.url.isValid() || request.url.host().isEmpty() ||
        (request.url.scheme() != QStringLiteral("https") && request.url.scheme() != QStringLiteral("http")))
        return std::nullopt;
    request.title = query.queryItemValue(QStringLiteral("title"), QUrl::FullyDecoded).simplified().left(200);
    request.format = query.queryItemValue(QStringLiteral("format"), QUrl::FullyDecoded).toLower();
    // DownloadsView still checks the format against the formats it offers.
    if (!QRegularExpression(QStringLiteral("^[a-z0-9]{0,8}$")).match(request.format).hasMatch()) request.format.clear();
    return request;
}

bool claimPrimaryInstance()
{
    // Held until the process exits.
    const std::wstring name = (QStringLiteral("Local\\") + serverName()).toStdWString();
    HANDLE mutex = CreateMutexW(nullptr, FALSE, name.c_str());
    return mutex && GetLastError() != ERROR_ALREADY_EXISTS;
}

QString linkFromArguments(const QStringList& arguments)
{
    const int index = int(arguments.indexOf(QStringLiteral("--open-link")));
    return index >= 0 && index + 1 < arguments.size() ? arguments.at(index + 1) : QString();
}

bool forwardToRunningInstance(const QString& link)
{
    QLocalSocket socket;
    socket.connectToServer(serverName());
    if (!socket.waitForConnected(1000)) return false;
    // Lets the running window come to the front; Windows only allows that to the process the user clicked.
    AllowSetForegroundWindow(ASFW_ANY);
    socket.write(link.toUtf8() + '\n');
    const bool written = socket.waitForBytesWritten(2000);
    socket.disconnectFromServer();
    if (socket.state() != QLocalSocket::UnconnectedState) socket.waitForDisconnected(1000);
    return written;
}

void registerProtocolIfMissing(const QString& executable)
{
    const QString current = QSettings(QStringLiteral("HKEY_CLASSES_ROOT\\mediasuite\\shell\\open\\command"), QSettings::NativeFormat)
                                .value(QStringLiteral(".")).toString();
    const auto match = QRegularExpression(QStringLiteral("^\"([^\"]+)\"")).match(current);
    if (match.hasMatch() && QFileInfo(match.captured(1)).isFile()) return;
    const QString path = QDir::toNativeSeparators(executable);
    QSettings key(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\mediasuite"), QSettings::NativeFormat);
    key.setValue(QStringLiteral("."), QStringLiteral("URL:Media Suite"));
    key.setValue(QStringLiteral("URL Protocol"), QString());
    key.setValue(QStringLiteral("DefaultIcon/."), QStringLiteral("\"%1\",0").arg(path));
    key.setValue(QStringLiteral("shell/open/command/."), QStringLiteral("\"%1\" --open-link \"%2\"").arg(path, QStringLiteral("%1")));
}

void open(QWidget& window, const QString& link)
{
    const auto request = parse(link);
    if (!request) {
        qWarning("Ignored an invalid Media Suite link.");
        return;
    }
    if (auto* navigation = window.findChild<QToolButton*>(QStringLiteral("nav_downloads"))) navigation->click();
    if (window.isMinimized()) window.showNormal();
    else window.show();
    window.raise();
    window.activateWindow();
    if (auto* downloads = window.findChild<DownloadsView*>())
        downloads->enqueueBrowserDownload(request->url, request->title, request->format);
}

Server::Server(QObject* parent) : QObject(parent)
{
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (auto* socket = m_server.nextPendingConnection()) {
            const auto readLines = [this, socket] {
                while (socket->canReadLine()) {
                    const QString link = QString::fromUtf8(socket->readLine()).trimmed();
                    if (!link.isEmpty()) emit linkReceived(link);
                }
            };
            connect(socket, &QLocalSocket::readyRead, this, readLines);
            connect(socket, &QLocalSocket::disconnected, this, [socket, readLines] {
                readLines();
                socket->deleteLater();
            });
            readLines();
        }
    });
}

bool Server::listen()
{
    return m_server.listen(serverName());
}

}  // namespace browserlink
