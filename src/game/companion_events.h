// What a play was, from the game's own state at its top and at its end (companion_log.cpp; docs/COMPANION_LOG.md).
// Header only and free of the recompiler, so tests/companion_log_test.cpp can feed it recorded state sequences.
//
// The game state block (0x802EA420, the arcade's game_info_t; build/analysis/rules_realism.md) is read twice a play:
//   - at the top of the per-play loop (checkpoint.cpp's hook at 0x802FF8E8): the next play exactly, before play select;
//   - where every play-outcome path of the game loop joins (play_log.cpp, 0x80301E0C): `play_type` and the spot, down,
//     marker and offense already describe the NEXT play, while `last_play_type` (set from play_type just before the result
//     is worked out), `game_flags`, `play_result` and `off_init` still describe the one just run.
// The team stats (0x802CA7D0, the arcade's tdata_blocks[2], 0x90 bytes a side) are the game's own counters for its stats
// screen; a play's change in them says what it was (an interception, a lost fumble, a sack, a pass or a run) without
// guessing from who has the ball.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

namespace blitz::companion {
    // play_type / last_play_type (arcade PT_*). The N64 game only uses 0, 1 and 4: punts and field goals are plays from
    // scrimmage, told apart by the ball's flags and the result.
    enum PlayType { PtNormal = 0, PtKickoff = 1, PtExtraPoint = 4 };
    // game_flags (arcade GF_*), cleared when the next play starts.
    enum Flags : uint32_t {
        GfRecInEz = 0x1, GfLeftEz = 0x2, GfThroughUprights = 0x4, GfPossChange = 0x8, GfBobble = 0x10, GfFdLineCrossed = 0x20,
        GfFwdPass = 0x40, GfPassThrown = 0x80, GfPunted = 0x100, GfKicked = 0x200, GfPlayEnding = 0x400, GfFumble = 0x800,
        GfQuickKick = 0x1000, GfAirCatch = 0x2000, GfCrossLos = 0x4000, GfHiking = 0x8000, GfOnside = 0x10000,
        GfOpeningKick = 0x40000,
    };
    // play_result (arcade PR_*), jump table ovl_a 0x80337860.
    enum Result {
        PrDown = 0, PrTouchdown = 1, PrSafety = 2, PrPatSafety = 3, PrNewPossession = 4, PrIncomplete = 5, PrFumbledOob = 6,
        PrFieldGoal = 7, PrExtraPoint = 8, PrMissedKick = 9, PrFailedConversion = 10, PrConversion = 11, PrPuntOob = 12,
        PrDownedPunt = 13, PrKickoffOob = 14, PrTouchback = 15,
    };

    // The words of tdata_t the companion uses (word index into a side's 36).
    enum StatWord {
        StFirstDowns = 1, StTouchdowns = 2, StPassTds = 3, StSafeties = 4, StFgAttempts = 5, StFieldGoals = 6, StExtraPoints = 8,
        StTwoPtConvs = 9, StTwoPtAttempts = 10, StPunts = 12, StInterceptions = 15, StFumbles = 16, StLostFumbles = 17,
        StRushes = 18, StRushYards = 19, StPasses = 20, StCompletions = 21, StPassYards = 22, StSacks = 26, StWords = 36,
    };

    struct State {
        int phase = 0;          // 2 a game being played
        int quarter = 0;        // 0-3, 4-6 overtime
        int clock = 0;          // seconds left in the quarter
        int off_side = 0;       // the side with the ball
        int off_init = 0;       // the side that had it at the snap (at a play's end: of the play just run)
        int los = 0;            // yards from the offense's own goal line
        int old_los = 0;        // the snap's spot of the play just run
        int down = 0;           // 1-4, -1 on a conversion try
        int first_down = 0;     // the marker (100 = goal to go)
        int off_turnover = 0;   // turnover on downs just happened
        int play_type = 0;      // next play (at an end) / this play (at a top)
        int last_play_type = 0; // the play just run (at an end)
        uint32_t flags = 0;     // game_flags
        int result = 0;         // play_result
        int score[2] = {0, 0};  // totals
        bool has_stats = false;
        int32_t stats[2][StWords] = {};
    };

