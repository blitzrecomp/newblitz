// Onside Assist (Settings → Rules; the team, 2026-11-29): an onside kick called any time between a score and the kickoff.
//
// The game's own onside kick (ovl_a_func_802FEF08, the game loop, right after play select returns for a kickoff after a
// score, 0x802FFC10-0x802FFCBC): it reads the kicking human's switches once, at that moment (get_player_sw_current,
// main 0x80276ED8: per player, the low nibble the stick or D-pad direction, 1 = straight up; 0x70 the three buttons).
// All three held and the direction exactly Up -> s0 = 1, and an onside kick: the ball spot 30, the play flags
// (0x802EA510) bit 0x10000, which the kicker's process (ovl_a 0x802F4AE8) kicks short. Otherwise possession turns
// over and it's a deep kick (flags bit 0x1000). A CPU kicking side decides with ovl_a 0x80303880. The opening kickoff
// and the second half's (the game loop's sp+0x34, sp+0x3C) never allow it: s0 is masked at 0x802FFCC8.
// Pressing all three on the "GET READY FOR KICKOFF" panel ends play select at once (the speed-through), so the game's
// way is: hold Up, then press the three; the moment it samples is the panel's end, which is easy to miss.
//
// The assist: from a score until that check, the kicking side's human calls it, and the check (a hook at 0x802FFCC8,
// before the mask: the game's own rule about which kickoffs allow it stays) takes the call:
//   - Up + A + B + Z (the help screen's combo), each within 0.3 s of the others, at any time in that window;
//   - x + square held at once (the game's A + B, in any order; once per chord), on the screens between (not while a
//     play is on: the conversion try): it toggles (with Up held too it only calls);
//   - a phone's touch controls: an ONSIDE pill (touch_controls.cpp) in that window, lit while called.
// No toasts (team): the pill shows the state; [onside] log lines say what happened.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>

#include "recomp.h"
#include "recompui/config.h"
#include "blitz_savestate.h"

extern "C" int blitz_play_select_on_screen(void);  // gfx_ext.cpp
namespace blitz {
    uint8_t* monitor_rdram();  // dev_monitor.cpp
    bool autopilot_engaged();  // autopilot.cpp
}

namespace {
    constexpr uint32_t game_phase = 0x802EA420;   // 2 a game, 3 between quarters
    constexpr uint32_t points = 0x802EA43C;       // [2 sides][7 periods]
    constexpr uint32_t offense = 0x802EA47C;      // at a kickoff: the kicking side
    constexpr uint32_t play_phase = 0x802EA4A8;   // 1 at the line, 2 live, 3 after the whistle, 5 the kicker's run-up
    constexpr uint32_t play_kind = 0x802EA508, last_kind = 0x802EA50C;  // 0 scrimmage, 1 kickoff, 4 a conversion try
    constexpr uint32_t play_flags = 0x802EA510;   // 0x10000 onside / 0x1000 deep: the kickoff's decision made
    constexpr uint16_t A = 0x8000, B = 0x4000, Z = 0x2000, D_UP = 0x0800;

    int32_t rd(uint8_t* rdram, uint32_t a) { return MEM_W(0, (gpr)(int32_t)a); }

    // The side a controller plays for, as the game itself has it (the onside check's own indexing, 0x802FFC20): its player
    // slot (main 0x8002AD94[port]) if that slot is a human's (0x802EA418, a bit per slot); with four players (0x80283BE8)
    // slots 0-1 are the left team and 2-3 the right, else slot n is side n (cpu_smart.cpp's side_has_human). -1: not in
    // the game. Not blitz_port_side (Controller Select's table): a Season game skips that screen, and every press was "not
    // the kicking side" (the team's iPhone, build 1088).
    constexpr uint32_t slot_of_pad = 0x8002AD94, humans = 0x802EA418, four_player = 0x80283BE8;
    int side_of(uint8_t* rdram, int port) {
        if (rdram == nullptr || port < 0 || port > 3) return -1;
        const int slot = rd(rdram, slot_of_pad + 4 * (uint32_t)port);
        if (slot < 0 || slot > 3 || !(rd(rdram, humans) & (1 << slot))) return -1;
        if (rd(rdram, four_player)) return slot / 2;
        return slot <= 1 ? slot : -1;
    }

    bool enabled() {
        return std::get<bool>(recompui::config::get_config("rules").get_option_value("onside_assist"));
    }

    // The window and the call, game thread (written) and the UI thread (the touch pill). Saved with a save state, so a
    // state saved before a kickoff still has its window (and its call).
    struct State {
        int32_t window = 0;     // a score happened; its kickoff's check hasn't
        int32_t side = -1;      // the side that scored (it kicks)
        int32_t called = 0;
        int32_t totals[2] = {-1, -1};
    };
    State st;
    std::mutex mutex;
    [[maybe_unused]] const bool registered = blitz::savestate_register_pod("onside", &st);
    std::atomic<bool> live{false};  // a play is on (the simple call and the pill wait)
    double closed_at = -100;        // when the last window closed (now_s)

