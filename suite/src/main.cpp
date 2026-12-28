#include "ApplicationController.h"
#ifdef Q_OS_ANDROID
#include "AndroidSupport.h"
#include "NetworkConnector.h"
#include "SettingsView.h"
#else
#include "BackgroundMode.h"
#include "BrowserLink.h"
#include "SettingsView.h"
#endif
#include "ControlServer.h"
#include "MainWindow.h"
#include "MpvBackend.h"
#include "Theme.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QIcon>
#include <QLoggingCategory>
#include <QMessageBox>
#include <QSurfaceFormat>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QToolButton>

#include <cstdio>
#include <cstring>
#include <memory>

namespace {

// Appends warnings and errors to <data dir>/localflix.log (cleared when it grows
// past 1 MB) so problems can be diagnosed after the fact.
QFile* g_logFile = nullptr;

void OnMessageCallback(QtMsgType type, const QMessageLogContext& ctx, const QString& msg)
{
    const char* level = type == QtDebugMsg ? "DEBUG" : type == QtInfoMsg ? "INFO " : type == QtWarningMsg ? "WARN " : "ERROR";
    const QString line = QStringLiteral("%1 %2 [%3] %4\n")
                             .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs), QString::fromLatin1(level), QString::fromLatin1(ctx.category), msg);
    if (g_logFile && g_logFile->isOpen()) {
        g_logFile->write(line.toUtf8());
        g_logFile->flush();
    }
    std::fputs(line.toLocal8Bit().constData(), stderr);
    if (type == QtFatalMsg) std::abort();
}

void installLogging(const QString& dataDir)
{
    QDir().mkpath(dataDir);
    const QString path = QDir(dataDir).filePath(QStringLiteral("localflix.log"));
    if (QFileInfo(path).size() > 1024 * 1024) QFile::remove(path);
    static QFile file(path);
    if (file.open(QIODevice::Append | QIODevice::Text)) g_logFile = &file;
    // info-level engine chatter is off unless the user asks for it with QT_LOGGING_RULES
    QLoggingCategory::setFilterRules(QStringLiteral("localflix.*.info=false\nlocalflix.*.debug=false"));
    qInstallMessageHandler(OnMessageCallback);
}

}  // namespace

