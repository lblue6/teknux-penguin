#include "ui/pause_exit_dialog.hpp"

#include "ui/theme.hpp"

#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QScreen>
#include <QVBoxLayout>

#ifdef __linux__
#include <fcntl.h>
#include <linux/joystick.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace parrotlichii::ui {

namespace {

constexpr int kDialogWidth = 440;
constexpr int kDialogHeight = 215;

// Standard Steam Deck / Xbox Linux joystick button indices.
constexpr uint32_t kBtnA  = (1u << 0);
constexpr uint32_t kBtnB  = (1u << 1);
constexpr uint32_t kBtnL1 = (1u << 4);
constexpr uint32_t kBtnR1 = (1u << 5);

} // namespace

PauseExitDialog::PauseExitDialog(const QString& game_title, int js_fd, QWidget* parent)
    : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
      js_fd_(js_fd) {
    setModal(true);
    setFixedSize(kDialogWidth, kDialogHeight);
    setAttribute(Qt::WA_ShowWithoutActivating, false);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 16);
    root->setSpacing(10);

    // Top red brand bar
    auto* top_bar = new QFrame(this);
    top_bar->setFixedHeight(4);
    top_bar->setStyleSheet(QString("background: %1; border-radius: 2px;").arg(BrandPalette::kTeknoRed));
    root->addWidget(top_bar);

    auto* title_lbl = new QLabel("TEKNUX PENGUIN", this);
    title_lbl->setAlignment(Qt::AlignCenter);
    title_lbl->setStyleSheet(QString(
        "color: %1; font-size: 20px; font-weight: 800; letter-spacing: 0.8px; background: transparent;")
        .arg(BrandPalette::kTextPrimary));
    root->addWidget(title_lbl);

    auto* body_lbl = new QLabel(QString("Game Paused\nExit %1?").arg(game_title), this);
    body_lbl->setAlignment(Qt::AlignCenter);
    body_lbl->setWordWrap(true);
    body_lbl->setStyleSheet(QString(
        "color: %1; font-size: 14px; font-weight: 600; background: transparent;")
        .arg(BrandPalette::kTextMuted));
    root->addWidget(body_lbl, 1);

    auto* btn_row = new QHBoxLayout();
    btn_row->setSpacing(14);

    exit_btn_ = new QPushButton("Exit Game", this);
    exit_btn_->setFixedHeight(44);
    exit_btn_->setCursor(Qt::PointingHandCursor);

    cancel_btn_ = new QPushButton("Cancel", this);
    cancel_btn_->setFixedHeight(44);
    cancel_btn_->setCursor(Qt::PointingHandCursor);

    btn_row->addWidget(exit_btn_, 1);
    btn_row->addWidget(cancel_btn_, 1);
    root->addLayout(btn_row);

    // Bottom blue brand bar
    auto* bot_bar = new QFrame(this);
    bot_bar->setFixedHeight(3);
    bot_bar->setStyleSheet(QString("background: %1; border-radius: 2px;").arg(BrandPalette::kParrotBlue));
    root->addWidget(bot_bar);

    connect(exit_btn_, &QPushButton::clicked, this, &QDialog::accept);
    connect(cancel_btn_, &QPushButton::clicked, this, &QDialog::reject);

    // Center on primary screen so it sits cleanly over fullscreen games.
    if (const QScreen* screen = QApplication::primaryScreen()) {
        const QRect geom = screen->geometry();
        move(geom.x() + (geom.width() - width()) / 2,
             geom.y() + (geom.height() - height()) / 2);
    }

    set_selected_index(1); // Default to Cancel for safety

    // Drain any buffered joystick events so holding L1+R1 doesn't trigger confirm.
    btn_state_ = kBtnL1 | kBtnR1;
    prev_btn_state_ = btn_state_;

    pad_timer_ = new QTimer(this);
    connect(pad_timer_, &QTimer::timeout, this, &PauseExitDialog::poll_gamepad);
    pad_timer_->start(16);
}

void PauseExitDialog::set_selected_index(int index) {
    selected_index_ = (index == 0) ? 0 : 1;

    const QString exit_style = QString(
        "QPushButton { background: %1; color: %2; border: 2px solid %3; "
        "border-radius: 8px; font-size: 14px; font-weight: 700; }"
        "QPushButton:hover { background: %4; }")
        .arg(selected_index_ == 0 ? BrandPalette::kTeknoRedHover : BrandPalette::kTeknoRed,
             BrandPalette::kTextPrimary,
             selected_index_ == 0 ? BrandPalette::kTextPrimary : BrandPalette::kTeknoRed,
             BrandPalette::kTeknoRedHover);

    const QString cancel_style = QString(
        "QPushButton { background: %1; color: %2; border: 2px solid %3; "
        "border-radius: 8px; font-size: 14px; font-weight: 700; }"
        "QPushButton:hover { background: %4; }")
        .arg(selected_index_ == 1 ? BrandPalette::kParrotBlueHover : BrandPalette::kParrotBlue,
             BrandPalette::kTextPrimary,
             selected_index_ == 1 ? BrandPalette::kTextPrimary : BrandPalette::kParrotBlue,
             BrandPalette::kParrotBlueHover);

    if (exit_btn_) {
        exit_btn_->setStyleSheet(exit_style);
    }
    if (cancel_btn_) {
        cancel_btn_->setStyleSheet(cancel_style);
    }
}

