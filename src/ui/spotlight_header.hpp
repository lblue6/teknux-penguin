#pragma once

#include "core/game_entry.hpp"

#include <QFrame>
#include <QLabel>
#include <QPushButton>

namespace parrotlichii::ui {

/// Lichii-inspired Spotlight Hero Header displaying the selected arcade game,
/// AMD/SteamOS compatibility status, and quick-launch actions.
class SpotlightHeader final : public QFrame {
    Q_OBJECT

public:
    explicit SpotlightHeader(QWidget* parent = nullptr);

    void set_game(const core::GameEntry& game);

signals:
    void play_requested(const QString& game_id);
    void test_menu_requested(const QString& game_id);
    void add_to_steam_requested(const QString& game_id);

private:
    QString current_game_id_;
    QLabel* title_label_ = nullptr;
    QLabel* subtitle_label_ = nullptr;
    QLabel* amd_badge_ = nullptr;
    QLabel* notes_label_ = nullptr;
    QPushButton* play_btn_ = nullptr;
    QPushButton* test_btn_ = nullptr;
    QPushButton* steam_btn_ = nullptr;
};

} // namespace parrotlichii::ui
