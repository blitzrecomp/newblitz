// BLITZ DS's Coach's Map (Companion Style, docs/BLITZ_DS.md "Companion styles"): what the map reads of the players, filled by
// receiver_targets.cpp (which knows their records) and drawn by ds_view.cpp.
#pragma once

#include <array>
#include <string>

namespace blitz {
    struct MapSnapshot {
        int phase = 0;                 // the play's phase (0x802EA4A8): 1 at the line before the snap, 2 live, 3 after the whistle
        bool whistled = false;         // the play's been whistled dead
        int offense = 0;               // the side with the ball: records 0-6 (side 0) or 7-13 (side 1)
        std::array<float, 14> x{};     // downfield, the game's units (7.8 a yard, the field's middle at 0)
        std::array<float, 14> z{};     // across
        std::array<float, 14> sx{};    // across the game's own picture (its projection, +0x750): which way is the offense's right
        int owner = -1;                // the ball's owner (a record), -1 none
        int passer = -1;               // who may throw and holds the ball, -1 none
        float downfield = 0.0f;        // +1 or -1: which way the offense goes along x; 0 not seen yet
        float line_x = 0.0f;           // the center's x at the line, when downfield is known
        bool throwable = false;        // a human's passer holds the ball behind the line
        bool p1_throws = false;        // ... and he's player 1's
        bool p1_offense_presnap = false;  // at the line, player 1 plays the offense's quarterback
        std::array<int, 3> targets{-1, -1, -1};  // the receivers in button order (C-left, C-down, C-right)
        std::array<std::string, 3> glyphs;       // player 1's buttons for them (PromptFont)
    };
    bool map_snapshot(MapSnapshot& out);  // receiver_targets.cpp; main thread
}
