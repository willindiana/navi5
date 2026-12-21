/* Navi5 — Options menu: About, and Log out behind an explicit confirmation.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include "nuvio_input.h"
#include <cstdint>

namespace ui {
// UI thread only, no I/O. Parent draws it and performs the logout.
struct OptionsMenu {
    enum class State { Closed, Menu, About, Confirm };
    enum class Action { None, Logout, FanartKey };
    enum Row { RowAbout = 0, RowFanartKey = 1, RowLogout = 2, RowCount = 3 };
    State state = State::Closed;
    int row = RowAbout;
    bool fanart_row = true;   // false in builds without a Fanart.tv project key: the row is hidden
    int rows() const { return fanart_row ? RowCount : RowCount - 1; }
    int slot(int r) const { return !fanart_row && r > RowFanartKey ? r - 1 : r; }   // drawn position
    bool open() const { return state != State::Closed; }
    void show() { state = State::Menu; row = RowAbout; }
    void close() { state = State::Closed; }
    // Circle wins ties, so a combined press can never confirm.
    Action input(uint32_t pressed) {
        if (state == State::Closed) return Action::None;
        if (pressed & NUVIO_BTN_OPTIONS) { state = State::Closed; return Action::None; }
        if (pressed & NUVIO_BTN_CIRCLE) {
            state = state == State::Menu ? State::Closed : State::Menu;
            return Action::None;
        }
        if (state == State::Menu) {
            if ((pressed & NUVIO_BTN_UP) && !(pressed & NUVIO_BTN_DOWN) && row > 0) {
                if (--row == RowFanartKey && !fanart_row) --row;
            } else if ((pressed & NUVIO_BTN_DOWN) && !(pressed & NUVIO_BTN_UP) && row < RowCount - 1) {
                if (++row == RowFanartKey && !fanart_row) ++row;
            }
        }
        if (!(pressed & NUVIO_BTN_CROSS)) return Action::None;
        switch (state) {
        case State::Menu:
            if (row == RowFanartKey) return Action::FanartKey;   // parent opens the key editor; menu stays open
            state = row == RowAbout ? State::About : State::Confirm;
            return Action::None;
        case State::About: state = State::Menu; return Action::None;
        case State::Confirm: state = State::Closed; return Action::Logout;
        case State::Closed: break;
        }
        return Action::None;
    }
};
} // namespace ui