int main(int argc, char* argv[])
{
    // Troubleshooting: `--software-opengl` renders with Qt's bundled software OpenGL
    // (slow, but works when a GPU driver cannot present OpenGL windows).
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--software-opengl") == 0) QCoreApplication::setAttribute(Qt::AA_UseSoftwareOpenGL);

    // The GL format must be chosen before QApplication exists: libmpv's renderer needs 3.x.
    QSurfaceFormat fmt;
#ifdef Q_OS_ANDROID
    fmt.setRenderableType(QSurfaceFormat::OpenGLES);
    fmt.setVersion(3, 0);
    androidsupport::configureEnvironment();
#else
    fmt.setVersion(3, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
#endif
    fmt.setSwapInterval(1);
    QSurfaceFormat::setDefaultFormat(fmt);

    QApplication app(argc, argv);
#ifndef Q_OS_ANDROID
    qputenv("PATH", (QCoreApplication::applicationDirPath() + QLatin1Char(';') + qEnvironmentVariable("PATH")).toLocal8Bit());
#endif
    QCoreApplication::setApplicationName(QStringLiteral("MediaSuite"));
    QCoreApplication::setOrganizationName(QString());  // data lives in %APPDATA%\MediaSuite
    QCoreApplication::setApplicationVersion(QStringLiteral(MEDIA_SUITE_VERSION));
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/media-suite.png")));
    lf::ui::Theme::apply(app);

#ifndef Q_OS_ANDROID
    // A link from the browser extension goes to the Media Suite already open instead of a second window.
    const QString browserLink = browserlink::linkFromArguments(app.arguments());
    const bool primary = browserlink::claimPrimaryInstance();
    const bool background = app.arguments().contains(QStringLiteral("--background"));
    if (background && !primary) return 0;
    // Opening Media Suite again shows the one that is running, which may have no window on the screen.
    const QString request = browserLink.isEmpty() && app.arguments().size() == 1 ? browserlink::kShowWindow : browserLink;
    if (!request.isEmpty() && !primary) {
        // The first copy may still be starting; give it a few seconds to listen.
        for (int attempt = 0; attempt < 20; ++attempt) {
            if (browserlink::forwardToRunningInstance(request)) return 0;
            QThread::msleep(250);
        }
    }
    browserlink::Server linkServer;
    if (primary) linkServer.listen();
    browserlink::registerProtocolIfMissing(QCoreApplication::applicationFilePath());
#endif

    const QString dataDir = lf::ApplicationController::defaultDataDir();
    installLogging(dataDir);

    QString error;
#ifdef Q_OS_ANDROID
    if (!androidsupport::prepareTools(&error)) {
        QMessageBox::critical(nullptr, QStringLiteral("Media Suite"), QStringLiteral("The bundled tools could not be prepared.\n\n%1").arg(error));
        return 5;
    }
    QDir::setCurrent(androidsupport::storageRoot());  // where file dialogs open
#endif
    if (!lf::MpvBackend::libraryAvailable(&error)) {
        QMessageBox::critical(nullptr, QStringLiteral("MediaSuite"),
                              QStringLiteral("The video engine could not be loaded.\n\n%1\n\nReinstall Media Suite or copy libmpv-2.dll next to MediaSuite.exe.").arg(error));
        return 2;
    }

    lf::MpvBackend::Options engineOptions;
#ifdef Q_OS_ANDROID
    engineOptions.hwdec = QStringLiteral("mediacodec-copy");
#endif
    auto backend = std::make_unique<lf::MpvBackend>(engineOptions);
    if (!backend->isValid()) {
        QMessageBox::critical(nullptr, QStringLiteral("MediaSuite"), QStringLiteral("The video engine failed to start.\n\n%1").arg(backend->initError()));
        return 3;
    }
    lf::MpvBackend* engine = backend.get();

    // The controller owns the backend, so it is declared first and destroyed last.
    lf::ApplicationController controller(dataDir, std::move(backend));
    if (!controller.initialize(&error)) {
        QMessageBox::critical(nullptr, QStringLiteral("Media Suite cannot open its library"),
                              QStringLiteral("%1\n\nData folder: %2").arg(error, QDir::toNativeSeparators(dataDir)));
        return 4;
    }

    int exitCode = 0;
    {
        // The window (and the video widget's libmpv render context) must die
        // before the controller tears down the engine.
        lf::ui::MainWindow window(controller, engine);
#ifdef Q_OS_ANDROID
        androidsupport::adaptInterface(window, [&window] { return window.goBack(); });
        control::Server controlServer(window, controller);
        window.findChild<lf::ui::SettingsView*>()->addGroup(new NetworkConnector(controlServer));
        androidsupport::setPictureInPictureHandlers([&window](bool on) { window.pictureInPictureChanged(on); },
                                                    [&controller] { controller.playback().togglePause(); });
        // Android stops an application that left the screen unless it says that it is working.
        QTimer jobsWatch;
        int idleSeconds = 0;
        bool working = false;
        QObject::connect(&jobsWatch, &QTimer::timeout, &window, [&] {
            idleSeconds = window.hasRunningJobs() ? 0 : idleSeconds + 1;
            // The next job of a queue may take a moment to start.
            const bool now = idleSeconds == 0 || (working && idleSeconds < 5);
            if (now != working) androidsupport::setBackgroundWork(now ? QStringLiteral("Downloading or converting") : QString());
            working = now;
        });
        jobsWatch.start(1000);
        window.showMaximized();
        const auto openShared = [&window] {
            const QString link = androidsupport::takeSharedLink();
            if (!link.isEmpty()) window.openSharedLink(link);
        };
        QObject::connect(&app, &QGuiApplication::applicationStateChanged, &window, [openShared, &controller](Qt::ApplicationState state) {
            if (state == Qt::ApplicationActive) openShared();
            // Off screen; the small picture in picture window counts as on screen.
            if (state == Qt::ApplicationSuspended && controller.playback().state() == lf::PlaybackState::Playing) controller.playback().setPaused(true);
        });
        QTimer::singleShot(0, &window, [&window, openShared] {
            if (!androidsupport::hasStorageAccess()) {
                QMessageBox::information(&window, QStringLiteral("Access to your files"),
                    QStringLiteral("Media Suite saves downloads and opens your videos in the phone's storage. Allow access to all files on the next screen, then come back."));
                androidsupport::requestStorageAccess();
            }
            openShared();
        });
#else
        auto* backgroundMode = new BackgroundMode(window);
        auto* settingsView = window.findChild<lf::ui::SettingsView*>();
        settingsView->addGroup(backgroundMode);
        QObject::connect(backgroundMode, &BackgroundMode::windowHidden, &window, [&controller] {
            if (controller.playback().state() == lf::PlaybackState::Playing) controller.playback().setPaused(true);
        });
        QObject::connect(settingsView, &lf::ui::SettingsView::updateAvailable, backgroundMode, [backgroundMode](const QString& version) {
            backgroundMode->notifyIfHidden(QStringLiteral("Media Suite %1 is available. Open Settings to download the update.").arg(version));
        });
        if (background) backgroundMode->startHidden();
        else window.show();
        // Claude's connector (MediaSuiteMcp.exe) talks to the first Media Suite of this Windows user.
        control::Server controlServer(window, controller);
        if (primary) {
            if (controlServer.listen()) {
                control::recordApplication(QCoreApplication::applicationFilePath());
                backgroundMode->setConnectorRunning(true);
            } else {
                qWarning("The Claude connector socket could not be opened.");
            }
        }
        QObject::connect(&linkServer, &browserlink::Server::linkReceived, &window, [&window, backgroundMode](const QString& link) {
            if (link == browserlink::kShowWindow) backgroundMode->showWindow();
            else browserlink::open(window, link);
        });
        if (!browserLink.isEmpty())
            QTimer::singleShot(0, &window, [&window, browserLink] { browserlink::open(window, browserLink); });
#endif
        if (app.arguments().contains(QStringLiteral("--downloads")))
            window.findChild<QToolButton*>(QStringLiteral("nav_downloads"))->click();
        if (app.arguments().contains(QStringLiteral("--tools")))
            window.findChild<QToolButton*>(QStringLiteral("nav_tools"))->click();
        if (app.arguments().contains(QStringLiteral("--settings")))
            window.navigateTo(lf::ui::Page::Settings);
        // `--screenshot <png>`: render the window with Qt itself, then exit (docs / smoke test).
        const QStringList args = app.arguments();
#ifdef Q_OS_ANDROID
        const QString browserLink;
#endif
        // Never from a browser link: a web page could choose where the file is written.
        if (const int i = int(args.indexOf(QStringLiteral("--screenshot"))); browserLink.isEmpty() && i >= 0 && i + 1 < args.size()) {
            const QString target = args.at(i + 1);
            QTimer::singleShot(1500, &app, [&window, &app, target] {
                window.grab().save(target);
                app.quit();
            });
        }
        exitCode = app.exec();
    }
    controller.shutdown();
    return exitCode;
}
