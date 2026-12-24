// BLITZ DS (docs/BLITZ_DS.md, 1.0.9): which window gets the game's picture, in every mode at every moment, decided here and
// nowhere else. tall_view.cpp calls it every frame and logs each change ([ds] mode=...). Nothing of the app in it, so
// tests/ds_layout_test.cpp can check it.
//
// The rule (team, 2026-12-02, for the Retroid Pocket Duo):
//   - The game is on the top screen, unless Settings → DS → Game Screen is Bottom.
//   - Play select is always on the bottom screen, where a thumb picks (Both, Companion and Stylus), unless Game Screen is
//     Bottom, which has the whole game there anyway.
//   - Both: during a play the tall picture spans the two screens.
//   - Companion: the drive board on the screen the game isn't on. Settings → DS → Companion Screen (2026-12-23, the team's Duo:
//     "I don't like having to switch my eyes"): Always Bottom keeps the game, play select included, on the top screen and
//     the board on the bottom at every moment; Follows Play Select is the 1.0.9 rule (play select moves to the bottom, the
//     board to the top). Auto: Always Bottom where the first window is the upper screen (the Duo), Follows elsewhere.
//   - Stylus: the touch part (the wheel and its tiles) always on the bottom screen, like a DS or a 3DS: the game always on
//     the top. Game Screen doesn't move it. On a device whose game window is the upper screen (the Duo), the wheel is drawn
//     on the second window (stylus_second).
//   - Controller: the game on the top, the touch controller on the game's own window's screen. Where the game's window is
//     the upper screen that's the same screen (known: no controller on the Duo's bottom; it's skipped with a pad in hand).
//
// Windows: the first is the game's own (Android: the activity; the menus and Settings), the second the other screen
// (a Presentation). first_upper: the first window is the upper screen (BlitzLauncher.firstIsUpper; a Duo: yes).
// rt64 (RT64's blitz_ds_mode): 1 the tall picture over both, 2 the picture on the first window and the second's panel on the
// other, 3 the picture on the second and the first's UI (and the board, panel_first) on the first.
#pragma once

namespace blitz::ds_layout {
    enum Mode { Both = 0, Companion = 1, Stylus = 2, Controller = 3 };
    enum CompanionScreen { CompanionAuto = 0, CompanionAlwaysBottom = 1, CompanionFollows = 2 };

    // Companion Screen's answer for this device: the board always on the bottom (the game never moves).
    inline bool companion_fixed(int companion_screen, bool first_upper) {
        return companion_screen == CompanionAlwaysBottom || (companion_screen == CompanionAuto && first_upper);
    }

    inline const char* mode_name(int mode) {
        switch (mode) {
            case Both: return "Both";
            case Companion: return "Companion";
            case Stylus: return "Stylus";
            case Controller: return "Controller";
            default: return "?";
        }
    }

    struct In {
        int mode = Both;
        bool first_upper = false;   // the first window is the upper screen
        bool game_bottom = false;   // Settings → DS → Game Screen: Bottom
        bool play_select = false;   // the game's play select is up
        bool tall = false;          // Both, in a play: the tall picture over both screens
        int companion_screen = CompanionFollows;  // Settings → DS → Companion Screen (CompanionScreen)
    };

    struct Out {
        int rt64 = 2;               // RT64's blitz_ds_mode
        bool picture_upper = true;  // the game's picture is on the upper screen (meaningless with rt64 1)
        bool panel_first = false;   // the drive board on the first window (the second has the picture)
        bool stylus_second = false; // Stylus's wheel on the second window (the first is the upper screen)
        bool operator==(const Out& o) const {
            return rt64 == o.rt64 && picture_upper == o.picture_upper && panel_first == o.panel_first && stylus_second == o.stylus_second;
        }
        bool operator!=(const Out& o) const { return !(*this == o); }
    };

    inline Out decide(const In& in) {
        Out out;
        out.stylus_second = in.mode == Stylus && in.first_upper;
        if (in.mode == Both && in.tall) {
            out.rt64 = 1;
            return out;
        }
        bool upper = true;
        switch (in.mode) {
            case Companion: upper = !in.game_bottom && (companion_fixed(in.companion_screen, in.first_upper) || !in.play_select); break;
            case Stylus: upper = !in.play_select; break;  // the stylus part is the bottom's: Game Screen doesn't move it
            case Controller: upper = true; break;
            default: upper = !in.game_bottom && !in.play_select; break;  // Both, outside a play
        }
        out.picture_upper = upper;
        const bool picture_first = upper == in.first_upper;
        out.rt64 = picture_first ? 2 : 3;
        // The board goes with the picture's other screen: on the second window by itself (rt64 2), on the first when the
        // picture's on the second (Companion always; every mode's play select). Not Stylus in play (its wheel has the first
        // window) nor Controller (the touch controller), nor Both's menus (the BLITZ DS title).
        out.panel_first = out.rt64 == 3 && in.mode != Controller && (in.mode == Companion || in.play_select);
        return out;
    }
}
