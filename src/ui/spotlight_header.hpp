#pragma once

#include "core/game_entry.hpp"

#include <QFrame>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>

namespace parrotlichii::ui {

/// Spotlight Hero Header displaying the selected arcade game over the
/// Teknux Penguin arcade banner artwork, with badges and primary actions.
class SpotlightHeader final : public QFrame {
    Q_OBJECT

public:
    explicit SpotlightHeader(QWidget* parent = nullptr);

    void set_game(const core::GameEntry& game);

    /// Highlights one of the top action buttons (0=Play, 1=Setting, 2=Add to Steam, -1=none)
    /// for Steam Deck D-Pad / Stick navigation.
    void set_gamepad_focus(int action_index);

    /// Invokes the specified action button (0=Play, 1=Setting, 2=Add to Steam).
    void trigger_action(int action_index);

signals:
    void play_requested(const QString& game_id);
    void settings_requested();
    void add_to_steam_requested(const QString& game_id);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QString current_game_id_;
    QPixmap banner_pixmap_;
    QLabel* title_label_ = nullptr;
    QLabel* platform_badge_ = nullptr;
    QLabel* runner_badge_ = nullptr;
    QLabel* amd_badge_ = nullptr;
    QPushButton* play_btn_ = nullptr;
    QPushButton* setting_btn_ = nullptr;
    QPushButton* steam_btn_ = nullptr;
};

} // namespace parrotlichii::ui
