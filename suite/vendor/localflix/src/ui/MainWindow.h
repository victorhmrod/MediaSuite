#pragma once

#include "ApplicationController.h"
#include "HomeView.h"
#include "Types.h"

#include <QMainWindow>
#include <QPoint>
#include <QRect>
#include <QSize>

class DownloadsView;
namespace magnify::ui { class MainWindow; }

class QButtonGroup;
class QFrame;
class QStackedWidget;
class QToolButton;

namespace lf {
class MpvBackend;
}

namespace lf::ui {

class CollectionsView;
class LibraryActions;
class LibraryView;
class PlayerView;
class SettingsView;
class ShowDetailsView;
class Toast;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(ApplicationController& app, MpvBackend* backend, QWidget* parent = nullptr);
    ~MainWindow() override;

    void navigateTo(Page page);
    void openShow(Id showId);
    // Starts playback of `mediaFileId` inside `context` and shows the player.
    void startPlayback(const QueueContext& context, Id mediaFileId, StartMode mode);
    // Plays a show from where it was left, or a movie.
    void playShow(Id showId);
    void playMovie(Id movieId);
    void setFullscreen(bool fullscreen);
    // Picture in picture: the window becomes a small always-on-top one in a corner of the screen while a video
    // plays, and goes back to what it was (size, position, maximized) when it is left.
    void setPictureInPicture(bool on);
    bool isPictureInPicture() const { return m_pip; }
    // True while downloads or conversions are running or waiting.
    bool hasActiveJobs() const;
#ifdef Q_OS_ANDROID
    bool hasRunningJobs() const;
    // Android opened or closed the small window.
    void pictureInPictureChanged(bool on);
    // The Back button: closes the menu, leaves the player or goes Home. False when there is nowhere to go back to.
    bool goBack();
    // Opens the download page with a link shared from another app.
    void openSharedLink(const QString& url);
#endif

protected:
    void closeEvent(QCloseEvent* event) override;
#ifdef Q_OS_ANDROID
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* object, QEvent* event) override;
#endif
    void showEvent(QShowEvent* event) override;

private slots:
    void onResumeDecisionNeeded(lf::QueueEntry entry, qint64 positionMs);

private:
    void buildUi();
    void enterPlayer();
    void leavePlayer();
    void applyFullscreen(bool fullscreen, bool remember);
    void setAlwaysOnTop(bool on);
    QWidget* pageWidget(Page page) const;

    DownloadsView* m_downloads = nullptr;
    magnify::ui::MainWindow* m_tools = nullptr;
    QToolButton* m_downloadNav = nullptr;
    QToolButton* m_toolsNav = nullptr;

    ApplicationController& m_app;
    MpvBackend* m_backend;

    QFrame* m_sidebar;
#ifdef Q_OS_ANDROID
    void setDrawerOpen(bool open);
    QFrame* m_topBar;
    QWidget* m_shade;  // covers the page behind the open menu; a tap closes it
#endif
    QStackedWidget* m_stack;
    QButtonGroup* m_navGroup;
    QToolButton* m_navButtons[6] = {};

    Toast* m_toast;
    LibraryActions* m_actions;
    HomeView* m_home;
    LibraryView* m_continue;
    LibraryView* m_shows;
    LibraryView* m_movies;
    CollectionsView* m_collections;
    SettingsView* m_settings;
    ShowDetailsView* m_details;
    PlayerView* m_player;

    QWidget* m_returnWidget = nullptr;          // where "back" from the player goes
    QWidget* m_detailsReturnWidget = nullptr;   // where "back" from a show page goes
    bool m_wasMaximized = false;
    bool m_darkTitleApplied = false;

    // picture in picture
    bool m_pip = false;
    bool m_pipRestoreMaximized = false;
    bool m_pipFromFullscreen = false;  // leaving the small window goes back to fullscreen
    QRect m_pipRestoreGeometry;   // the normal window to go back to
    QSize m_pipRestoreMinimum;
    bool m_pipPlaced = false;     // the user has had the small window before: reuse its size and place
    QSize m_pipSize;
    QPoint m_pipPos;
};

}  // namespace lf::ui
