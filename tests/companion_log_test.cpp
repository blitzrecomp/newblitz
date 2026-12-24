// Unit tests for the companion log (src/game/companion_events.h, src/game/companion_store.h): what each play was, from the
// game's state at its top and end, and the file's lines (segs, a torn last line, a load going back). `make test-companion`.
// The states are as the game leaves them (build/analysis/rules_realism.md, the arcade nfl.c result switch); the Mac run's
// `[companion raw]` lines (BLITZ_COMPANION_RAW=1) are where the cases marked "recorded" come from.
#include <cstdio>
#include <string>

#include "../src/game/companion_store.h"
#include "../src/game/drive_rules.h"

using namespace blitz::companion;

static int failures = 0;
#define CHECK(cond)                                                         \
    do {                                                                    \
        if (!(cond)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                     \
        }                                                                   \
    } while (0)

// A snap from scrimmage: side `off` with the ball at `los`, down, marker.
static State snap_at(int off, int los, int down, int fd, int s0 = 0, int s1 = 0) {
    State s;
    s.phase = 2;
    s.off_side = s.off_init = off;
    s.los = los;
    s.down = down;
    s.first_down = fd;
    s.play_type = PtNormal;
    s.score[0] = s0;
    s.score[1] = s1;
    s.has_stats = true;
    return s;
}
// Its end: what the game wrote at the join.
static State end_of(const State& snap, int last_type, uint32_t flags, int result, int next_off, int next_los, int next_down, int next_fd,
                    int next_type = PtNormal) {
    State e = snap;
    e.last_play_type = last_type;
    e.flags = flags;
    e.result = result;
    e.off_init = snap.play_type == PtKickoff && (flags & GfQuickKick) ? 1 - snap.off_side : snap.off_init;
    e.off_side = next_off;
    e.los = next_los;
    e.old_los = snap.los;
    e.down = next_down;
    e.first_down = next_fd;
    e.play_type = next_type;
    return e;
}

