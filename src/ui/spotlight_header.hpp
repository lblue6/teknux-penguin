#pragma once

#include "core/game_entry.hpp"

#include <QFrame>
#include <QLabel>
#include <QPushButton>

namespace parrotlichii::ui {

/// Spotlight Hero Header displaying the selected arcade game,
/// platform/runner/AMD badges, and primary actions matching the Teknux Penguin layout.
class SpotlightHeader final : public QFrame {
    Q_OBJECT

public:
    explicit SpotlightHeader(QWidget* parent = nullptr);

    void set_game(const core::GameEntry& game);

signals:
    void play_requested(const QString& game_id);
    void add_to_steam_requested(const QString& game_id);

private:
    QString current_game_id_;
    QLabel* title_label_ = nullptr;
    QLabel* platform_badge_ = nullptr;
    QLabel* runner_badge_ = nullptr;
    QLabel* amd_badge_ = nullptr;
    QPushButton* play_btn_ = nullptr;
    QPushButton* setting_btn_ = nullptr;
    QPushButton* steam_btn_ = nullptr;
};

} // namespace parrotlichii::ui