    enum Event {
        EvNone = 0, EvKickoff, EvOnside, EvPunt, EvFieldGoal, EvFieldGoalMissed, EvExtraPoint, EvExtraPointMissed, EvTwoPoint,
        EvTwoPointFailed, EvTouchdown, EvSafety, EvInterception, EvFumbleLost, EvDowns, EvIncomplete, EvSack, EvPass, EvRun,
        EvPlay, EvQuarterEnd, EvHalfEnd, EvGameEnd, EvCount
    };
    inline const char* event_name(int e) {
        static const char* const names[EvCount] = {
            "none", "kickoff", "onside", "punt", "field_goal", "field_goal_missed", "extra_point", "extra_point_missed",
            "two_point", "two_point_failed", "touchdown", "safety", "interception", "fumble_lost", "downs", "incomplete",
            "sack", "pass", "run", "play", "quarter_end", "half_end", "game_end"};
        return e >= 0 && e < EvCount ? names[e] : "none";
    }
    inline int event_from_name(const std::string& s) {
        for (int e = 0; e < EvCount; e++)
            if (s == event_name(e)) return e;
        return EvNone;
    }

    // How sure the call is: 2 the game's own result or counters say so, 1 inferred from state changes, 0 a guess.
    struct Call {
        int event = EvNone;
        int side = 0;            // the offense at the snap (the kicking side on a kickoff or punt)
        int ball_after = 0;      // the side with the ball for the next play
        bool turnover = false;   // the ball lost: interception, lost fumble, downs (never a kickoff, punt or score)
        bool first_down = false;
        bool touchdown = false;  // anybody's, on this play (a return or a defensive score too)
        int td_side = -1;        // whose touchdown
        bool has_gain = false;   // a gain that means something: the same side kept the ball, or scored
        int gain = 0;
        int scored[2] = {0, 0};
        std::string how;         // more words: "pass", "run", "return", "touchback", "interception return", ...
        int confidence = 0;
    };

    inline int stat_delta(const State& a, const State& b, int side, int word) {
        if (!a.has_stats || !b.has_stats || side < 0 || side > 1) return 0;
        return b.stats[side][word] - a.stats[side][word];
    }

