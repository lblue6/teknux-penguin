#pragma once

#include "core/app_settings.hpp"
#include "core/game_entry.hpp"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <cstdint>
#include <vector>

namespace parrotlichii::ui {

class SpotlightHeader;

/// Main desktop/SteamOS window combining Lichii's game library ergonomics
/// with TeknoParrot's profiles, metadata, and red/blue logo theme.
class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(const QString& teknoparrot_root, bool steam_deck_mode, QWidget* parent = nullptr);
    ~MainWindow() override;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    enum class NavZone {
        GameList,
        Sidebar,
        ActionButtons
    };

    void setup_ui(bool steam_deck_mode);
    void load_library();
    void apply_filters();
    void open_game_file(const QString& file_path);
    void handle_launch(const QString& game_id, bool test_menu);
    void open_settings_dialog();
    void open_scan_games_dialog();
    void poll_ui_gamepad();
    void handle_gamepad_vertical(int delta);
    void handle_gamepad_horizontal(int delta);
    void handle_gamepad_confirm();
    void move_game_selection(int delta);
    void move_category_selection(int delta);
    void update_gamepad_focus_visuals();
    const core::GameEntry* find_game(const QString& game_id) const;

    QString teknoparrot_root_;
    bool steam_deck_mode_ = false;
    bool game_running_ = false;
    core::AppSettings settings_;
    std::vector<core::GameEntry> all_games_;
    std::vector<size_t> filtered_indices_;

    QListWidget* sidebar_nav_ = nullptr;
    QPushButton* open_file_btn_ = nullptr;
    QPushButton* scan_btn_ = nullptr;
    QLabel* screenshot_preview_ = nullptr;
    QLabel* screenshot_caption_ = nullptr;
    SpotlightHeader* spotlight_ = nullptr;
    QLineEdit* search_box_ = nullptr;
    QLabel* count_label_ = nullptr;
    QTableWidget* game_table_ = nullptr;
    QLabel* status_label_ = nullptr;

    // Native Linux / Steam Deck 2D gamepad UI navigation state (/dev/input/js*).
    QTimer* ui_pad_timer_ = nullptr;
    int js_fd_ = -1;
    NavZone nav_zone_ = NavZone::GameList;
    int sidebar_focus_idx_ = 0; // 0..4 categories, 5=Open File, 6=Scan Folder
    int action_focus_idx_ = 0;  // 0=Play, 1=Setting, 2=+ Add to Steam
    uint32_t pad_btn_state_ = 0;
    uint32_t pad_prev_btn_state_ = 0;
    int16_t pad_stick_x_ = 0;
    int16_t pad_stick_y_ = 0;
    int16_t pad_hat_x_ = 0;
    int16_t pad_hat_y_ = 0;
    int pad_dir_y_ = 0;
    int pad_dir_x_ = 0;
    int pad_repeat_y_ticks_ = 0;
    int pad_repeat_x_ticks_ = 0;
};

} // namespace parrotlichii::ui
