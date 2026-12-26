#include "core/deck_keymap.hpp"

namespace parrotlichii::core {

std::vector<DeckBinding> DeckKeymap::default_player1_bindings() {
    return {
        {"P1ButtonUp",    "DPAD_UP / LSTICK_UP",    "Up"},
        {"P1ButtonDown",  "DPAD_DOWN / LSTICK_DOWN","Down"},
        {"P1ButtonLeft",  "DPAD_LEFT / LSTICK_LEFT","Left"},
        {"P1ButtonRight", "DPAD_RIGHT / LSTICK_RIGHT","Right"},
        {"P1Button1",     "BTN_X",                  "Shoot / Action 1"},
        {"P1Button2",     "BTN_A",                  "Jump / Action 2"},
        {"P1Button3",     "BTN_B / BTN_Y",          "Select / Action 3"},
        {"P1ButtonStart", "BTN_START (Menu)",       "Start"},
        {"Service1",      "BTN_SELECT (View)",      "Coin / Service"},
        {"Test",          "L3 + R3",                "Test Menu"}
    };
}

std::string DeckKeymap::lookup_control(const std::string& input_mapping) {
    for (const auto& binding : default_player1_bindings()) {
        if (binding.input_mapping == input_mapping) {
            return binding.deck_control;
        }
    }
    return {};
}

} // namespace parrotlichii::core