    int total(uint8_t* rdram, int side) {
        int t = 0;
        for (uint32_t q = 0; q < 7; q++) t += rd(rdram, points + 4 * (7 * (uint32_t)side + q));
        return t;
    }

    // Per controller: when each part of the combo was last down, and the A / B presses.
    struct Pad {
        uint16_t prev = 0;
        bool up_prev = false;
        double up_at = -1, a_at = -1, b_at = -1, z_at = -1;  // last seen down (s)
        bool chord_armed = true;                              // A and B both up since the last chord
    };
    Pad pads[4];

    double now_s() {
        using C = std::chrono::steady_clock;
        static const C::time_point t0 = C::now();
        return std::chrono::duration<double>(C::now() - t0).count();
    }

    void set_called(bool on, const char* how, int port) {
        if ((st.called != 0) == on) return;
        st.called = on ? 1 : 0;
        fprintf(stderr, "[onside] %s (%s, player %d)\n", on ? "called" : "cancelled", how, port + 1);
    }

    // The window, from the score: port 0's reads (every frame).
    void track(uint8_t* rdram) {
        const int phase = rd(rdram, game_phase);
        if (phase != 2 && phase != 3) {  // no game on
            if (st.window) fprintf(stderr, "[onside] window closed (the game ended)\n");
            st = State{};
            live = false;
            return;
        }
        const int pp = rd(rdram, play_phase);
        live = !blitz_play_select_on_screen() && (pp == 1 || pp == 2 || pp == 5);
        for (int s = 0; s < 2; s++) {
            const int t = total(rdram, s);
            if (st.totals[s] >= 0 && t > st.totals[s] && st.totals[0] >= 0) {
                if (!st.window || st.side != s) {
                    st.window = 1;
                    st.side = s;
                    st.called = 0;
                    fprintf(stderr, "[onside] window open: side %d scored (%d -> %d)\n", s, st.totals[s], t);
                }
            }
            st.totals[s] = t;
        }
        // Between a touchdown and its kickoff without a window: a save state, Redo or a step back from before this build
        // or from before the score. The game says where it is: a conversion try to come (the side that scored has the
        // ball), or a kickoff after one whose decision isn't made yet. (A field goal's kickoff opens it only by the score.)
        if (!st.window && phase == 2) {
            const int kind = rd(rdram, play_kind);
            const bool decided = (rd(rdram, play_flags) & 0x11000) != 0;
            if (kind == 4 || (kind == 1 && rd(rdram, last_kind) == 4 && !decided)) {
                st.window = 1;
                st.side = rd(rdram, offense) & 1;
                st.called = 0;
                fprintf(stderr, "[onside] window open: side %d, %s\n", st.side, kind == 4 ? "a conversion try to come" : "the kickoff after a try");
            }
        }
        // The touch controls' ONSIDE pill (player 1's), as onside_touch_window decides it: logged here, on every platform.
        static bool pill = false;
        const bool show = st.window && !live && enabled() && !blitz::autopilot_engaged() && side_of(rdram, 0) == st.side;
        if (show != pill) {
            pill = show;
            fprintf(stderr, "[onside] pill %s (play phase %d, play select %d)\n", show ? "shown" : "hidden", pp, blitz_play_select_on_screen());
        }
    }
}

namespace blitz {
    // Settings → Rules (house_rules.cpp).
    void add_onside_option(recomp::config::Config& c) {
        c.add_bool_option("onside_assist", "Onside Assist",
                          "Call an onside kick any time after your team scores, before the kickoff: <b>✕</b> and <b>□</b> "
                          "together (again calls it off), or the game's own <b>Up</b> + all three buttons, early or late. "
                          "On a phone, the touch controls show an <b>ONSIDE</b> button then (lit while it's called). "
                          "Off: only the game's own way (hold Up and press all three as the kickoff screen ends).",
                          true);
    }

