#include "NetworkConnector.h"

#include "../mcp/McpProtocol.h"
#include "ControlServer.h"

#include <QCheckBox>
#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageAuthenticationCode>
#include <QNetworkInterface>
#include <QPushButton>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QTimer>
#include <QVBoxLayout>

namespace {

constexpr quint16 kPort = 47810;
constexpr qsizetype kMaxRequestBytes = 64 * 1024;
constexpr int kMaxConnections = 16;
const QString kKeySetting = QStringLiteral("claude/key");
const QString kEnabledSetting = QStringLiteral("claude/enabled");

// The device's address in the local network, empty without one.
QString localAddress()
{
    QString found;
    for (const auto& interface : QNetworkInterface::allInterfaces()) {
        if (!interface.flags().testFlag(QNetworkInterface::IsUp) || interface.flags().testFlag(QNetworkInterface::IsLoopBack)) continue;
        for (const auto& entry : interface.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol || !entry.ip().isPrivateUse()) continue;
            // Wi-Fi before mobile data and VPNs.
            if (interface.name().startsWith(QStringLiteral("wlan"))) return entry.ip().toString();
            if (found.isEmpty()) found = entry.ip().toString();
        }
    }
    return found;
}

// Compares without telling by the time taken how much of the key was right.
bool sameKey(const QByteArray& given, const QByteArray& expected)
{
    const auto digest = [&expected](const QByteArray& value) { return QMessageAuthenticationCode::hash(value, expected, QCryptographicHash::Sha256); };
    const QByteArray left = digest(given), right = digest(expected);
    char difference = 0;
    for (qsizetype i = 0; i < left.size(); ++i) difference |= left[i] ^ right[i];
    return difference == 0;
}

void reply(QTcpSocket* socket, const QByteArray& status, const QByteArray& body = {}, const QByteArray& headers = {})
{
    QObject::disconnect(socket, &QTcpSocket::readyRead, nullptr, nullptr);
    socket->write("HTTP/1.1 " + status + "\r\n" + headers + (body.isEmpty() ? QByteArray() : QByteArray("Content-Type: application/json\r\n"))
                  + "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
    socket->disconnectFromHost();
}

}  // namespace

NetworkConnector::NetworkConnector(control::Server& control, QWidget* parent)
    : QGroupBox(QStringLiteral("Claude"), parent), m_control(control)
{
    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(12);
    auto* description = new QLabel(QStringLiteral(
        "Lets Claude Code on a computer in the same Wi-Fi network download, convert, search and play in this Media Suite. "
        "Whoever has the access key can do that too, and the connection is not encrypted: turn it on only in networks you trust. "
        "Claude reaches Media Suite while it is open on the screen or working in the background."), this);
    description->setWordWrap(true);
    description->setProperty("muted", true);
    layout->addWidget(description);
    m_enabled = new QCheckBox(QStringLiteral("Allow Claude to connect"), this);
    layout->addWidget(m_enabled);
    m_status = new QLabel(this);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    auto* actions = new QHBoxLayout;
    m_copy = new QPushButton(QStringLiteral("Copy command with key"), this);
    m_newKey = new QPushButton(QStringLiteral("New key"), this);
    m_newKey->setProperty("variant", QStringLiteral("ghost"));
    actions->addWidget(m_copy);
    actions->addWidget(m_newKey);
    actions->addStretch();
    layout->addLayout(actions);

    m_server.setMaxPendingConnections(kMaxConnections);
    connect(&m_server, &QTcpServer::newConnection, this, [this] {
        while (auto* socket = m_server.nextPendingConnection()) accept(socket);
    });
    connect(m_enabled, &QCheckBox::toggled, this, [this](bool on) {
        m_settings.setValue(kEnabledSetting, on);
        setListening(on);
    });
    connect(m_copy, &QPushButton::clicked, this, [this] {
        QGuiApplication::clipboard()->setText(command());
        m_status->setText(QStringLiteral("Copied. Paste the command in a terminal of the computer where Claude Code is installed."));
    });
    connect(m_newKey, &QPushButton::clicked, this, [this] {
        m_settings.remove(kKeySetting);
        m_status->setText(QStringLiteral("The old key no longer works. Copy the command again for each computer."));
    });
    // The address changes with the network.
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] { if (m_server.isListening() && isVisible() && localAddress() != m_address) refresh(); });
    timer->start(5000);
    m_enabled->setChecked(m_settings.value(kEnabledSetting, false).toBool());
    refresh();
}

