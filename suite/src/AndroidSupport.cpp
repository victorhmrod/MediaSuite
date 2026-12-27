#include "AndroidSupport.h"

#include <QAbstractItemView>
#include <QAbstractScrollArea>
#include <QApplication>
#include <QBoxLayout>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QJniEnvironment>
#include <QJniObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMainWindow>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QScroller>
#include <QScrollerProperties>
#include <QSplitter>
#include <QTabWidget>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>
#include <memory>
#include <utility>

#include <dlfcn.h>
#include <unistd.h>

namespace androidsupport {

namespace {

constexpr const char* kHelper = "io/github/victorhmrod/mediasuite/AndroidHelper";
constexpr const char* kActivity = "io/github/victorhmrod/mediasuite/MediaSuiteActivity";

std::function<void(bool)> pictureInPictureHandler;
std::function<void()> togglePlaybackHandler;

// Java calls these on Android's thread.
void onPictureInPictureChanged(JNIEnv*, jclass, jboolean active)
{
    QMetaObject::invokeMethod(qApp, [active] { pictureInPictureHandler(active); }, Qt::QueuedConnection);
}

void onTogglePlayback(JNIEnv*, jclass)
{
    QMetaObject::invokeMethod(qApp, [] { togglePlaybackHandler(); }, Qt::QueuedConnection);
}

QJniObject context()
{
    return QNativeInterface::QAndroidApplication::context();
}

bool sendFile(const QString& path, bool share)
{
    return QJniObject::callStaticMethod<jboolean>(kHelper, "sendFile", "(Landroid/app/Activity;Ljava/lang/String;Z)Z",
                                                  context().object(), QJniObject::fromString(path).object(), jboolean(share));
}

// Narrows desktop layouts to a phone: rows that do not fit are broken into several lines.
class PhoneLayout {
public:
    static constexpr const char* kWidth = "phoneWidth";  // room a widget has; -1 when it scrolls sideways by design

    static void fit(QWidget* widget, int width)
    {
        if (widget->property(kWidth).isValid()) return;
        widget->setProperty(kWidth, width);
        widget->ensurePolished();
        if (auto* label = qobject_cast<QLabel*>(widget)) {
            if (!label->text().isEmpty() && label->sizeHint().width() > width) label->setWordWrap(true);
        } else if (auto* combo = qobject_cast<QComboBox*>(widget)) {
            if (combo->sizeHint().width() > width) {
                combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
                combo->setMinimumContentsLength(10);
            }
        } else if (auto* splitter = qobject_cast<QSplitter*>(widget)) {
            splitter->setOrientation(Qt::Vertical);
            for (int i = 0; i < splitter->count(); ++i) fit(splitter->widget(i), width);
        } else if (auto* area = qobject_cast<QScrollArea*>(widget)) {
            if (area->widget()) fit(area->widget(), width);
        } else if (auto* tabs = qobject_cast<QTabWidget*>(widget)) {
            for (int i = 0; i < tabs->count(); ++i) fit(tabs->widget(i), width);
        } else if (auto* window = qobject_cast<QMainWindow*>(widget)) {
            if (window->centralWidget()) fit(window->centralWidget(), width);
        } else if (widget->layout()) {
            fit(widget->layout(), width);
        }
        if (widget->minimumWidth() > width) {
            if (widget->maximumWidth() == widget->minimumWidth()) widget->setMaximumWidth(width);
            widget->setMinimumWidth(0);
        }
    }

    // Widgets created later (cards, details) take their room from the closest page already fitted.
    static void fitLate(QWidget* widget)
    {
        if (widget->property(kWidth).isValid() || !widget->layout()) return;
        for (QWidget* parent = widget->parentWidget(); parent; parent = parent->parentWidget()) {
            const QVariant width = parent->property(kWidth);
            if (!width.isValid()) continue;
            if (width.toInt() > 0) fit(widget, width.toInt() - margins(parent->layout()));
            return;
        }
    }

private:
    static int margins(const QLayout* layout)
    {
        if (!layout) return 0;
        const QMargins m = layout->contentsMargins();
        return m.left() + m.right();
    }

