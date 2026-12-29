#pragma once

#include "core/app_settings.hpp"

#include <QCheckBox>
#include <QDialog>
#include <QLineEdit>

namespace parrotlichii::ui {

/// Themed Teknux Penguin settings dialog hosting arcade credit mode (Free Play
/// toggle) and optional BIOS / profile directory preferences.
class SettingsDialog final : public QDialog {
    Q_OBJECT

public:
    explicit SettingsDialog(const core::AppSettings& current, QWidget* parent = nullptr);

    [[nodiscard]] core::AppSettings result_settings() const;

private:
    core::AppSettings settings_;
    QCheckBox* free_play_check_ = nullptr;
    QLineEdit* bios_dir_edit_ = nullptr;
    QLineEdit* tp_root_edit_ = nullptr;
};

} // namespace parrotlichii::ui
