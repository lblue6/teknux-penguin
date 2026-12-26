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

    auto* root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(18, 16, 18, 16);
    root_layout->setSpacing(10);

    auto* top_row = new QHBoxLayout();
    auto* text_col = new QVBoxLayout();
    text_col->setSpacing(4);

    title_label_ = new QLabel("Select a TeknoParrot game", this);
    QFont title_font = title_label_->font();
    title_font.setPointSize(17);
    title_font.setBold(true);
    title_label_->setFont(title_font);

    subtitle_label_ = new QLabel("Linux / SteamOS Arcade Library", this);
    subtitle_label_->setObjectName("MutedLabel");

    amd_badge_ = new QLabel("AMD: UNKNOWN", this);
    amd_badge_->setAlignment(Qt::AlignRight | Qt::AlignTop);
    amd_badge_->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);

    text_col->addWidget(title_label_);
    text_col->addWidget(subtitle_label_);
    top_row->addLayout(text_col, 1);
    top_row->addWidget(amd_badge_, 0, Qt::AlignTop);

    notes_label_ = new QLabel("Choose a title from the library to view GPU compatibility and launch options.", this);
    notes_label_->setWordWrap(true);
    notes_label_->setObjectName("MutedLabel");

    auto* action_row = new QHBoxLayout();
    action_row->setSpacing(10);

    play_btn_ = new QPushButton("Play", this);
    play_btn_->setObjectName("PlayButton");

    test_btn_ = new QPushButton("Test Menu", this);

    steam_btn_ = new QPushButton("+ Add to Steam", this);
    steam_btn_->setObjectName("SteamButton");

    action_row->addWidget(play_btn_);
    action_row->addWidget(test_btn_);
    action_row->addWidget(steam_btn_);
    action_row->addStretch(1);

    root_layout->addLayout(top_row);
    root_layout->addWidget(notes_label_);
    root_layout->addLayout(action_row);

    connect(play_btn_, &QPushButton::clicked, this, [this]() {
        if (!current_game_id_.isEmpty()) {
            emit play_requested(current_game_id_);
        }
    });
    connect(test_btn_, &QPushButton::clicked, this, [this]() {
        if (!current_game_id_.isEmpty()) {
            emit test_menu_requested(current_game_id_);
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
    const QString year = game.release_year.empty() ? "N/A" : QString::fromStdString(game.release_year);
    subtitle_label_->setText(QString("%1  •  %2  •  %3")
        .arg(platform, QString::fromStdString(game.emulator_type), year));

    const QString amd = QString::fromStdString(core::gpu_compat_to_string(game.amd));
    amd_badge_->setText("AMD: " + amd);
    if (game.amd == core::GpuCompat::Ok) {
        amd_badge_->setStyleSheet(QString("color: %1; font-weight: 700;").arg(BrandPalette::kStatusOk));
    } else if (game.amd == core::GpuCompat::HasIssues) {
        amd_badge_->setStyleSheet(QString("color: %1; font-weight: 700;").arg(BrandPalette::kStatusWarn));
    } else if (game.amd == core::GpuCompat::No) {
        amd_badge_->setStyleSheet(QString("color: %1; font-weight: 700;").arg(BrandPalette::kStatusError));
    } else {
        amd_badge_->setStyleSheet(QString("color: %1; font-weight: 600;").arg(BrandPalette::kTextMuted));
    }

    if (!game.amd_issues.empty()) {
        notes_label_->setText("AMD Note: " + QString::fromStdString(game.amd_issues));
    } else if (!game.general_issues.empty()) {
        notes_label_->setText(QString::fromStdString(game.general_issues));
    } else {
        notes_label_->setText("Executable: " + QString::fromStdString(game.executable_name));
    }
}

} // namespace parrotlichii::ui