    static void fit(QLayout* layout, int width)
    {
        QMargins m = layout->contentsMargins();
        if (m.left() > 16 || m.right() > 16) {
            m.setLeft(qMin(m.left(), 16));
            m.setRight(qMin(m.right(), 16));
            layout->setContentsMargins(m);
        }
        const int inner = width - margins(layout);
        for (int i = 0; i < layout->count(); ++i) {
            QLayoutItem* item = layout->itemAt(i);
            if (item->widget()) fit(item->widget(), inner);
            else if (item->layout()) fit(item->layout(), inner);
        }
        layout->invalidate();
        if (layout->minimumSize().width() <= width) return;
        if (auto* form = qobject_cast<QFormLayout*>(layout)) form->setRowWrapPolicy(QFormLayout::WrapAllRows);
        else if (auto* row = qobject_cast<QBoxLayout*>(layout); row && row->direction() == QBoxLayout::LeftToRight) breakRow(row, inner);
        layout->invalidate();
    }

    static void breakRow(QBoxLayout* row, int width)
    {
        struct Entry { QLayoutItem* item; int stretch; };
        QList<Entry> entries;
        while (row->count() > 0) {
            const int stretch = row->stretch(0);
            entries.append({row->takeAt(0), stretch});
        }
        const int spacing = qMax(row->spacing(), 6);
        const auto room = [](const Entry& entry) { return entry.item->minimumSize().width(); };
        const auto isLabel = [](const Entry& entry) { return qobject_cast<QLabel*>(entry.item->widget()) != nullptr; };

        QList<QList<Entry>> lines(1);
        int used = 0;
        for (const Entry& entry : std::as_const(entries)) {
            QList<Entry>* line = &lines.last();
            if (!line->isEmpty() && !entry.item->spacerItem() && used + spacing + room(entry) > width) {
                // A caption stays with the field it names.
                QList<Entry> next;
                if (line->size() > 1 && isLabel(line->last())) next.append(line->takeLast());
                lines.append(next);
                line = &lines.last();
                used = next.isEmpty() ? 0 : room(next.first());
            }
            used += (line->isEmpty() ? 0 : spacing) + room(entry);
            line->append(entry);
        }

        row->setDirection(QBoxLayout::TopToBottom);
        for (const QList<Entry>& line : std::as_const(lines)) {
            auto* part = new QHBoxLayout;
            part->setSpacing(spacing);
            row->addLayout(part);
            for (const Entry& entry : line) {
                if (entry.item->layout()) part->addLayout(entry.item->layout(), entry.stretch);
                else {
                    part->addItem(entry.item);
                    part->setStretch(part->count() - 1, entry.stretch);
                }
            }
        }
    }
};

void scrollByFinger(QWidget* viewport)
{
    // Qt speeds up a flick that follows another one, and the page then runs in the wrong direction.
    QScrollerProperties properties = QScroller::scroller(viewport)->scrollerProperties();
    properties.setScrollMetric(QScrollerProperties::AcceleratingFlickMaximumTime, 0.0);
    properties.setScrollMetric(QScrollerProperties::AcceleratingFlickSpeedupFactor, 1.0);
    QScroller::scroller(viewport)->setScrollerProperties(properties);
    QScroller::grabGesture(viewport, QScroller::TouchGesture);
}

// Android gives every Qt window its own view, and modal ones do not receive touches (Qt 6.7). Dialogs are
// therefore shown inside the main window, over a shade that keeps the page behind out of reach.
class TouchInterface final : public QObject {
public:
    TouchInterface(QWidget* window, std::function<bool()> back) : QObject(window), m_window(window), m_back(std::move(back)) {}

protected:
    bool eventFilter(QObject* object, QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::Polish:
            if (auto* area = qobject_cast<QAbstractScrollArea*>(object)) scrollByFinger(area->viewport());
            if (auto* view = qobject_cast<QAbstractItemView*>(object)) useByFinger(view);
            // Before the first show, while the dialog can still change parent without closing.
            if (auto* dialog = qobject_cast<QDialog*>(object); dialog && dialog->isWindow() && dialog->isHidden()) dialog->setParent(m_window, Qt::Widget);
            break;
        case QEvent::Show:
            if (auto* dialog = qobject_cast<QDialog*>(object); dialog && dialog->parentWidget() == m_window) open(dialog);
            else if (auto* widget = qobject_cast<QWidget*>(object); widget && !widget->isWindow()) PhoneLayout::fitLate(widget);
            break;
        case QEvent::Hide:
            if (auto* dialog = qobject_cast<QDialog*>(object)) close(dialog);
            break;
        case QEvent::Resize:
            if (object == m_window) {
                for (const Open& entry : std::as_const(m_open)) place(entry);
            } else if (auto* dialog = qobject_cast<QMessageBox*>(object)) {
                for (const Open& entry : std::as_const(m_open))
                    if (entry.dialog == dialog) place(entry);
            }
            break;
        case QEvent::LayoutRequest:
            // Contents that appear or change after the dialog opened make it taller or shorter.
            for (const Open& entry : std::as_const(m_open))
                if (entry.dialog && entry.content == object) QTimer::singleShot(0, entry.dialog, [this, dialog = entry.dialog.data()] { placeDialog(dialog); });
            break;
        case QEvent::TouchCancel:
            if (!std::exchange(m_cancelled, true)) QTimer::singleShot(0, this, [this] { forgetTouch(); });
            break;
        case QEvent::MouseButtonPress:
        case QEvent::MouseMove:
        case QEvent::MouseButtonRelease:
            holdScrolling(object, event->type());
            return holdListTouch(object, static_cast<QMouseEvent*>(event));
        case QEvent::KeyPress:
        case QEvent::KeyRelease:
            if (static_cast<QKeyEvent*>(event)->key() == Qt::Key_Back) return goBack(object, event->type() == QEvent::KeyRelease);
            break;
        default:
            break;
        }
        return false;
    }

private:
    // Android takes a touch away when it becomes a system gesture or a system window opens. Qt keeps waiting for its
    // end and ignores the next swipes, so scrolling starts afresh.
    void forgetTouch()
    {
        m_cancelled = false;
        m_touch.reset();
        m_touchMoved = false;
        m_held.clear();
        for (auto* widget : m_window->findChildren<QWidget*>()) {
            if (!QScroller::hasScroller(widget)) continue;
            QScroller::scroller(widget)->handleInput(QScroller::InputRelease, {});
            QScroller::scroller(widget)->stop();
            QScroller::ungrabGesture(widget);
            scrollByFinger(widget);
        }
    }