static void classify_cases() {
    // A run for 6, the same side keeps it.
    {
        State s = snap_at(0, 25, 1, 55);
        State e = end_of(s, PtNormal, 0, PrDown, 0, 31, 2, 55);
        e.stats[0][StRushes] = 1;
        Call c = classify(s, true, e);
        CHECK(c.event == EvRun && c.has_gain && c.gain == 6 && !c.first_down && !c.turnover && c.confidence == 2);
    }
    // A completed pass for a first down.
    {
        State s = snap_at(1, 40, 3, 60);
        State e = end_of(s, PtNormal, GfFwdPass | GfPassThrown | GfFdLineCrossed, PrDown, 1, 72, 1, 100);
        e.stats[1][StPasses] = 1;
        e.stats[1][StCompletions] = 1;
        e.stats[1][StFirstDowns] = 1;
        Call c = classify(s, true, e);
        CHECK(c.event == EvPass && c.gain == 32 && c.first_down && !c.turnover);
    }
    // Incomplete.
    {
        State s = snap_at(0, 30, 2, 60);
        State e = end_of(s, PtNormal, GfFwdPass | GfPassThrown, PrIncomplete, 0, 30, 3, 60);
        e.stats[0][StPasses] = 1;
        Call c = classify(s, true, e);
        CHECK(c.event == EvIncomplete && !c.has_gain && !c.turnover);
    }
    // A sack: the defense's sack counter.
    {
        State s = snap_at(0, 30, 1, 60);
        State e = end_of(s, PtNormal, 0, PrDown, 0, 24, 2, 60);
        e.stats[1][StSacks] = 1;
        Call c = classify(s, true, e);
        CHECK(c.event == EvSack && c.gain == -6);
    }
    // Incomplete on 4th down: turnover on downs (off_turnover set, the other side's ball at 100 - los).
    {
        State s = snap_at(0, 45, 4, 75);
        State e = end_of(s, PtNormal, GfFwdPass | GfPassThrown, PrIncomplete, 1, 55, 1, 85);
        e.off_turnover = 1;
        Call c = classify(s, true, e);
        CHECK(c.event == EvDowns && c.turnover && c.ball_after == 1 && c.confidence == 2);
    }
    // Interception: the intercepting side's counter, the other side's ball.
    {
        State s = snap_at(0, 50, 2, 80);
        State e = end_of(s, PtNormal, GfFwdPass | GfPassThrown | GfPossChange, PrNewPossession, 1, 38, 1, 68);
        e.stats[0][StPasses] = 1;
        e.stats[1][StInterceptions] = 1;
        Call c = classify(s, true, e);
        CHECK(c.event == EvInterception && c.turnover && c.confidence == 2);
    }
    // Interception from the flags alone (no counters): a pass thrown, no fumble.
    {
        State s = snap_at(0, 50, 2, 80);
        s.has_stats = false;
        State e = end_of(s, PtNormal, GfFwdPass | GfPassThrown | GfPossChange, PrNewPossession, 1, 38, 1, 68);
        e.has_stats = false;
        Call c = classify(s, true, e);
        CHECK(c.event == EvInterception && c.turnover && c.confidence == 1);
    }
    // A lost fumble after a catch: the loser's lost_fumbles counter says fumble, though a pass was thrown.
    {
        State s = snap_at(1, 35, 1, 65);
        State e = end_of(s, PtNormal, GfFwdPass | GfPassThrown | GfFumble | GfPossChange, PrNewPossession, 0, 40, 1, 70);
        e.stats[1][StCompletions] = 0;
        e.stats[1][StLostFumbles] = 1;
        Call c = classify(s, true, e);
        CHECK(c.event == EvFumbleLost && c.turnover && c.confidence == 2);
    }
    // A fumble the offense got back: not a turnover.
    {
        State s = snap_at(0, 20, 1, 50);
        State e = end_of(s, PtNormal, GfFumble | GfPossChange, PrNewPossession, 0, 22, 2, 50);
        Call c = classify(s, true, e);
        CHECK(!c.turnover && c.has_gain && c.gain == 2);
    }
    // Rushing touchdown, then the try.
    {
        State s = snap_at(0, 88, 1, 100, 0, 3);
        State e = end_of(s, PtNormal, 0, PrTouchdown, 0, 90, -1, 100, PtExtraPoint);
        e.score[0] = 6;
        Call c = classify(s, true, e);
        CHECK(c.event == EvTouchdown && c.touchdown && c.td_side == 0 && c.gain == 12 && c.how == "run" && !c.turnover);
        CHECK(c.scored[0] == 6 && c.scored[1] == 0);
    }
    // Interception returned for a touchdown: the defense's.
    {
        State s = snap_at(0, 60, 2, 90);
        State e = end_of(s, PtNormal, GfFwdPass | GfPassThrown | GfPossChange, PrTouchdown, 1, 90, -1, 100, PtExtraPoint);
        e.score[1] = 6;
        e.stats[1][StInterceptions] = 1;
        Call c = classify(s, true, e);
        CHECK(c.event == EvTouchdown && c.td_side == 1 && c.turnover && c.how == "interception return");
    }
    // Two-point try: good, failed; the free extra point.
    {
        State s = snap_at(0, 90, -1, 100, 6, 0);
        s.play_type = PtExtraPoint;
        State e = end_of(s, PtExtraPoint, GfFwdPass, PrConversion, 0, 30, -1, 100, PtKickoff);
        e.score[0] = 8;
        Call c = classify(s, true, e);
        CHECK(c.event == EvTwoPoint && c.scored[0] == 2);
        State f = end_of(s, PtExtraPoint, GfFwdPass, PrFailedConversion, 0, 30, -1, 100, PtKickoff);
        CHECK(classify(s, true, f).event == EvTwoPointFailed);
        State x = end_of(s, PtExtraPoint, 0, PrExtraPoint, 0, 30, -1, 100, PtKickoff);
        x.score[0] = 7;
        CHECK(classify(s, true, x).event == EvExtraPoint);
    }
    // A quick kickoff returned: never a turnover, though the ball goes to the other side (the 1.0.12 "KICKOFF: TURNOVER").
    {
        State s = snap_at(0, 30, -1, 100, 7, 0);
        s.play_type = PtKickoff;
        State e = end_of(s, PtKickoff, GfQuickKick | GfKicked, PrNewPossession, 1, 31, 1, 61);
        Call c = classify(s, true, e);
        CHECK(c.event == EvKickoff && c.side == 0 && c.ball_after == 1 && !c.turnover && c.how == "returned");
    }
    // The opening kick (a real kick: off_init the kicker), returned.
    {
        State s = snap_at(1, 30, 1, 100);
        s.play_type = PtKickoff;
        State e = end_of(s, PtKickoff, GfKicked | GfPossChange | GfOpeningKick, PrNewPossession, 0, 27, 1, 57);
        Call c = classify(s, true, e);
        CHECK(c.event == EvKickoff && c.side == 1 && !c.turnover);
    }
    // An onside kick the kicking team recovers.
    {
        State s = snap_at(0, 30, 1, 100, 0, 7);
        s.play_type = PtKickoff;
        State e = end_of(s, PtKickoff, GfKicked | GfOnside, PrNewPossession, 0, 42, 1, 72);
        Call c = classify(s, true, e);
        CHECK(c.event == EvOnside && c.ball_after == 0 && !c.turnover && c.how == "recovered by the kicking team");
    }
    // Kickoff touchback and kick return touchdown.
    {
        State s = snap_at(0, 30, -1, 100);
        s.play_type = PtKickoff;
        State tb = end_of(s, PtKickoff, GfQuickKick, PrTouchback, 1, 20, 1, 50);
        CHECK(classify(s, true, tb).how == "touchback");
        State td = end_of(s, PtKickoff, GfQuickKick, PrTouchdown, 1, 90, -1, 100, PtExtraPoint);
        td.score[1] = 6;
        Call c = classify(s, true, td);
        CHECK(c.event == EvKickoff && c.touchdown && c.td_side == 1 && !c.turnover);
    }
    // A punt, returned: not a turnover.
    {
        State s = snap_at(0, 30, 4, 60);
        State e = end_of(s, PtNormal, GfPunted | GfPossChange, PrNewPossession, 1, 28, 1, 58);
        Call c = classify(s, true, e);
        CHECK(c.event == EvPunt && !c.turnover && c.how == "returned" && c.ball_after == 1);
        State oob = end_of(s, PtNormal, GfPunted, PrPuntOob, 1, 15, 1, 45);
        CHECK(classify(s, true, oob).how == "out of bounds");
    }
    // Field goal good and missed.
    {
        State s = snap_at(1, 70, 4, 100, 0, 0);
        State g = end_of(s, PtNormal, GfKicked | GfThroughUprights, PrFieldGoal, 1, 30, 1, 100, PtKickoff);
        g.score[1] = 3;
        Call c = classify(s, true, g);
        CHECK(c.event == EvFieldGoal && c.scored[1] == 3 && !c.turnover);
        State m = end_of(s, PtNormal, GfKicked, PrMissedKick, 0, 30, 1, 60);
        Call cm = classify(s, true, m);
        CHECK(cm.event == EvFieldGoalMissed && !cm.turnover);
    }
    // Safety.
    {
        State s = snap_at(0, 3, 1, 33);
        State e = end_of(s, PtNormal, 0, PrSafety, 0, 20, 1, 50, PtKickoff);
        e.score[1] = 2;
        Call c = classify(s, true, e);
        CHECK(c.event == EvSafety && c.scored[1] == 2);
    }
    // The free extra point folded into the kickoff (recorded: a top with play type 4, then a kickoff's end, 7-2 already).
    {
        State s = snap_at(0, 90, -1, 100, 6, 2);
        s.play_type = PtExtraPoint;
        State e = end_of(s, PtKickoff, GfQuickKick | GfPlayEnding | GfPossChange, PrNewPossession, 1, 27, 1, 57);
        e.off_init = 1;  // the receiver, a quick kick
        e.score[0] = 7;
        CHECK(try_folded(s, true, e));
        int pts = -1;
        Call t = classify_folded_try(s, e, &pts);
        CHECK(t.event == EvExtraPoint && pts == 1 && t.scored[0] == 1 && t.side == 0);
        State k = after_folded_try(s, pts);
        CHECK(k.score[0] == 7 && k.play_type == PtKickoff);
        Call c = classify(k, true, e);
        CHECK(c.event == EvKickoff && c.side == 0 && c.scored[0] == 0 && c.scored[1] == 0 && !c.turnover);
        // A miss (Extra Points Can Miss): no point.
        State m = e;
        m.score[0] = 6;
        CHECK(classify_folded_try(s, m, &pts).event == EvExtraPointMissed && pts == 0);
        // A two-point try has its own end: not folded.
        State two = end_of(s, PtExtraPoint, GfFwdPass, PrConversion, 0, 30, -1, 100, PtKickoff);
        CHECK(!try_folded(s, true, two));
    }
    // No snap seen (a load from before the log, mid-play): the spot from old_los, the score from the end.
    {
        State s;
        State e = snap_at(0, 40, 2, 55);
        e.old_los = 33;
        e.last_play_type = PtNormal;
        e.result = PrDown;
        e.has_stats = false;
        Call c = classify(s, false, e);
        CHECK(c.has_gain && c.gain == 7 && c.scored[0] == 0);
    }
}

