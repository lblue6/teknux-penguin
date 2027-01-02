#include "ui/main_window.hpp"

#include "backend/runner_factory.hpp"
#include "backend/wine_locator.hpp"
#include "core/app_settings.hpp"
#include "core/deck_keymap.hpp"
#include "core/library_cache.hpp"
#include "core/library_scanner.hpp"
#include "steamos/steam_shortcut_writer.hpp"
#include "steamos/udev_checker.hpp"
#include "steamos/xdg_paths.hpp"
#include "ui/pause_exit_dialog.hpp"
#include "ui/settings_dialog.hpp"
#include "ui/spotlight_header.hpp"
#include "ui/theme.hpp"

#ifdef __linux__
#include <fcntl.h>
#include <linux/joystick.h>
#include <unistd.h>
#endif

#include <QApplication>
#include <QBrush>
#include <QColor>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMessageBox>
#include <QMimeData>
#include <QPixmap>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QStatusBar>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <filesystem>

namespace parrotlichii::ui {

MainWindow::MainWindow(const QString& teknoparrot_root, bool steam_deck_mode, QWidget* parent)
    : QMainWindow(parent),
      teknoparrot_root_(teknoparrot_root),
      steam_deck_mode_(steam_deck_mode) {
    setWindowTitle("Teknux Penguin");
    setAcceptDrops(true);
    resize(steam_deck_mode_ ? 1280 : 1440, steam_deck_mode_ ? 800 : 860);

    settings_ = core::AppSettings::load((steamos::XdgPaths::config_dir() / "settings.ini").string());
    if (!teknoparrot_root_.isEmpty()) {
        settings_.teknoparrot_root = teknoparrot_root_.toStdString();
    }

    setup_ui(steam_deck_mode_);
    load_library();

    ui_pad_timer_ = new QTimer(this);
    connect(ui_pad_timer_, &QTimer::timeout, this, &MainWindow::poll_ui_gamepad);
    ui_pad_timer_->start(16);
}

MainWindow::~MainWindow() {
#ifdef __linux__
    if (js_fd_ >= 0) {
        ::close(js_fd_);
        js_fd_ = -1;
    }
#endif
}

void MainWindow::setup_ui(bool steam_deck_mode) {
    auto* central = new QWidget(this);
    auto* root_layout = new QHBoxLayout(central);
    root_layout->setContentsMargins(14, 14, 14, 14);
    root_layout->setSpacing(14);

    // Left Sidebar (Teknux Penguin brand + navigation + screenshot slot + 2 actions)
    auto* sidebar = new QFrame(central);
    sidebar->setObjectName("Sidebar");
    // Keep enough horizontal room in Steam Deck Gaming Mode (1280x800) so the brand
    // title and all 5 filter labels render completely without scrollbars or clipping.
    sidebar->setFixedWidth(steam_deck_mode ? 248 : 244);
    auto* side_layout = new QVBoxLayout(sidebar);
    side_layout->setContentsMargins(12, 12, 12, 12);
    side_layout->setSpacing(8);

    // Brand header row (icon + title + version)
    auto* brand_row = new QHBoxLayout();
    brand_row->setSpacing(8);

    auto* logo_label = new QLabel(sidebar);
    logo_label->setFixedSize(44, 44);
    logo_label->setAlignment(Qt::AlignCenter);
    logo_label->setStyleSheet("background: transparent;");
    const QPixmap logo_pix(":/assets/ui/teknux_icon.png");
    if (!logo_pix.isNull()) {
        logo_label->setPixmap(logo_pix.scaled(44, 44, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }

    auto* brand_text_col = new QVBoxLayout();
    brand_text_col->setSpacing(2);
    auto* brand_title = new QLabel("TEKNUX PENGUIN", sidebar);
    brand_title->setStyleSheet(QString("color: %1; font-size: 13px; font-weight: 800; letter-spacing: 0.4px;")
        .arg(BrandPalette::kTextPrimary));
    auto* brand_sub = new QLabel("v1.2.0", sidebar);
    brand_sub->setStyleSheet(QString("color: %1; font-size: 11px; font-weight: 600;")
        .arg(BrandPalette::kTextMuted));
    brand_text_col->addWidget(brand_title);
    brand_text_col->addWidget(brand_sub);

    brand_row->addWidget(logo_label);
    brand_row->addLayout(brand_text_col, 1);

    sidebar_nav_ = new QListWidget(sidebar);
    sidebar_nav_->setObjectName("SidebarNav");
    sidebar_nav_->addItems({
        "All Compatible Games",
        "AMD OK (SteamOS Ready)",
        "Native Linux (ElfLdr2)",
        "SEGA Chihiro (cxbxr)",
        "Light Gun / Shooter"
    });
    sidebar_nav_->setCurrentRow(0);
    // Size navigation list to fit all 5 categories cleanly with zero scrollbars.
    sidebar_nav_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    sidebar_nav_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    sidebar_nav_->setTextElideMode(Qt::ElideRight);
    sidebar_nav_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    const int row_height = std::max(sidebar_nav_->sizeHintForRow(0), 34);
    sidebar_nav_->setFixedHeight(
        row_height * sidebar_nav_->count() + sidebar_nav_->frameWidth() * 2 + 12);

    // Screenshot preview slot (same UI font as the rest of the launcher)
    screenshot_preview_ = new QLabel("No Screenshot", sidebar);
    screenshot_preview_->setAlignment(Qt::AlignCenter);
    screenshot_preview_->setFixedSize(steam_deck_mode ? 148 : 164, steam_deck_mode ? 178 : 204);
    screenshot_preview_->setStyleSheet(QString(
        "background: %1; border: 1px solid %2; border-radius: 6px; color: %3; font-size: 11px;")
        .arg(BrandPalette::kBackground, BrandPalette::kBorder, BrandPalette::kTextMuted));

    screenshot_caption_ = new QLabel("ScreenShot", sidebar);
    screenshot_caption_->setAlignment(Qt::AlignCenter);
    QFont caption_font = brand_title->font();
    caption_font.setPointSize(11);
    caption_font.setBold(true);
    screenshot_caption_->setFont(caption_font);
    screenshot_caption_->setStyleSheet(QString("color: %1;").arg(BrandPalette::kTextPrimary));

    open_file_btn_ = new QPushButton("Open Game File / ZIP...", sidebar);
    open_file_btn_->setObjectName("PlayButton");

    scan_btn_ = new QPushButton("Scan Games Folder", sidebar);
    scan_btn_->setObjectName("SteamButton");

    side_layout->addLayout(brand_row);
    side_layout->addSpacing(4);
    side_layout->addWidget(sidebar_nav_);
    side_layout->addStretch(1);
    side_layout->addWidget(screenshot_preview_, 0, Qt::AlignHCenter);
    side_layout->addWidget(screenshot_caption_, 0, Qt::AlignHCenter);
    side_layout->addStretch(1);
    side_layout->addWidget(open_file_btn_);
    side_layout->addWidget(scan_btn_);

    // Main Content Area
    auto* content_layout = new QVBoxLayout();
    content_layout->setSpacing(12);

    spotlight_ = new SpotlightHeader(central);

    auto* toolbar = new QFrame(central);
    toolbar->setObjectName("ToolbarCard");
    auto* tool_layout = new QHBoxLayout(toolbar);
    tool_layout->setContentsMargins(12, 8, 12, 8);
    tool_layout->setSpacing(10);

    search_box_ = new QLineEdit(toolbar);
    search_box_->setPlaceholderText("Search games...");

    count_label_ = new QLabel("0 games found", toolbar);
    count_label_->setStyleSheet(QString("color: %1; font-size: 12px; font-weight: 600;")
        .arg(BrandPalette::kTextMuted));

    tool_layout->addWidget(search_box_, 1);
    tool_layout->addWidget(count_label_);

    game_table_ = new QTableWidget(central);
    game_table_->setColumnCount(5);
    game_table_->setHorizontalHeaderLabels({"TITLE", "PLATFORM", "RUNNER", "YEAR", "AMD"});
    game_table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    game_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    game_table_->setSelectionMode(QAbstractItemView::SingleSelection);
    game_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);

    content_layout->addWidget(spotlight_);
    content_layout->addWidget(toolbar);
    content_layout->addWidget(game_table_, 1);

    root_layout->addWidget(sidebar);
    root_layout->addLayout(content_layout, 1);
    setCentralWidget(central);

    status_label_ = new QLabel(this);
    statusBar()->addPermanentWidget(status_label_);

    connect(sidebar_nav_, &QListWidget::currentRowChanged, this, [this](int) { apply_filters(); });
    connect(search_box_, &QLineEdit::textChanged, this, [this](const QString&) { apply_filters(); });

    connect(game_table_, &QTableWidget::currentCellChanged, this,
        [this](int row, int, int, int) {
            if (row >= 0 && static_cast<size_t>(row) < filtered_indices_.size()) {
                const auto& selected = all_games_[filtered_indices_[static_cast<size_t>(row)]];
                spotlight_->set_game(selected);
                if (screenshot_preview_) {
                    QString cover_res;
                    if (selected.id == "Contra") {
                        cover_res = ":/assets/ui/contra_cover.png";
                    } else if (selected.id == "abcELF2" ||
                               selected.display_name.find("After Burner Climax") != std::string::npos) {
                        cover_res = ":/assets/ui/abc_cover.png";
                    } else if (selected.id == "AliensExtermination" ||
                               selected.display_name.find("Aliens: Extermination") != std::string::npos) {
                        cover_res = ":/assets/ui/aliens_extermination_cover.jpg";
                    } else if (selected.id == "DeadHeat" ||
                               selected.id == "DeadHeatRiders" ||
                               selected.display_name.find("Dead Heat") != std::string::npos) {
                        cover_res = ":/assets/ui/deadheat_cover.jpg";
                    }
                    if (!cover_res.isEmpty()) {
                        const QPixmap cover(cover_res);
                        if (!cover.isNull()) {
                            screenshot_preview_->setPixmap(cover.scaled(
                                screenshot_preview_->size(),
                                Qt::KeepAspectRatio,
                                Qt::SmoothTransformation));
                            return;
                        }
                    }
                    screenshot_preview_->clear();
                    screenshot_preview_->setText("No Screenshot");
                }
            }
        });

    connect(spotlight_, &SpotlightHeader::play_requested, this, [this](const QString& id) {
        handle_launch(id, false);
    });
    connect(spotlight_, &SpotlightHeader::settings_requested, this, [this]() {
        open_settings_dialog();
    });
    connect(spotlight_, &SpotlightHeader::add_to_steam_requested, this, [this](const QString& id) {
        const auto* game = find_game(id);
        if (!game) {
            return;
        }
        const auto vdf_paths = steamos::SteamShortcutWriter::find_shortcuts_vdf_paths();
        if (vdf_paths.empty()) {
            QMessageBox::information(this, "Steam Not Found",
                "Could not find Steam's userdata/*/config/shortcuts.vdf on this system.\n"
                "Run Teknux Penguin on SteamOS or Linux with Steam installed.");
            return;
        }
        const QString cli_path = QCoreApplication::applicationDirPath() + "/parrotlichii-cli";
        const auto result = steamos::SteamShortcutWriter::add_game_shortcut(
            vdf_paths.front(),
            *game,
            cli_path.toStdString(),
            teknoparrot_root_.toStdString());
        if (result.ok) {
            QMessageBox::information(this, "Added to SteamOS", QString::fromStdString(result.message));
        } else {
            QMessageBox::warning(this, "Steam Shortcut Error", QString::fromStdString(result.message));
        }
    });

    connect(open_file_btn_, &QPushButton::clicked, this, [this]() {
        const QString file = QFileDialog::getOpenFileName(
            this,
            "Select Game Executable or ZIP Archive",
            QString(),
            "All Game Files (*);;Arcade Games (*.exe *.elf *.zip)");
        if (!file.isEmpty()) {
            open_game_file(file);
        }
    });

    connect(scan_btn_, &QPushButton::clicked, this, [this]() {
        open_scan_games_dialog();
    });

    update_gamepad_focus_visuals();
}

void MainWindow::open_settings_dialog() {
    SettingsDialog dlg(settings_, this);
    if (dlg.exec() == QDialog::Accepted) {
        const auto updated = dlg.result_settings();
        const bool root_changed = (updated.teknoparrot_root != settings_.teknoparrot_root);
        settings_ = updated;
        settings_.save((steamos::XdgPaths::config_dir() / "settings.ini").string());
        if (root_changed && !settings_.teknoparrot_root.empty()) {
            teknoparrot_root_ = QString::fromStdString(settings_.teknoparrot_root);
            load_library();
        } else {
            const QString fp_state = settings_.free_play ? "Free Play: ON" : "Credits: Numeric";
            const QString bios_state = settings_.has_chihiro_bios() ? "BIOS: OK" : "BIOS: missing";
            status_label_->setText(QString("Settings saved  |  %1  |  %2").arg(fp_state, bios_state));
        }
    }
}

void MainWindow::open_scan_games_dialog() {
    const QString dir = QFileDialog::getExistingDirectory(
        this, "Select Games Folder (may also contain BIOS / EmuMediaBoard)");
    if (dir.isEmpty()) {
        return;
    }
    settings_.last_games_dir = dir.toStdString();
    if (std::filesystem::exists(std::filesystem::path(dir.toStdString()) / "EmuMediaBoard") ||
        std::filesystem::exists(std::filesystem::path(dir.toStdString()) / "fpr21042_m29w160et.bin")) {
        settings_.bios_dir = dir.toStdString();
    }
    settings_.save((steamos::XdgPaths::config_dir() / "settings.ini").string());

    core::LibraryScanner scanner(teknoparrot_root_.toStdString());
    const size_t found = scanner.scan_game_directories(all_games_, {dir.toStdString()});
    core::LibraryCache::save(steamos::XdgPaths::data_dir() / "library_cache.tsv", all_games_);
    const QString bios_state = settings_.has_chihiro_bios() ? "BIOS: OK" : "BIOS: missing";
    status_label_->setText(QString("Matched %1 installed game(s)  |  %2").arg(found).arg(bios_state));
    apply_filters();
}

void MainWindow::move_game_selection(int delta) {
    if (!game_table_ || game_table_->rowCount() == 0) {
        return;
    }
    const int count = game_table_->rowCount();
    int row = game_table_->currentRow();
    if (row < 0) {
        row = 0;
    } else {
        row = std::clamp(row + delta, 0, count - 1);
    }
    game_table_->selectRow(row);
    if (auto* item = game_table_->item(row, 0)) {
        game_table_->scrollToItem(item, QAbstractItemView::EnsureVisible);
    }
}

void MainWindow::move_category_selection(int delta) {
    if (!sidebar_nav_ || sidebar_nav_->count() == 0) {
        return;
    }
    const int count = sidebar_nav_->count();
    int row = sidebar_nav_->currentRow();
    if (row < 0) {
        row = 0;
    } else {
        row = (row + delta + count) % count;
    }
    sidebar_nav_->setCurrentRow(row);
    if (nav_zone_ == NavZone::Sidebar && sidebar_focus_idx_ < count) {
        sidebar_focus_idx_ = row;
    }
}

void MainWindow::update_gamepad_focus_visuals() {
    const QString focus_ring = "border: 2px solid #F2F6FA;";
    const QString table_focus = QString("QTableWidget { border: 2px solid %1; }").arg(BrandPalette::kParrotBlueHover);
    const QString nav_focus   = QString("QListWidget#SidebarNav { border: 2px solid %1; }").arg(BrandPalette::kParrotBlueHover);

    if (spotlight_) {
        spotlight_->set_gamepad_focus(nav_zone_ == NavZone::ActionButtons ? action_focus_idx_ : -1);
    }
    if (open_file_btn_) {
        open_file_btn_->setStyleSheet(
            (nav_zone_ == NavZone::Sidebar && sidebar_focus_idx_ == 5) ? focus_ring : QString());
    }
    if (scan_btn_) {
        scan_btn_->setStyleSheet(
            (nav_zone_ == NavZone::Sidebar && sidebar_focus_idx_ == 6) ? focus_ring : QString());
    }
    if (sidebar_nav_) {
        sidebar_nav_->setStyleSheet(
            (nav_zone_ == NavZone::Sidebar && sidebar_focus_idx_ < 5) ? nav_focus : QString());
    }
    if (game_table_) {
        game_table_->setStyleSheet(nav_zone_ == NavZone::GameList ? table_focus : QString());
    }
}

void MainWindow::handle_gamepad_vertical(int delta) {
    if (nav_zone_ == NavZone::GameList) {
        const int row = game_table_ ? game_table_->currentRow() : 0;
        if (delta < 0 && row <= 0) {
            nav_zone_ = NavZone::ActionButtons;
            update_gamepad_focus_visuals();
            return;
        }
        move_game_selection(delta);
    } else if (nav_zone_ == NavZone::Sidebar) {
        constexpr int kSidebarItems = 7; // 0..4 categories, 5=Open File, 6=Scan Folder
        sidebar_focus_idx_ = std::clamp(sidebar_focus_idx_ + delta, 0, kSidebarItems - 1);
        if (sidebar_nav_ && sidebar_focus_idx_ < sidebar_nav_->count()) {
            sidebar_nav_->setCurrentRow(sidebar_focus_idx_);
        }
        update_gamepad_focus_visuals();
    } else if (nav_zone_ == NavZone::ActionButtons) {
        if (delta > 0) {
            nav_zone_ = NavZone::GameList;
            update_gamepad_focus_visuals();
        }
    }
}

void MainWindow::handle_gamepad_horizontal(int delta) {
    if (nav_zone_ == NavZone::Sidebar) {
        if (delta > 0) {
            nav_zone_ = NavZone::GameList;
            update_gamepad_focus_visuals();
        }
    } else if (nav_zone_ == NavZone::GameList) {
        if (delta < 0) {
            nav_zone_ = NavZone::Sidebar;
            if (sidebar_nav_ && sidebar_nav_->currentRow() >= 0) {
                sidebar_focus_idx_ = sidebar_nav_->currentRow();
            }
            update_gamepad_focus_visuals();
        } else if (delta > 0) {
            nav_zone_ = NavZone::ActionButtons;
            action_focus_idx_ = 0;
            update_gamepad_focus_visuals();
        }
    } else if (nav_zone_ == NavZone::ActionButtons) {
        if (delta < 0 && action_focus_idx_ == 0) {
            nav_zone_ = NavZone::Sidebar;
            if (sidebar_nav_ && sidebar_nav_->currentRow() >= 0) {
                sidebar_focus_idx_ = sidebar_nav_->currentRow();
            }
        } else {
            action_focus_idx_ = std::clamp(action_focus_idx_ + delta, 0, 2);
        }
        update_gamepad_focus_visuals();
    }
}

void MainWindow::handle_gamepad_confirm() {
    if (nav_zone_ == NavZone::GameList) {
        const int row = game_table_ ? game_table_->currentRow() : -1;
        if (row >= 0 && static_cast<size_t>(row) < filtered_indices_.size()) {
            const auto& selected = all_games_[filtered_indices_[static_cast<size_t>(row)]];
            handle_launch(QString::fromStdString(selected.id), false);
        }
    } else if (nav_zone_ == NavZone::ActionButtons) {
        if (spotlight_) {
            spotlight_->trigger_action(action_focus_idx_);
        }
    } else if (nav_zone_ == NavZone::Sidebar) {
        if (sidebar_focus_idx_ == 5 && open_file_btn_) {
            open_file_btn_->click();
        } else if (sidebar_focus_idx_ == 6 && scan_btn_) {
            scan_btn_->click();
        } else {
            nav_zone_ = NavZone::GameList;
            update_gamepad_focus_visuals();
        }
    }
}

void MainWindow::poll_ui_gamepad() {
#ifdef __linux__
    if (game_running_ || !isVisible() || QApplication::activeModalWidget() != nullptr) {
        if (js_fd_ >= 0) {
            ::close(js_fd_);
            js_fd_ = -1;
        }
        pad_btn_state_ = 0;
        pad_prev_btn_state_ = 0;
        pad_dir_y_ = 0;
        pad_dir_x_ = 0;
        return;
    }

    if (js_fd_ < 0) {
        for (int idx = 0; idx < 4; ++idx) {
            const std::string path = "/dev/input/js" + std::to_string(idx);
            const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK);
            if (fd >= 0) {
                js_fd_ = fd;
                pad_btn_state_ = 0;
                pad_prev_btn_state_ = 0;
                pad_stick_x_ = 0;
                pad_stick_y_ = 0;
                pad_hat_x_ = 0;
                pad_hat_y_ = 0;
                break;
            }
        }
        if (js_fd_ < 0) {
            return;
        }
    }

    struct js_event ev{};
    while (::read(js_fd_, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
        const uint8_t type = ev.type & ~JS_EVENT_INIT;
        if (type == JS_EVENT_BUTTON && ev.number < 32) {
            if (ev.value) {
                pad_btn_state_ |= (1u << ev.number);
            } else {
                pad_btn_state_ &= ~(1u << ev.number);
            }
        } else if (type == JS_EVENT_AXIS) {
            if (ev.number == 0)      pad_stick_x_ = ev.value;
            else if (ev.number == 1) pad_stick_y_ = ev.value;
            else if (ev.number == 6) pad_hat_x_ = ev.value;
            else if (ev.number == 7) pad_hat_y_ = ev.value;
        }
    }

    const uint32_t edge = pad_btn_state_ & ~pad_prev_btn_state_;
    pad_prev_btn_state_ = pad_btn_state_;

    // Vertical input: D-Pad hat, D-Pad buttons (13/14), or Left Stick Y.
    int dir_y = 0;
    if (pad_hat_y_ < -16000 || pad_stick_y_ < -18000 || (pad_btn_state_ & (1u << 13))) dir_y = -1;
    else if (pad_hat_y_ > 16000 || pad_stick_y_ > 18000 || (pad_btn_state_ & (1u << 14))) dir_y = 1;

    if (dir_y != 0) {
        if (dir_y != pad_dir_y_) {
            handle_gamepad_vertical(dir_y);
            pad_dir_y_ = dir_y;
            pad_repeat_y_ticks_ = 16; // ~256 ms initial delay
        } else if (--pad_repeat_y_ticks_ <= 0) {
            handle_gamepad_vertical(dir_y);
            pad_repeat_y_ticks_ = 5; // ~80 ms repeat rate
        }
    } else {
        pad_dir_y_ = 0;
        pad_repeat_y_ticks_ = 0;
    }

    // Horizontal input: D-Pad hat, D-Pad buttons (11/12), or Left Stick X.
    int dir_x = 0;
    if (pad_hat_x_ < -16000 || pad_stick_x_ < -20000 || (pad_btn_state_ & (1u << 11))) dir_x = -1;
    else if (pad_hat_x_ > 16000 || pad_stick_x_ > 20000 || (pad_btn_state_ & (1u << 12))) dir_x = 1;

    if (dir_x != 0) {
        if (dir_x != pad_dir_x_) {
            handle_gamepad_horizontal(dir_x);
            pad_dir_x_ = dir_x;
            pad_repeat_x_ticks_ = 18;
        } else if (--pad_repeat_x_ticks_ <= 0) {
            handle_gamepad_horizontal(dir_x);
            pad_repeat_x_ticks_ = 10;
        }
    } else {
        pad_dir_x_ = 0;
        pad_repeat_x_ticks_ = 0;
    }

    if (edge & (1u << 4)) { // L1: quick previous category
        move_category_selection(-1);
    } else if (edge & (1u << 5)) { // R1: quick next category
        move_category_selection(1);
    } else if (edge & (1u << 0)) { // A: confirm / activate focused item
        handle_gamepad_confirm();
    } else if (edge & (1u << 1)) { // B: return focus to game list
        if (nav_zone_ != NavZone::GameList) {
            nav_zone_ = NavZone::GameList;
            update_gamepad_focus_visuals();
        }
    } else if ((edge & (1u << 3)) || (edge & (1u << 7))) { // Y or Start: Settings
        open_settings_dialog();
    } else if (edge & (1u << 2)) { // X: Scan Games Folder
        open_scan_games_dialog();
    }
#endif
}

void MainWindow::load_library() {
    core::LibraryScanner scanner(teknoparrot_root_.toStdString());
    all_games_ = scanner.load_compatible_games();
    const auto cache_path = steamos::XdgPaths::data_dir() / "library_cache.tsv";
    size_t restored = core::LibraryCache::load(cache_path, all_games_);
    if (restored == 0 && !settings_.last_games_dir.empty() && !all_games_.empty()) {
        std::error_code ec;
        if (std::filesystem::is_directory(settings_.last_games_dir, ec)) {
            restored = scanner.scan_game_directories(all_games_, {settings_.last_games_dir});
            core::LibraryCache::save(cache_path, all_games_);
        }
    }
    apply_filters();

    if (all_games_.empty()) {
        status_label_->setText(
            "No GameProfiles loaded — click 'Set BIOS / TP Folder...' and pick your TeknoParrotUi folder");
        return;
    }

    const QString bios_state = settings_.has_chihiro_bios() ? "BIOS: OK" : "BIOS: missing";
    const QString udev_state = steamos::UdevChecker::is_input_rule_installed() ? "udev: OK" : "udev: missing";
    status_label_->setText(QString("%1 games (%2 cached)  |  D-Pad/Stick: Move  |  L1/R1: Filter  |  A: Play  |  Y: Settings  |  %3  |  %4")
        .arg(all_games_.size()).arg(restored).arg(bios_state).arg(udev_state));
}

void MainWindow::apply_filters() {
    const int nav_row = sidebar_nav_->currentRow();
    const QString query = search_box_->text().trimmed().toLower();

    filtered_indices_.clear();
    for (size_t i = 0; i < all_games_.size(); ++i) {
        const auto& g = all_games_[i];

        if (nav_row == 1 && g.amd != core::GpuCompat::Ok) continue;
        if (nav_row == 2 && g.emulator_type != "ElfLdr2" && g.emulator_type != "Lindbergh") continue;
        if (nav_row == 3 && g.emulator_type != "cxbxr") continue;
        if (nav_row == 4 && !g.gun_game) continue;

        if (!query.isEmpty()) {
            const QString hay = QString::fromStdString(g.display_name + " " + g.platform + " " + g.genre).toLower();
            if (!hay.contains(query)) continue;
        }

        filtered_indices_.push_back(i);
    }

    // Float games that already have files on disk to the top so they are easy to launch.
    std::stable_sort(filtered_indices_.begin(), filtered_indices_.end(), [this](size_t a, size_t b) {
        return all_games_[a].is_installed && !all_games_[b].is_installed;
    });

    const QBrush all_white_brush(QColor(BrandPalette::kTextPrimary));
    const QBrush electric_blue_brush(QColor(BrandPalette::kParrotBlueHover));
    const QBrush missing_brush(QColor(BrandPalette::kTextMuted));

    game_table_->setRowCount(static_cast<int>(filtered_indices_.size()));
    for (size_t row = 0; row < filtered_indices_.size(); ++row) {
        const auto& g = all_games_[filtered_indices_[row]];
        const QString title_text = (g.is_installed ? "● " : "") + QString::fromStdString(g.display_name);

        auto* title_item = new QTableWidgetItem(title_text);
        auto* plat_item = new QTableWidgetItem(QString::fromStdString(g.platform));
        auto* runner_item = new QTableWidgetItem(QString::fromStdString(g.emulator_type));
        auto* year_item = new QTableWidgetItem(QString::fromStdString(g.release_year));
        auto* amd_item = new QTableWidgetItem(QString::fromStdString(core::gpu_compat_to_string(g.amd)));

        QFont row_font = title_item->font();
        if (nav_row == 0) {
            // "All Compatible Games": every game row rendered in crisp white.
            if (g.is_installed) {
                row_font.setBold(true);
            }
            for (auto* item : {title_item, plat_item, runner_item, year_item, amd_item}) {
                item->setForeground(all_white_brush);
                item->setFont(row_font);
            }
        } else if (g.is_installed) {
            // Category tabs: detected games highlighted in electric blue.
            row_font.setBold(true);
            for (auto* item : {title_item, plat_item, runner_item, year_item, amd_item}) {
                item->setForeground(electric_blue_brush);
                item->setFont(row_font);
            }
        } else {
            // Category tabs: undetected games stay muted gray.
            for (auto* item : {title_item, plat_item, runner_item, year_item, amd_item}) {
                item->setForeground(missing_brush);
            }
        }

        game_table_->setItem(static_cast<int>(row), 0, title_item);
        game_table_->setItem(static_cast<int>(row), 1, plat_item);
        game_table_->setItem(static_cast<int>(row), 2, runner_item);
        game_table_->setItem(static_cast<int>(row), 3, year_item);
        game_table_->setItem(static_cast<int>(row), 4, amd_item);
    }

    if (count_label_) {
        count_label_->setText(QString("%1 games found").arg(filtered_indices_.size()));
    }

    if (!filtered_indices_.empty()) {
        game_table_->selectRow(0);
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void MainWindow::dropEvent(QDropEvent* event) {
    const auto urls = event->mimeData()->urls();
    if (urls.isEmpty()) {
        return;
    }

    const QString local_path = urls.first().toLocalFile();
    if (local_path.isEmpty()) {
        return;
    }

    if (std::filesystem::is_directory(local_path.toStdString())) {
        core::LibraryScanner scanner(teknoparrot_root_.toStdString());
        const size_t found = scanner.scan_game_directories(all_games_, {local_path.toStdString()});
        core::LibraryCache::save(steamos::XdgPaths::data_dir() / "library_cache.tsv", all_games_);
        status_label_->setText(QString("Matched %1 installed game(s) — cache saved").arg(found));
        apply_filters();
    } else {
        open_game_file(local_path);
    }
}

void MainWindow::open_game_file(const QString& file_path) {
    if (all_games_.empty()) {
        QMessageBox::warning(
            this,
            "TeknoParrot Folder Not Set",
            "No TeknoParrot GameProfiles are loaded yet.\n\n"
            "Click 'Set BIOS / TP Folder...' in the left sidebar and select your "
            "'TeknoParrotUi-2.0.0.196-linux-x64' folder first.");
        return;
    }

    core::LibraryScanner scanner(teknoparrot_root_.toStdString());
    const auto matched_idx = scanner.match_game_source(all_games_, file_path.toStdString());
    if (!matched_idx.has_value()) {
        QMessageBox::warning(
            this,
            "Game Not Recognized",
            QString("Could not match '%1' to a compatible profile.\nSupports .exe, .elf, .zip archives, and game folders.")
                .arg(file_path));
        return;
    }

    const auto& game = all_games_[*matched_idx];
    const QString matched_name = QString::fromStdString(game.display_name);
    core::LibraryCache::save(steamos::XdgPaths::data_dir() / "library_cache.tsv", all_games_);
    apply_filters();
    spotlight_->set_game(game);
    status_label_->setText(QString("Ready to play: %1 (saved to cache)").arg(matched_name));
}

const core::GameEntry* MainWindow::find_game(const QString& game_id) const {
    const std::string id = game_id.toStdString();
    for (const auto& g : all_games_) {
        if (g.id == id) {
            return &g;
        }
    }
    return nullptr;
}

void MainWindow::handle_launch(const QString& game_id, bool test_menu) {
    const auto* game = find_game(game_id);
    if (!game) {
        return;
    }

    auto runner = backend::RunnerFactory::create_for_emulator(game->emulator_type);
    backend::LaunchRequest req;
    req.game = *game;
    req.teknoparrot_root = teknoparrot_root_.toStdString();
    req.test_menu = test_menu;
    req.free_play = settings_.free_play;
    req.prefer_direct_wine = true;
    // SteamOS Gaming Mode already runs Teknux Penguin inside a top-level gamescope
    // session (with FSR, fullscreen scaling, and MangoApp). Spawning a nested
    // gamescope triggers VkLayer_FROG_gamescope_wsi swapchain hooking errors.
    req.use_gamescope = false;
    req.use_mangohud = false;

    const auto cmd = runner->build_command(req);
    if (!cmd.error_message.empty() || cmd.program.empty()) {
        QMessageBox::warning(
            this,
            "Cannot Launch Game Directly",
            QString::fromStdString(cmd.error_message.empty()
                ? "Standalone launch command could not be constructed."
                : cmd.error_message));
        return;
    }
    QStringList qt_args;
    for (const auto& arg : cmd.arguments) {
        qt_args.push_back(QString::fromStdString(arg));
    }

    const std::filesystem::path log_dir = steamos::XdgPaths::data_dir() / "logs";
    std::error_code log_ec;
    std::filesystem::create_directories(log_dir, log_ec);
    const std::string log_file = (log_dir / (game->id + ".log")).string();

    auto* process = new QProcess(this);
    process->setProgram(QString::fromStdString(cmd.program));
    process->setArguments(qt_args);
    process->setWorkingDirectory(QString::fromStdString(cmd.working_directory));
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->setStandardOutputFile(QString::fromStdString(log_file), QIODevice::Truncate);
#ifdef __linux__
    // Put each launched game in its own session/process group so L1+R1 can cleanly
    // pause (SIGSTOP), resume (SIGCONT), or stop (SIGTERM) the full process tree.
    process->setChildProcessModifier([]() {
        ::setsid();
    });
#endif

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // Strip AppImage runtime variables so Proton (Python) and Wine load system
    // libraries cleanly instead of colliding with /tmp/.mount_Teknux.../usr/lib.
    env.remove("LD_LIBRARY_PATH");
    env.remove("LD_PRELOAD");
    env.remove("PYTHONHOME");
    env.remove("PYTHONPATH");
    env.remove("QT_PLUGIN_PATH");
    env.remove("QT_QPA_PLATFORM_PLUGIN_PATH");
    // Disable SteamOS Gaming Mode's Gamescope WSI Vulkan layer so child games
    // launched from this AppImage never trip "Creating swapchain for non-Gamescope
    // swapchain" dialogs under DXVK/Wine or 32-bit Linux OpenGL.
    env.remove("ENABLE_GAMESCOPE_WSI");
    env.insert("ENABLE_GAMESCOPE_WSI", "0");
    env.insert("DISABLE_GAMESCOPE_WSI", "1");
    for (const auto& [k, v] : cmd.environment) {
        env.insert(QString::fromStdString(k), QString::fromStdString(v));
    }
    process->setProcessEnvironment(env);

    const QString game_title = QString::fromStdString(game->display_name);
    const QString runner_name = QString::fromStdString(cmd.runner_name);
    const QString qt_log_file = QString::fromStdString(log_file);
    const bool has_builtin_overlay =
        (game->id == "Contra") ||
        (game->id == "AliensExtermination") ||
        (game->id == "abcELF2") ||
        (game->id == "DeadHeat") ||
        (game->id == "DeadHeatRiders") ||
        (game->emulator_type == "Lindbergh");

    connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
        [this, process, game_title, qt_log_file](int exit_code, QProcess::ExitStatus) {
            game_running_ = false;
            if (steam_deck_mode_) {
                showFullScreen();
                raise();
                activateWindow();
            }
            if (exit_code != 0) {
                status_label_->setText(QString("%1 exited (code %2) — log: %3")
                    .arg(game_title).arg(exit_code).arg(qt_log_file));
            } else {
                status_label_->setText(QString("%1 closed cleanly").arg(game_title));
            }
            process->deleteLater();
        });

    process->start();
    const bool started = process->waitForStarted(3000);

    if (!started) {
        process->deleteLater();
        QMessageBox::warning(this, "Launch Failed",
            QString("Could not start:\n%1 %2\n\nLog: %3")
                .arg(QString::fromStdString(cmd.program), qt_args.join(' '), qt_log_file));
    } else {
        game_running_ = true;
#ifdef __linux__
        if (js_fd_ >= 0) {
            ::close(js_fd_);
            js_fd_ = -1;
        }
#endif
        // In Steam Deck Gaming Mode (Gamescope), hide the launcher window while a game
        // runs so Gamescope unconditionally focuses and displays the game's surface.
        if (steam_deck_mode_) {
            hide();
        }
        // Only attach the host Qt Pause/Exit monitor for titles without an in-framebuffer
        // shim overlay (in Gaming Mode, separate Qt dialogs are hidden behind Gamescope).
        if (!has_builtin_overlay && !steam_deck_mode_) {
            new GameSessionMonitor(process, game_title, process);
        }
        status_label_->setText(QString("Running %1 via %2 (log: %3)")
            .arg(game_title, runner_name, qt_log_file));
    }
}

} // namespace parrotlichii::ui
