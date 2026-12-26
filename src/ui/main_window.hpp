#pragma once

#include "core/app_settings.hpp"
#include "core/game_entry.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QTableWidget>
#include <vector>

namespace parrotlichii::ui {

class SpotlightHeader;

/// Main desktop/SteamOS window combining Lichii's game library ergonomics
/// with TeknoParrot's profiles, metadata, and red/blue logo theme.
class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(const QString& teknoparrot_root, bool steam_deck_mode, QWidget* parent = nullptr);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void setup_ui(bool steam_deck_mode);
    void load_library();
    void apply_filters();
    void open_game_file(const QString& file_path);
    void handle_launch(const QString& game_id, bool test_menu);
    const core::GameEntry* find_game(const QString& game_id) const;

    QString teknoparrot_root_;
    bool steam_deck_mode_ = false;
    core::AppSettings settings_;
    std::vector<core::GameEntry> all_games_;
    std::vector<size_t> filtered_indices_;

    QListWidget* sidebar_nav_ = nullptr;
    SpotlightHeader* spotlight_ = nullptr;
    QLineEdit* search_box_ = nullptr;
    QComboBox* runner_filter_ = nullptr;
    QCheckBox* direct_wine_toggle_ = nullptr;
    QTableWidget* game_table_ = nullptr;
    QLabel* status_label_ = nullptr;
};

} // namespace parrotlichii::ui
