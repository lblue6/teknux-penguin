#pragma once

#include <string>
#include <vector>

namespace parrotlichii::core {

/// One-to-one binding between an arcade JVS/IO input action (matching
/// TeknoParrot XML <InputMapping> names) and the built-in Steam Deck controller.
struct DeckBinding {
    std::string input_mapping;    ///< e.g. "P1Button1", "Service1", "Test"
    std::string deck_control;     ///< e.g. "BTN_X", "BTN_SELECT", "DPAD_UP"
    std::string friendly_label;   ///< Short label shown in the UI
};

/// Provides a zero-config, arcade-ready Steam Deck controller layout so users
/// can jump straight into games like Contra: Evolution without manual mapping.
class DeckKeymap {
public:
    /// Returns the default single-player arcade layout for the Steam Deck.
    [[nodiscard]] static std::vector<DeckBinding> default_player1_bindings();

    /// Returns the human-readable Steam Deck control for a given XML InputMapping.
    [[nodiscard]] static std::string lookup_control(const std::string& input_mapping);
};

} // namespace parrotlichii::core