    // Sliders and the crop selection follow the finger themselves, so what they are in must not scroll meanwhile.
    void holdScrolling(QObject* object, QEvent::Type type)
    {
        if (type == QEvent::MouseButtonPress) {
            const bool slider = object->inherits("QAbstractSlider") && !object->inherits("QScrollBar");
            if (!slider && !object->inherits("magnify::ui::CropLabel")) return;
            for (auto* widget = static_cast<QWidget*>(object)->parentWidget(); widget; widget = widget->parentWidget()) {
                if (!QScroller::hasScroller(widget)) continue;
                QScroller::scroller(widget)->stop();
                QScroller::ungrabGesture(widget);
                m_held.append(widget);
            }
        } else if (type == QEvent::MouseButtonRelease) {
            for (const auto& widget : std::exchange(m_held, {}))
                if (widget) scrollByFinger(widget);
        }
    }

    // While a finger scrolls a list, the list also gets it as a mouse and would select what it passes over and scroll
    // by itself near its edges. It is told about a touch only once the finger is up again without having moved.
    bool holdListTouch(QObject* object, QMouseEvent* event)
    {
        auto* view = event == m_replayed ? nullptr : qobject_cast<QAbstractItemView*>(object->parent());
        if (!view || object != view->viewport() || qobject_cast<QHeaderView*>(view) || view->inherits("QComboBoxListView")) return false;
        if (event->type() == QEvent::MouseButtonPress) {
            m_touch.reset(event->button() == Qt::LeftButton ? event->clone() : nullptr);
            m_touched = object;
            return m_touch != nullptr;
        }
        if (!m_touch || m_touched != object) return false;
        if ((event->globalPosition() - m_touch->globalPosition()).manhattanLength() > QApplication::startDragDistance()) m_touchMoved = true;
        if (event->type() == QEvent::MouseMove) return true;
        const std::unique_ptr<QMouseEvent> press = std::move(m_touch);
        if (std::exchange(m_touchMoved, false)) return true;
        const QPointer<QObject> target = object;
        const std::unique_ptr<QMouseEvent> release(event->clone());
        // The tap may open a dialog that runs until it is closed, so only these two events pass.
        m_replayed = press.get();
        QCoreApplication::sendEvent(object, press.get());
        m_replayed = release.get();
        if (target) QCoreApplication::sendEvent(object, release.get());
        return true;
    }

