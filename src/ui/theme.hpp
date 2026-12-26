#pragma once

#include <QString>

namespace parrotlichii::ui {

/// Color palette extracted strictly from the Teknux Penguin splash artwork
/// (red, blue, charcoal slate, and ice white — no orange/gold accents).
struct BrandPalette {
    static constexpr const char* kBackground      = "#0F141C";
    static constexpr const char* kSurface         = "#151C26";
    static constexpr const char* kSurfaceAlt      = "#1D2634";
    static constexpr const char* kBorder          = "#2B3548";
    static constexpr const char* kTextPrimary     = "#F2F6FA";
    static constexpr const char* kTextMuted       = "#9FB0C4";

    // Logo Red ("TEKNUX" & bottom crimson glow)
    static constexpr const char* kTeknoRed        = "#E01A22";
    static constexpr const char* kTeknoRedHover   = "#FF2E37";
    static constexpr const char* kTeknoRedDark    = "#7A0D16";

    // Logo Blue ("PENGUIN" & top sky-blue glow)
    static constexpr const char* kParrotBlue      = "#1BA1E2";
    static constexpr const char* kParrotBlueHover = "#38B9F7";
    static constexpr const char* kParrotBlueDark  = "#0E4D7A";

    // Neutral status aliases mapped strictly to the image's red/blue/white palette
    static constexpr const char* kStatusOk        = "#1BA1E2";
    static constexpr const char* kStatusWarn      = "#F2F6FA";
    static constexpr const char* kStatusError     = "#E01A22";
};

/// Returns the global Qt StyleSheet implementing the Lichii-inspired layout
/// with Teknux Penguin's strict red, blue, charcoal, and white palette.
[[nodiscard]] QString build_application_stylesheet(bool steam_deck_mode);

} // namespace parrotlichii::ui