    // snap: the state at the play's top (have_snap false: not seen, e.g. the first play after a load from before this log).
    // end: at the join, the play just run. Pure: the same input always gives the same call.
    inline Call classify(const State& snap, bool have_snap, const State& end) {
        Call c;
        const int last = end.last_play_type;
        const uint32_t f = end.flags;
        const int res = end.result;
        const int init = end.off_init & 1;
        c.ball_after = end.off_side & 1;
        const int before[2] = {have_snap ? snap.score[0] : end.score[0], have_snap ? snap.score[1] : end.score[1]};
        for (int s = 0; s < 2; s++) c.scored[s] = end.score[s] - before[s] > 0 ? end.score[s] - before[s] : 0;
        const bool stats = have_snap && snap.has_stats && end.has_stats;
        const int snap_los = have_snap ? snap.los : end.old_los;

        if (last == PtKickoff) {
            // A quick kick (every kickoff but the half's opening one and an onside try) starts mid-return, with the
            // receiver already holding the ball: off_init is the receiver. A real kick's off_init is the kicker.
            const int kicker = (f & GfQuickKick) ? 1 - init : init;
            c.side = kicker;
            c.event = (f & GfOnside) ? EvOnside : EvKickoff;
            c.confidence = 2;
            if (res == PrTouchdown) {
                c.touchdown = true;
                c.td_side = c.scored[0] >= 6 ? 0 : c.scored[1] >= 6 ? 1 : 1 - kicker;
                c.how = c.td_side == kicker ? "recovered for a touchdown" : "returned for a touchdown";
            }
            else if (res == PrTouchback) c.how = "touchback";
            else if (res == PrKickoffOob) c.how = "out of bounds";
            else if (res == PrSafety) c.how = "returner tackled in the end zone";
            else if (c.ball_after == kicker) c.how = (f & GfOnside) ? "recovered by the kicking team" : "fumbled, kicking team recovers";
            else c.how = (f & GfOnside) ? "receiving team recovers" : "returned";
            return c;
        }

        if (last == PtExtraPoint) {
            c.side = init;
            c.confidence = 2;
            if (res == PrConversion || c.scored[init] == 2) c.event = EvTwoPoint;
            else if (res == PrFailedConversion) c.event = EvTwoPointFailed;
            else if (res == PrExtraPoint || c.scored[init] == 1) c.event = EvExtraPoint;
            else if (res == PrMissedKick) c.event = EvExtraPointMissed;
            else if (res == PrPatSafety) {
                c.event = EvTwoPointFailed;
                c.how = "safety on the try";
            }
            else {
                c.event = EvTwoPointFailed;  // a try with no points and no result we know
                c.confidence = 1;
            }
            return c;
        }

        // A play from scrimmage, a punt or a field goal.
        c.side = init;
        const int other = 1 - init;
        if (f & GfPunted) {
            c.event = EvPunt;
            c.confidence = 2;
            if (res == PrTouchdown) {
                c.touchdown = true;
                c.td_side = c.scored[init] >= 6 ? init : other;
                c.how = c.td_side == other ? "returned for a touchdown" : "muffed, kicking team scores";
            }
            else if (res == PrPuntOob) c.how = "out of bounds";
            else if (res == PrDownedPunt) c.how = "downed";
            else if (res == PrTouchback) c.how = "touchback";
            else if (res == PrSafety) c.how = c.scored[other] >= 2 ? "safety" : "returner tackled in the end zone";
            else if (c.ball_after == init) c.how = "muffed, kicking team recovers";
            else c.how = "returned";
            return c;
        }
        if (res == PrFieldGoal) {
            c.event = EvFieldGoal;
            c.confidence = 2;
            return c;
        }
        if (res == PrMissedKick) {
            c.event = EvFieldGoalMissed;
            c.confidence = 2;
            return c;
        }
        if ((f & GfKicked) && c.ball_after != init && res == PrNewPossession) {
            c.event = EvFieldGoalMissed;  // blocked or short and returned
            c.how = "blocked or returned";
            c.confidence = 1;
            return c;
        }

        // Who threw, who ran, from the game's own counters where they changed; else from the flags.
        const bool int_stat = stats && stat_delta(snap, end, other, StInterceptions) > 0;
        const bool fum_stat = stats && stat_delta(snap, end, init, StLostFumbles) > 0;
        const bool sack_stat = stats && stat_delta(snap, end, other, StSacks) > 0;
        // The game's stats screen counts a completed forward pass as a pass and a ball caught behind the line as a run
        // (the arcade nfl.c): its counters decide, then the flags.
        const bool comp_stat = stats && stat_delta(snap, end, init, StCompletions) > 0;
        const bool att_stat = stats && stat_delta(snap, end, init, StPasses) > 0;
        const bool rush_stat = stats && stat_delta(snap, end, init, StRushes) > 0;
        const bool pass_stat = comp_stat || (att_stat && !rush_stat);
        const bool passed = att_stat || comp_stat || (f & (GfFwdPass | GfPassThrown)) != 0;

        if (res == PrSafety) {
            c.event = EvSafety;
            c.confidence = 2;
            c.how = sack_stat ? "sack" : passed ? "pass" : "run";
            return c;
        }
        if (res == PrTouchdown) {
            c.event = EvTouchdown;
            c.touchdown = true;
            c.confidence = 2;
            c.td_side = c.scored[init] >= 6 ? init : c.scored[other] >= 6 ? other : (f & GfPossChange) ? other : init;
            if (c.td_side == init) {
                c.has_gain = true;
                c.gain = 100 - snap_los;
                c.how = (f & GfPossChange) ? "recovered" : (f & GfFwdPass) ? "pass" : "run";
            }
            else {
                c.turnover = true;
                c.how = int_stat ? "interception return" : fum_stat ? "fumble return" : (f & GfFumble) ? "fumble return"
                      : passed ? "interception return" : "return";
                if (!int_stat && !fum_stat) c.confidence = 1;
            }
            return c;
        }

        // The ball changed hands on a play from scrimmage: turnover on downs, an interception or a lost fumble.
        if (c.ball_after != init) {
            c.turnover = true;
            if (end.off_turnover != 0 || ((res == PrDown || res == PrIncomplete) && !(f & GfPossChange))) {
                c.event = EvDowns;
                c.confidence = end.off_turnover != 0 ? 2 : 1;
                c.how = res == PrIncomplete ? "incomplete" : "short";
                return c;
            }
            if (int_stat) { c.event = EvInterception; c.confidence = 2; }
            else if (fum_stat) { c.event = EvFumbleLost; c.confidence = 2; }
            else if ((f & GfFumble) && !(f & GfPassThrown)) { c.event = EvFumbleLost; c.confidence = 1; }
            else if (passed && !(f & GfFumble)) { c.event = EvInterception; c.confidence = 1; }
            else { c.event = (f & GfFumble) ? EvFumbleLost : EvInterception; c.confidence = 0; }
            return c;
        }

        // The same side keeps it.
        c.has_gain = true;
        c.gain = end.los - snap_los;
        c.first_down = end.down == 1 && (res == PrDown || res == PrFumbledOob) && end.play_type == PtNormal;
        c.confidence = stats ? 2 : 1;
        if (res == PrIncomplete) {
            c.event = EvIncomplete;
            c.has_gain = false;
            c.gain = 0;
            c.first_down = false;
            c.confidence = 2;
        }
        else if (sack_stat) c.event = EvSack;
        else if (pass_stat || (!stats && (f & GfFwdPass))) c.event = EvPass;
        else if (rush_stat || (!stats && !(f & (GfFwdPass | GfPassThrown)))) c.event = EvRun;
        else c.event = EvPlay;
        if (res == PrTouchback) {  // a fumble out of the other end zone: theirs at the 20 (the off_side flipped above)
            c.how = "touchback";
        }
        else if (f & GfPossChange) c.how = "fumbled, recovered";
        return c;
    }