    struct Open {
        QPointer<QDialog> dialog;
        QPointer<QWidget> shade;
        QPointer<QWidget> content;  // what scrolls inside the dialog
    };

    static int contentHeight(const Open& entry, int width)
    {
        QLayout* outer = entry.dialog->layout();
        const QMargins margins = outer->contentsMargins();
        int height = margins.top() + margins.bottom();
        if (auto* title = entry.dialog->findChild<QLabel*>(QStringLiteral("SectionTitle"), Qt::FindDirectChildrenOnly)) height += title->sizeHint().height() + outer->spacing();
        QLayout* inner = entry.content->layout();
        inner->activate();
        const int room = width - margins.left() - margins.right();
        return height + qMax(inner->sizeHint().height(), inner->hasHeightForWidth() ? inner->heightForWidth(room) : 0);
    }

    bool goBack(QObject* object, bool released)
    {
        // Delivered to the window first and then to the focused widget: act once.
        if (!object->isWindowType()) return false;
        if (!released) return true;
        if (auto* popup = QApplication::activePopupWidget()) {
            popup->close();
        } else if (!m_open.isEmpty() && m_open.last().dialog) {
            m_open.last().dialog->reject();
        } else if (!m_back()) {
            QTimer::singleShot(0, m_window, &QWidget::close);
        }
        return true;
    }

    void open(QDialog* dialog)
    {
        for (const Open& entry : std::as_const(m_open))
            if (entry.dialog == dialog) return;
        if (!dialog->property("fitted").toBool()) {
            dialog->setProperty("fitted", true);
            fill(dialog);
        }
        auto* shade = new QWidget(m_window);
        shade->setAttribute(Qt::WA_StyledBackground);
        shade->setStyleSheet(QStringLiteral("background: rgba(0, 0, 0, 170);"));
        connect(dialog, &QObject::destroyed, shade, &QObject::deleteLater);
        m_open.append({dialog, shade, dialog->property("content").value<QWidget*>()});
        shade->show();
        shade->raise();
        dialog->raise();
        dialog->setAttribute(Qt::WA_Moved);  // QDialog would center itself as a desktop window
        place(m_open.last());
        QTimer::singleShot(0, dialog, [this, dialog] {
            placeDialog(dialog);
            // Moving the contents loses the focus the dialog had chosen; without one, typing goes nowhere.
            QWidget* focus = dialog->focusWidget();
            for (auto* field : dialog->findChildren<QLineEdit*>()) {
                if (focus) break;
                if (field->isVisible() && field->isEnabled() && !field->isReadOnly()) focus = field;
            }
            (focus ? focus : dialog)->setFocus();
        });
    }

    void close(QDialog* dialog)
    {
        for (qsizetype i = m_open.size() - 1; i >= 0; --i) {
            if (m_open[i].dialog && m_open[i].dialog != dialog) continue;
            if (m_open[i].shade) {
                m_open[i].shade->hide();
                m_open[i].shade->deleteLater();
            }
            m_open.removeAt(i);
        }
    }

    void placeDialog(QDialog* dialog)
    {
        for (const Open& entry : std::as_const(m_open))
            if (entry.dialog == dialog) place(entry);
    }

