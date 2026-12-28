#include "ApplicationController.h"
#include "BackgroundMode.h"
#include "BrowserLink.h"
#include "ControlServer.h"
#include "DownloadsView.h"
#include "MainWindow.h"
#include "MpvBackend.h"
#include "PlayerView.h"
#include "Theme.h"
#include "ui/DocumentEditorDialog.h"
#include "ui/MainWindow.h"
#include "core/ConversionJob.h"
#include "core/JobManager.h"
#include "core/HostProcess.h"
#include "engines/ffmpeg/FFprobe.h"
#include "engines/ffmpeg/SizeTarget.h"
#include "UpdatePanel.h"

#include <QApplication>
#include <QEnterEvent>
#include <QMenu>
#include <QFile>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QMessageBox>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QToolButton>
#include <QListWidget>
#include <QTableWidget>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QLabel>
#include <QCryptographicHash>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>
#include <QElapsedTimer>
#include <QtTest>

#include <future>

class SuiteTest : public QObject {
    Q_OBJECT
private slots:
    void chamferedButtonInteractions()
    {
        QWidget host;
        host.resize(360, 160);
        host.setAutoFillBackground(true);
        QPushButton button(&host);
        button.setGeometry(24, 24, 180, 44);
        button.setFocusPolicy(Qt::NoFocus);
        host.show();
        QTest::qWait(200);
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(&button, &leave);
        QTest::qWait(180);
        const QImage idle = button.grab().toImage();
        // Opposite corners are cut out; the other two stay square.
        QCOMPARE(idle.pixelColor(177, 2).alpha(), 0);
        QCOMPARE(idle.pixelColor(2, 41).alpha(), 0);
        QCOMPARE(idle.pixelColor(3, 3).alpha(), 255);
        QCOMPARE(idle.pixelColor(176, 40).alpha(), 255);
        QEnterEvent enter(QPointF(80, 20), QPointF(104, 44), QPointF(104, 44));
        QApplication::sendEvent(&button, &enter);
        QTest::qWait(65);
        const QColor moving = button.grab().toImage().pixelColor(90, 12);
        QVERIFY(moving != idle.pixelColor(90, 12));
        QTest::qWait(150);
        const QImage hovered = button.grab().toImage();
        QVERIFY(hovered.pixelColor(90, 12) != moving);
        QSignalSpy clicks(&button, &QPushButton::clicked);
        QTest::mousePress(&button, Qt::LeftButton, Qt::NoModifier, QPoint(80, 20));
        QTest::qWait(130);
        QVERIFY(button.grab().toImage().pixelColor(90, 12) != hovered.pixelColor(90, 12));
        QTest::mouseRelease(&button, Qt::LeftButton, Qt::NoModifier, QPoint(80, 20));
        QCOMPARE(clicks.count(), 1);
        button.setEnabled(false);
        QTest::mouseClick(&button, Qt::LeftButton);
        QCOMPARE(clicks.count(), 1);
        button.setEnabled(true);
        button.setFocusPolicy(Qt::StrongFocus);
        button.setFocus();
        QTest::keyClick(&button, Qt::Key_Space);
        QCOMPARE(clicks.count(), 2);
        QToolButton menuButton(&host);
        menuButton.setGeometry(220, 24, 110, 44);
        menuButton.setText(QStringLiteral("Options"));
        menuButton.setToolButtonStyle(Qt::ToolButtonTextOnly);
        menuButton.setPopupMode(QToolButton::InstantPopup);
        QMenu menu;
        QAction* action = menu.addAction(QStringLiteral("Choose format"));
        menuButton.setMenu(&menu);
        menuButton.show();
        QSignalSpy selected(action, &QAction::triggered);
        QTimer::singleShot(80, &menu, [&] {
            QTest::keyClick(&menu, Qt::Key_Down);
            QTest::keyClick(&menu, Qt::Key_Return);
        });
        QTest::mouseClick(&menuButton, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(selected.count(), 1, 1000);
    }

    void browserLinks()
    {
        const auto request = browserlink::parse(QStringLiteral("mediasuite://download?url=https%3A%2F%2Fwww.example.com%2Fwatch%3Fv%3Da%26t%3D1&format=MP3&title=%20A%20%20video%20"));
        QVERIFY(request);
        QCOMPARE(request->url.toString(), QStringLiteral("https://www.example.com/watch?v=a&t=1"));
        QCOMPARE(request->format, QStringLiteral("mp3"));
        QCOMPARE(request->title, QStringLiteral("A video"));
        QVERIFY(browserlink::parse(QStringLiteral("mediasuite://download?url=https%3A%2F%2Fexample.com&format=..%5Cx"))->format.isEmpty());
        for (const auto& rejected : {QStringLiteral("mediasuite://download?url=file%3A%2F%2F%2FC%3A%2Fx"), QStringLiteral("mediasuite://download?url=javascript%3Aalert(1)"),
                                     QStringLiteral("mediasuite://download"), QStringLiteral("mediasuite://settings?url=https%3A%2F%2Fexample.com"),
                                     QStringLiteral("https://example.com")})
            QVERIFY2(!browserlink::parse(rejected), qPrintable(rejected));
        QCOMPARE(browserlink::linkFromArguments({QStringLiteral("MediaSuite.exe"), QStringLiteral("--open-link"), QStringLiteral("mediasuite://download")}),
                 QStringLiteral("mediasuite://download"));
        QVERIFY(browserlink::linkFromArguments({QStringLiteral("MediaSuite.exe"), QStringLiteral("mediasuite://download")}).isEmpty());

        // A second launch hands its link to the running copy.
        qputenv("MEDIA_SUITE_LINK_SERVER", "MediaSuiteTests-" + QUuid::createUuid().toByteArray(QUuid::WithoutBraces));
        QVERIFY(!browserlink::forwardToRunningInstance(QStringLiteral("mediasuite://download?url=https%3A%2F%2Fexample.com")));
        browserlink::Server server;
        QVERIFY(server.listen());
        QSignalSpy received(&server, &browserlink::Server::linkReceived);
        // The second launch is another process; a thread stands in so this event loop can accept it.
        auto forwarded = std::async(std::launch::async, [] { return browserlink::forwardToRunningInstance(QStringLiteral("mediasuite://download?url=https%3A%2F%2Fexample.com")); });
        QTRY_COMPARE(received.count(), 1);
        QVERIFY(forwarded.get());
        QCOMPARE(received.first().first().toString(), QStringLiteral("mediasuite://download?url=https%3A%2F%2Fexample.com"));
        qunsetenv("MEDIA_SUITE_LINK_SERVER");
    }

    void downloadImportAndNavigation()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString settingsOrganization = QStringLiteral("MediaSuiteTests-") + QFileInfo(temp.path()).fileName();
        QSettings(QStringLiteral("MediaSuite"), QCoreApplication::applicationName()).setValue(QStringLiteral("updates/checkAtStartup"), false);
        qputenv("MEDIA_SUITE_SETTINGS_ORGANIZATION", settingsOrganization.toUtf8());
        const QString clip = temp.filePath(QStringLiteral("original.mp4"));
        QProcess ffmpeg;
        ffmpeg.start(QStringLiteral("ffmpeg"), {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("color=c=blue:s=160x90:r=25"), QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("sine=frequency=440"), QStringLiteral("-t"), QStringLiteral("0.5"),
            QStringLiteral("-c:a"), QStringLiteral("aac"), clip});
        QVERIFY(ffmpeg.waitForFinished(15000));
        QCOMPARE(ffmpeg.exitCode(), 0);
        QFile file(clip);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray video = file.readAll();
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, this, [&] {
            auto* socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [socket, video, &server] {
                const QByteArray request = socket->readAll();
                QByteArray content = video;
                QByteArray contentType("video/mp4");
                if (request.startsWith("GET /playlist.xspf")) {
                    content = QStringLiteral("<?xml version=\"1.0\"?><playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\"><title>Download playlist</title><trackList><track><location>http://127.0.0.1:%1/first.mp4</location><title>First</title></track><track><location>http://127.0.0.1:%1/second.mp4</location><title>Second</title></track></trackList></playlist>").arg(server.serverPort()).toUtf8();
                    contentType = "application/xspf+xml";
                }
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: " + contentType + "\r\nContent-Length: " + QByteArray::number(content.size()) + "\r\nConnection: close\r\n\r\n");
                if (!request.startsWith("HEAD")) socket->write(content);
                socket->disconnectFromHost();
            });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        });

        lf::MpvBackend::Options options;
        options.audio = false;
        options.video = false;
        auto backend = std::make_unique<lf::MpvBackend>(options);
        QVERIFY(backend->isValid());
        auto* engine = backend.get();
        lf::ApplicationController controller(temp.filePath(QStringLiteral("library")), std::move(backend));
        QString error;
        QVERIFY2(controller.initialize(&error), qPrintable(error));
        lf::ui::MainWindow window(controller, engine);
        window.show();
        auto* downloads = window.findChild<DownloadsView*>();
        auto* tools = window.findChild<magnify::ui::MainWindow*>();
        auto* downloadNav = window.findChild<QToolButton*>(QStringLiteral("nav_downloads"));
        auto* toolsNav = window.findChild<QToolButton*>(QStringLiteral("nav_tools"));
        QVERIFY(downloads && tools && downloadNav && toolsNav);
        downloadNav->click();
        QVERIFY(downloads->isVisible());
        QVERIFY(downloadNav->isChecked());
        auto* url = downloads->findChild<QLineEdit*>(QStringLiteral("downloadUrl"));
        url->setText(QStringLiteral("https://invalid.example/video"));
        QVERIFY(!downloads->findChild<QPushButton*>(QStringLiteral("startDownload"))->isEnabled());

        url->setText(QStringLiteral("http://127.0.0.1:%1/fixture.mp4").arg(server.serverPort()));
        downloads->findChild<QPushButton*>(QStringLiteral("searchDownload"))->click();
        auto* startDownload = downloads->findChild<QPushButton*>(QStringLiteral("startDownload"));
        QTRY_VERIFY_WITH_TIMEOUT(startDownload->isEnabled(), 45000);
        downloads->findChild<QLineEdit*>(QStringLiteral("downloadDirectory"))->setText(temp.filePath(QStringLiteral("downloads with spaces \u2603")));
        downloads->findChild<QCheckBox*>(QStringLiteral("autoImportDownload"))->setChecked(true);
        for (auto* combo : tools->findChildren<QComboBox*>()) {
            const int cpu = combo->findData(QStringLiteral("cpu"));
            if (cpu >= 0) combo->setCurrentIndex(cpu);
        }
        auto* output = downloads->findChild<QComboBox*>(QStringLiteral("downloadOutputFormat"));
        QVERIFY(output->findData(QStringLiteral("mp3")) >= 0);
        QVERIFY(output->findData(QStringLiteral("webm")) >= 0);
        QVERIFY(output->findData(QStringLiteral("png")) >= 0);
        QVERIFY(output->findData(QStringLiteral("pdf")) < 0);
        output->setCurrentIndex(output->findData(QStringLiteral("mkv")));
        const QDir downloadTemp(QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath(QStringLiteral("MediaSuite downloads")));
        const auto tempFolders = [&downloadTemp] { return downloadTemp.entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(); };
        const auto tempBefore = tempFolders();
        startDownload->click();
        auto* card = downloads->findChild<DownloadCard*>();
        QVERIFY(card);
        QSignalSpy imported(card, &DownloadCard::importRequested);
        QTRY_COMPARE_WITH_TIMEOUT(imported.count(), 1, 45000);
        QTRY_VERIFY_WITH_TIMEOUT(!card->active(), 10000);
        const QString downloaded = imported.first().first().toString();
        QVERIFY(downloaded.endsWith(QStringLiteral(".mkv")));
        QVERIFY(QFile::exists(downloaded));
        QVERIFY(downloads->isVisible());
        // Download and convert downloads to %TEMP%, saves only the converted file, and removes the temporary folder.
        QCOMPARE(QFileInfo(downloaded).absolutePath(), QFileInfo(temp.filePath(QStringLiteral("downloads with spaces \u2603"))).absoluteFilePath());
        QVERIFY(!QFile::exists(QFileInfo(downloaded).dir().filePath(QStringLiteral("fixture.mp4"))));
        QCOMPARE(tempFolders(), tempBefore);
        const QString original = downloaded;
        QTRY_COMPARE_WITH_TIMEOUT(controller.library().movies().size(), 1, 10000);
        auto* conversionFormat = card->findChild<QComboBox*>(QStringLiteral("conversionFormat"));
        auto* convert = card->findChild<QPushButton*>(QStringLiteral("convertDownload"));
        for (const auto& extension : {QStringLiteral("mp3"), QStringLiteral("png"), QStringLiteral("webm"), QStringLiteral("avi"), QStringLiteral("wmv"), QStringLiteral("flv")}) {
            conversionFormat->setCurrentIndex(conversionFormat->findData(extension));
            convert->click();
            QTRY_VERIFY_WITH_TIMEOUT(!card->active(), 30000);
            auto* job = tools->jobManager().jobs().last();
            QVERIFY2(job->status() == magnify::core::JobStatus::Completed, qPrintable(job->errorMessage()));
            QVERIFY(QFile::exists(job->outputPath()));
            QVERIFY(QFile::exists(original));
            QVERIFY(downloads->isVisible());
        }
        // Failure and retry reuse the downloaded source instead of downloading again.
        const QString backup = original + QStringLiteral(".backup");
        QVERIFY(QFile::rename(original, backup));
        conversionFormat->setCurrentIndex(conversionFormat->findData(QStringLiteral("mp3")));
        convert->click();
        QTRY_VERIFY_WITH_TIMEOUT(!card->active(), 10000);
        QCOMPARE(tools->jobManager().jobs().last()->status(), magnify::core::JobStatus::Failed);
        QVERIFY(QFile::rename(backup, original));
        card->findChild<QPushButton*>(QStringLiteral("retryDownload"))->click();
        QTRY_VERIFY_WITH_TIMEOUT(!card->active(), 10000);
        QCOMPARE(tools->jobManager().jobs().last()->status(), magnify::core::JobStatus::Completed);
        // Preserve an existing result when converting to that format again.
        QFile sentinel(QFileInfo(original).dir().filePath(QStringLiteral("fixture.mov")));
        QVERIFY(sentinel.open(QIODevice::WriteOnly));
        sentinel.write("keep this file");
        sentinel.close();
        conversionFormat->setCurrentIndex(conversionFormat->findData(QStringLiteral("mov")));
        convert->click();
        QTRY_VERIFY_WITH_TIMEOUT(!card->active(), 10000);
        QCOMPARE(tools->jobManager().jobs().last()->status(), magnify::core::JobStatus::Completed);
        QVERIFY(sentinel.open(QIODevice::ReadOnly));
        QCOMPARE(sentinel.readAll(), QByteArray("keep this file"));
        sentinel.close();
        // Converting again from the card keeps the source.
        QVERIFY(QFile::exists(original));
        conversionFormat->setCurrentIndex(conversionFormat->findData(QStringLiteral("webm")));
        convert->click();
        card->cancel();
        card->findChild<QPushButton*>(QStringLiteral("retryDownload"))->click();
        QTRY_VERIFY_WITH_TIMEOUT(!card->active(), 30000);
        QVERIFY2(tools->jobManager().jobs().last()->status() == magnify::core::JobStatus::Completed,
            qPrintable(tools->jobManager().jobs().last()->errorMessage()));
        toolsNav->click();
        QVERIFY(tools->isVisible());
        QVERIFY(toolsNav->isChecked());
        QVERIFY(tools->styleSheet().isEmpty());
        QVERIFY(window.width() <= 1400);
        for (auto* combo : tools->findChildren<QComboBox*>()) {
            const int cpu = combo->findData(QStringLiteral("cpu"));
            if (cpu >= 0) combo->setCurrentIndex(cpu);
        }
        tools->openExternalFiles({downloaded}, QStringLiteral("mkv"));
        auto* table = tools->findChild<QTableWidget*>();
        const int rows = table->rowCount();
        QTRY_VERIFY_WITH_TIMEOUT(table->rowCount() > rows, 10000);
        QTimer::singleShot(10000, &window, [] {
            if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                qWarning() << message->text();
                message->reject();
            }
        });
        for (auto* button : tools->findChildren<QPushButton*>())
            if (button->text() == QStringLiteral("Start queue")) button->click();
        QTRY_COMPARE_WITH_TIMEOUT(table->item(table->rowCount() - 1, 2)->text(), QStringLiteral("Completed"), 30000);
        const QString converted = tools->jobManager().jobs().last()->outputPath();
        QVERIFY(QFile::exists(converted));
        emit tools->importRequested(converted);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.importer().isBusy(), 10000);
        downloadNav->click();
        QVERIFY(downloads->isVisible());
        downloads->findChild<QCheckBox*>(QStringLiteral("autoImportDownload"))->setChecked(false);
        output->setCurrentIndex(output->findData(QStringLiteral("mp3")));
        url->setText(QStringLiteral("http://127.0.0.1:%1/playlist.xspf").arg(server.serverPort()));
        downloads->findChild<QPushButton*>(QStringLiteral("searchDownload"))->click();
        QTRY_VERIFY_WITH_TIMEOUT(startDownload->isEnabled(), 10000);
        const int beforeBatch = tools->jobManager().jobs().size();
        startDownload->click();
        DownloadCard* batch = nullptr;
        for (auto* item : downloads->findChildren<DownloadCard*>())
            if (item != card) batch = item;
        QVERIFY(batch);
        QTRY_VERIFY_WITH_TIMEOUT(!batch->active(), 30000);
        QCOMPARE(tools->jobManager().jobs().size(), beforeBatch + 2);
        for (int i = beforeBatch; i < tools->jobManager().jobs().size(); ++i) {
            auto* job = tools->jobManager().jobs()[i];
            QVERIFY2(job->status() == magnify::core::JobStatus::Completed, qPrintable(job->errorMessage()));
            QVERIFY(!QFile::exists(job->inputPath()));
            QVERIFY(QFile::exists(job->outputPath()));
            QVERIFY(job->outputPath().endsWith(QStringLiteral(".mp3")));
            QVERIFY(job->outputPath().startsWith(temp.path()));
        }
        // A link from the browser extension starts at once with the saved folder and the requested format.
        toolsNav->click();
        const int beforeBrowser = tools->jobManager().jobs().size();
        browserlink::open(window, QStringLiteral("mediasuite://download?url=%1&format=wav&title=From%20the%20browser")
            .arg(QString::fromUtf8(QUrl::toPercentEncoding(QStringLiteral("http://127.0.0.1:%1/browser.mp4").arg(server.serverPort())))));
        QVERIFY(downloads->isVisible());
        DownloadCard* fromBrowser = downloads->findChildren<DownloadCard*>().last();
        QVERIFY(fromBrowser != card && fromBrowser != batch);
        QTRY_VERIFY_WITH_TIMEOUT(!fromBrowser->active(), 30000);
        QCOMPARE(tools->jobManager().jobs().size(), beforeBrowser + 1);
        QVERIFY2(tools->jobManager().jobs().last()->status() == magnify::core::JobStatus::Completed, qPrintable(tools->jobManager().jobs().last()->errorMessage()));
        QVERIFY(QFile::exists(temp.filePath(QStringLiteral("downloads with spaces \u2603/browser.wav"))));
        window.close();
        QSettings(settingsOrganization, QStringLiteral("YTDownloader")).clear();
    }

    void compressPlans()
    {
        using namespace magnify::engines;
        MediaProbeResult source;
        source.valid = true;
        source.width = 1920;
        source.height = 1080;
        source.frameRate = 60;
        source.durationSeconds = 60;
        source.bitrateBps = 20'000'000;
        source.audioCodec = QStringLiteral("aac");
        source.audioChannels = 2;
        const auto plan = [&source](double megabytes, QVariantMap options = {}) {
            options.insert(QStringLiteral("targetSizeBytes"), qint64(megabytes * 1e6));
            return ffmpeg::planForSize(source, options);
        };
        const auto small = plan(8);
        QVERIFY2(small.error.isEmpty(), qPrintable(small.error));
        QVERIFY(small.resize && small.shortSide < 1080 && small.frameRate == 30);
        QVERIFY((small.videoKbps + small.audioKbps) * 1000.0 / 8 * 60 < 8e6);
        const auto large = plan(100);
        QVERIFY(!large.resize && large.shortSide == 1080 && large.frameRate == 0);
        QVERIFY(plan(8, {{QStringLiteral("removeAudio"), true}}).videoKbps > small.videoKbps);
        QCOMPARE(plan(8, {{QStringLiteral("trimStart"), 10.0}, {QStringLiteral("trimEnd"), 25.0}}).durationSeconds, 15.0);
        std::swap(source.width, source.height);  // a portrait video gets the same plan
        QCOMPARE(plan(8).shortSide, small.shortSide);
        source.durationSeconds = 3 * 3600;
        QVERIFY(plan(8).error.contains(QStringLiteral("Too long for 8 MB")));
        QCOMPARE(ffmpeg::sizeLabel(2'500'000), QStringLiteral("2.5 MB"));
        QCOMPARE(ffmpeg::sizeLabel(10'000'000'000), QStringLiteral("10000 MB"));
        source.durationSeconds = 0;
        QVERIFY(!plan(8).error.isEmpty());
    }

    // Drops real videos on the converter, picks a size in the dialog and measures the files.
    void compressToSize()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        // Noise compresses badly, so without a size target these results would be several times larger.
        const auto makeClip = [](const QString& path, const QString& size, int fps, bool audio, int noise) {
            QProcess ffmpeg;
            QStringList args{QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("testsrc2=s=%1:r=%2,noise=alls=%3:allf=t").arg(size).arg(fps).arg(noise)};
            if (audio) args << QStringLiteral("-f") << QStringLiteral("lavfi") << QStringLiteral("-i") << QStringLiteral("sine=frequency=440") << QStringLiteral("-c:a") << QStringLiteral("aac");
            args << QStringLiteral("-t") << QStringLiteral("6") << QStringLiteral("-c:v") << QStringLiteral("libx264") << QStringLiteral("-preset") << QStringLiteral("ultrafast") << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p") << path;
            ffmpeg.start(QStringLiteral("ffmpeg"), args);
            return ffmpeg.waitForFinished(30000) && ffmpeg.exitCode() == 0;
        };
        const QString wide = temp.filePath(QStringLiteral("wide.mkv"));  // H.264/AAC, which a plain conversion would only copy
        const QString tall = temp.filePath(QStringLiteral("p\u00e9 \u2603 100%.mp4"));
        QVERIFY(makeClip(wide, QStringLiteral("1280x720"), 30, true, 8));
        QVERIFY(makeClip(tall, QStringLiteral("406x720"), 60, false, 30));  // needs a smaller picture than planned
        QVERIFY(QFileInfo(wide).size() > 6'000'000);
        QVERIFY(QFileInfo(tall).size() > 6'000'000);

        magnify::ui::MainWindow tools;
        tools.show();
        // Answers the modal dialogs like a user would.
        bool compressed = false;
        QTimer user;
        connect(&user, &QTimer::timeout, this, [&] {
            auto* dialog = QApplication::activeModalWidget();
            if (!dialog) return;
            if (auto* box = qobject_cast<QMessageBox*>(dialog)) {
                if (box->buttons().size() == 1) return box->buttons().first()->click();  // "Conversion failed"
                for (auto* button : box->buttons())
                    if (box->buttonRole(button) == QMessageBox::RejectRole) return button->click();
            }
            if (auto* choose = dialog->findChild<QPushButton*>(QStringLiteral("compressToSize"))) return choose->click();
            if (auto* start = dialog->findChild<QPushButton*>(QStringLiteral("compressStart"))) {
                dialog->findChild<QDoubleSpinBox*>(QStringLiteral("compressSize"))->setValue(2);
                compressed = start->isEnabled();
                start->click();
            }
        });
        user.start(50);
        tools.openExternalFiles({wide, tall});
        QTRY_VERIFY_WITH_TIMEOUT(compressed, 10000);
        auto& manager = tools.jobManager();
        QTRY_COMPARE_WITH_TIMEOUT(manager.jobs().size(), 2, 5000);
        for (auto* job : manager.jobs()) {
            QTRY_VERIFY_WITH_TIMEOUT(job->status() == magnify::core::JobStatus::Completed || job->status() == magnify::core::JobStatus::Failed, 60000);
            QVERIFY2(job->status() == magnify::core::JobStatus::Completed, qPrintable(job->errorMessage()));
            const QFileInfo result(job->outputPath());
            QVERIFY(result.fileName().endsWith(QStringLiteral(" (2 MB).mp4")));
            QVERIFY2(result.size() <= 2'000'000 && result.size() > 1'200'000, qPrintable(QString::number(result.size())));
            const auto probe = magnify::engines::ffmpeg::FFprobe::probe(result.filePath());
            QCOMPARE(probe.videoCodec, QStringLiteral("h264"));
            QVERIFY(qAbs(probe.durationSeconds - 6) < 0.2);
            const bool isWide = job->inputPath() == wide;
            QCOMPARE(probe.width > probe.height, isWide);
            QCOMPARE(probe.audioCodec.isEmpty(), !isWide);
        }
        const auto passLogs = [] { return QDir(magnify::core::HostProcess::sharedTempDir()).entryList({QStringLiteral("compress-*")}).size(); };
        QCOMPARE(passLogs(), 0);

        // A plain conversion of a clip whose width is odd.
        const QString odd = temp.filePath(QStringLiteral("odd.mkv"));
        QCOMPARE(QProcess::execute(QStringLiteral("ffmpeg"), {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
            QStringLiteral("testsrc2=s=853x480:d=1"), QStringLiteral("-c:v"), QStringLiteral("ffv1"), odd}), 0);
        auto* even = tools.enqueueFile(odd, QStringLiteral("mp4"));
        QTRY_VERIFY_WITH_TIMEOUT(even->status() == magnify::core::JobStatus::Completed || even->status() == magnify::core::JobStatus::Failed, 60000);
        QVERIFY2(even->status() == magnify::core::JobStatus::Completed, qPrintable(even->errorMessage()));
        QCOMPARE(magnify::engines::ffmpeg::FFprobe::probe(even->outputPath()).width, 852);

        // A phone clip is stored sideways with a rotation tag. Cut to 3 seconds, without sound.
        const QString phone = temp.filePath(QStringLiteral("phone.mp4"));
        QCOMPARE(QProcess::execute(QStringLiteral("ffmpeg"), {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-display_rotation"), QStringLiteral("90"),
            QStringLiteral("-i"), wide, QStringLiteral("-c"), QStringLiteral("copy"), phone}), 0);
        auto* cut = tools.enqueueFile(phone, QStringLiteral("mp4"), {{QStringLiteral("targetSizeBytes"), 200'000},
            {QStringLiteral("trimStart"), 1.0}, {QStringLiteral("trimEnd"), 4.0}, {QStringLiteral("removeAudio"), true}});
        QTRY_VERIFY_WITH_TIMEOUT(cut->status() == magnify::core::JobStatus::Completed || cut->status() == magnify::core::JobStatus::Failed, 60000);
        QVERIFY2(cut->status() == magnify::core::JobStatus::Completed, qPrintable(cut->errorMessage()));
        QVERIFY(QFileInfo(cut->outputPath()).size() <= 200'000);
        const auto cutProbe = magnify::engines::ffmpeg::FFprobe::probe(cut->outputPath());
        QVERIFY2(qAbs(cutProbe.durationSeconds - 3) < 0.2, qPrintable(QString::number(cutProbe.durationSeconds)));
        QVERIFY(cutProbe.audioCodec.isEmpty());
        QVERIFY2(cutProbe.width == 540 && cutProbe.height == 960, qPrintable(QStringLiteral("%1x%2").arg(cutProbe.width).arg(cutProbe.height)));

        // The video editor joins clips of any size, with or without sound; the first one, here an upright phone clip, sets the picture.
        const QString small = temp.filePath(QStringLiteral("small.mkv"));
        QVERIFY(makeClip(small, QStringLiteral("321x181"), 25, false, 0));
        const auto edit = [&](const QStringList& clips, const QString& name) {
            auto job = std::make_unique<magnify::core::ConversionJob>(clips.first(), temp.filePath(name));
            job->setExtraInputPaths(clips.mid(1));
            job->setSourceFormat(QFileInfo(clips.first()).suffix());
            job->setTargetFormat(QStringLiteral("mp4"));
            job->setEngineName(QStringLiteral("FFmpeg"));
            job->setParameters({{QStringLiteral("operation"), QStringLiteral("videoEdit")}});
            auto* queued = manager.addJob(std::move(job));
            manager.startQueue();
            return queued;
        };
        auto* joined = edit({phone, small}, QStringLiteral("joined.mp4"));
        auto* silent = edit({small}, QStringLiteral("silent.mp4"));
        for (auto* job : {joined, silent}) {
            QTRY_VERIFY_WITH_TIMEOUT(job->status() == magnify::core::JobStatus::Completed || job->status() == magnify::core::JobStatus::Failed, 60000);
            QVERIFY2(job->status() == magnify::core::JobStatus::Completed, qPrintable(job->errorMessage()));
        }
        const auto joinedProbe = magnify::engines::ffmpeg::FFprobe::probe(joined->outputPath());
        QVERIFY2(joinedProbe.width == 720 && joinedProbe.height == 1280 && !joinedProbe.audioCodec.isEmpty(), qPrintable(QStringLiteral("%1x%2").arg(joinedProbe.width).arg(joinedProbe.height)));
        QVERIFY2(qAbs(joinedProbe.durationSeconds - 12) < 0.3, qPrintable(QString::number(joinedProbe.durationSeconds)));
        const auto silentProbe = magnify::engines::ffmpeg::FFprobe::probe(silent->outputPath());
        QVERIFY2(silentProbe.width == 320 && silentProbe.height == 180 && qAbs(silentProbe.durationSeconds - 6) < 0.3, qPrintable(QString::number(silentProbe.durationSeconds)));

        // Cancelling or removing a job in the second pass leaves nothing behind.
        for (const bool remove : {false, true}) {
            auto* job = tools.enqueueFile(wide, QStringLiteral("mp4"), {{QStringLiteral("targetSizeBytes"), 1'000'000}});
            const QString output = job->outputPath();
            manager.startQueue();
            QTRY_VERIFY_WITH_TIMEOUT(job->progressPercent() >= 50 && QFile::exists(output), 60000);
            QCOMPARE(job->status(), magnify::core::JobStatus::Running);
            remove ? manager.removeJob(job->id()) : manager.cancelJob(job->id());
            QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(output) && passLogs() == 0, 5000);
        }
        tools.close();
        QSettings(QStringLiteral("MediaSuite"), QCoreApplication::applicationName()).remove(QStringLiteral("compress"));
    }

    // Document conversion next to files that have the name LibreOffice gives its result, and a failure in between.
    void watchedFolderConvertsEachFileOnce()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) QSKIP("FFmpeg was not found.");
        QTemporaryDir temp;
        const QString folder = temp.filePath(QStringLiteral("watched"));
        QVERIFY(QDir().mkpath(folder));
        const QString sound = temp.filePath(QStringLiteral("sound.wav"));
        QCOMPARE(QProcess::execute(QStringLiteral("ffmpeg"), {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("sine=duration=2"), sound}), 0);
        QFile source(sound);
        QVERIFY(source.open(QIODevice::ReadOnly));
        const QByteArray data = source.readAll();

        QSettings settings(QStringLiteral("MediaSuite"), QCoreApplication::applicationName());
        settings.beginWriteArray(QStringLiteral("watchFolders/rules"));
        settings.setArrayIndex(0);
        settings.setValue(QStringLiteral("folderPath"), folder);
        settings.setValue(QStringLiteral("targetExt"), QStringLiteral("mp3"));
        settings.endArray();
        const auto forget = qScopeGuard([] { QSettings(QStringLiteral("MediaSuite"), QCoreApplication::applicationName()).remove(QStringLiteral("watchFolders")); });
        magnify::ui::MainWindow tools;

        // A copy that takes longer than the pause before a new file is used.
        QFile copy(folder + QStringLiteral("/sound.wav"));
        QVERIFY(copy.open(QIODevice::WriteOnly));
        for (int part = 0; part < 6; ++part) {
            copy.write(data.mid(part * (data.size() / 6 + 1), data.size() / 6 + 1));
            copy.flush();
            QTest::qWait(500);
            QVERIFY(tools.jobManager().jobs().isEmpty());
        }
        copy.close();
        QTRY_COMPARE_WITH_TIMEOUT(tools.jobManager().jobs().size(), 1, 8000);
        auto* job = tools.jobManager().jobs().first();
        QTRY_COMPARE_WITH_TIMEOUT(job->status(), magnify::core::JobStatus::Completed, 20000);
        QVERIFY(qAbs(magnify::engines::ffmpeg::FFprobe::probe(job->outputPath()).durationSeconds - 2) < 0.2);
        QTest::qWait(5000);
        QCOMPARE(tools.jobManager().jobs().size(), 1);
    }

    void pdfEditorOpensBeforeItsThumbnails()
    {
        QTemporaryDir temp;
        QPixmap picture(20, 30);
        picture.fill(Qt::red);
        QVERIFY(picture.save(temp.filePath(QStringLiteral("picture.png"))));
        // Copies of this program stand in for the tools; see main().
        for (const QString& tool : {QStringLiteral("qpdf.exe"), QStringLiteral("pdftoppm.exe")})
            QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), temp.filePath(tool)));
        const QByteArray path = qgetenv("PATH");
        const auto restore = qScopeGuard([&path] { qputenv("PATH", path); });
        qputenv("PATH", QDir::toNativeSeparators(temp.path()).toLocal8Bit() + ';' + path);

        magnify::core::JobManager manager;
        {
            magnify::ui::DocumentEditorDialog editor(temp.filePath(QStringLiteral("book.pdf")), &manager);
            auto* pages = editor.findChild<QListWidget*>();
            QCOMPARE(pages->count(), 3);
            const auto drawn = [pages](int row) { return pages->item(row)->icon().pixmap(120, 160).toImage().pixelColor(60, 60).alpha() == 255; };
            QVERIFY(!drawn(2));
            // Changes made before the pictures arrive are kept.
            pages->item(1)->setSelected(true);
            for (auto* button : editor.findChildren<QPushButton*>())
                if (button->text() == QStringLiteral("Rotate Right")) button->click();
            delete pages->takeItem(0);
            QTRY_VERIFY_WITH_TIMEOUT(drawn(0) && drawn(1), 10000);
            const QSize turned = pages->item(0)->icon().availableSizes().first();
            const QSize upright = pages->item(1)->icon().availableSizes().first();
            QVERIFY(turned.width() > turned.height() && upright.height() > upright.width());
        }
        // Closing the editor while it is still drawing is fine and leaves nothing behind.
        { magnify::ui::DocumentEditorDialog closed(temp.filePath(QStringLiteral("book.pdf")), &manager); }
        QCOMPARE(QDir(magnify::core::HostProcess::sharedTempDir()).entryList({QStringLiteral("magnify_docthumb_*")}).size(), 0);
    }

    void documentConversionKeepsOtherFiles()
    {
        QTemporaryDir temp;
        // Stands in for LibreOffice, with the arguments DocumentEngine passes. cmd splits -env:X=Y in two.
        QFile program(temp.filePath(QStringLiteral("soffice.bat")));
        QVERIFY(program.open(QIODevice::WriteOnly));
        program.write("@echo off\r\nif \"%~n9\"==\"bad\" exit 1\r\necho converted>\"%~8\\%~n9.%~6\"\r\n");
        program.close();
        const auto write = [&temp](const QString& name, const QByteArray& text) {
            QFile file(temp.filePath(name));
            if (file.open(QIODevice::WriteOnly)) file.write(text);
            return file.fileName();
        };
        const auto read = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll().trimmed() : QByteArray("missing");
        };
        const QString source = write(QStringLiteral("report.docx"), "original");
        const QString other = write(QStringLiteral("report.odt"), "another document");
        const QString broken = write(QStringLiteral("bad.docx"), "broken");
        const QByteArray path = qgetenv("PATH");
        const auto restore = qScopeGuard([&path] { qputenv("PATH", path); });
        qputenv("PATH", QDir::toNativeSeparators(temp.path()).toLocal8Bit() + ';' + path);

        magnify::ui::MainWindow tools;
        QCOMPARE(tools.enqueueFile(write(QStringLiteral("cube.obj"), "v 0 0 0"), QStringLiteral("stl"))->engineName(), QStringLiteral("3D Model Tools"));
        tools.jobManager().removeJob(tools.jobManager().jobs().first()->id());
        tools.jobManager().setMaxConcurrentJobs(1);
        auto* failed = tools.enqueueFile(broken, QStringLiteral("odt"));
        auto* same = tools.enqueueFile(source, QStringLiteral("docx"));
        auto* taken = tools.enqueueFile(source, QStringLiteral("odt"));
        tools.jobManager().startQueue();
        // The message about the failed one stays open and does not hold the others.
        QTRY_COMPARE_WITH_TIMEOUT(taken->status(), magnify::core::JobStatus::Completed, 20000);
        QCOMPARE(failed->status(), magnify::core::JobStatus::Failed);
        QCOMPARE(tools.findChildren<QMessageBox*>().size(), 1);
        QCOMPARE(same->status(), magnify::core::JobStatus::Completed);
        QCOMPARE(read(source), QByteArray("original"));
        QCOMPARE(read(other), QByteArray("another document"));
        QCOMPARE(read(same->outputPath()), QByteArray("converted"));
        QCOMPARE(read(taken->outputPath()), QByteArray("converted"));
        QVERIFY(same->outputPath() != source && taken->outputPath() != other);
        QCOMPARE(QDir(magnify::core::HostProcess::sharedTempDir()).entryList({QStringLiteral("magnify_soffice_*")}).size(), 0);
    }

    // Claude's connector end to end: MediaSuiteMcp.exe over stdio, the control socket and the real window.
    void backgroundOptions()
    {
        const QString root = QStringLiteral("HKEY_CURRENT_USER\\Software\\MediaSuiteTests-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QSettings(QStringLiteral("MediaSuite"), QCoreApplication::applicationName()).remove(QStringLiteral("background"));
        const auto cleanup = qScopeGuard([&] {
            QSettings(root, QSettings::NativeFormat).clear();
            QSettings(QStringLiteral("MediaSuite"), QCoreApplication::applicationName()).remove(QStringLiteral("background"));
        });
        const auto runValue = [&] { return QSettings(root + QStringLiteral("\\Run"), QSettings::NativeFormat).value(QStringLiteral("Media Suite")).toString(); };
        QWidget window;
        {
            BackgroundMode mode(window, nullptr, root);
            auto* autostart = mode.findChild<QCheckBox*>(QStringLiteral("StartWithWindows"));
            auto* tray = mode.findChild<QCheckBox*>(QStringLiteral("CloseToTray"));
            QVERIFY(!autostart->isChecked() && !tray->isChecked());
            QVERIFY(runValue().isEmpty());
            autostart->setChecked(true);
            QVERIFY(tray->isChecked());
            QVERIFY(runValue().startsWith(QLatin1Char('"')) && runValue().endsWith(QStringLiteral("\" --background")));
        }
        BackgroundMode mode(window, nullptr, root);
        auto* autostart = mode.findChild<QCheckBox*>(QStringLiteral("StartWithWindows"));
        QVERIFY(autostart->isChecked() && mode.findChild<QCheckBox*>(QStringLiteral("CloseToTray"))->isChecked());
        autostart->setChecked(false);
        QVERIFY(runValue().isEmpty());
    }

    void claudeConnector()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString settingsOrganization = QStringLiteral("MediaSuiteTests-") + QFileInfo(temp.path()).fileName();
        qputenv("MEDIA_SUITE_SETTINGS_ORGANIZATION", settingsOrganization.toUtf8());
        const QByteArray serverName = "MediaSuiteTests-" + QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
        qputenv("MEDIA_SUITE_CONTROL_SERVER", serverName);
        const QString clip = temp.filePath(QStringLiteral("clip.mp4"));
        QProcess ffmpeg;
        ffmpeg.start(QStringLiteral("ffmpeg"), {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("color=c=red:s=160x90:r=25"), QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("sine=frequency=330"), QStringLiteral("-t"), QStringLiteral("0.5"),
            QStringLiteral("-c:a"), QStringLiteral("aac"), clip});
        QVERIFY(ffmpeg.waitForFinished(15000));
        QCOMPARE(ffmpeg.exitCode(), 0);
        QFile file(clip);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray video = file.readAll();
        QTcpServer http;
        QVERIFY(http.listen(QHostAddress::LocalHost));
        connect(&http, &QTcpServer::newConnection, this, [&] {
            auto* socket = http.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [socket, video] {
                const QByteArray request = socket->readAll();
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\nContent-Length: " + QByteArray::number(video.size()) + "\r\nConnection: close\r\n\r\n");
                if (!request.startsWith("HEAD")) socket->write(video);
                socket->disconnectFromHost();
            });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        });

        lf::MpvBackend::Options options;
        options.audio = false;
        options.video = false;
        auto backend = std::make_unique<lf::MpvBackend>(options);
        QVERIFY(backend->isValid());
        auto* engine = backend.get();
        lf::ApplicationController controller(temp.filePath(QStringLiteral("library")), std::move(backend));
        QString error;
        QVERIFY2(controller.initialize(&error), qPrintable(error));
        lf::ui::MainWindow window(controller, engine);
        window.show();
        auto* downloads = window.findChild<DownloadsView*>();
        auto* tools = window.findChild<magnify::ui::MainWindow*>();
        QVERIFY(downloads && tools);
        downloads->findChild<QLineEdit*>(QStringLiteral("downloadDirectory"))->setText(temp.filePath(QStringLiteral("downloads")));
        downloads->findChild<QCheckBox*>(QStringLiteral("autoImportDownload"))->setChecked(true);
        for (auto* combo : tools->findChildren<QComboBox*>()) {
            const int cpu = combo->findData(QStringLiteral("cpu"));
            if (cpu >= 0) combo->setCurrentIndex(cpu);
        }
        control::Server server(window, controller);
        QVERIFY(server.listen());

        QProcess bridge;
        bridge.setProgram(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("MediaSuiteMcp.exe")));
        bridge.start();
        QVERIFY2(bridge.waitForStarted(5000), qPrintable(bridge.errorString()));
        int nextId = 0;
        // Sends one JSON-RPC request and waits for its reply while this event loop keeps the window running.
        const auto rpc = [&](const QString& method, const QJsonObject& params) {
            const int id = ++nextId;
            bridge.write(QJsonDocument(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id},
                                                   {QStringLiteral("method"), method}, {QStringLiteral("params"), params}}).toJson(QJsonDocument::Compact) + '\n');
            QElapsedTimer timer;
            timer.start();
            while (!bridge.canReadLine() && timer.elapsed() < 40000) QTest::qWait(20);
            const QJsonObject reply = QJsonDocument::fromJson(bridge.readLine()).object();
            if (reply.value(QStringLiteral("id")).toInt() != id) qWarning() << "No reply to" << method << bridge.readAllStandardError();
            return reply;
        };
        const auto callTool = [&](const QString& name, const QJsonObject& arguments) {
            return rpc(QStringLiteral("tools/call"), {{QStringLiteral("name"), name}, {QStringLiteral("arguments"), arguments}}).value(QStringLiteral("result")).toObject();
        };
        const auto content = [](const QJsonObject& result) { return result.value(QStringLiteral("structuredContent")).toObject(); };
        const auto failed = [](const QJsonObject& result) { return result.value(QStringLiteral("isError")).toBool(); };

        const QJsonObject initialized = rpc(QStringLiteral("initialize"), {{QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18")},
            {QStringLiteral("capabilities"), QJsonObject{}}, {QStringLiteral("clientInfo"), QJsonObject{{QStringLiteral("name"), QStringLiteral("tst_suite")}, {QStringLiteral("version"), QStringLiteral("1")}}}});
        QCOMPARE(initialized.value(QStringLiteral("result")).toObject().value(QStringLiteral("protocolVersion")).toString(), QStringLiteral("2025-06-18"));
        bridge.write(R"({"jsonrpc":"2.0","method":"notifications/initialized"})" "\n");
        QCOMPARE(rpc(QStringLiteral("tools/list"), {}).value(QStringLiteral("result")).toObject().value(QStringLiteral("tools")).toArray().size(), 7);

        // Download with conversion, as Claude would ask for it; the bridge returns at once.
        QVERIFY(failed(callTool(QStringLiteral("download_media"), {{QStringLiteral("url"), QStringLiteral("file:///C:/Windows/win.ini")}})));
        QVERIFY(failed(callTool(QStringLiteral("download_media"), {{QStringLiteral("url"), QStringLiteral("https://example.com/v")}, {QStringLiteral("format"), QStringLiteral("exe")}})));
        const QJsonObject started = callTool(QStringLiteral("download_media"),
            {{QStringLiteral("url"), QStringLiteral("http://127.0.0.1:%1/claude.mp4").arg(http.serverPort())}, {QStringLiteral("format"), QStringLiteral("mkv")}});
        QVERIFY2(!failed(started), qPrintable(QJsonDocument(started).toJson()));
        const QString downloadId = content(started).value(QStringLiteral("id")).toString();
        QVERIFY(!downloadId.isEmpty());
        QJsonObject download;
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 45000) {
            for (const auto& value : content(callTool(QStringLiteral("list_downloads"), {})).value(QStringLiteral("downloads")).toArray())
                if (value.toObject().value(QStringLiteral("id")).toString() == downloadId) download = value.toObject();
            const QString state = download.value(QStringLiteral("state")).toString();
            if (state == QStringLiteral("done") || state == QStringLiteral("error") || state == QStringLiteral("cancelled")) break;
            QTest::qWait(300);
        }
        QCOMPARE(download.value(QStringLiteral("state")).toString(), QStringLiteral("done"));
        const QString downloaded = download.value(QStringLiteral("files")).toArray().first().toString();
        QVERIFY2(downloaded.endsWith(QStringLiteral(".mkv")) && QFile::exists(downloaded), qPrintable(downloaded));

        // Conversion of a local file, with the same checks as the Convert dialog.
        QVERIFY(failed(callTool(QStringLiteral("convert_file"), {{QStringLiteral("path"), QStringLiteral("clip.mp4")}, {QStringLiteral("format"), QStringLiteral("mp3")}})));
        QVERIFY(failed(callTool(QStringLiteral("convert_file"), {{QStringLiteral("path"), clip}, {QStringLiteral("format"), QStringLiteral("docx")}})));
        QVERIFY(failed(callTool(QStringLiteral("convert_file"), {{QStringLiteral("path"), temp.filePath(QStringLiteral("none.mp4"))}, {QStringLiteral("format"), QStringLiteral("mp3")}})));
        window.findChild<magnify::ui::MainWindow*>()->jobManager().pauseQueue();  // as after starting Media Suite
        const QJsonObject queued = callTool(QStringLiteral("convert_file"),
            {{QStringLiteral("path"), QDir::toNativeSeparators(clip)}, {QStringLiteral("format"), QStringLiteral("wav")}, {QStringLiteral("output_directory"), temp.filePath(QStringLiteral("converted"))}});
        QVERIFY2(!failed(queued), qPrintable(QJsonDocument(queued).toJson()));
        const QString jobId = content(queued).value(QStringLiteral("id")).toString();
        QJsonObject job;
        timer.restart();
        while (timer.elapsed() < 30000) {
            for (const auto& value : content(callTool(QStringLiteral("list_conversions"), {})).value(QStringLiteral("conversions")).toArray())
                if (value.toObject().value(QStringLiteral("id")).toString() == jobId) job = value.toObject();
            if (job.value(QStringLiteral("status")).toString() == QStringLiteral("completed") || job.value(QStringLiteral("status")).toString() == QStringLiteral("failed")) break;
            QTest::qWait(300);
        }
        QVERIFY2(job.value(QStringLiteral("status")).toString() == QStringLiteral("completed"), qPrintable(job.value(QStringLiteral("error")).toString()));
        QVERIFY(QFile::exists(temp.filePath(QStringLiteral("converted/clip.wav"))));
        QVERIFY(QFile::exists(clip));
        const QJsonObject formats = content(callTool(QStringLiteral("list_formats"), {}));
        QVERIFY(formats.value(QStringLiteral("download")).toArray().contains(QStringLiteral("mp3")));
        QVERIFY(formats.value(QStringLiteral("conversion")).toObject().value(QStringLiteral("video")).toObject().value(QStringLiteral("targets")).toArray().contains(QStringLiteral("mp3")));

        // The download was added to the library; find it and play it.
        QTRY_COMPARE_WITH_TIMEOUT(controller.library().movies().size(), 1, 10000);
        QVERIFY(content(callTool(QStringLiteral("search_library"), {{QStringLiteral("query"), QStringLiteral("no such title")}})).value(QStringLiteral("items")).toArray().isEmpty());
        const QJsonArray movies = content(callTool(QStringLiteral("search_library"), {{QStringLiteral("kind"), QStringLiteral("movie")}})).value(QStringLiteral("items")).toArray();
        QCOMPARE(movies.size(), 1);
        const qint64 movieId = movies.first().toObject().value(QStringLiteral("id")).toInteger();
        QVERIFY(failed(callTool(QStringLiteral("play_media"), {{QStringLiteral("kind"), QStringLiteral("show")}, {QStringLiteral("id"), movieId + 1000}})));
        QVERIFY(!failed(callTool(QStringLiteral("play_media"), {{QStringLiteral("kind"), QStringLiteral("movie")}, {QStringLiteral("id"), movieId}})));
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<lf::ui::PlayerView*>()->isVisible(), 10000);

        // Requests the bridge never sends are refused too.
        QCOMPARE(server.handle({{QStringLiteral("tool"), QStringLiteral("delete_everything")}}).value(QStringLiteral("ok")).toBool(), false);
        QCOMPARE(server.handle({{QStringLiteral("tool"), QStringLiteral("hello")}}).value(QStringLiteral("result")).toObject().value(QStringLiteral("protocol")).toInt(), control::kProtocolVersion);

        bridge.closeWriteChannel();
        QVERIFY(bridge.waitForFinished(5000));
        QCOMPARE(bridge.exitCode(), 0);
        window.close();
        qunsetenv("MEDIA_SUITE_CONTROL_SERVER");
        QSettings(settingsOrganization, QStringLiteral("YTDownloader")).clear();
    }
};

int main(int argc, char** argv)
{
    const QString program = QFileInfo(QString::fromLocal8Bit(argv[0])).completeBaseName();
    if (program == QStringLiteral("qpdf")) {  // --show-npages <pdf>, with warnings about the file
        std::puts("3");
        return 3;
    }
    if (program == QStringLiteral("pdftoppm")) {  // -png -r 50 <pdf> <prefix>
        QThread::msleep(500);
        const QString prefix = QString::fromLocal8Bit(argv[5]);
        for (int page = 1; page <= 3; ++page)
            if (!QFile::copy(QFileInfo(QString::fromLocal8Bit(argv[4])).dir().filePath(QStringLiteral("picture.png")), QStringLiteral("%1-%2.png").arg(prefix).arg(page))) return 1;
        return 0;
    }
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("MediaSuiteTests"));
    lf::ui::Theme::apply(app);
    SuiteTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_suite.moc"