    // dev_input.cpp's get_input, after the scripted presses (game thread): watches, changes nothing.
    void onside_input(int port, uint16_t* buttons, float* x, float* y) {
        if (port < 0 || port > 3) return;
        uint8_t* rdram = monitor_rdram();
        if (rdram == nullptr) return;
        std::lock_guard lock{mutex};
        if (port == 0) track(rdram);
        Pad& p = pads[port];
        const uint16_t b = *buttons;
        const bool up = (b & D_UP) || (*y > 0.6f && std::fabs(*x) < 0.6f);
        const double t = now_s();
        const bool fresh = ((b & ~p.prev) & (A | B | Z)) != 0 || (up && !p.up_prev);
        if (b & A) p.a_at = t;
        if (b & B) p.b_at = t;
        if (b & Z) p.z_at = t;
        if (up) p.up_at = t;
        p.prev = b;
        p.up_prev = up;
        // x + square: both held at once, in any order and at any pace (the team's touch thumb: square, then x while it's down),
        // Z either way. Once per chord: both let go before the next.
        const bool chord = (b & A) && (b & B) && p.chord_armed;
        if (chord) p.chord_armed = false;
        if (!(b & A) && !(b & B)) p.chord_armed = true;
        // Up + the three, within 0.3 s of each other (the latest just pressed).
        const double first = std::min({p.up_at, p.a_at, p.b_at, p.z_at});
        const bool natural = fresh && first >= 0 && t - first <= 0.3;
        if (!chord && !natural) return;
        const char* why = !st.window ? "no score to kick off after" : !enabled() ? "Onside Assist is off"
                        : autopilot_engaged() ? "Autopilot" : side_of(rdram, port) != st.side ? "not the kicking side"
                        : nullptr;
        if (why == nullptr && natural) {
            set_called(true, "Up + all three", port);
            return;
        }
        if (why == nullptr && live) why = "a play is on";
        // No window: news only just after one closed (a press a moment too late); Up + the three in play is a hurdle.
        const bool news = st.window || (!natural && t - closed_at < 5.0);
        if (why != nullptr && news) {
            static int said = 0;
            if (said++ < 40) {
                fprintf(stderr, "[onside] ignored: %s (%s, player %d, buttons %04X, play phase %d, play select %d)\n", why,
                        natural ? "Up + all three" : "x + square", port + 1, b, rd(rdram, play_phase), blitz_play_select_on_screen());
            }
        }
        if (why != nullptr) return;
        // Up held with the chord is the game's combo on its way: a call, never a cancel.
        set_called(up ? true : !st.called, "x + square", port);
    }

    // The touch controls (UI thread): the pill shows while player 1 (touch_port) may call it, lit while called.
    bool onside_touch_window(int touch_port) {
        std::lock_guard lock{mutex};
        return st.window && !live && enabled() && !autopilot_engaged() && side_of(monitor_rdram(), touch_port) == st.side;
    }
    bool onside_called() {
        std::lock_guard lock{mutex};
        return st.window && st.called;
    }
    void onside_touch_toggle(int touch_port) {
        std::lock_guard lock{mutex};
        const char* why = !st.window ? "no score to kick off after" : live ? "a play is on" : !enabled() ? "Onside Assist is off"
                        : side_of(monitor_rdram(), touch_port) != st.side ? "not the kicking side" : nullptr;
        if (why != nullptr) {
            fprintf(stderr, "[onside] ignored: %s (the ONSIDE button, player %d)\n", why, touch_port + 1);
            return;
        }
        set_called(!st.called, "the ONSIDE button", touch_port);
    }
}

// The hook (blitz2000.toml, ovl_a_func_802FEF08 0x802FFCC8; the game thread): s0 is the game's onside decision for this
// kickoff, t3 / t2 the loop's "no onside at this kickoff" words (the opening and second-half kickoffs), still to be
// applied. Returns s0: 1 with a call from the kicking side's human. The window closes here, whatever happens.
// Every kickoff passes the hook as the kick's decided, so it's also where the companion boards learn who kicked: before the
// kick the game's offense can still be the other side (after an extra point it's already the receivers).
std::atomic<int> kick_seen_side{-1};
std::atomic<int> kick_seen_count{0};
extern "C" int blitz_kickoff_seen(int* side) {
    if (side != nullptr) *side = kick_seen_side.load();
    return kick_seen_count.load();
}

extern "C" int32_t blitz_onside_decide(uint8_t* rdram, recomp_context* ctx) {
    int32_t s0 = (int32_t)ctx->r16;
    const bool allowed = ((uint32_t)ctx->r10 | (uint32_t)ctx->r11) == 0;
    const int kicking = rd(rdram, offense) & 1;
    kick_seen_side = kicking;
    kick_seen_count++;
    std::lock_guard lock{mutex};
    if (st.window || s0) {
        const char* what = !allowed ? "not at this kickoff" : s0 ? "the game's own (Up + all three as the panel ended)"
                         : st.called && st.side == kicking && enabled() ? "applied (called)"
                         : st.called ? "called by the other side, not applied" : "not called";
        fprintf(stderr, "[onside] kickoff by side %d: %s\n", kicking, what);
        if (allowed && !s0 && st.called && st.side == kicking && enabled() && !blitz::autopilot_engaged()) s0 = 1;
    }
    if (st.window) closed_at = now_s();
    st.window = 0;
    st.called = 0;
    st.side = -1;
    return s0;
}
