#include "ui/spotlight_header.hpp"

#include "ui/theme.hpp"

#include <QFont>
#include <QHBoxLayout>
#include <QSizePolicy>
#include <QVBoxLayout>

namespace parrotlichii::ui {

SpotlightHeader::SpotlightHeader(QWidget* parent)
    : QFrame(parent) {
    setObjectName("SpotlightCard");
    setMinimumHeight(180);

    auto* root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(24, 24, 24, 20);
    root_layout->setSpacing(10);
    root_layout->addStretch(1);

    title_label_ = new QLabel("Select a TeknoParrot game", this);
    QFont title_font = title_label_->font();
    title_font.setPointSize(20);
    title_font.setBold(true);
    title_label_->setFont(title_font);
    title_label_->setStyleSheet(QString("color: %1;").arg(BrandPalette::kTextPrimary));

    // Pill badges row (Platform, Runner, AMD status)
    auto* badge_row = new QHBoxLayout();
    badge_row->setSpacing(8);

    const QString pill_base =
        "border-radius: 10px; padding: 3px 10px; font-size: 11px; font-weight: 600;";

    platform_badge_ = new QLabel("Arcade PC", this);
    platform_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
        .arg(BrandPalette::kSurfaceAlt, BrandPalette::kTextMuted, pill_base));

    runner_badge_ = new QLabel("TeknoParrot", this);
    runner_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
        .arg(BrandPalette::kSurfaceAlt, BrandPalette::kTextPrimary, pill_base));

    amd_badge_ = new QLabel("AMD: OK", this);
    amd_badge_->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    amd_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
        .arg(BrandPalette::kParrotBlue, BrandPalette::kTextPrimary, pill_base));

    badge_row->addWidget(platform_badge_);
    badge_row->addWidget(runner_badge_);
    badge_row->addWidget(amd_badge_);
    badge_row->addStretch(1);

    // Primary action row: Play, Setting (placeholder, inactive), + Add to Steam
    auto* action_row = new QHBoxLayout();
    action_row->setSpacing(10);

    play_btn_ = new QPushButton("▶  Play", this);
    play_btn_->setObjectName("PlayButton");

    setting_btn_ = new QPushButton("Setting", this);
    setting_btn_->setObjectName("SettingButton");
    setting_btn_->setFont(play_btn_->font());
    // Intentionally inactive placeholder until BIOS and Steam Deck controls move inside.
    setting_btn_->setEnabled(false);

    steam_btn_ = new QPushButton("+ Add to Steam", this);
    steam_btn_->setObjectName("SteamButton");

    action_row->addWidget(play_btn_);
    action_row->addWidget(setting_btn_);
    action_row->addWidget(steam_btn_);
    action_row->addStretch(1);

    root_layout->addWidget(title_label_);
    root_layout->addLayout(badge_row);
    root_layout->addSpacing(4);
    root_layout->addLayout(action_row);

    connect(play_btn_, &QPushButton::clicked, this, [this]() {
        if (!current_game_id_.isEmpty()) {
            emit play_requested(current_game_id_);
        }
    });
    connect(steam_btn_, &QPushButton::clicked, this, [this]() {
        if (!current_game_id_.isEmpty()) {
            emit add_to_steam_requested(current_game_id_);
        }
    });
}

void SpotlightHeader::set_game(const core::GameEntry& game) {
    current_game_id_ = QString::fromStdString(game.id);
    title_label_->setText(QString::fromStdString(game.display_name));

    const QString platform = game.platform.empty() ? "Arcade PC" : QString::fromStdString(game.platform);
    platform_badge_->setText(platform);
    runner_badge_->setText(QString::fromStdString(game.emulator_type));

    const QString pill_base =
        "border-radius: 10px; padding: 3px 10px; font-size: 11px; font-weight: 700;";
    const QString amd = QString::fromStdString(core::gpu_compat_to_string(game.amd));
    amd_badge_->setText("AMD: " + amd);
    if (game.amd == core::GpuCompat::Ok) {
        amd_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
            .arg(BrandPalette::kParrotBlue, BrandPalette::kTextPrimary, pill_base));
    } else if (game.amd == core::GpuCompat::HasIssues) {
        amd_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
            .arg(BrandPalette::kSurfaceAlt, BrandPalette::kStatusWarn, pill_base));
    } else if (game.amd == core::GpuCompat::No) {
        amd_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
            .arg(BrandPalette::kTeknoRedDark, BrandPalette::kTextPrimary, pill_base));
    } else {
        amd_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
            .arg(BrandPalette::kSurfaceAlt, BrandPalette::kTextMuted, pill_base));
    }
}

} // namespace parrotlichii::ui