void PauseExitDialog::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
        case Qt::Key_Left:
        case Qt::Key_A:
            set_selected_index(0);
            return;
        case Qt::Key_Right:
        case Qt::Key_D:
            set_selected_index(1);
            return;
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Space:
            if (selected_index_ == 0) {
                accept();
            } else {
                reject();
            }
            return;
        case Qt::Key_Escape:
            reject();
            return;
        default:
            QDialog::keyPressEvent(event);
            return;
    }
}

void PauseExitDialog::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), QColor(BrandPalette::kBackground));
    p.setPen(QPen(QColor(BrandPalette::kBorder), 1.5));
    p.setBrush(QColor(BrandPalette::kSurface));
    p.drawRoundedRect(rect().adjusted(6, 6, -6, -6), 12, 12);
}

void PauseExitDialog::poll_gamepad() {
#ifdef __linux__
    if (js_fd_ < 0) {
        return;
    }

    struct js_event ev{};
    while (::read(js_fd_, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
        const uint8_t type = ev.type & ~JS_EVENT_INIT;
        if (type == JS_EVENT_BUTTON && ev.number < 32) {
            if (ev.value) {
                btn_state_ |= (1u << ev.number);
            } else {
                btn_state_ &= ~(1u << ev.number);
            }
        } else if (type == JS_EVENT_AXIS) {
            if (ev.number == 0) {
                stick_x_ = ev.value;
            } else if (ev.number == 6) {
                hat_x_ = ev.value;
            }
        }
    }

    const uint32_t edge = btn_state_ & ~prev_btn_state_;
    prev_btn_state_ = btn_state_;

    if (stick_x_ < -18000 || hat_x_ < -16000) {
        if (selected_index_ != 0) {
            set_selected_index(0);
        }
    } else if (stick_x_ > 18000 || hat_x_ > 16000) {
        if (selected_index_ != 1) {
            set_selected_index(1);
        }
    }

    if (edge & kBtnA) {
        if (selected_index_ == 0) {
            accept();
        } else {
            reject();
        }
    } else if (edge & kBtnB) {
        reject();
    }
#endif
}

GameSessionMonitor::GameSessionMonitor(QProcess* process, const QString& game_title, QObject* parent)
    : QObject(parent),
      process_(process),
      game_title_(game_title) {
    poll_timer_ = new QTimer(this);
    connect(poll_timer_, &QTimer::timeout, this, &GameSessionMonitor::poll_trigger);
    poll_timer_->start(16);
}

GameSessionMonitor::~GameSessionMonitor() {
#ifdef __linux__
    if (js_fd_ >= 0) {
        ::close(js_fd_);
        js_fd_ = -1;
    }
#endif
}

void GameSessionMonitor::signal_process_group(int sig) const {
#ifdef __linux__
    if (!process_ || process_->state() == QProcess::NotRunning) {
        return;
    }
    const qint64 pid = process_->processId();
    if (pid > 0) {
        // Signal the entire session/process group created via setsid(), plus pid directly.
        ::kill(-static_cast<pid_t>(pid), sig);
        ::kill(static_cast<pid_t>(pid), sig);
    }
#else
    Q_UNUSED(sig);
#endif
}

void GameSessionMonitor::poll_trigger() {
#ifdef __linux__
    if (dialog_open_ || !process_ || process_->state() == QProcess::NotRunning) {
        return;
    }

    if (js_fd_ < 0) {
        js_fd_ = ::open("/dev/input/js0", O_RDONLY | O_NONBLOCK);
        if (js_fd_ < 0) {
            return;
        }
        btn_state_ = 0;
        combo_latched_ = false;
    }

    struct js_event ev{};
    while (::read(js_fd_, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
        const uint8_t type = ev.type & ~JS_EVENT_INIT;
        if (type == JS_EVENT_BUTTON && ev.number < 32) {
            if (ev.value) {
                btn_state_ |= (1u << ev.number);
            } else {
                btn_state_ &= ~(1u << ev.number);
            }
        }
    }

    const bool combo_now = ((btn_state_ & kBtnL1) != 0u) && ((btn_state_ & kBtnR1) != 0u);
    if (combo_now && !combo_latched_) {
        combo_latched_ = true;
        open_pause_dialog();
    } else if (!combo_now) {
        combo_latched_ = false;
    }
#endif
}

void GameSessionMonitor::open_pause_dialog() {
#ifdef __linux__
    dialog_open_ = true;
    poll_timer_->stop();

    // Freeze the running game process group cleanly while the overlay is open.
    signal_process_group(SIGSTOP);

    PauseExitDialog dlg(game_title_, js_fd_);
    dlg.show();
    dlg.raise();
    dlg.activateWindow();
    const int res = dlg.exec();

    // Always resume before terminating or returning to gameplay so no zombie/stopped
    // processes remain stuck in T state.
    signal_process_group(SIGCONT);

    if (res == QDialog::Accepted) {
        signal_process_group(SIGTERM);
        if (process_) {
            process_->terminate();
            QTimer::singleShot(800, process_, [this]() {
                if (process_ && process_->state() != QProcess::NotRunning) {
                    signal_process_group(SIGKILL);
                    process_->kill();
                }
            });
        }
    } else {
        // Sync button state after dialog consumed js_fd_ events so the combo
        // unlatches cleanly once L1/R1 are released.
        btn_state_ = dlg.button_state();
        combo_latched_ = ((btn_state_ & kBtnL1) != 0u) && ((btn_state_ & kBtnR1) != 0u);
        dialog_open_ = false;
        poll_timer_->start(16);
    }
#endif
}

} // namespace parrotlichii::ui
