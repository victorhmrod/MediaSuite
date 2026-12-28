#include "BackgroundMode.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDir>
#include <QLabel>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

namespace {

const QString kCloseToTray = QStringLiteral("background/closeToTray");
const QString kExplained = QStringLiteral("background/explained");
const QString kRunValue = QStringLiteral("Media Suite");  // also in installer/MediaSuite.iss

QString startCommand()
{
    return QStringLiteral("\"%1\" --background").arg(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()));
}

}  // namespace

BackgroundMode::BackgroundMode(QWidget& window, QWidget* parent, QString registryRoot)
    : QGroupBox(QStringLiteral("Background"), parent), m_window(window), m_registryRoot(std::move(registryRoot))
{
    m_autostart = new QCheckBox(QStringLiteral("Start with Windows, hidden next to the clock"), this);
    m_autostart->setObjectName(QStringLiteral("StartWithWindows"));
    m_closeToTray = new QCheckBox(QStringLiteral("Keep running next to the clock when I close the window"), this);
    m_closeToTray->setObjectName(QStringLiteral("CloseToTray"));
    auto* note = new QLabel(QStringLiteral("Claude can use Media Suite for as long as it is running, even without its window. "
                                           "Click the icon next to the clock to open the window; right-click it and choose Exit to quit."), this);
    note->setProperty("muted", true);
    note->setWordWrap(true);
    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(12);
    layout->addWidget(m_autostart);
    layout->addWidget(m_closeToTray);
    layout->addWidget(note);

    connect(m_menu.addAction(QStringLiteral("Open Media Suite")), &QAction::triggered, this, &BackgroundMode::showWindow);
    m_connector = m_menu.addAction(QString());
    m_connector->setEnabled(false);
    setConnectorRunning(false);
    m_menu.addSeparator();
    connect(m_menu.addAction(QStringLiteral("Exit")), &QAction::triggered, this, &BackgroundMode::exit);
    m_icon.setIcon(QApplication::windowIcon());
    m_icon.setToolTip(QStringLiteral("Media Suite"));
    m_icon.setContextMenu(&m_menu);
    connect(&m_icon, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) showWindow();
    });
    connect(&m_icon, &QSystemTrayIcon::messageClicked, this, &BackgroundMode::showWindow);

    m_closeToTray->setChecked(m_settings.value(kCloseToTray, false).toBool());
    m_autostart->setChecked(startsWithWindows());
    m_icon.setVisible(m_closeToTray->isChecked());
    connect(m_closeToTray, &QCheckBox::toggled, this, [this](bool on) {
        m_settings.setValue(kCloseToTray, on);
        m_icon.setVisible(on);
    });
    connect(m_autostart, &QCheckBox::toggled, this, [this](bool on) {
        setStartsWithWindows(on);
        // Otherwise closing the window once would end what was started to stay.
        if (on) m_closeToTray->setChecked(true);
    });

    // Windows also ends hidden programs, for an installer or at shutdown, and Qt then only announces it.
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        if (m_window.isHidden()) QMetaObject::invokeMethod(qApp, &QCoreApplication::quit, Qt::QueuedConnection);
    });
    m_window.installEventFilter(this);
}

void BackgroundMode::startHidden()
{
    m_window.winId();  // Qt closes only windows that exist, and closing is what saves and stops everything
    QGuiApplication::setQuitOnLastWindowClosed(false);
    m_icon.show();
}

void BackgroundMode::showWindow()
{
    m_window.setWindowState(m_window.windowState() & ~Qt::WindowMinimized);
    m_window.show();
    m_window.raise();
    m_window.activateWindow();
}

void BackgroundMode::setConnectorRunning(bool running)
{
    m_connector->setText(running ? QStringLiteral("Claude connector: on") : QStringLiteral("Claude connector: off"));
}

void BackgroundMode::notifyIfHidden(const QString& text)
{
    if (m_window.isHidden() && m_icon.isVisible()) m_icon.showMessage(QStringLiteral("Media Suite"), text, QApplication::windowIcon());
}

void BackgroundMode::exit()
{
    m_window.setProperty("exiting", true);
    if (m_window.close()) QCoreApplication::quit();
    else m_window.setProperty("exiting", false);
}

bool BackgroundMode::eventFilter(QObject* object, QEvent* event)
{
    if (object == &m_window && event->type() == QEvent::Show) {
        QGuiApplication::setQuitOnLastWindowClosed(true);
    } else if (object == &m_window && event->type() == QEvent::Close && m_closeToTray->isChecked() && QSystemTrayIcon::isSystemTrayAvailable()
               && !m_window.property("exiting").toBool() && !qApp->isSavingSession()) {
        event->ignore();
        // A message box that closes later must not count as the last window.
        QGuiApplication::setQuitOnLastWindowClosed(false);
        m_window.hide();
        emit windowHidden();
        if (!m_settings.value(kExplained, false).toBool()) {
            m_settings.setValue(kExplained, true);
            notifyIfHidden(QStringLiteral("Media Suite is still running here. Right-click this icon and choose Exit to quit."));
        }
        return true;
    }
    return QGroupBox::eventFilter(object, event);
}

void BackgroundMode::showEvent(QShowEvent* event)
{
    QGroupBox::showEvent(event);
    // Task Manager can change it too.
    const QSignalBlocker blocker(m_autostart);
    m_autostart->setChecked(startsWithWindows());
}

bool BackgroundMode::startsWithWindows() const
{
    const QSettings run(m_registryRoot + QStringLiteral("\\Run"), QSettings::NativeFormat);
    if (run.value(kRunValue).toString().compare(startCommand(), Qt::CaseInsensitive) != 0) return false;
    // Task Manager's switch: binary data whose first byte is odd when the program is turned off.
    const QSettings approved(m_registryRoot + QStringLiteral("\\Explorer\\StartupApproved\\Run"), QSettings::NativeFormat);
    const QString state = approved.value(kRunValue).toString();
    return state.isEmpty() || !(state.at(0).unicode() & 1);
}

void BackgroundMode::setStartsWithWindows(bool on)
{
    QSettings run(m_registryRoot + QStringLiteral("\\Run"), QSettings::NativeFormat);
    if (on) run.setValue(kRunValue, startCommand());
    else run.remove(kRunValue);
    QSettings(m_registryRoot + QStringLiteral("\\Explorer\\StartupApproved\\Run"), QSettings::NativeFormat).remove(kRunValue);
}
