#pragma once

#include <QLocalServer>
#include <QObject>
#include <QStringList>
#include <QUrl>

#include <optional>

class QWidget;

// Links from the browser extension: mediasuite://download?url=<page>&format=<ext>&title=<text>.
// Windows starts MediaSuite.exe --open-link "<link>"; a running instance receives it over a local socket.
// Any web page can open such a link, so only these three fields are read and the URL must be http(s).
namespace browserlink {

struct Request {
    QUrl url;
    QString title;
    QString format;
};

std::optional<Request> parse(const QString& link);

// True for the first Media Suite in this Windows session, which receives links from later launches.
// (Windows lets two local servers share a name, so a named mutex decides.)
bool claimPrimaryInstance();

// The link after --open-link, or an empty string.
QString linkFromArguments(const QStringList& arguments);

// Sent instead of a link when Media Suite is opened again: the running one shows its window, which may be hidden.
inline const QString kShowWindow = QStringLiteral("show");

// Hands the link to a running Media Suite. Returns false when none is listening.
bool forwardToRunningInstance(const QString& link);

// Makes mediasuite:// open this executable when no working handler is registered (portable copies).
void registerProtocolIfMissing(const QString& executable);

// Shows the Downloads page of the suite window and starts the download the link describes.
void open(QWidget& window, const QString& link);

class Server : public QObject {
    Q_OBJECT
public:
    explicit Server(QObject* parent = nullptr);
    bool listen();
signals:
    void linkReceived(QString link);
private:
    QLocalServer m_server;
};

}  // namespace browserlink
