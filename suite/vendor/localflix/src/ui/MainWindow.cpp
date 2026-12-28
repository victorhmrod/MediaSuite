#include "MainWindow.h"

#ifdef Q_OS_ANDROID
#include "AndroidSupport.h"
#endif
#include "DownloadsView.h"
#include "ui/MainWindow.h"
#include "core/JobManager.h"

#include "CollectionsView.h"
#include "Dialogs.h"
#include "HomeView.h"
#include "LibraryActions.h"
#include "LibraryView.h"
#include "MpvBackend.h"
#include "PlayerView.h"
#include "SettingsView.h"
#include "ShowDetailsView.h"
#include "Theme.h"
#include "Toast.h"

#include <QButtonGroup>
#include <QCloseEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QDir>
#include <QSettings>
#include <QScreen>
#include <QShortcut>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <cmath>

namespace lf::ui {

namespace {
struct NavEntry {
    Page page;
    Icon icon;
    const char* label;
};
constexpr NavEntry kNav[] = {
    {Page::Home, Icon::Home, "Home"},
    {Page::Continue, Icon::Continue, "Continue watching"},
    {Page::Shows, Icon::Tv, "TV shows"},
    {Page::Movies, Icon::Movie, "Movies and videos"},
    {Page::Collections, Icon::Collections, "Collections"},
    {Page::Settings, Icon::Settings, "Settings"},
};
}  // namespace

MainWindow::MainWindow(ApplicationController& app, MpvBackend* backend, QWidget* parent)
    : QMainWindow(parent), m_app(app), m_backend(backend)
{
    setWindowTitle(QStringLiteral("Media Suite"));
#ifndef Q_OS_ANDROID
    setMinimumSize(980, 640);
#endif
    buildUi();

#ifndef Q_OS_ANDROID
    const QByteArray geometry = m_app.settings().windowGeometry();
    if (geometry.isEmpty() || !restoreGeometry(geometry)) resize(1360, 840);
#endif

    connect(&m_app.library(), &LibraryManager::errorOccurred, this, [this](const QString& message) { m_toast->showMessage(message, Toast::Kind::Error, 7000); });
    connect(&m_app.playback(), &PlaybackController::resumeDecisionNeeded, this, &MainWindow::onResumeDecisionNeeded);
    navigateTo(Page::Home);
}

MainWindow::~MainWindow()
{
    // Download cards observe conversion jobs owned by m_tools.
    delete m_downloads;
}

void MainWindow::buildUi()
{
    auto* central = new QWidget(this);
    auto* root = new QHBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ---- sidebar
    m_sidebar = new QFrame(central);
    m_sidebar->setObjectName(QStringLiteral("Sidebar"));
    m_sidebar->setFixedWidth(252);
    auto* sl = new QVBoxLayout(m_sidebar);
    sl->setContentsMargins(16, 28, 16, 20);
    sl->setSpacing(6);
    auto* brandRow = new QHBoxLayout;
    brandRow->setSpacing(12);
    auto* mark = new QLabel(m_sidebar);
    mark->setPixmap(Theme::iconPixmap(Icon::Movie, QColor(11, 21, 32), 26));
    mark->setObjectName(QStringLiteral("BrandMark"));
    mark->setAlignment(Qt::AlignCenter);
    mark->setFixedSize(42, 42);
    brandRow->addWidget(mark);
    auto* brand = new QLabel(QStringLiteral("Media Suite"), m_sidebar);
    brand->setObjectName(QStringLiteral("Brand"));
    auto* tag = new QLabel(QStringLiteral("Download. Transform. Watch."), m_sidebar);
    tag->setObjectName(QStringLiteral("BrandTag"));
    auto* brandText = new QVBoxLayout;
    brandText->setSpacing(0);
    brandText->addWidget(brand);
    brandText->addWidget(tag);
    brandRow->addLayout(brandText);
    sl->addLayout(brandRow);
    sl->addSpacing(24);
    auto* libraryLabel = new QLabel(QStringLiteral("LIBRARY"), m_sidebar);
    libraryLabel->setObjectName(QStringLiteral("NavSection"));
    sl->addWidget(libraryLabel);

    m_navGroup = new QButtonGroup(this);
    m_navGroup->setExclusive(true);
    for (int i = 0; i < 6; ++i) {
        auto* b = new QToolButton(m_sidebar);
        b->setText(QStringLiteral("  ") + QString::fromUtf8(kNav[i].label));
        b->setIcon(Theme::icon(kNav[i].icon, Colors::text, 22));
        b->setIconSize(QSize(22, 22));
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setCheckable(true);
        b->setProperty("nav", true);
        b->setObjectName(QStringLiteral("nav_%1").arg(QString::fromUtf8(kNav[i].label).toLower().remove(QLatin1Char(' '))));
        b->setCursor(Qt::PointingHandCursor);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->setToolTip(QStringLiteral("%1 (Ctrl+%2)").arg(QString::fromUtf8(kNav[i].label)).arg(i + 1));
        m_navGroup->addButton(b, i);
        m_navButtons[i] = b;
        sl->addWidget(b);
        connect(b, &QToolButton::clicked, this, [this, i] { navigateTo(kNav[i].page); });
        auto* sc = new QShortcut(QKeySequence(QStringLiteral("Ctrl+%1").arg(i + 1)), this);
        connect(sc, &QShortcut::activated, this, [this, i] {
            if (!m_player->isVisible()) navigateTo(kNav[i].page);
        });
    }
    sl->addSpacing(14);
    auto* toolsLabel = new QLabel(QStringLiteral("TOOLS"), m_sidebar);
    toolsLabel->setObjectName(QStringLiteral("NavSection"));
    sl->addWidget(toolsLabel);
    m_downloadNav = new QToolButton(m_sidebar);
    m_toolsNav = new QToolButton(m_sidebar);
    for (auto* button : {m_downloadNav, m_toolsNav}) {
        button->setCheckable(true);
        button->setProperty("nav", true);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setCursor(Qt::PointingHandCursor);
        m_navGroup->addButton(button);
        sl->addWidget(button);
    }
    m_downloadNav->setText(QStringLiteral("  Download videos"));
    m_downloadNav->setObjectName(QStringLiteral("nav_downloads"));
    m_downloadNav->setIcon(Theme::icon(Icon::Folder));
    m_toolsNav->setText(QStringLiteral("  Convert and edit"));
    m_toolsNav->setObjectName(QStringLiteral("nav_tools"));
    m_toolsNav->setIcon(Theme::icon(Icon::Edit));
    sl->addStretch();
    auto* version = new QLabel(QStringLiteral("v%1 · Media Suite").arg(QCoreApplication::applicationVersion()), m_sidebar);
    version->setObjectName(QStringLiteral("Version"));
    sl->addWidget(version);

    // ---- pages
    m_stack = new QStackedWidget(central);
    m_toast = new Toast(central);
    m_actions = new LibraryActions(m_app, this, m_toast);

    m_home = new HomeView(m_app, m_actions, m_stack);
    m_continue = new LibraryView(m_app, m_actions, LibraryView::Mode::Continue, m_stack);
    m_shows = new LibraryView(m_app, m_actions, LibraryView::Mode::Shows, m_stack);
    m_movies = new LibraryView(m_app, m_actions, LibraryView::Mode::Movies, m_stack);
    m_collections = new CollectionsView(m_app, m_actions, m_stack);
    const QString engine = m_backend ? m_backend->mpvVersion() : QStringLiteral("none");
    m_settings = new SettingsView(m_app, QStringLiteral("libmpv (%1)").arg(engine), m_toast, m_stack);
    m_details = new ShowDetailsView(m_app, m_actions, m_stack);
    m_player = new PlayerView(m_app, m_backend, m_stack);

    for (QWidget* w : std::initializer_list<QWidget*>{m_home, m_continue, m_shows, m_movies, m_collections, m_settings, m_details, m_player})
        m_stack->addWidget(w);

    m_tools = new magnify::ui::MainWindow(m_stack);
    m_downloads = new DownloadsView(*m_tools, m_stack);
    connect(m_settings, &SettingsView::updateAvailable, this, [this](const QString& version) {
        m_toast->showMessage(QStringLiteral("Media Suite %1 is available. Open Settings to download the update.").arg(version), Toast::Kind::Info, 10000);
    });
    connect(m_settings, &SettingsView::installUpdateRequested, this, [this](const QString& installer) {
        if (hasActiveJobs()) {
            QMessageBox::information(this, QStringLiteral("Application update"), QStringLiteral("Finish or cancel active download and conversion jobs before installing the update."));
            return;
        }
#ifdef Q_OS_ANDROID
        if (!androidsupport::installPackage(installer))
            QMessageBox::critical(this, QStringLiteral("Application update"), QStringLiteral("Android's installer could not be opened."));
#else
        if (QMessageBox::question(this, QStringLiteral("Application update"), QStringLiteral("Close Media Suite and launch the verified update installer?")) != QMessageBox::Yes) return;
        const QString directory = QCoreApplication::applicationDirPath();
        const QString key = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{BF48B7AD-D1F1-45ED-AB6A-8DF807F66CAB}_is1");
        QSettings machine(QStringLiteral("HKEY_LOCAL_MACHINE\\") + key, QSettings::NativeFormat);
        QSettings user(QStringLiteral("HKEY_CURRENT_USER\\") + key, QSettings::NativeFormat);
        QStringList arguments{QStringLiteral("/NORESTART")};
        const QString machineLocation = machine.value(QStringLiteral("InstallLocation")).toString();
        const QString userLocation = user.value(QStringLiteral("InstallLocation")).toString();
        const bool machineInstall = !machineLocation.isEmpty() && QDir(machineLocation) == QDir(directory);
        if (machineInstall)
            arguments << QStringLiteral("/ALLUSERS") << QStringLiteral("/DIR=") + QDir::toNativeSeparators(directory);
        if (!machineInstall && !userLocation.isEmpty() && QDir(userLocation) == QDir(directory))
            arguments << QStringLiteral("/CURRENTUSER") << QStringLiteral("/DIR=") + QDir::toNativeSeparators(directory);
        setProperty("exiting", true);  // not to the icon next to the clock (BackgroundMode)
        if (!close()) {
            setProperty("exiting", false);
            return;
        }
        if (!QProcess::startDetached(installer, arguments))
            QMessageBox::critical(nullptr, QStringLiteral("Application update"), QStringLiteral("Could not launch the installer. You can restart Media Suite and try again."));
#endif
    });
    m_tools->setWindowFlags(Qt::Widget);
    m_stack->addWidget(m_downloads);
    m_stack->addWidget(m_tools);
    connect(m_downloadNav, &QToolButton::clicked, this, [this] {
        if (m_stack->currentWidget() == m_player) return;
        m_stack->setCurrentWidget(m_downloads);
    });
    connect(m_toolsNav, &QToolButton::clicked, this, [this] {
        if (m_stack->currentWidget() == m_player) return;
        m_stack->setCurrentWidget(m_tools);
    });
    connect(m_downloads, &DownloadsView::importRequested, m_actions, [this](const QString& path) {
        m_actions->importMovies({path});
    });
    connect(m_tools, &magnify::ui::MainWindow::importRequested, m_actions, [this](const QString& path) {
        m_actions->importMovies({path});
    });

#ifdef Q_OS_ANDROID
    // A phone has no room for the sidebar: it slides over the page from a menu button.
    m_topBar = new QFrame(central);
    m_topBar->setObjectName(QStringLiteral("Sidebar"));
    auto* bar = new QHBoxLayout(m_topBar);
    bar->setContentsMargins(8, 6, 16, 6);
    auto* menu = new QToolButton(m_topBar);
    menu->setObjectName(QStringLiteral("openMenu"));
    menu->setIcon(Theme::icon(Icon::Menu));
    menu->setIconSize(QSize(24, 24));
    menu->setAccessibleName(QStringLiteral("Menu"));
    menu->setFixedSize(52, 48);
    bar->addWidget(menu);
    auto* barTitle = new QLabel(QStringLiteral("Media Suite"), m_topBar);
    barTitle->setObjectName(QStringLiteral("Brand"));
    bar->addWidget(barTitle, 1);
    auto* column = new QVBoxLayout;
    column->setSpacing(0);
    column->addWidget(m_topBar);
    column->addWidget(m_stack, 1);
    root->addLayout(column, 1);
    m_shade = new QWidget(central);
    m_shade->setStyleSheet(QStringLiteral("background: rgba(0, 0, 0, 150);"));
    m_shade->setAttribute(Qt::WA_StyledBackground);
    m_shade->installEventFilter(this);
    m_shade->hide();
    m_sidebar->hide();
    connect(menu, &QToolButton::clicked, this, [this] { setDrawerOpen(true); });
    connect(m_navGroup, &QButtonGroup::buttonClicked, this, [this] { setDrawerOpen(false); });
#else
    root->addWidget(m_sidebar);
    root->addWidget(m_stack, 1);
#endif
    setCentralWidget(central);

    // ---- navigation & playback wiring
    connect(m_home, &HomeView::navigateRequested, this, &MainWindow::navigateTo);
    connect(m_actions, &LibraryActions::openShowRequested, this, &MainWindow::openShow);
    connect(m_actions, &LibraryActions::playShowRequested, this, &MainWindow::playShow);
    connect(m_actions, &LibraryActions::playMovieRequested, this, &MainWindow::playMovie);
    connect(m_actions, &LibraryActions::playMediaRequested, this, &MainWindow::startPlayback);
    connect(m_actions, &LibraryActions::fileRelinked, this, [this](Id mediaFileId) {
        // Reconnected while the player is showing "File not found": try again right away.
        if (m_stack->currentWidget() == m_player && !m_app.playback().isActive()) m_app.playback().playEntry(mediaFileId, StartMode::Resume);
    });
    connect(m_collections, &CollectionsView::playRequested, this, &MainWindow::startPlayback);
    connect(m_details, &ShowDetailsView::playRequested, this, &MainWindow::startPlayback);
    connect(m_details, &ShowDetailsView::backRequested, this, [this] {
        QWidget* target = m_detailsReturnWidget ? m_detailsReturnWidget : static_cast<QWidget*>(m_shows);
        m_stack->setCurrentWidget(target);
        for (int i = 0; i < 6; ++i)
            if (pageWidget(kNav[i].page) == target) m_navButtons[i]->setChecked(true);
    });
    connect(m_player, &PlayerView::backRequested, this, &MainWindow::leavePlayer);
    // In picture in picture "fullscreen" (F, double click) means "back to the full window".
    connect(m_player, &PlayerView::fullscreenToggleRequested, this, [this] {
        if (m_pip)
            setPictureInPicture(false);
        else
            setFullscreen(!isFullScreen());
    });
#ifdef Q_OS_ANDROID
    connect(&m_app.playback(), &PlaybackController::stateChanged, this, [this](PlaybackState state) {
        if (m_pip) androidsupport::updatePictureInPicture(m_backend->videoAspect() > 0.0 ? m_backend->videoAspect() : 16.0 / 9.0, state == PlaybackState::Playing);
    });
#endif
    connect(m_player, &PlayerView::pictureInPictureToggleRequested, this, [this] { setPictureInPicture(!m_pip); });
    connect(m_player, &PlayerView::locateFileRequested, m_actions, &LibraryActions::locateMissing);
    connect(m_player, &PlayerView::titleChanged, this, [this](const QString& t) {
        setWindowTitle(t.isEmpty() ? QStringLiteral("Media Suite") : QStringLiteral("%1 — Media Suite").arg(t));
    });
}

QWidget* MainWindow::pageWidget(Page page) const
{
    switch (page) {
    case Page::Home: return m_home;
    case Page::Continue: return m_continue;
    case Page::Shows: return m_shows;
    case Page::Movies: return m_movies;
    case Page::Collections: return m_collections;
    case Page::Settings: return m_settings;
    }
    return m_home;
}

void MainWindow::navigateTo(Page page)
{
    if (m_stack->currentWidget() == m_player) return;  // leave the player explicitly first
    m_stack->setCurrentWidget(pageWidget(page));
    for (int i = 0; i < 6; ++i)
        if (kNav[i].page == page) m_navButtons[i]->setChecked(true);
}

void MainWindow::openShow(Id showId)
{
    if (m_stack->currentWidget() == m_player) return;
    if (m_stack->currentWidget() != m_details) m_detailsReturnWidget = m_stack->currentWidget();
    m_details->setShow(showId);
    m_stack->setCurrentWidget(m_details);
    m_navButtons[2]->setChecked(true);  // a show lives under "TV Shows"
}

void MainWindow::showEvent(QShowEvent* e)
{
    QMainWindow::showEvent(e);
    if (!m_darkTitleApplied) {
        m_darkTitleApplied = true;
        Theme::useDarkTitleBar(this);
    }
}

// ---------------------------------------------------------------- playback glue

void MainWindow::playShow(Id showId)
{
    const ResumeTarget t = m_app.library().resumeTarget(showId);
    if (!t.valid()) {
        m_toast->showMessage(QStringLiteral("This show has no episodes yet."), Toast::Kind::Info);
        return;
    }
    startPlayback({ContextType::Show, showId}, t.mediaFileId, t.allCompleted() ? StartMode::FromStart : StartMode::Resume);
}

void MainWindow::playMovie(Id movieId)
{
    const auto movie = m_app.library().movie(movieId);
    if (!movie) return;
    startPlayback({ContextType::Movie, movieId}, movie->file.id, StartMode::Auto);
}

void MainWindow::startPlayback(const QueueContext& context, Id mediaFileId, StartMode mode)
{
    // "Resume automatically" is off: ask here, on the library page, before the player opens.
    if (mode == StartMode::Auto && !m_app.settings().resumeAutomatically()) {
        const QueueEntry entry = m_app.library().entryForMedia(mediaFileId);
        if (entry.valid() && !entry.completed && entry.positionMs > 0) {
            const ResumeChoice choice = askResumeChoice(this, entry.displayTitle(), entry.positionMs);
            if (choice == ResumeChoice::Cancel) return;
            mode = choice == ResumeChoice::Resume ? StartMode::Resume : StartMode::FromStart;
        }
    }
    enterPlayer();
    m_player->whenVideoReady([this, context, mediaFileId, mode] { m_app.playback().play(context, mediaFileId, mode); });
}

void MainWindow::onResumeDecisionNeeded(QueueEntry entry, qint64 positionMs)
{
    // Safety net for paths that reach the controller with StartMode::Auto.
    const ResumeChoice choice = askResumeChoice(this, entry.displayTitle(), positionMs);
    if (choice == ResumeChoice::Cancel) {
        if (!m_app.playback().isActive()) leavePlayer();
        return;
    }
    m_app.playback().playEntry(entry.mediaFileId, choice == ResumeChoice::Resume ? StartMode::Resume : StartMode::FromStart);
}

void MainWindow::enterPlayer()
{
    if (m_stack->currentWidget() == m_player) return;
    m_returnWidget = m_stack->currentWidget();
#ifdef Q_OS_ANDROID
    setDrawerOpen(false);
    m_topBar->hide();
#endif
    m_sidebar->hide();
    m_toast->setAnchoredToTop(true);
    m_stack->setCurrentWidget(m_player);
    switch (m_app.settings().fullscreenBehavior()) {
    case FullscreenBehavior::OnPlayback: setFullscreen(true); break;
    case FullscreenBehavior::Remember: setFullscreen(m_app.settings().lastFullscreen()); break;
    case FullscreenBehavior::Manual: break;
    }
    m_player->setFullscreen(isFullScreen());
}

void MainWindow::leavePlayer()
{
    if (m_stack->currentWidget() != m_player) return;
    if (m_pip) setPictureInPicture(false);     // the library is not shown in the small window
    if (isFullScreen()) setFullscreen(false);  // library screens are not meant for fullscreen
#ifdef Q_OS_ANDROID
    m_topBar->show();
#else
    m_sidebar->show();
#endif
    m_toast->setAnchoredToTop(false);
    setWindowTitle(QStringLiteral("Media Suite"));
    QWidget* target = m_returnWidget ? m_returnWidget : static_cast<QWidget*>(m_home);
    m_stack->setCurrentWidget(target);
    for (int i = 0; i < 6; ++i)
        if (pageWidget(kNav[i].page) == target) m_navButtons[i]->setChecked(true);
}

void MainWindow::setFullscreen(bool fullscreen)
{
    applyFullscreen(fullscreen, /*remember=*/true);
}

void MainWindow::applyFullscreen(bool fullscreen, bool remember)
{
    if (fullscreen == isFullScreen()) {
        m_player->setFullscreen(fullscreen);
        return;
    }
    if (fullscreen) {
        m_wasMaximized = isMaximized();
        showFullScreen();
    } else if (m_wasMaximized) {
        showMaximized();
    } else {
        showNormal();
    }
    m_player->setFullscreen(fullscreen);
    // "Remember" mode stores what the user chose while watching (not the automatic exit, nor leaving
    // fullscreen to go to picture in picture).
    if (remember && m_stack->currentWidget() == m_player && m_app.settings().fullscreenBehavior() == FullscreenBehavior::Remember)
        m_app.settings().setLastFullscreen(fullscreen);
}

// Moves the window to the always-on-top layer without re-creating it: the video widget's OpenGL context lives
// in the native window, which must survive (the same reason the MpvWidget is never reparented). QWindow::setFlag
// changes the layer in place (tst_ui_e2e checks the window handle stays the same); QWidget::setWindowFlag may
// re-create the window, and a plain SetWindowPos is undone by Qt's own bookkeeping of the flag.
void MainWindow::setAlwaysOnTop(bool on)
{
    if (QWindow* w = windowHandle()) w->setFlag(Qt::WindowStaysOnTopHint, on);
}

bool MainWindow::hasActiveJobs() const
{
    using magnify::core::JobStatus;
    if (m_downloads->hasActiveDownloads()) return true;
    for (const auto* job : m_tools->jobManager().jobs())
        if (job->status() == JobStatus::Queued || job->status() == JobStatus::Preparing || job->status() == JobStatus::Running || job->status() == JobStatus::Paused) return true;
    return false;
}

#ifdef Q_OS_ANDROID
// Unlike hasActiveJobs(), without what waits for "Start queue": that must not keep the phone awake.
bool MainWindow::hasRunningJobs() const
{
    using magnify::core::JobStatus;
    if (m_downloads->hasActiveDownloads()) return true;
    for (const auto* job : m_tools->jobManager().jobs())
        if (job->status() == JobStatus::Preparing || job->status() == JobStatus::Running) return true;
    return false;
}

// Android moves and resizes the window itself and leaves the mode only when the user asks for it.
void MainWindow::setPictureInPicture(bool on)
{
    if (on && !m_pip && m_stack->currentWidget() == m_player)
        androidsupport::showPictureInPicture(m_backend->videoAspect() > 0.0 ? m_backend->videoAspect() : 16.0 / 9.0, m_app.playback().state() == PlaybackState::Playing);
}

void MainWindow::pictureInPictureChanged(bool on)
{
    m_pip = on;
    m_player->setPictureInPicture(on);
}
#else
void MainWindow::setPictureInPicture(bool on)
{
    if (on == m_pip) return;
    if (on) {
        if (m_stack->currentWidget() != m_player) return;  // only while a video is on screen
        // What to go back to is read before anything is changed: right after leaving fullscreen the window's
        // own state flags may not have caught up yet (it would look "not maximized" and come back as a big normal window).
        m_pipFromFullscreen = isFullScreen();
        m_pipRestoreMaximized = m_pipFromFullscreen ? m_wasMaximized : isMaximized();
        m_pipRestoreGeometry = (isMaximized() || isFullScreen()) ? normalGeometry() : geometry();
        m_pipRestoreMinimum = minimumSize();
        if (m_pipFromFullscreen) applyFullscreen(false, /*remember=*/false);
        if (m_pipRestoreMaximized || isMaximized()) showNormal();

        const double aspect = m_backend && m_backend->videoAspect() > 0.0 ? m_backend->videoAspect() : 16.0 / 9.0;
        const QSize pipSize = m_pipPlaced ? m_pipSize : QSize(480, int(std::lround(480.0 / aspect)));
        setMinimumSize(240, int(std::lround(240.0 / aspect)));
        resize(pipSize);

        const QScreen* placedOn = QGuiApplication::screenAt(m_pipPos + QPoint(pipSize.width() / 2, pipSize.height() / 2));
        if (m_pipPlaced && placedOn) {
            move(m_pipPos);
        } else {
            // bottom right corner of the screen the window is on
            const QScreen* current = this->screen() ? this->screen() : QGuiApplication::primaryScreen();
            const QRect avail = current->availableGeometry();
            move(avail.right() - frameGeometry().width() - 24, avail.bottom() - frameGeometry().height() - 24);
        }
        setAlwaysOnTop(true);
        m_pip = true;
        m_player->setPictureInPicture(true);
    } else {
        m_pipSize = size();
        m_pipPos = pos();
        m_pipPlaced = true;
        setAlwaysOnTop(false);
        m_pip = false;
        m_player->setPictureInPicture(false);
        setMinimumSize(m_pipRestoreMinimum);
        setGeometry(m_pipRestoreGeometry);
        if (m_pipRestoreMaximized) showMaximized();
        // it was fullscreen when the small window was asked for: back to that (not a choice to remember)
        if (m_pipFromFullscreen) {
            applyFullscreen(true, /*remember=*/false);
            m_wasMaximized = m_pipRestoreMaximized;  // what leaving fullscreen later goes back to
        }
        m_pipFromFullscreen = false;
    }
}
#endif

#ifdef Q_OS_ANDROID
void MainWindow::setDrawerOpen(bool open)
{
    m_shade->setGeometry(centralWidget()->rect());
    m_sidebar->setGeometry(0, 0, m_sidebar->width(), centralWidget()->height());
    m_shade->setVisible(open);
    m_sidebar->setVisible(open);
    if (!open) return;
    m_shade->raise();
    m_sidebar->raise();
}

void MainWindow::resizeEvent(QResizeEvent* event)
{
    QMainWindow::resizeEvent(event);
    if (m_shade->isVisible()) QTimer::singleShot(0, this, [this] { setDrawerOpen(m_shade->isVisible()); });
}

bool MainWindow::eventFilter(QObject* object, QEvent* event)
{
    if (object == m_shade && event->type() == QEvent::MouseButtonRelease) {
        setDrawerOpen(false);
        return true;
    }
    return QMainWindow::eventFilter(object, event);
}

bool MainWindow::goBack()
{
    if (m_shade->isVisible()) {
        setDrawerOpen(false);
        return true;
    }
    if (m_stack->currentWidget() == m_player) {
        leavePlayer();
        return true;
    }
    if (m_stack->currentWidget() == m_home) return false;
    navigateTo(Page::Home);
    return true;
}

void MainWindow::openSharedLink(const QString& url)
{
    if (m_stack->currentWidget() == m_player) leavePlayer();
    m_downloadNav->click();
    m_downloads->lookUp(url);
}
#endif

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (m_downloads->hasActiveDownloads() && QMessageBox::question(this, QStringLiteral("Media Suite"),
            QStringLiteral("Downloads are still running. Exit and cancel them?"), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
        event->ignore();
        return;
    }
    m_downloads->cancelAll();
    if (!m_tools->close()) {
        event->ignore();
        return;
    }
    // Save progress and stop the engine before anything is torn down.
    m_app.playback().shutdown();
    if (m_pip) setPictureInPicture(false);  // what is saved is the normal window, never the small one
    if (!isFullScreen()) m_app.settings().setWindowGeometry(saveGeometry());
    QMainWindow::closeEvent(event);
}

}  // namespace lf::ui
