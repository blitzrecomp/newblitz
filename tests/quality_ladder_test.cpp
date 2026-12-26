// src/game/quality_ladder.h: when the picture gets sharper or simpler. make test-quality
#include "../src/game/quality_ladder.h"
using namespace quality;
static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); bad++; } } while (0)

// One launch on a device that manages 30 fps up to `best` and `slow_fps` past it. Returns the step it ended at.
static int play(Line& l, const Limits& s, int best, int checks, int* drops = nullptr, float slow_fps = 20) {
    std::string file = write(l);
    CHECK(read(file, l) && write(l) == file);
    int step = launch(l, s, true);
    Watch w;
    for (int i = 0; i < checks; i++) {
        if (w.check(l, s, step <= best ? 30.0f : slow_fps, 26)) {
            const int now = w.step(l);
            CHECK(now <= step);  // never sharper in the middle of a game
            if (now < step && drops) ++*drops;
            step = now;
        }
    }
    return step;
}

int main() {
    const Limits all;
    Line l;
    // The team's tablet: 1.1.5 left "1 0 1 0". The new renderer starts from the usual step, not from there.
    CHECK(read("1 0 1 0", l) && l.step == Original && l.renderer == 0);
    CHECK(launch(l, all, true) == Twice && l.renderer == RENDERER && l.trying < 0);

    // However fast the device, it settles on its best step, goes past it once at most, and then stays.
    for (int best = Original; best <= Smooth; best++) {
        read("1 0 1 0", l);
        int drops = 0, step = 0;
        for (int run = 0; run < 12; run++) step = play(l, all, best, 60, &drops);
        CHECK(step == best);
        CHECK(drops <= 1);
        const std::string settled = write(l);
        for (int run = 0; run < 5; run++) CHECK(play(l, all, best, 60, &drops) == best);
        CHECK(write(l) == settled && drops <= 1);
    }
    // A step that only just misses 30 isn't kept either.
    read("1 0 1 1", l);
    for (int run = 0; run < 6; run++) play(l, all, Twice, 60, nullptr, 27.5f);
    CHECK(l.step == Twice && l.failed == Three);

    // One smooth launch, then the next tries: not the same one.
    l = Line{};
    CHECK(play(l, all, Smooth, 60) == Twice && l.smooth == 1 && l.trying < 0);
    CHECK(launch(l, all, true) == Three && l.trying == Three && l.step == Twice);
    // Launches too short to say: tried three times in all, then left alone.
    CHECK(launch(l, all, true) == Three); CHECK(launch(l, all, true) == Three);
    CHECK(launch(l, all, true) == Twice && l.failed == Three);
    CHECK(launch(l, all, true) == Twice);

    // Short launches never raise anything.
    l = Line{};
    for (int run = 0; run < 20; run++) CHECK(play(l, all, Smooth, 10) == Twice);
    // Potato Mode, a recipe: nothing tried.
    l = Line{}; l.smooth = 1;
    CHECK(launch(l, all, false) == Twice && l.trying < 0);

    // Settings are the ceiling: 2x chosen and no antialiasing leaves nothing to try.
    Limits two; two.resolution = 1; two.antialiasing = false;
    l = Line{};
    for (int run = 0; run < 5; run++) CHECK(play(l, two, Smooth, 60) == Twice && l.trying < 0);
    two.antialiasing = true;
    CHECK(up(Twice, two) == Smooth); CHECK(down(Smooth, two) == Full); CHECK(down(Full, two) == Original);
    Limits small; small.three = false;  // two screens, or a 720-line one
    CHECK(up(Twice, small) == Full); CHECK(down(Full, small) == Three); CHECK(down(Three, small) == Original);
    Limits lowest; lowest.resolution = 0; lowest.antialiasing = false;
    CHECK(up(Original, lowest) == -1); CHECK(down(Original, lowest) == -1);

    // Pins and other lines from before: kept where they're higher.
    CHECK(read("2 0 0 2", l) && l.screens == 2 && launch(l, all, true) == Smooth);
    CHECK(read("0 2", l) && l.screens == 1 && launch(l, all, true) == Smooth);
    CHECK(read("1 0 1 2", l) && launch(l, all, true) == Full);
    CHECK(!read("", l) && !read("x", l) && !read("1 2 3", l));
    // 30 a second on average but unevenly (the onn tablet, 2026-12-24): not smooth, so nothing sharper; and not slow either.
    {
        l = Line{};
        Watch w;
        for (int i = 0; i < 60; i++) CHECK(!w.check(l, all, 30.0f, 26, 0.14f));
        CHECK(!l.smooth && l.step == Twice);
        bool said = false;
        for (int i = 0; i < 60; i++) said |= w.check(l, all, 30.0f, 26, i % 6 == 0 ? 0.15f : 0.02f);  // a load's hitches now and then
        CHECK(said && l.smooth);
    }
    // Tried a step that's fast enough on average and uneven all the time (800 lines on that tablet: 25 to 29, 18% late): back down
    // within 15 s, and not tried again. The same for a step above the usual that was kept before this was looked at.
    {
        l = Line{}; l.step = Three; l.smooth = 1;
        CHECK(launch(l, all, true) == Full);
        Watch w;
        CHECK(!w.check(l, all, 28.6f, 26, 0.18f)); CHECK(!w.check(l, all, 28.9f, 26, 0.13f)); CHECK(w.check(l, all, 28.1f, 26, 0.2f));
        CHECK(l.step == Three && l.failed == Full && l.trying < 0);
        CHECK(launch(l, all, true) == Three);
        l = Line{}; l.step = Full;
        w = Watch{};
        for (int i = 0; i < 2; i++) CHECK(!w.check(l, all, 29.0f, 26, 0.2f));
        CHECK(w.check(l, all, 29.0f, 26, 0.2f) && l.step == Three);
        l = Line{}; l.step = Three;
        w = Watch{};
        for (int i = 0; i < 60; i++) CHECK(!w.check(l, all, 30.0f, 26, i % 3 == 0 ? 0.2f : 0.03f) || l.step == Three);  // camera cuts
    }
    // An older app reads the first four numbers.
    l = Line{}; l.step = Three;
    CHECK(write(l).rfind("1 0 1 3 ", 0) == 0);
    printf(bad ? "%d failed\n" : "quality ladder: OK\n", bad);
    return bad != 0;
}
