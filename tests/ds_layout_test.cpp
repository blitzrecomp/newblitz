// Unit tests for BLITZ DS's one rule for which window gets the game (src/game/ds_layout.h). Run with `make test-screens`.
// Each case is a screen, not a window: the same answer whichever window is the upper one (a Retroid Pocket Duo's first window
// is the top screen; an RG DS's the bottom).
#include <cstdio>
#include <initializer_list>

#include "../src/game/ds_layout.h"

using namespace blitz::ds_layout;

static int failures = 0;
#define CHECK(cond)                                                         \
    do {                                                                    \
        if (!(cond)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                     \
        }                                                                   \
    } while (0)

static Out run(int mode, bool first_upper, bool game_bottom, bool select, bool tall = false, int companion = CompanionFollows) {
    In in;
    in.companion_screen = companion;
    in.mode = mode;
    in.first_upper = first_upper;
    in.game_bottom = game_bottom;
    in.play_select = select;
    in.tall = tall;
    return decide(in);
}

// The picture's window from rt64: 2 the first, 3 the second. Its screen from that and which window is upper.
static bool picture_on_top(const Out& o, bool first_upper) { return (o.rt64 == 2) == first_upper; }

int main() {
    for (bool first_upper : {true, false}) {
        // Both: tall in a play; play select on the bottom; menus on top, or the bottom with Game Screen Bottom.
        CHECK(run(Both, first_upper, false, false, true).rt64 == 1);
        CHECK(!picture_on_top(run(Both, first_upper, false, true), first_upper));
        CHECK(picture_on_top(run(Both, first_upper, false, false), first_upper));
        CHECK(!picture_on_top(run(Both, first_upper, true, false), first_upper));
        CHECK(run(Both, first_upper, false, false, false).panel_first == false);
        // Companion: the game on top in a play, play select moves to the bottom; the board always on the other screen.
        CHECK(picture_on_top(run(Companion, first_upper, false, false), first_upper));
        CHECK(!picture_on_top(run(Companion, first_upper, false, true), first_upper));
        CHECK(!picture_on_top(run(Companion, first_upper, true, false), first_upper));
        CHECK(!picture_on_top(run(Companion, first_upper, true, true), first_upper));
        for (bool select : {false, true}) {
            for (bool bottom : {false, true}) {
                const Out o = run(Companion, first_upper, bottom, select);
                CHECK(o.panel_first == (o.rt64 == 3));  // the board is wherever the picture isn't
                CHECK(o.rt64 != 1);
            }
        }
        // Stylus: the game always on top in a play, Game Screen or not; the wheel on the bottom: the second window where the
        // first is the top screen.
        for (bool bottom : {false, true}) {
            const Out o = run(Stylus, first_upper, bottom, false);
            CHECK(picture_on_top(o, first_upper));
            CHECK(o.stylus_second == first_upper);
            CHECK(!o.panel_first);
            CHECK(!picture_on_top(run(Stylus, first_upper, bottom, true), first_upper));  // play select below
        }
        // Controller: the game on top.
        CHECK(picture_on_top(run(Controller, first_upper, false, false), first_upper));
        CHECK(picture_on_top(run(Controller, first_upper, true, true), first_upper));
        CHECK(!run(Controller, first_upper, false, true).panel_first);
        // Cycling modes outside play select never flips the game's screen (the team's Duo, 2026-12-02).
        for (int m : {Companion, Stylus, Controller}) CHECK(picture_on_top(run(m, first_upper, false, false), first_upper));
    }
    // Companion Screen (2026-12-23): Always Bottom keeps the game on top and the board below at every moment, play select
    // included, on either kind of device; Auto is that where the first window is the top screen (the Duo) and Follows elsewhere.
    for (bool first_upper : {true, false}) {
        for (bool select : {false, true}) {
            const Out o = run(Companion, first_upper, false, select, false, CompanionAlwaysBottom);
            CHECK(picture_on_top(o, first_upper));
            CHECK(o.panel_first == (o.rt64 == 3));
            CHECK(o.rt64 != 1);
            // Game Screen Bottom still says where the game is: then it stays below and the board above.
            CHECK(!picture_on_top(run(Companion, first_upper, true, select, false, CompanionAlwaysBottom), first_upper));
        }
        // Follows Play Select is the 1.0.9 rule.
        CHECK(!picture_on_top(run(Companion, first_upper, false, true, false, CompanionFollows), first_upper));
        // Other modes don't look at it.
        for (int m : {Both, Stylus, Controller}) {
            for (bool select : {false, true}) CHECK(run(m, first_upper, false, select, false, CompanionAlwaysBottom) == run(m, first_upper, false, select));
        }
    }
    CHECK(picture_on_top(run(Companion, true, false, true, false, CompanionAuto), true));     // the Duo: Always Bottom
    CHECK(!picture_on_top(run(Companion, false, false, true, false, CompanionAuto), false));  // an RG DS: Follows
    CHECK(run(Companion, true, false, true, false, CompanionAuto).rt64 == 2);   // the Duo's play select on the first window
    CHECK(!run(Companion, true, false, true, false, CompanionAuto).panel_first);  // the board on the second, the bottom
    // The Duo (first window on top) in Companion's play: the picture on the first window, the board's on the second.
    CHECK(run(Companion, true, false, false).rt64 == 2);
    CHECK(run(Stylus, true, false, false).rt64 == 2);
    // An RG DS (first window below) in Stylus's play: the picture on the second, the wheel on the first, as before 1.0.9.
    CHECK(run(Stylus, false, false, false).rt64 == 3);
    CHECK(!run(Stylus, false, false, false).stylus_second);
    if (failures == 0) printf("ds_layout: all passed\n");
    return failures == 0 ? 0 : 1;
}
