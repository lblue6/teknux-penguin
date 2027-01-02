#include "ui/spotlight_header.hpp"

#include "ui/theme.hpp"

#include <QFont>
#include <QHBoxLayout>
#include <QIcon>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPen>
#include <QSizePolicy>
#include <QVBoxLayout>
#include <cmath>

namespace parrotlichii::ui {

namespace {

/// Draws a crisp gear icon via QPainter so the Setting button never depends
/// on emoji fonts or external SVG plugins on SteamOS/AppImage.
QIcon make_gear_icon(const QColor& color, int size = 16) {
    QPixmap pix(size, size);
    pix.fill(Qt::transparent);

    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.translate(size / 2.0, size / 2.0);

    const double outer_r = size * 0.44;
    const double inner_r = size * 0.31;
    const double hole_r = size * 0.14;
    constexpr int kTeeth = 8;

    QPainterPath path;
    for (int i = 0; i < kTeeth; ++i) {
        const double a0 = (i * 2.0 * M_PI) / kTeeth;
        const double a1 = a0 + (M_PI / kTeeth) * 0.35;
        const double a2 = a0 + (M_PI / kTeeth) * 0.85;
        const double a3 = a0 + (M_PI / kTeeth) * 1.20;
        const QPointF p0(std::cos(a0) * inner_r, std::sin(a0) * inner_r);
        const QPointF p1(std::cos(a1) * outer_r, std::sin(a1) * outer_r);
        const QPointF p2(std::cos(a2) * outer_r, std::sin(a2) * outer_r);
        const QPointF p3(std::cos(a3) * inner_r, std::sin(a3) * inner_r);
        if (i == 0) {
            path.moveTo(p0);
        } else {
            path.lineTo(p0);
        }
        path.lineTo(p1);
        path.lineTo(p2);
        path.lineTo(p3);
    }
    path.closeSubpath();

    QPainterPath hole;
    hole.addEllipse(QPointF(0, 0), hole_r, hole_r);
    path = path.subtracted(hole);

    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawPath(path);
    p.end();
    return QIcon(pix);
}

} // namespace

SpotlightHeader::SpotlightHeader(QWidget* parent)
    : QFrame(parent),
      banner_pixmap_(":/assets/ui/spotlight_banner.png") {
    setObjectName("SpotlightCard");
    setMinimumHeight(190);

    auto* root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(24, 24, 24, 22);
    root_layout->setSpacing(10);
    root_layout->addStretch(1);

    title_label_ = new QLabel("Select a TeknoParrot game", this);
    QFont title_font = title_label_->font();
    title_font.setPointSize(21);
    title_font.setBold(true);
    title_label_->setFont(title_font);
    title_label_->setStyleSheet(QString("background: transparent; color: %1;").arg(BrandPalette::kTextPrimary));

    // Pill badges row (Platform, Runner, AMD status)
    auto* badge_row = new QHBoxLayout();
    badge_row->setSpacing(8);

    const QString pill_base =
        "border-radius: 10px; padding: 3px 10px; font-size: 11px; font-weight: 600;";

    platform_badge_ = new QLabel("Arcade PC", this);
    platform_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
        .arg(BrandPalette::kSurfaceAlt, BrandPalette::kTextMuted, pill_base));

    runner_badge_ = new QLabel("TeknoParrot", this);
    runner_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
        .arg(BrandPalette::kSurfaceAlt, BrandPalette::kTextPrimary, pill_base));

    amd_badge_ = new QLabel("AMD: OK", this);
    amd_badge_->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    amd_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
        .arg(BrandPalette::kParrotBlue, BrandPalette::kTextPrimary, pill_base));

    badge_row->addWidget(platform_badge_);
    badge_row->addWidget(runner_badge_);
    badge_row->addWidget(amd_badge_);
    badge_row->addStretch(1);

    // Primary action row: Play, Setting (placeholder, inactive), + Add to Steam
    auto* action_row = new QHBoxLayout();
    action_row->setSpacing(10);

    play_btn_ = new QPushButton("▶  Play", this);
    play_btn_->setObjectName("PlayButton");

    setting_btn_ = new QPushButton("Setting", this);
    setting_btn_->setObjectName("SettingButton");
    setting_btn_->setFont(play_btn_->font());
    setting_btn_->setIcon(make_gear_icon(QColor(BrandPalette::kTextPrimary), 16));
    setting_btn_->setIconSize(QSize(16, 16));
    setting_btn_->setEnabled(true);

    steam_btn_ = new QPushButton("+ Add to Steam", this);
    steam_btn_->setObjectName("SteamButton");

    action_row->addWidget(play_btn_);
    action_row->addWidget(setting_btn_);
    action_row->addWidget(steam_btn_);
    action_row->addStretch(1);

    root_layout->addWidget(title_label_);
    root_layout->addLayout(badge_row);
    root_layout->addSpacing(4);
    root_layout->addLayout(action_row);

    connect(play_btn_, &QPushButton::clicked, this, [this]() {
        if (!current_game_id_.isEmpty()) {
            emit play_requested(current_game_id_);
        }
    });
    connect(setting_btn_, &QPushButton::clicked, this, [this]() {
        emit settings_requested();
    });
    connect(steam_btn_, &QPushButton::clicked, this, [this]() {
        if (!current_game_id_.isEmpty()) {
            emit add_to_steam_requested(current_game_id_);
        }
    });
}

