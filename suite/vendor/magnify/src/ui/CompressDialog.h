#pragma once

#include <QDialog>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

#include "engines/IMediaEngine.h"

QT_BEGIN_NAMESPACE
class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QTableWidget;
QT_END_NAMESPACE

namespace magnify::ui {

// "Compress to size": pick a maximum file size for one or more videos and see,
// before starting, the resolution and quality each one will get. Encoding is
// done by the FFmpeg engine (see engines/ffmpeg/SizeTarget.h).
class CompressDialog : public QDialog {
    Q_OBJECT
public:
    explicit CompressDialog(const QStringList &files, QWidget *parent = nullptr);

    // Files that need compressing and can reach the size; the rest are explained in the list.
    QStringList filesToCompress() const;
    QVariantMap parameters() const;

private:
    struct Item {
        QString path;
        magnify::engines::MediaProbeResult probe;
        bool compress = false;
    };

    void updatePlans();
    void chooseTrim();

    QVector<Item> m_items;
    QTableWidget *m_table = nullptr;
    QDoubleSpinBox *m_size = nullptr;
    QCheckBox *m_removeAudio = nullptr;
    QLabel *m_trimLabel = nullptr;
    QPushButton *m_start = nullptr;
    QVector<QPushButton *> m_sizeButtons;
    QVariantMap m_trim; // trimStart/trimEnd, empty = whole video
};

} // namespace magnify::ui
