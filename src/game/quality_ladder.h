// How sharp a handheld or tablet's picture is, and when a sharper one is tried (ds_view.cpp; tests/quality_ladder_test.cpp).
//
// The game steps down when play is too slow and keeps that for the next launches (gfx_limits.txt). It used to stay there for
// good: a tablet 1.1.5 had put at the original resolution kept it on 1.1.6, which had plenty to spare (team, 2026-12-24). Now:
//   - a build that draws faster (RENDERER, below) measures again from the usual start;
//   - after a launch that played smoothly, the next launch tries one step sharper. Never in the middle of a game;
//   - too slow, and it goes back at once, and that step isn't tried again until RENDERER changes.
#pragma once
#include <cstdio>
#include <string>

namespace quality {
    // One more whenever drawing gets much faster: every device then measures again. 1: the 1.1.6 test builds, 2: 1.1.6 (docs/PERFORMANCE.md).
    constexpr int RENDERER = 2;

    enum Step { Original, Twice, Three, Full, Smooth };  // 240 lines, 480, 720, the screen's own, and that with antialiasing
    constexpr int Usual = Twice, Never = 99;
    constexpr int CHECKS = 24;       // 5 s of play each: two minutes before a launch says anything
    constexpr int MOST_TRIES = 3;    // launches that tried a step and ended before it was settled

    struct Line {
        int screens = 1, lean = 0;
        int step = Usual;      // known good
        int renderer = RENDERER;
        int failed = Never;    // the lowest step that was too slow
        int smooth = 0;        // 1: this step played smoothly for a whole CHECKS
        int trying = -1;       // the step being tried, and at how many launches
        int tries = 0;
    };

    // "<screens> <lean> <antialiasing off> <resolution: 0 original, 1 2x, 2 the screen's, 3 720 lines> [<renderer> <failed> <smooth> <trying> <tries>]"
    // An older app reads the first four. Two numbers are from before the first two: one screen, not Potato Mode.
    inline bool read(const std::string& text, Line& l) {
        int v[9];
        const int n = sscanf(text.c_str(), "%d %d %d %d %d %d %d %d %d", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7, v + 8);
        l = Line{};
        if (n != 2 && n != 4 && n != 9) return false;
        const int aa_off = n == 2 ? v[0] : v[2], res = n == 2 ? v[1] : v[3];
        if (n != 2) { l.screens = v[0]; l.lean = v[1]; }
        l.step = res <= 0 ? Original : res == 1 ? Twice : res == 3 ? Three : aa_off ? Full : Smooth;
        l.renderer = 0;
        if (n == 9) { l.renderer = v[4]; l.failed = v[5]; l.smooth = v[6]; l.trying = v[7]; l.tries = v[8]; }
        return true;
    }
    inline std::string write(const Line& l) {
        const int res = l.step == Original ? 0 : l.step == Twice ? 1 : l.step == Three ? 3 : 2;
        char out[96];
        snprintf(out, sizeof(out), "%d %d %d %d %d %d %d %d %d", l.screens, l.lean, l.step == Smooth ? 0 : 1, res, l.renderer, l.failed, l.smooth, l.trying, l.tries);
        return out;
    }

    // What the player chose in Settings, and the screen: steps past either change nothing.
    struct Limits {
        int resolution = 2;       // 0 original, 1 2x, 2 the screen's own
        bool antialiasing = true;
        bool three = true;        // 720 lines is less than the screen's own (and there's one screen)
    };
    inline bool differs(int step, const Limits& s) {  // from the step below it
        switch (step) {
        case Twice: return s.resolution >= 1;
        case Three: return s.resolution >= 2 && s.three;
        case Full: return s.resolution >= 2;
        case Smooth: return s.antialiasing;
        }
        return false;
    }
    inline int up(int step, const Limits& s) {
        for (int i = step + 1; i <= Smooth; i++) if (differs(i, s)) return i;
        return -1;
    }
    inline int down(int step, const Limits& s) {
        for (int i = step; i > Original; i--) if (differs(i, s)) return i - 1;
        return -1;
    }

    // A launch: the step to draw at. l is changed for the file. can_try: not Potato Mode, a recipe or a test.
    inline int launch(Line& l, const Limits& s, bool can_try) {
        if (l.renderer != RENDERER) {
            const Line old = l;
            l = Line{};
            l.screens = old.screens;
            l.lean = old.lean;
            l.step = old.step > Usual ? old.step : Usual;  // never lower than it was
        }
        if (l.trying >= 0 && l.tries >= MOST_TRIES) {  // it never lasted long enough to say: a crash, perhaps
            l.failed = l.trying < l.failed ? l.trying : l.failed;
            l.trying = -1;
            l.tries = 0;
        }
        if (!can_try) return l.step;
        if (l.trying < 0 && l.smooth) {
            const int next = up(l.step, s);
            if (next > 0 && next < l.failed) { l.trying = next; l.tries = 0; }
        }
        if (l.trying < 0) return l.step;
        l.tries++;
        return l.trying;
    }

    // Every 5 s of play. True: l changed, save it, and draw at step().
    struct Watch {
        int slow = 0, checks = 0, good = 0, even = 0;
        int step(const Line& l) const { return l.trying >= 0 ? l.trying : l.step; }
        // late: the share of frames held past their two vblanks. 30 a second on average can still feel hitchy: an onn tablet did at
        // 10% and up, and at 3% it didn't.
        bool check(Line& l, const Limits& s, float fps, float floor_fps, float late = 0.0f) {
            const bool trial = l.trying >= 0;
            // The game runs at 30. A step being tried has to hold it; the one it has may dip to the floor.
            // Above the usual step it also has to be even: the tablet tried its screen's 800 lines at 25 to 29 with 18% of its
            // frames late, which never counted as slow, and played worse than before for the whole session (2026-12-24).
            const bool uneven = step(l) > Usual && late > 0.12f;
            slow = uneven || fps < (trial && floor_fps < 28.0f ? 28.0f : floor_fps) ? slow + 1 : 0;
            checks++;
            if (fps >= 29.0f) good++;
            if (late <= 0.08f) even++;
            if (slow >= 3) {
                const int was = step(l), next = trial ? l.step : down(was, s);
                *this = Watch{};
                if (next < 0) return false;  // nothing lower
                l.failed = was < l.failed ? was : l.failed;
                l.step = next;
                l.trying = -1;
                l.tries = 0;
                l.smooth = 0;
                return true;
            }
            if (checks < CHECKS) return false;
            const bool smooth = good * 20 >= checks * 19 && even * 5 >= checks * 4;  // 95%, and 80% of them even
            *this = Watch{};
            if (!smooth || (l.smooth && !trial)) return false;
            if (trial) l.step = l.trying;
            l.trying = -1;
            l.tries = 0;
            l.smooth = 1;
            return true;
        }
    };
}
