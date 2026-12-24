// What a play does to the drive on the companion board (ds_view.cpp), as it happens (blitz_ds_play) and when a load brings the
// game back from the companion log (companion_reload). Pure, so the two can be tested against each other
// (tests/companion_log_test.cpp).
//
// `played` is the game's own word on the play just run (0x802EA50C: 0 from scrimmage, 1 a kickoff, 4 an extra point), never the
// snap the play before it promised: at the end of a half that promise ("1st & goal at opp 16") is never kept, the kickoff that
// follows has no play select, and a return by the side whose drive the half cut short read as that drive's next play
// (the team's Duo, 2026-12-24: "1ST & GOAL, OSU 16: RETURN", then a drive of -13 yards).
#pragma once
#include <cstddef>

namespace blitz::drive_rules {
    constexpr int scrimmage = 0, kickoff = 1, extra_point = 4;

    // The ball changed hands on a play from scrimmage. A kickoff always gives it away, and that's no turnover.
    inline bool changed_hands(int played, int next_kind, int side_before, int side_after) {
        return played == scrimmage && next_kind == scrimmage && side_before >= 0 && side_before != side_after;
    }

    // The play is one of the drive on the board: it goes on the list and in its count.
    inline bool counts(int played, int drive_side) { return played == scrimmage && drive_side >= 0; }

    // The drive goes on after it, with the same side at a new snap from scrimmage.
    inline bool goes_on(int played, int drive_side, int next_side, int next_kind, bool turnover) {
        return played == scrimmage && drive_side >= 0 && next_side == drive_side && next_kind == scrimmage && !turnover;
    }

    // The first of `plays` (companion::Play) in the drive under way at their end; plays.size() when none is yet. A marker (a
    // quarter's end) isn't a play.
    template <class Plays>
    size_t drive_first(const Plays& plays) {
        size_t first = plays.size();
        for (size_t i = plays.size(); i > 0; i--) {
            const auto& p = plays[i - 1];
            if (p.marker()) continue;
            if (p.kind != scrimmage || p.ball_after != p.side || p.next_kind != scrimmage) break;
            first = i - 1;
        }
        return first;
    }
}
