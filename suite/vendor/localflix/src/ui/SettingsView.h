#pragma once

#include "ApplicationController.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QSlider;
class QSpinBox;
class QVBoxLayout;

namespace lf::ui {

class Toast;

// Persistent application settings. Every control writes through to the
// SettingsManager immediately; nothing needs an "Apply" button.
class SettingsView : public QWidget {
    Q_OBJECT
public:
    SettingsView(ApplicationController& app, const QString& engineInfo, Toast* toast, QWidget* parent = nullptr);

    // Puts a group of settings made elsewhere above the last one, About.
    void addGroup(QWidget* group);

signals:
    void updateAvailable(QString version);
    void installUpdateRequested(QString installer);

protected:
    void showEvent(QShowEvent* event) override;

private:
    void load();
    void updateAbout();
    void updateDependentControls();

    ApplicationController& m_app;
    QString m_engineInfo;
    Toast* m_toast;
    QVBoxLayout* m_groups;
    bool m_loading = false;

    QCheckBox* m_autoPlay;
    QSpinBox* m_countdown;
    QCheckBox* m_resume;
    QCheckBox* m_skipCompleted;
    QCheckBox* m_autoSkipIntro;
    QCheckBox* m_autoSkipEnding;
    QLineEdit* m_audioLang;
    QLineEdit* m_subLang;
    QSlider* m_volumeSlider;
    QSpinBox* m_volumeSpin;
    QComboBox* m_speed;
    QComboBox* m_fullscreen;
    QLineEdit* m_importDir;
    QLabel* m_verifyStatus;
    QLabel* m_about;
};

}  // namespace lf::ui