    // The free extra point: picked at the try's play select, it scores with no play of its own, and the kickoff follows in the
    // same turn of the game loop, with no top between (recorded on the Mac, 2026-12-24: a top with play_type 4, then an end
    // whose last_play_type is 1, the point already on the board). Only the free kick does this: a two-point try is a snap with
    // its own end (results 10 and 11).
    inline bool try_folded(const State& snap, bool have_snap, const State& end) {
        return have_snap && snap.play_type == PtExtraPoint && end.last_play_type == PtKickoff;
    }
    // The try, as a call of its own; points: what it scored (the kicking side's points between the snap and the kickoff's end,
    // less a touchdown of theirs on the kickoff).
    inline Call classify_folded_try(const State& snap, const State& end, int* points) {
        Call c;
        const int side = snap.off_side & 1;
        c.side = side;
        c.ball_after = side;  // it kicks off next
        int d = end.score[side] - snap.score[side];
        if (d >= 6) d -= 6;
        d = d < 0 ? 0 : d > 2 ? 2 : d;
        *points = d;
        c.scored[side] = d;
        c.event = d == 1 ? EvExtraPoint : d == 2 ? EvTwoPoint : EvExtraPointMissed;
        c.how = "free kick";
        c.confidence = 1;  // no play end of its own: the score says
        return c;
    }
    // The kickoff's snap after such a try: the same moment, the point on the board, a kickoff.
    inline State after_folded_try(const State& snap, int points) {
        State k = snap;
        k.score[snap.off_side & 1] += points;
        k.play_type = PtKickoff;
        return k;
    }
}