    void place(const Open& entry)
    {
        if (!entry.dialog || !entry.shade) return;
        const QRect area = m_window->rect();
        entry.shade->setGeometry(area);
        QSize size = area.size();
        if (qobject_cast<QMessageBox*>(entry.dialog)) size = entry.dialog->size().boundedTo(size);
        else if (entry.content) size = QSize(area.width(), qMin(contentHeight(entry, area.width()), area.height()));
        entry.dialog->setGeometry(QRect(QPoint((area.width() - size.width()) / 2, (area.height() - size.height()) / 2), size));
    }

    // The title Android does not draw, and scrolling for what does not fit.
    void fill(QDialog* dialog)
    {
        const int width = qMin(m_window->screen()->availableSize().width(), m_window->screen()->availableSize().height());
        dialog->setMinimumSize(0, 0);
        if (qobject_cast<QMessageBox*>(dialog)) {
            dialog->setStyleSheet(QStringLiteral("QMessageBox { border: 1px solid #3a4353; }"));
            return;
        }
        if (qobject_cast<QFileDialog*>(dialog)) {
            fitFileDialog(static_cast<QFileDialog*>(dialog));
            return;
        }
        if (!dialog->layout()) return;
        dialog->layout()->setSizeConstraint(QLayout::SetDefaultConstraint);
        dialog->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);  // left behind by layouts that fix the size
        auto* content = new QWidget;
        content->setLayout(dialog->layout());
        auto* scroll = new QScrollArea(dialog);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setWidget(content);
        auto* outer = new QVBoxLayout(dialog);
        outer->setContentsMargins(8, 12, 8, 8);
        if (!dialog->windowTitle().isEmpty()) {
            auto* title = new QLabel(dialog->windowTitle(), dialog);
            title->setObjectName(QStringLiteral("SectionTitle"));
            title->setContentsMargins(8, 0, 8, 4);
            outer->addWidget(title);
        }
        outer->addWidget(scroll);
        dialog->setStyleSheet(QStringLiteral("#%1 { border: 1px solid #303c4d; }").arg(dialog->objectName().isEmpty() ? QStringLiteral("phoneDialog") : dialog->objectName()));
        if (dialog->objectName().isEmpty()) dialog->setObjectName(QStringLiteral("phoneDialog"));
        dialog->setProperty("content", QVariant::fromValue(content));
        for (auto* child : dialog->findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) child->show();
        content->show();
        dialog->setProperty(PhoneLayout::kWidth, width);
        PhoneLayout::fit(content, width - 16);
    }

    // A finger that moves scrolls. Dragging items would take the same gesture, and there is no Ctrl key to select several.
    static void useByFinger(QAbstractItemView* view)
    {
        if (auto* list = qobject_cast<QListView*>(view); list && list->movement() != QListView::Static) list->setMovement(QListView::Static);
        if (view->dragDropMode() != QAbstractItemView::NoDragDrop) view->setDragDropMode(QAbstractItemView::NoDragDrop);
        if (view->selectionMode() == QAbstractItemView::ExtendedSelection) view->setSelectionMode(QAbstractItemView::MultiSelection);
    }

    static void fitFileDialog(QFileDialog* dialog)
    {
        // Whether several files can be chosen is only set after the dialog was built.
        for (auto* view : dialog->findChildren<QAbstractItemView*>()) useByFinger(view);
        // The list of places takes half of a phone's width, and names matter more than dates.
        if (auto* places = dialog->findChild<QWidget*>(QStringLiteral("sidebar"))) places->hide();
        if (auto* tree = dialog->findChild<QTreeView*>(QStringLiteral("treeView")))
            for (int column = 1; column < 4; ++column) tree->setColumnHidden(column, true);
        for (auto* combo : dialog->findChildren<QComboBox*>()) {
            combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            combo->setMinimumContentsLength(6);
        }
    }

    QWidget* m_window;
    std::function<bool()> m_back;
    QList<Open> m_open;
    std::unique_ptr<QMouseEvent> m_touch;
    QPointer<QObject> m_touched;
    bool m_touchMoved = false;
    bool m_cancelled = false;
    const QEvent* m_replayed = nullptr;
    QList<QPointer<QWidget>> m_held;
};

}  // namespace

