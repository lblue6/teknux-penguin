#include "core/app_settings.hpp"
#include "steamos/xdg_paths.hpp"
#include "ui/main_window.hpp"
#include "ui/theme.hpp"

#include <QApplication>
#include <QIcon>
#include <QPixmap>
#include <QSplashScreen>
#include <QString>
#include <QTimer>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("Teknux Penguin");
    app.setOrganizationName("TeknuxPenguin");
    app.setWindowIcon(QIcon(":/assets/icons/teknoparrot.png"));

    const bool deck_mode = parrotlichii::steamos::XdgPaths::is_steam_deck_mode();
    app.setStyleSheet(parrotlichii::ui::build_application_stylesheet(deck_mode));

    // Show branded Teknux Penguin splash screen while indexing compatible profiles
    QPixmap splash_pixmap(":/assets/splash/teknux_penguin_splash.jpg");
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

    QString tp_root = qEnvironmentVariable("TEKNOPARROT_ROOT");
    if (tp_root.isEmpty()) {
        const auto saved = parrotlichii::core::AppSettings::load(
            parrotlichii::steamos::XdgPaths::config_dir() / "settings.ini");
        if (!saved.teknoparrot_root.empty()) {
            tp_root = QString::fromStdString(saved.teknoparrot_root);
        } else {
            tp_root = QApplication::applicationDirPath();
        }
    }

    parrotlichii::ui::MainWindow window(tp_root, deck_mode);

    // Keep the splash screen visible briefly for a smooth SteamOS launch feel
    QTimer::singleShot(1400, &splash, [&]() {
        if (deck_mode) {
            window.showFullScreen();
        } else {
            window.show();
        }
        splash.finish(&window);
    });

    return app.exec();
}
