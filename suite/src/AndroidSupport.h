#pragma once

#include <QString>
#include <functional>

class QWidget;

// What the desktop application gets from Windows, for the Android build only.
namespace androidsupport {

// Before QApplication exists: scaling, long press as right click, dialogs with real file paths.
void configureEnvironment();
// Unpacks Python, yt-dlp and the FFmpeg libraries once per version and points PATH at the bundled tools.
bool prepareTools(QString* error);
// Touch scrolling, pages and dialogs that fit the screen, and the Back button. `back` handles Back in
// the main window and returns false to leave the application.
void adaptInterface(QWidget& window, std::function<bool()> back);

bool hasStorageAccess();
void requestStorageAccess();
QString storageRoot();
// The public Download folder, visible to other apps.
QString downloadDirectory();

void setKeepAwake(bool on);
// Shows `text` in a notification that keeps the application running off screen; an empty text ends it.
void setBackgroundWork(const QString& text);
// Hands a downloaded APK to Android's installer.
bool installPackage(const QString& path);

// Android shrinks the whole activity into a floating window with a play/pause button of its own. `changed`
// tells when that window opens and closes, `togglePlayback` that its button was pressed.
bool supportsPictureInPicture();
void setPictureInPictureHandlers(std::function<void(bool active)> changed, std::function<void()> togglePlayback);
void showPictureInPicture(double aspect, bool playing);
void updatePictureInPicture(double aspect, bool playing);

bool openFile(const QString& path);
bool shareFile(const QString& path);
// The link last shared to Media Suite from another app; empty once taken.
QString takeSharedLink();

}  // namespace androidsupport
