#include "core/app_settings.hpp"
#include "steamos/steam_shortcut_writer.hpp"
#include "steamos/xdg_paths.hpp"
#include "ui/main_window.hpp"
#include "ui/theme.hpp"

#include <QApplication>
#include <QIcon>
#include <QPixmap>
#include <QSplashScreen>
#include <QString>
#include <QTimer>
#include <filesystem>
#include <vector>

namespace {

/// Checks whether `dir` looks like a valid TeknoParrotUi installation folder.
bool has_game_profiles(const std::filesystem::path& dir) {
    std::error_code ec;
    return !dir.empty() && std::filesystem::is_directory(dir / "GameProfiles", ec);
}

/// Discovers TeknoParrotUi automatically next to the AppImage or in common
/// Steam Deck locations so users do not need Launch Options.
QString detect_teknoparrot_root() {
    namespace fs = std::filesystem;

    // 1. Explicit env var takes highest priority.
    const QString env_root = qEnvironmentVariable("TEKNOPARROT_ROOT");
    if (!env_root.isEmpty() && has_game_profiles(env_root.toStdString())) {
        return env_root;
    }

    // 2. Saved user preference from "Set BIOS / TP Folder...".
    const auto saved = parrotlichii::core::AppSettings::load(
        (parrotlichii::steamos::XdgPaths::config_dir() / "settings.ini").string());
    if (!saved.teknoparrot_root.empty() && has_game_profiles(saved.teknoparrot_root)) {
        return QString::fromStdString(saved.teknoparrot_root);
    }

    // 3. Probe directories next to the .AppImage, executable, and common Deck paths.
    std::vector<fs::path> search_bases;
    const QString appimage_path = qEnvironmentVariable("APPIMAGE");
    if (!appimage_path.isEmpty()) {
        search_bases.push_back(fs::path(appimage_path.toStdString()).parent_path());
    }
    search_bases.push_back(fs::path(QApplication::applicationDirPath().toStdString()));

    const QString home = qEnvironmentVariable("HOME");
    if (!home.isEmpty()) {
        const fs::path h(home.toStdString());
        search_bases.push_back(h / "TeknuxPenguin");
        search_bases.push_back(h / "Desktop");
        search_bases.push_back(h / "Downloads");
        search_bases.push_back(h);
    }

    std::error_code ec;
    for (const auto& base : search_bases) {
        if (!fs::is_directory(base, ec)) {
            continue;
        }
        if (has_game_profiles(base)) {
            return QString::fromStdString(base.string());
        }
        for (const auto& entry : fs::directory_iterator(base, fs::directory_options::skip_permission_denied, ec)) {
            if (entry.is_directory(ec) && has_game_profiles(entry.path())) {
                return QString::fromStdString(entry.path().string());
            }
        }
    }

    return env_root.isEmpty() ? QApplication::applicationDirPath() : env_root;
}

} // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("Teknux Penguin");
    app.setOrganizationName("TeknuxPenguin");
    app.setWindowIcon(QIcon(":/assets/icons/teknux_penguin.png"));

    const bool deck_mode = parrotlichii::steamos::XdgPaths::is_steam_deck_mode();
    app.setStyleSheet(parrotlichii::ui::build_application_stylesheet(deck_mode));

    // Automatically install Steam Deck Gaming Mode artwork (Capsule, Wide Capsule,
    // Hero, Logo, Icon) into Steam's userdata/*/config/grid/ for Teknux Penguin.
    parrotlichii::steamos::SteamShortcutWriter::install_launcher_artwork();

    // Show branded Teknux Penguin splash screen (PNG is built directly into Qt6Gui,
    // avoiding missing JPEG imageformat plugins inside AppImages on SteamOS).
    QPixmap splash_pixmap(":/assets/splash/teknux_penguin_splash.png");
    if (splash_pixmap.isNull()) {
        splash_pixmap = QPixmap(800, 450);
        splash_pixmap.fill(QColor("#0F141C"));
    }
    QSplashScreen splash(splash_pixmap.scaled(
        deck_mode ? 960 : 800,
        deck_mode ? 540 : 450,
        Qt::KeepAspectRatio,
        Qt::SmoothTransformation));
    splash.setWindowFlags(Qt::SplashScreen | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    splash.show();
    splash.showMessage(
        "Loading Teknux Penguin arcade library...",
        Qt::AlignBottom | Qt::AlignHCenter,
        QColor("#F2F6FA"));
    app.processEvents();

    // Keep MainWindow off the first paint tick so Wayland/KWin displays the
    // full-color PNG splash screen immediately instead of a black buffer while
    // scanning the GameProfiles/Metadata directories.
    const QString tp_root = detect_teknoparrot_root();
    parrotlichii::ui::MainWindow* window = nullptr;

    QTimer::singleShot(150, &app, [&]() {
        window = new parrotlichii::ui::MainWindow(tp_root, deck_mode);
        window->setAttribute(Qt::WA_DeleteOnClose);
        QTimer::singleShot(1200, &splash, [&]() {
            if (deck_mode) {
                window->showFullScreen();
            } else {
                window->show();
            }
            splash.finish(window);
        });
    });

    return app.exec();
}