static Play play(int seg, int n, int ev) {
    Play p;
    p.seg = seg;
    p.n = n;
    p.event = ev;
    p.team = "ARI";
    p.quarter = n / 10;
    p.score[0] = n;
    return p;
}

static void store_cases() {
    Header h;
    h.id = "test";
    h.teams[0] = "ARI";
    h.teams[1] = "DAL";
    std::string file = header_line(h);
    GameFile g;
    g.head = h;
    g.valid = true;
    begin_seg(g, 0, -1, 0);
    for (int n = 0; n < 20; n++) {
        Play p = play(0, n, n % 2 ? EvPass : EvRun);
        CHECK(add_play(g, p));
        file += play_line(p);
    }
    // A play out of place is refused.
    CHECK(!add_play(g, play(0, 5, EvRun)));
    // Read back.
    GameFile r = parse(file);
    CHECK(r.valid && r.head.teams[1] == "DAL" && r.length(0) == 20);
    CHECK(r.line(0, 20).size() == 20 && r.line(0, 7).size() == 7);
    // A save state at play 10, loaded later, played on: seg 1 from 10.
    file += seg_line(1, 0, 10);
    for (int n = 10; n < 13; n++) file += play_line(play(1, n, EvSack));
    r = parse(file);
    std::vector<Play> l1 = r.line(1, 13);
    CHECK(l1.size() == 13 && l1[9].event == EvPass && l1[10].event == EvSack && l1[12].seg == 1);
    // The old line still has its plays, for a state saved at play 20 of seg 0.
    std::vector<Play> l0 = r.line(0, 20);
    CHECK(l0.size() == 20 && l0[12].event == EvRun);
    // A seg off seg 1, from 11; truncating to 11 along seg 2 drops seg 1's later plays.
    file += seg_line(2, 1, 11);
    file += play_line(play(2, 11, EvInterception));
    r = parse(file);
    std::vector<Play> l2 = r.line(2, 12);
    CHECK(l2.size() == 12 && l2[10].event == EvSack && l2[11].event == EvInterception);
    CHECK(r.next_seg() == 3);
    // A torn last line (a kill mid-write) and a junk line are skipped.
    std::string torn = file + "{\"t\":\"play\",\"seg\":2,\"n\":12,\"ev\":\"ru";
    r = parse(torn);
    CHECK(r.length(2) == 12);
    r = parse(file + "not json\n" + play_line(play(2, 12, EvTouchdown)));
    CHECK(r.length(2) == 13 && r.line(2, 13).back().event == EvTouchdown);
    // A seg with an unknown parent is ignored, and so are its plays.
    r = parse(file + seg_line(9, 7, 3) + play_line(play(9, 3, EvRun)));
    CHECK(r.segs.count(9) == 0);
    // Round trip of every field.
    Play p = play(0, 3, EvTouchdown);
    p.clock_before = 95;
    p.clock_after = 88;
    p.down = 3;
    p.togo = 6;
    p.spot = 72;
    p.has_gain = true;
    p.gain = 28;
    p.touchdown = true;
    p.td_side = 0;
    p.scored[0] = 6;
    p.how = "pass";
    p.flags = 0x40c0;
    p.result = 1;
    p.ball_after = 0;
    p.next_kind = 4;
    p.wall_ms = 1766000000000;
    p.snap_ms = 1765999990000;
    Play q;
    CHECK(from_json(nlohmann::json::parse(play_line(p)), q));
    CHECK(q.event == EvTouchdown && q.clock_before == 95 && q.gain == 28 && q.has_gain && q.touchdown && q.td_side == 0 && q.how == "pass" &&
          q.flags == 0x40c0 && q.next_kind == 4 && q.wall_ms == p.wall_ms && q.snap_ms == p.snap_ms && q.scored[0] == 6);
    // Words.
    CHECK(describe(p).find("touchdown (pass)") != std::string::npos);
    Play m;
    m.event = EvHalfEnd;
    m.score[0] = 14;
    m.score[1] = 7;
    CHECK(describe(m) == "end of the half, 14-7");
    m.event = EvGameEnd;
    m.quarter = 3;
    CHECK(describe(m) == "final, 14-7");
    m.quarter = 4;
    CHECK(describe(m) == "final OT1, 14-7");
    // Ids are file names.
    std::string id = make_id(1766000000000, "A/R", "D AL", 0xBEEF);
    CHECK(id.find('/') == std::string::npos && id.find(' ') == std::string::npos && id.find("AR-DAL-beef") != std::string::npos);
}

