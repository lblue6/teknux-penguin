#include "ui/settings_dialog.hpp"

#include "ui/theme.hpp"

#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace parrotlichii::ui {

SettingsDialog::SettingsDialog(const core::AppSettings& current, QWidget* parent)
    : QDialog(parent),
      settings_(current) {
    setWindowTitle("Teknux Penguin — Setting");
    setModal(true);
    setMinimumWidth(520);
    setStyleSheet(QString(R"(
        QDialog {
            background-color: %1;
            color: %2;
        }
        QFrame#SettingsCard {
            background-color: %3;
            border: 1px solid %4;
            border-radius: 10px;
        }
        QLabel#SectionTitle {
            color: %2;
            font-size: 14px;
            font-weight: 700;
        }
        QLabel#HintLabel {
            color: %5;
            font-size: 12px;
        }
        QCheckBox {
            color: %2;
            font-size: 13px;
            font-weight: 600;
            spacing: 8px;
        }
        QCheckBox::indicator {
            width: 18px;
            height: 18px;
            border-radius: 4px;
            border: 1px solid %4;
            background: %1;
        }
        QCheckBox::indicator:checked {
            background: %6;
            border-color: %6;
        }
    )").arg(BrandPalette::kBackground,
            BrandPalette::kTextPrimary,
            BrandPalette::kSurface,
            BrandPalette::kBorder,
            BrandPalette::kTextMuted,
            BrandPalette::kParrotBlue));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 16, 16, 16);
    root->setSpacing(12);

    // Top red brand bar
    auto* top_bar = new QFrame(this);
    top_bar->setFixedHeight(4);
    top_bar->setStyleSheet(QString("background: %1; border-radius: 2px;").arg(BrandPalette::kTeknoRed));
    root->addWidget(top_bar);

    auto* heading = new QLabel("TEKNUX PENGUIN — SETTING", this);
    heading->setStyleSheet(QString("color: %1; font-size: 16px; font-weight: 800; letter-spacing: 0.6px;")
        .arg(BrandPalette::kTextPrimary));
    root->addWidget(heading);

    // Arcade Credit Mode section
    auto* credit_card = new QFrame(this);
    credit_card->setObjectName("SettingsCard");
    auto* credit_layout = new QVBoxLayout(credit_card);
    credit_layout->setContentsMargins(14, 12, 14, 12);
    credit_layout->setSpacing(6);

    auto* credit_title = new QLabel("Arcade Credits", credit_card);
    credit_title->setObjectName("SectionTitle");

    free_play_check_ = new QCheckBox("Enable Free Play Mode", credit_card);
    free_play_check_->setChecked(settings_.free_play);

    auto* credit_hint = new QLabel(
        "When OFF (default), games use the numeric credit counter. Press View / Back on the "
        "Steam Deck controller (or key 5 on keyboard) to insert credits and Start to play.",
        credit_card);
    credit_hint->setObjectName("HintLabel");
    credit_hint->setWordWrap(true);

    credit_layout->addWidget(credit_title);
    credit_layout->addWidget(free_play_check_);
    credit_layout->addWidget(credit_hint);
    root->addWidget(credit_card);

    // Directories section (BIOS & Profiles)
    auto* paths_card = new QFrame(this);
    paths_card->setObjectName("SettingsCard");
    auto* paths_layout = new QVBoxLayout(paths_card);
    paths_layout->setContentsMargins(14, 12, 14, 12);
    paths_layout->setSpacing(8);

    auto* paths_title = new QLabel("BIOS & Profiles", paths_card);
    paths_title->setObjectName("SectionTitle");
    paths_layout->addWidget(paths_title);

    auto* bios_row = new QHBoxLayout();
    bios_dir_edit_ = new QLineEdit(QString::fromStdString(settings_.bios_dir), paths_card);
    bios_dir_edit_->setPlaceholderText("BIOS / EmuMediaBoard folder (optional)");
    auto* bios_browse = new QPushButton("Browse...", paths_card);
    bios_browse->setObjectName("SettingButton");
    bios_row->addWidget(bios_dir_edit_, 1);
    bios_row->addWidget(bios_browse);
    paths_layout->addLayout(bios_row);

    auto* tp_row = new QHBoxLayout();
    tp_root_edit_ = new QLineEdit(QString::fromStdString(settings_.teknoparrot_root), paths_card);
    tp_root_edit_->setPlaceholderText("TeknoParrot profiles folder (optional)");
    auto* tp_browse = new QPushButton("Browse...", paths_card);
    tp_browse->setObjectName("SettingButton");
    tp_row->addWidget(tp_root_edit_, 1);
    tp_row->addWidget(tp_browse);
    paths_layout->addLayout(tp_row);

    root->addWidget(paths_card);

    // Bottom action row
    auto* btn_row = new QHBoxLayout();
    btn_row->addStretch(1);

    auto* cancel_btn = new QPushButton("Cancel", this);
    cancel_btn->setObjectName("SettingButton");
    auto* save_btn = new QPushButton("Save", this);
    save_btn->setObjectName("SteamButton");

    btn_row->addWidget(cancel_btn);
    btn_row->addWidget(save_btn);
    root->addLayout(btn_row);

    // Bottom blue brand bar
    auto* bot_bar = new QFrame(this);
    bot_bar->setFixedHeight(3);
    bot_bar->setStyleSheet(QString("background: %1; border-radius: 2px;").arg(BrandPalette::kParrotBlue));
    root->addWidget(bot_bar);

    connect(bios_browse, &QPushButton::clicked, this, [this]() {
        const QString dir = QFileDialog::getExistingDirectory(
            this, "Select BIOS / EmuMediaBoard Folder", bios_dir_edit_->text());
        if (!dir.isEmpty()) {
            bios_dir_edit_->setText(dir);
        }
    });
    connect(tp_browse, &QPushButton::clicked, this, [this]() {
        const QString dir = QFileDialog::getExistingDirectory(
            this, "Select TeknoParrot Profiles Folder", tp_root_edit_->text());
        if (!dir.isEmpty()) {
            tp_root_edit_->setText(dir);
        }
    });
    connect(cancel_btn, &QPushButton::clicked, this, &QDialog::reject);
    connect(save_btn, &QPushButton::clicked, this, &QDialog::accept);
}

core::AppSettings SettingsDialog::result_settings() const {
    core::AppSettings updated = settings_;
    updated.free_play = free_play_check_ ? free_play_check_->isChecked() : false;
    if (bios_dir_edit_) {
        updated.bios_dir = bios_dir_edit_->text().trimmed().toStdString();
    }
    if (tp_root_edit_) {
        updated.teknoparrot_root = tp_root_edit_->text().trimmed().toStdString();
    }
    return updated;
}

} // namespace parrotlichii::ui
