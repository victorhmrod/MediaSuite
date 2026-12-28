#pragma once

#include <QCoreApplication>
#include <QGroupBox>
#include <QMenu>
#include <QSettings>
#include <QSystemTrayIcon>

class QAction;
class QCheckBox;

// Keeps Media Suite working without its window on Windows: an icon next to the clock, closing to it, and starting
// hidden with Windows (--background). Claude's connector answers for as long as the program runs, shown or not.
// This is also the group with both options on the Settings page.
class BackgroundMode : public QGroupBox {
    Q_OBJECT
public:
    explicit BackgroundMode(QWidget& window, QWidget* parent = nullptr,
        // Holds Run and Explorer\StartupApproved\Run; tests use their own.
        QString registryRoot = QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion"));

    void startHidden();
    void showWindow();
    void setConnectorRunning(bool running);
    // Tells about something the hidden window cannot show.
    void notifyIfHidden(const QString& text);

signals:
    void windowHidden();

protected:
    bool eventFilter(QObject* object, QEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void exit();
    bool startsWithWindows() const;
    void setStartsWithWindows(bool on);

    QWidget& m_window;
    QString m_registryRoot;
    QSettings m_settings{QStringLiteral("MediaSuite"), QCoreApplication::applicationName()};
    QMenu m_menu;
    QSystemTrayIcon m_icon;
    QAction* m_connector;
    QCheckBox* m_autostart;
    QCheckBox* m_closeToTray;
};