// The drive on the board, both ways: as the plays happen (ds_view.cpp's blitz_ds_play) and rebuilt from the log after a load
// (companion_reload). Every prefix of a game must agree.
struct Drive {
    int side = -1, start = 0, plays = 0, yards = 0;
    bool operator==(const Drive& o) const { return side == o.side && start == o.start && plays == o.plays && yards == o.yards; }
};
static Drive live_drive(const std::vector<Play>& plays) {
    using namespace blitz::drive_rules;
    Drive d;
    for (const Play& p : plays) {
        if (p.marker()) continue;
        const bool turnover = changed_hands(p.kind, p.next_kind, p.side, p.ball_after);
        const bool on = goes_on(p.kind, d.side, p.ball_after, p.next_kind, turnover);
        if (counts(p.kind, d.side)) d.plays++;
        if (on) d.yards = p.next_spot - d.start;
        else {
            d = Drive{};
            d.side = p.next_kind == 0 ? p.ball_after : -1;
            d.start = p.next_kind == 0 ? p.next_spot : 0;
        }
    }
    return d;
}
static Drive loaded_drive(const std::vector<Play>& plays) {
    Drive d;
    const Play* last = nullptr;
    for (size_t i = blitz::drive_rules::drive_first(plays); i < plays.size(); i++) {
        const Play& p = plays[i];
        if (p.marker()) continue;
        if (d.side < 0) d.side = p.side, d.start = p.spot;
        d.plays++;
        d.yards = p.next_spot - d.start;
    }
    for (const Play& p : plays) if (!p.marker()) last = &p;
    if (d.side < 0 && last != nullptr && last->next_kind == 0) d.side = last->ball_after, d.start = last->next_spot;
    return d;
}
static Play logged(int kind, int event, int side, int spot, int after, int next_spot, int next_kind) {
    Play p;
    p.kind = kind;
    p.event = event;
    p.side = side;
    p.spot = spot;
    p.ball_after = after;
    p.next_spot = next_spot;
    p.next_kind = next_kind;
    return p;
}
static Play half_end() {
    Play p;
    p.event = EvHalfEnd;
    p.quarter = 1;
    return p;
}
static void drive_cases() {
    using namespace blitz::drive_rules;
    auto agree = [](const std::vector<Play>& game) {
        for (size_t n = 1; n <= game.size(); n++) {
            const std::vector<Play> so_far(game.begin(), game.begin() + (long)n);
            // From the first play whose drive the live side saw begin (a history that starts mid-drive is seeded by the log).
            if (live_drive(so_far).side >= 0 || loaded_drive(so_far).side < 0) CHECK(live_drive(so_far) == loaded_drive(so_far));
        }
    };
    const Play opening = logged(1, EvKickoff, 0, 40, 1, 43, 0);
    // The team's Duo (2026-12-24, BSU side 1): the half ends on a play, 1st & goal at the 16 left hanging; BSU gets the kickoff
    // and starts at its own 32. The return is no play of the drive: 3 plays, 64 yards, from the 32.
    std::vector<Play> game = {opening, logged(0, EvPass, 1, 43, 1, 84, 0), half_end(), logged(1, EvKickoff, 0, 40, 1, 32, 0),
                              logged(0, EvRun, 1, 32, 1, 71, 0), logged(0, EvPass, 1, 71, 1, 96, 0), logged(0, EvIncomplete, 1, 96, 1, 96, 0)};
    agree(game);
    CHECK((live_drive({game.begin(), game.begin() + 4}) == Drive{1, 32, 0, 0}));
    CHECK((live_drive(game) == Drive{1, 32, 3, 64}));
    // The same, the other side receiving: no turnover, and a drive of its own.
    game[3] = logged(1, EvKickoff, 1, 40, 0, 25, 0);
    game.resize(4);
    agree(game);
    CHECK((live_drive(game) == Drive{0, 25, 0, 0}));
    CHECK(!changed_hands(kickoff, scrimmage, 1, 0));
    CHECK(changed_hands(scrimmage, scrimmage, 1, 0));
    // The half ends on a field goal, by the side that then receives.
    game = {opening, logged(0, EvPass, 1, 43, 1, 84, 0), logged(0, EvFieldGoal, 1, 84, 1, 84, 1), half_end(), logged(1, EvKickoff, 0, 40, 1, 27, 0),
            logged(0, EvRun, 1, 27, 1, 33, 0)};
    agree(game);
    CHECK((live_drive({game.begin(), game.begin() + 4}) == Drive{-1, 0, 0, 0}));
    CHECK((live_drive(game) == Drive{1, 27, 1, 6}));
    // A touchdown, its extra point and the kickoff; a turnover; downs; a punt; a quarter's end in a drive.
    Play q = half_end();
    q.event = EvQuarterEnd;
    game = {logged(1, EvKickoff, 1, 40, 0, 60, 0), logged(0, EvRun, 0, 60, 0, 100, 4), logged(4, EvExtraPoint, 0, 0, 0, 40, 1), logged(1, EvKickoff, 0, 40, 1, 20, 0),
            logged(0, EvRun, 1, 20, 1, 24, 0), q, logged(0, EvInterception, 1, 24, 0, 70, 0), logged(0, EvDowns, 0, 70, 1, 31, 0), logged(0, EvPunt, 1, 31, 0, 12, 0),
            logged(0, EvSack, 0, 12, 0, 6, 0)};
    agree(game);
    CHECK((live_drive({game.begin(), game.begin() + 6}) == Drive{1, 20, 1, 4}));
    CHECK((live_drive(game) == Drive{0, 12, 1, -6}));
}

int main() {
    classify_cases();
    drive_cases();
    store_cases();
    if (failures == 0) printf("companion_log: all passed\n");
    return failures == 0 ? 0 : 1;
}