QString NetworkConnector::key()
{
    QString value = m_settings.value(kKeySetting).toString();
    if (value.isEmpty()) {
        quint32 random[8];
        QRandomGenerator::system()->fillRange(random);
        value = QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(random), sizeof(random)).toHex());
        m_settings.setValue(kKeySetting, value);
    }
    return value;
}

QString NetworkConnector::command()
{
    return QStringLiteral("claude mcp add --transport http media-suite-android http://%1:%2/mcp --header \"Authorization: Bearer %3\"")
        .arg(localAddress()).arg(kPort).arg(key());
}

void NetworkConnector::setListening(bool on)
{
    if (!on) {
        m_server.close();
        for (auto* socket : m_server.findChildren<QTcpSocket*>()) socket->abort();
    } else if (!m_server.isListening()) {
        m_server.listen(QHostAddress::AnyIPv4, kPort);
    }
    refresh();
}

void NetworkConnector::refresh()
{
    const QString address = m_address = localAddress();
    m_copy->setEnabled(m_server.isListening() && !address.isEmpty());
    if (!m_enabled->isChecked()) m_status->setText(QStringLiteral("Off."));
    else if (!m_server.isListening()) m_status->setText(QStringLiteral("Could not start: %1.").arg(m_server.errorString()));
    else if (address.isEmpty()) m_status->setText(QStringLiteral("Waiting for a Wi-Fi network."));
    else m_status->setText(QStringLiteral("On at http://%1:%2/mcp").arg(address).arg(kPort));
}

void NetworkConnector::accept(QTcpSocket* socket)
{
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    if (!(socket->peerAddress().isLoopback() || QHostAddress(socket->peerAddress().toIPv4Address()).isPrivateUse())
        || m_server.findChildren<QTcpSocket*>().size() > kMaxConnections) {
        socket->abort();
        return;
    }
    connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
    // A request is one small message; whoever takes longer is not sending one.
    QTimer::singleShot(30000, socket, [socket] { socket->abort(); });
}

void NetworkConnector::read(QTcpSocket* socket)
{
    QByteArray request = socket->property("request").toByteArray() + socket->readAll();
    const qsizetype end = request.indexOf("\r\n\r\n");
    if (request.size() > kMaxRequestBytes) return reply(socket, "413 Content Too Large");
    if (end < 0) {
        socket->setProperty("request", request);
        return;
    }
    const QList<QByteArray> lines = request.left(end).split('\n');
    const QList<QByteArray> start = lines.first().trimmed().split(' ');
    QByteArray authorization, length = "0";
    bool origin = false, chunked = false;
    for (const QByteArray& line : lines.mid(1)) {
        const qsizetype colon = line.indexOf(':');
        const QByteArray name = line.left(colon).trimmed().toLower(), value = line.mid(colon + 1).trimmed();
        if (name == "authorization") authorization = value;
        else if (name == "content-length") length = value;
        else if (name == "origin") origin = true;
        else if (name == "transfer-encoding") chunked = true;
    }
    // Browsers send Origin; no web page has business here.
    if (origin) return reply(socket, "403 Forbidden");
    if (!authorization.startsWith("Bearer ") || !sameKey(authorization.mid(7).trimmed(), key().toLatin1()))
        return reply(socket, "401 Unauthorized", {}, "WWW-Authenticate: Bearer\r\n");
    if (start.value(1) != "/mcp") return reply(socket, "404 Not Found");
    if (start.value(0) != "POST") return reply(socket, "405 Method Not Allowed", {}, "Allow: POST\r\n");
    bool valid = false;
    const qsizetype expected = length.toLongLong(&valid);
    if (chunked || !valid || expected < 0) return reply(socket, "411 Length Required");
    if (expected > kMaxRequestBytes) return reply(socket, "413 Content Too Large");
    const QByteArray body = request.mid(end + 4);
    if (body.size() < expected) {
        socket->setProperty("request", request);
        return;
    }
    QJsonParseError problem;
    const QJsonDocument document = QJsonDocument::fromJson(body.left(expected), &problem);
    if (!document.isObject())
        return reply(socket, "400 Bad Request", QJsonDocument(mcp::parseError(problem.errorString())).toJson(QJsonDocument::Compact));
    const auto answer = mcp::answer(document.object(), [this](const QString& name, const QJsonObject& arguments, QString*) {
        return m_control.handle({{QStringLiteral("tool"), name}, {QStringLiteral("arguments"), arguments}});
    });
    if (answer) reply(socket, "200 OK", QJsonDocument(*answer).toJson(QJsonDocument::Compact));
    else reply(socket, "202 Accepted");
}
