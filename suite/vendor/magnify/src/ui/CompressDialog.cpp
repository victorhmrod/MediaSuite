#include "CompressDialog.h"

#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QCoreApplication>
#include <QSettings>
#include <QTableWidget>
#include <QTime>
#include <QVBoxLayout>
#include <cmath>

#include "TrimDialog.h"
#include "engines/ffmpeg/FFprobe.h"
#include "engines/ffmpeg/SizeTarget.h"

using magnify::engines::ffmpeg::FFprobe;
using magnify::engines::ffmpeg::planForSize;
using magnify::engines::ffmpeg::sizeLabel;

namespace magnify::ui {

namespace {
QString clock(double seconds) {
    const int total = qMax(0, static_cast<int>(seconds));
    return QTime(0, 0).addSecs(total).toString(total >= 3600 ? QStringLiteral("h:mm:ss") : QStringLiteral("m:ss"));
}
} // namespace

CompressDialog::CompressDialog(const QStringList &files, QWidget *parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Compress to size"));
    setModal(true);
    setMinimumWidth(720);

    for (const QString &file : files) m_items.append({file, FFprobe::probe(file)});

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(14);

    auto *hint = new QLabel(QStringLiteral("Choose the largest size the video may have. The best resolution and quality that fit are picked for you."), this);
    hint->setProperty("muted", true);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto *sizes = new QHBoxLayout();
    sizes->setSpacing(8);
    const QVector<QPair<QString, double>> presets{{QStringLiteral("8 MB"), 8}, {QStringLiteral("10 MB (Discord)"), 10},
                                                  {QStringLiteral("25 MB"), 25}, {QStringLiteral("50 MB"), 50},
                                                  {QStringLiteral("100 MB"), 100}};
    m_size = new QDoubleSpinBox(this);
    m_size->setObjectName(QStringLiteral("compressSize"));
    m_size->setRange(0.5, 10000);
    m_size->setDecimals(1);
    m_size->setSuffix(QStringLiteral(" MB"));
    m_size->setValue(QSettings(QStringLiteral("MediaSuite"), QCoreApplication::applicationName()).value(QStringLiteral("compress/megabytes"), 8.0).toDouble());
    for (const auto &[label, megabytes] : presets) {
        auto *button = new QPushButton(label, this);
        button->setCheckable(true);
        button->setAutoDefault(false);
        button->setProperty("megabytes", megabytes);
        // The box is the single source of truth; updatePlans() marks the matching button.
        connect(button, &QPushButton::clicked, this, [this, value = megabytes] {
            m_size->setValue(value);
            updatePlans();
        });
        m_sizeButtons.append(button);
        sizes->addWidget(button);
    }
    sizes->addSpacing(8);
    sizes->addWidget(m_size);
    sizes->addStretch(1);
    layout->addLayout(sizes);

    m_table = new QTableWidget(int(m_items.size()), 3, this);
    m_table->setObjectName(QStringLiteral("compressPlans"));
    m_table->setHorizontalHeaderLabels({QStringLiteral("Video"), QStringLiteral("Now"), QStringLiteral("Result")});
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->setColumnWidth(1, 170);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionMode(QAbstractItemView::NoSelection);
    m_table->setFocusPolicy(Qt::NoFocus);
    m_table->setShowGrid(false);
    m_table->setWordWrap(true);
    m_table->setMinimumHeight(m_items.size() > 1 ? 220 : 110);
    for (int row = 0; row < m_items.size(); ++row) {
        const Item &item = m_items[row];
        auto *name = new QTableWidgetItem(QFileInfo(item.path).fileName());
        name->setToolTip(item.path);
        m_table->setItem(row, 0, name);
        m_table->setItem(row, 1, new QTableWidgetItem(QStringLiteral("%1 MB, %2").arg(QFileInfo(item.path).size() / 1e6, 0, 'f', 1).arg(clock(item.probe.durationSeconds))));
        m_table->setItem(row, 2, new QTableWidgetItem());
    }
    layout->addWidget(m_table, 1);

    auto *options = new QHBoxLayout();
    m_removeAudio = new QCheckBox(QStringLiteral("Remove sound"), this);
    m_removeAudio->setObjectName(QStringLiteral("compressRemoveAudio"));
    options->addWidget(m_removeAudio);
    if (m_items.size() == 1 && m_items.first().probe.durationSeconds >= 2) {
        options->addSpacing(20);
        auto *trim = new QPushButton(QStringLiteral("Trim"), this);
        trim->setAutoDefault(false);
        connect(trim, &QPushButton::clicked, this, &CompressDialog::chooseTrim);
        options->addWidget(trim);
        m_trimLabel = new QLabel(QStringLiteral("Whole video"), this);
        m_trimLabel->setProperty("muted", true);
        options->addWidget(m_trimLabel);
    }
    options->addStretch(1);
    auto *cancel = new QPushButton(QStringLiteral("Cancel"), this);
    cancel->setAutoDefault(false);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    options->addWidget(cancel);
    m_start = new QPushButton(QStringLiteral("Compress"), this);
    m_start->setObjectName(QStringLiteral("compressStart"));
    m_start->setProperty("variant", QStringLiteral("primary"));
    m_start->setDefault(true);
    connect(m_start, &QPushButton::clicked, this, [this] {
        QSettings(QStringLiteral("MediaSuite"), QCoreApplication::applicationName()).setValue(QStringLiteral("compress/megabytes"), m_size->value());
        accept();
    });
    options->addWidget(m_start);
    layout->addLayout(options);

    connect(m_size, &QDoubleSpinBox::valueChanged, this, &CompressDialog::updatePlans);
    connect(m_removeAudio, &QCheckBox::toggled, this, &CompressDialog::updatePlans);
    updatePlans();
}

QStringList CompressDialog::filesToCompress() const {
    QStringList files;
    for (const Item &item : m_items)
        if (item.compress) files << item.path;
    return files;
}

QVariantMap CompressDialog::parameters() const {
    QVariantMap parameters = m_trim;
    parameters.insert(QStringLiteral("targetSizeBytes"), qRound64(m_size->value() * 1'000'000));
    if (m_removeAudio->isChecked()) parameters.insert(QStringLiteral("removeAudio"), true);
    return parameters;
}

void CompressDialog::updatePlans() {
    for (auto *button : std::as_const(m_sizeButtons))
        button->setChecked(qFuzzyCompare(button->property("megabytes").toDouble(), m_size->value()));

    const QVariantMap options = parameters();
    const qint64 target = options.value(QStringLiteral("targetSizeBytes")).toLongLong();
    int count = 0;
    for (int row = 0; row < m_items.size(); ++row) {
        Item &item = m_items[row];
        QString text;
        const auto plan = planForSize(item.probe, options);
        item.compress = false;
        if (!plan.error.isEmpty()) {
            text = plan.error;
        } else if (QFileInfo(item.path).size() <= target && m_trim.isEmpty() && !m_removeAudio->isChecked()) {
            text = QStringLiteral("Already under %1").arg(sizeLabel(target));
        } else {
            item.compress = true;
            ++count;
            text = QStringLiteral("%1p, %2 quality").arg(plan.shortSide).arg(plan.quality());
            if (plan.quality() == QStringLiteral("low")) text += QStringLiteral(". A larger size or a trim looks better.");
        }
        m_table->item(row, 2)->setText(text);
    }
    m_table->resizeRowsToContents();
    m_start->setEnabled(count > 0);
    m_start->setText(count > 1 ? QStringLiteral("Compress %1 videos").arg(count) : QStringLiteral("Compress"));
}

void CompressDialog::chooseTrim() {
    const Item &item = m_items.first();
    TrimDialog dialog(item.path, this);
    if (dialog.exec() != QDialog::Accepted) return;
    m_trim.clear();
    const double start = dialog.startSeconds();
    const double end = dialog.endSeconds();
    if (start > 0) m_trim.insert(QStringLiteral("trimStart"), start);
    // The picker works in whole seconds; its last one means "to the end".
    if (end < std::floor(item.probe.durationSeconds)) m_trim.insert(QStringLiteral("trimEnd"), end);
    m_trimLabel->setText(m_trim.isEmpty() ? QStringLiteral("Whole video")
                                          : QStringLiteral("%1 to %2").arg(clock(start), clock(end)));
    updatePlans();
}

} // namespace magnify::ui
