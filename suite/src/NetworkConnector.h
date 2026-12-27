#pragma once

#include <QElapsedTimer>
#include <QGroupBox>
#include <QCoreApplication>
#include <QSettings>
#include <QTcpServer>

class QCheckBox;
class QLabel;
class QPushButton;
class QTcpSocket;
namespace control { class Server; }

// Android's counterpart of MediaSuiteMcp.exe: Claude on a computer of the same network reaches Media Suite over
// HTTP (MCP's "streamable HTTP" transport, without streams). Off until the user turns it on; every request needs
// the access key shown here. The traffic is not encrypted, so it accepts only addresses of private networks.
class NetworkConnector : public QGroupBox {
    Q_OBJECT
public:
    explicit NetworkConnector(control::Server& control, QWidget* parent = nullptr);

private:
    void setListening(bool on);
    void accept(QTcpSocket* socket);
    void read(QTcpSocket* socket);
    void refresh();
    QString key();
    QString command();

    control::Server& m_control;
    QSettings m_settings{QStringLiteral("MediaSuite"), QCoreApplication::applicationName()};
    QTcpServer m_server;
    QString m_address;
    QCheckBox* m_enabled;
    QLabel* m_status;
    QPushButton* m_copy;
    QPushButton* m_newKey;
};