void SpotlightHeader::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const QRectF r = rect().adjusted(1, 1, -1, -1);
    QPainterPath clip;
    clip.addRoundedRect(r, 10, 10);
    p.setClipPath(clip);

    // Base dark surface
    p.fillRect(r, QColor(BrandPalette::kSurface));

    // Scaled arcade cabinets banner artwork
    if (!banner_pixmap_.isNull()) {
        const QPixmap scaled = banner_pixmap_.scaled(
            rect().size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        const int sx = (scaled.width() - rect().width()) / 2;
        const int sy = (scaled.height() - rect().height()) / 2;
        p.drawPixmap(rect(), scaled, QRect(sx, sy, rect().width(), rect().height()));
    }

    // Smooth dark gradient scrim from left so text & buttons remain crisp
    QLinearGradient scrim(0, 0, r.width(), 0);
    scrim.setColorAt(0.0, QColor(15, 20, 28, 225));
    scrim.setColorAt(0.45, QColor(15, 20, 28, 165));
    scrim.setColorAt(1.0, QColor(15, 20, 28, 55));
    p.fillRect(r, scrim);

    // Top red & bottom blue brand accent lines
    p.setClipping(false);
    p.setPen(QPen(QColor(BrandPalette::kBorder), 1));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r, 10, 10);

    p.fillRect(QRectF(10, 0, r.width() - 18, 3), QColor(BrandPalette::kTeknoRed));
    p.fillRect(QRectF(10, r.height() - 1, r.width() - 18, 2), QColor(BrandPalette::kParrotBlue));
}

void SpotlightHeader::set_game(const core::GameEntry& game) {
    current_game_id_ = QString::fromStdString(game.id);
    title_label_->setText(QString::fromStdString(game.display_name));

    const QString platform = game.platform.empty() ? "Arcade PC" : QString::fromStdString(game.platform);
    platform_badge_->setText(platform);
    runner_badge_->setText(QString::fromStdString(game.emulator_type));

    const QString pill_base =
        "border-radius: 10px; padding: 3px 10px; font-size: 11px; font-weight: 700;";
    const QString amd = QString::fromStdString(core::gpu_compat_to_string(game.amd));
    amd_badge_->setText("AMD: " + amd);
    if (game.amd == core::GpuCompat::Ok) {
        amd_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
            .arg(BrandPalette::kParrotBlue, BrandPalette::kTextPrimary, pill_base));
    } else if (game.amd == core::GpuCompat::HasIssues) {
        amd_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
            .arg(BrandPalette::kSurfaceAlt, BrandPalette::kStatusWarn, pill_base));
    } else if (game.amd == core::GpuCompat::No) {
        amd_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
            .arg(BrandPalette::kTeknoRedDark, BrandPalette::kTextPrimary, pill_base));
    } else {
        amd_badge_->setStyleSheet(QString("background: %1; color: %2; %3")
            .arg(BrandPalette::kSurfaceAlt, BrandPalette::kTextMuted, pill_base));
    }
}

void SpotlightHeader::set_gamepad_focus(int action_index) {
    const QString focus_ring = "border: 2px solid #F2F6FA;";
    play_btn_->setStyleSheet(action_index == 0 ? focus_ring : QString());
    setting_btn_->setStyleSheet(action_index == 1 ? focus_ring : QString());
    steam_btn_->setStyleSheet(action_index == 2 ? focus_ring : QString());
}

void SpotlightHeader::trigger_action(int action_index) {
    if (action_index == 0 && play_btn_) {
        play_btn_->click();
    } else if (action_index == 1 && setting_btn_) {
        setting_btn_->click();
    } else if (action_index == 2 && steam_btn_) {
        steam_btn_->click();
    }
}

} // namespace parrotlichii::ui