void configureEnvironment()
{
    qputenv("QT_ANDROID_ENABLE_RIGHT_MOUSE_FROM_LONG_PRESS", "1");
    // The desktop pages need more room than a phone reports; tablets keep their own scale.
    const auto metrics = context().callObjectMethod("getResources", "()Landroid/content/res/Resources;").callObjectMethod("getConfiguration", "()Landroid/content/res/Configuration;");
    const int smallest = metrics.getField<jint>("smallestScreenWidthDp");
    if (smallest > 0 && smallest < 600) qputenv("QT_SCALE_FACTOR", "0.8");
    // The system picker returns content:// addresses, which FFmpeg and the library cannot open.
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
}

bool prepareTools(QString* error)
{
    const QJniObject info = context().callObjectMethod("getApplicationInfo", "()Landroid/content/pm/ApplicationInfo;");
    const QString libraries = info.getObjectField<jstring>("nativeLibraryDir").toString();
    const QString apk = info.getObjectField<jstring>("sourceDir").toString();
    const QString files = context().callObjectMethod("getFilesDir", "()Ljava/io/File;").callObjectMethod("getAbsolutePath", "()Ljava/lang/String;").toString();
    const QString tools = files + QStringLiteral("/tools");

    QFile bundled(QStringLiteral("assets:/tools.sha256"));
    const QByteArray wanted = bundled.open(QIODevice::ReadOnly) ? bundled.readAll().trimmed() : QByteArray();
    QFile stamp(tools + QStringLiteral("/installed"));
    if (wanted.isEmpty() || !stamp.open(QIODevice::ReadOnly) || stamp.readAll() != wanted) {
        stamp.close();
        QDir(tools).removeRecursively();
        QDir().mkpath(tools);
        const QString problem = QJniObject::callStaticObjectMethod(kHelper, "unpackAsset", "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
            context().object(), QJniObject::fromString(QStringLiteral("tools.zip")).object(), QJniObject::fromString(tools).object()).toString();
        if (!problem.isEmpty() || !stamp.open(QIODevice::WriteOnly) || stamp.write(wanted) != wanted.size()) {
            *error = problem.isEmpty() ? stamp.errorString() : problem;
            return false;
        }
    }

    // The native library folder changes with every installation, so the links are made at each start.
    const QString bin = tools + QStringLiteral("/bin");
    QDir().mkpath(bin);
    for (const char* name : {"ffmpeg", "ffprobe", "python", "qjs", "7z", "qpdf", "model3d"}) {
        // The 3D converter answers to the command line of Blender, which does not exist for Android.
        const QLatin1String command(qstrcmp(name, "model3d") == 0 ? "blender" : name);
        const QByteArray link = (bin + QLatin1Char('/') + command).toUtf8();
        const QByteArray target = (libraries + QStringLiteral("/lib") + QLatin1String(name) + QStringLiteral(".so")).toUtf8();
        ::unlink(link.constData());
        if (::symlink(target.constData(), link.constData()) != 0) {
            *error = QStringLiteral("Could not link %1.").arg(QLatin1String(name));
            return false;
        }
    }

    // Only programs started from here on read these; this process is already loaded.
    qputenv("PATH", (bin + QLatin1Char(':') + qEnvironmentVariable("PATH")).toUtf8());
    qputenv("LD_LIBRARY_PATH", (tools + QStringLiteral("/lib")).toUtf8());
    qputenv("PYTHONHOME", tools.toUtf8());
    qputenv("PYTHONPATH", (tools + QStringLiteral("/yt-dlp.zip")).toUtf8());
    qputenv("PYTHONDONTWRITEBYTECODE", "1");
    qputenv("SSL_CERT_FILE", (tools + QStringLiteral("/cert.pem")).toUtf8());
    qputenv("HOME", files.toUtf8());
    qputenv("TMPDIR", QDir::tempPath().toUtf8());
    qputenv("MEDIA_SUITE_TOOLS", tools.toUtf8());
    qputenv("MEDIA_SUITE_APK", apk.toUtf8());
    qputenv("MEDIA_SUITE_PACKAGE", context().callObjectMethod("getPackageName", "()Ljava/lang/String;").toString().toUtf8());

    // libmpv decodes with MediaCodec and plays through AudioTrack over JNI.
    if (void* codec = ::dlopen("libavcodec.so", RTLD_NOW)) {
        using SetJavaVm = int (*)(void*, void*);
        if (auto setJavaVm = reinterpret_cast<SetJavaVm>(::dlsym(codec, "av_jni_set_java_vm"))) setJavaVm(QJniEnvironment::javaVM(), nullptr);
    }
    return true;
}

