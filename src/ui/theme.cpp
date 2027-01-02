#include "ui/theme.hpp"

namespace parrotlichii::ui {

QString build_application_stylesheet(bool steam_deck_mode) {
    const QString base_font = steam_deck_mode ? "15px" : "13px";
    const QString btn_pad   = steam_deck_mode ? "10px 18px" : "7px 14px";

    return QString(R"(
        QMainWindow, QWidget {
            background-color: %1;
            color: %5;
            font-size: %11;
        }
        QFrame#Sidebar, QFrame#SpotlightCard, QFrame#DetailPanel, QFrame#ToolbarCard {
            background-color: %2;
            border: 1px solid %4;
            border-radius: 10px;
        }
        QFrame#SpotlightCard {
            border-top: 3px solid %7;
            border-bottom: 2px solid %9;
        }
        QLineEdit, QComboBox {
            background-color: %1;
            border: 1px solid %4;
            border-radius: 7px;
            padding: 6px 10px;
            color: %5;
        }
        QLineEdit:focus, QComboBox:focus {
            border: 1px solid %9;
        }
        QPushButton {
            background-color: %3;
            border: 1px solid %4;
            border-radius: 7px;
            padding: %12;
            color: %5;
            font-weight: 600;
        }
        QPushButton:hover {
            border-color: %9;
            background-color: #243044;
        }
        QPushButton#PlayButton {
            background-color: %7;
            border: 1px solid %8;
            color: #F2F6FA;
        }
        QPushButton#PlayButton:hover {
            background-color: %8;
        }
        QPushButton#SteamButton {
            background-color: %9;
            border: 1px solid %10;
            color: #F2F6FA;
        }
        QPushButton#SteamButton:hover {
            background-color: %10;
        }
        QPushButton#SettingButton, QPushButton#SettingButton:disabled {
            background-color: %3;
            border: 1px solid %4;
            color: %6;
        }
        QListWidget, QTableWidget {
            background-color: %2;
            border: 1px solid %4;
            border-radius: 10px;
            outline: none;
        }
        QListWidget::item {
            padding: 8px 10px;
            border-radius: 6px;
        }
        QListWidget#SidebarNav {
            padding: 4px;
            font-size: 13px;
        }
        QListWidget#SidebarNav::item {
            padding: 7px 10px;
            border-radius: 6px;
        }
        QListWidget::item:selected {
            background-color: %7;
            color: #F2F6FA;
        }
        QTableWidget::item:selected {
            background-color: %9;
            color: #F2F6FA;
        }
        QHeaderView::section {
            background-color: %3;
            color: %6;
            border: none;
            border-bottom: 1px solid %4;
            padding: 6px 8px;
            font-weight: 600;
        }
        QLabel#MutedLabel {
            color: %6;
        }
    )")
        .arg(BrandPalette::kBackground)      // %1
        .arg(BrandPalette::kSurface)         // %2
        .arg(BrandPalette::kSurfaceAlt)      // %3
        .arg(BrandPalette::kBorder)          // %4
        .arg(BrandPalette::kTextPrimary)     // %5
        .arg(BrandPalette::kTextMuted)       // %6
        .arg(BrandPalette::kTeknoRed)        // %7
        .arg(BrandPalette::kTeknoRedHover)   // %8
        .arg(BrandPalette::kParrotBlue)      // %9
        .arg(BrandPalette::kParrotBlueHover) // %10
        .arg(base_font)                      // %11
        .arg(btn_pad);                       // %12
}

} // namespace parrotlichii::ui
