#pragma once

#include <QDialog>
#include <QObject>
#include <QProcess>
#include <QPushButton>
#include <QString>
#include <QTimer>
#include <cstdint>

namespace parrotlichii::ui {

/// Themed Teknux Penguin pause & exit confirmation dialog shown over any
/// running game when the user presses L1 + R1 on Steam Deck (or Esc).
class PauseExitDialog final : public QDialog {
    Q_OBJECT

public:
    explicit PauseExitDialog(const QString& game_title, int js_fd = -1, QWidget* parent = nullptr);

    [[nodiscard]] uint32_t button_state() const { return btn_state_; }

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void set_selected_index(int index);
    void poll_gamepad();

    int selected_index_ = 1; // 0 = Exit Game, 1 = Cancel (safe default)
    int js_fd_ = -1;
    uint32_t btn_state_ = 0;
    uint32_t prev_btn_state_ = 0;
    int16_t stick_x_ = 0;
    int16_t hat_x_ = 0;
    QPushButton* exit_btn_ = nullptr;
    QPushButton* cancel_btn_ = nullptr;
    QTimer* pad_timer_ = nullptr;
};

/// Monitors /dev/input/js0 while any game QProcess is running. On L1 + R1,
/// suspends the game process group (SIGSTOP), opens PauseExitDialog, and
/// either resumes (SIGCONT) or cleanly terminates the game.
class GameSessionMonitor final : public QObject {
    Q_OBJECT

public:
    GameSessionMonitor(QProcess* process, const QString& game_title, QObject* parent = nullptr);
    ~GameSessionMonitor() override;

private:
    void poll_trigger();
    void open_pause_dialog();
    void signal_process_group(int sig) const;

    QProcess* process_ = nullptr;
    QString game_title_;
    QTimer* poll_timer_ = nullptr;
    int js_fd_ = -1;
    uint32_t btn_state_ = 0;
    bool combo_latched_ = false;
    bool dialog_open_ = false;
};

} // namespace parrotlichii::ui