void adaptInterface(QWidget& window, std::function<bool()> back)
{
    const QSize screen = window.screen()->availableSize();
    if (auto* main = qobject_cast<QMainWindow*>(&window)) PhoneLayout::fit(main, qMin(screen.width(), screen.height()));
    qApp->installEventFilter(new TouchInterface(&window, std::move(back)));
    QJniObject(context().object()).callMethod<void>("correctPopupTouches", "(F)V", jfloat(qApp->devicePixelRatio()));
    // Widgets built before the filter was installed.
    for (auto* area : window.findChildren<QAbstractScrollArea*>()) scrollByFinger(area->viewport());
}

bool hasStorageAccess()
{
    return QJniObject::callStaticMethod<jboolean>(kHelper, "hasStorageAccess", "(Landroid/content/Context;)Z", context().object());
}

void requestStorageAccess()
{
    QJniObject::callStaticMethod<void>(kHelper, "requestStorageAccess", "(Landroid/app/Activity;)V", context().object());
}

QString storageRoot()
{
    return QJniObject::callStaticObjectMethod(kHelper, "storageRoot", "()Ljava/lang/String;").toString();
}

QString downloadDirectory()
{
    return storageRoot() + QStringLiteral("/Download/Media Suite");
}

void setKeepAwake(bool on)
{
    QJniObject::callStaticMethod<void>(kHelper, "setKeepAwake", "(Landroid/app/Activity;Z)V", context().object(), jboolean(on));
}

void setBackgroundWork(const QString& text)
{
    if (!text.isEmpty()) QJniObject::callStaticMethod<void>(kHelper, "requestNotifications", "(Landroid/app/Activity;)V", context().object());
    QJniObject::callStaticMethod<void>("io/github/victorhmrod/mediasuite/JobsService", "update", "(Landroid/content/Context;Ljava/lang/String;)V",
                                       context().object(), QJniObject::fromString(text).object());
}

bool installPackage(const QString& path)
{
    return QJniObject::callStaticMethod<jboolean>(kHelper, "installPackage", "(Landroid/app/Activity;Ljava/lang/String;)Z",
                                                  context().object(), QJniObject::fromString(path).object());
}

bool supportsPictureInPicture()
{
    return QJniObject(context().object()).callMethod<jboolean>("supportsPictureInPicture", "()Z");
}

void setPictureInPictureHandlers(std::function<void(bool)> changed, std::function<void()> togglePlayback)
{
    pictureInPictureHandler = std::move(changed);
    togglePlaybackHandler = std::move(togglePlayback);
    QJniEnvironment().registerNativeMethods(kActivity, {
        {"pictureInPictureChanged", "(Z)V", reinterpret_cast<void*>(onPictureInPictureChanged)},
        {"togglePlayback", "()V", reinterpret_cast<void*>(onTogglePlayback)}});
}

void showPictureInPicture(double aspect, bool playing)
{
    QJniObject(context().object()).callMethod<void>("showPictureInPicture", "(DZ)V", jdouble(aspect), jboolean(playing));
}

void updatePictureInPicture(double aspect, bool playing)
{
    QJniObject(context().object()).callMethod<void>("updatePictureInPicture", "(DZ)V", jdouble(aspect), jboolean(playing));
}

bool openFile(const QString& path)
{
    return sendFile(path, false);
}

bool shareFile(const QString& path)
{
    return sendFile(path, true);
}

QString takeSharedLink()
{
    const QString text = QJniObject::callStaticObjectMethod(kActivity, "takeSharedText", "()Ljava/lang/String;").toString();
    // Apps often share a title together with the address.
    return QRegularExpression(QStringLiteral("https?://\\S+")).match(text).captured();
}

}  // namespace androidsupport
