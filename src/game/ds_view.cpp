// BLITZ DS (docs/BLITZ_DS.md): the game on two screens. One build for every Android device: a second screen is found at
// startup (BlitzActivity.java) and used if Settings allows it; BLITZ_DS=1 on a Mac opens a second window to stand in.
//   - During play the tall picture (tall_view.cpp) spans both, and nothing is hidden by the hinge: each screen draws its
//     share (RT64: platform/rt64-patches/0010, drawn in turn on its present thread).
//   - Menus and play select stay whole on the lower screen; the upper one shows the drive and the score.
//   - Receiver icons sit on whichever screen their receiver is on, and taps work on both.
// The second screen's content is RML the UI tick writes here (recompui::ds_panel_set), only when it changes.
// Logging: [ds] lines for every change of state and a line of timings every 5 s, in blitz.log.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#if defined(__ANDROID__)
#include <sys/sysinfo.h>
#endif
#include "blitz_platform.h"
#include "SDL2/SDL.h"
#include "SDL2/SDL_syswm.h"
#if defined(BLITZ_PLATFORM_LINUX)
// SDL_syswm.h brings in Xlib on Linux; its macros collide with names in the runtime (as in main.cpp).
#undef None
#undef Bool
#undef Status
#undef Always
#undef Success
#undef True
#undef False
#undef LockMask
#undef KeyPress
#undef KeyRelease
#undef FocusIn
#undef FocusOut
#endif
#include "recomp.h"
#include "librecomp/game.hpp"
#include "recompui/recompui.h"
#include "recompui/config.h"
#include "ultramodern/ultramodern.hpp"
#include <map>
#include "ds_layout.h"
#include "quality_ladder.h"
#include "ds_stylus_view.h"
#include "ds_map.h"
#include "drive_rules.h"
#include "companion_log.h"  // the companion log (companion_log.cpp): the game so far, across loads and restarts

extern "C" {
    extern volatile int blitz_ds_mode;
    extern volatile int blitz_edge_trim_px;       // rt64_vi_renderer.cpp
    extern volatile int blitz_ds_clip_right;      // rt64_present_queue.cpp: the last play's clip at the second screen's right
    extern volatile float blitz_ds_split;
    extern volatile float blitz_ds_first_width, blitz_ds_second_width;  // rt64_present_queue.cpp: each window's share of the width
    extern volatile int blitz_ds_second_on_top;
    extern volatile float blitz_ds_second_ratio;  // rt64_workload_queue.cpp
    extern volatile int blitz_ds_panel_first;     // ui_state.cpp
    extern volatile int blitz_ds_second_icons;    // rt64_present_queue.cpp
    extern volatile int blitz_ds_screen_mode;     // tall_view.cpp: 0 both screens, 1 game + companion, 2 stylus
    extern volatile int blitz_one_res_max;        // lib/rt64 rt64_workload_queue.cpp: Auto's most on one screen, 0 for the screen's own
    extern volatile int blitz_ds_res_max;         // lib/rt64 rt64_workload_queue.cpp: Auto's most over two screens
    extern volatile uint64_t blitz_ds_second_frames;
    extern volatile uint64_t blitz_ds_second_failures;
    extern volatile float blitz_ds_second_ms;
    extern volatile int blitz_ds_clip_enabled;
    extern volatile int blitz_ds_clip_restart;
    extern volatile int blitz_ds_clip_show;
    extern volatile int blitz_ds_clip_frames;
    extern volatile float blitz_tall_ratio;
    extern volatile float blitz_tall_aspect_on;
    extern volatile float blitz_ds_clip_box[4];   // rt64_present_queue.cpp (rt64 0061): a companion style's place for the clip
    extern volatile int blitz_ds_second_dirty;    // rt64_present_queue.cpp: the second window's panel changed, draw it
    extern volatile int blitz_ds_companion_screen;  // tall_view.cpp: Settings → DS → Companion Screen
    void blitz_ds_set_window(void* a, void* b);
    void blitz_ds_read_state(uint8_t* rdram, void* out);  // play_log.cpp
    int blitz_play_select_on_screen(void);
}

extern "C" void blitz_rt64_render_to_ram(int mode);  // rt64_raster_shader_cache.cpp
extern "C" volatile int blitz_field_up;  // tall_view.cpp
namespace blitz { int potato_frame_copy(); void host_hide_splash(); void host_first_frame(); uint64_t first_presents(); }  // config.cpp, platform_android.cpp, fps_counter.cpp
namespace blitz::firstrun_ui { bool shown(); }  // firstrun_screen.cpp
extern "C" int blitz_kickoff_seen(int* side);  // onside_assist.cpp: kickoffs so far, and the last one's kicking side
static int kicks_before_this_kickoff = -1;     // its count at the last play's end, or while the down wasn't a kickoff
#ifdef __ANDROID__
namespace blitz { double potato_scale(); bool potato_narrow_waits(); }  // config.cpp
#endif

namespace blitz {
    uint8_t* monitor_rdram();
    bool original_game();
    std::optional<std::vector<uint8_t>> rom_file_at(int32_t index);  // art_dropin.cpp
}

namespace {
    std::atomic<bool> have_second{false};
    std::atomic<int> second_w{0}, second_h{0}, first_w{0}, first_h{0};
    std::atomic<bool> swapped{false};  // the first window is the upper screen (Android: BlitzLauncher.firstIsUpper; a Mac test: Swap Screens)
    std::atomic<bool> shapes_changed{false};

    float shape(int w, int h) { return w > 0 ? (float)h / (float)w : 0.75f; }

    // The picture's shape and the upper screen's share of it follow the two screens' own shapes.
    // Two screens of different widths (a wide upper screen over a 4:3 lower one: Retroid Pocket Duo, AYN Thor): the picture is
    // as wide as the wider, each screen at the same scale, the narrower showing the middle of its part (team, 2026-11-27: "just
    // wide on top and 4:3 on bottom"). Sizes are taken as at one density (a Mac test sizes its windows to the device's
    // physical screens; a device's own densities differ a little: BLITZ_DS_WIDTHS=<first>/<second> in inches overrides).
    // Same widths: the picture as before, each screen's own shape stacked. BLITZ_DS_SAME_WIDTH=1: always that.
    void apply_shapes() {
        float a = shape(first_w, first_h), b = shape(second_w, second_h);
        float wf = (float)std::max(first_w.load(), 1), ws = (float)std::max(second_w.load(), 1);
        if (const char* inches = getenv("BLITZ_DS_WIDTHS")) {
            float f = 0, sc = 0;
            if (sscanf(inches, "%f/%f", &f, &sc) == 2 && f > 0 && sc > 0) { wf = f; ws = sc; }
        }
        static const bool same = getenv("BLITZ_DS_SAME_WIDTH") != nullptr;
        if (same || std::fabs(wf - ws) <= 0.02f * std::max(wf, ws)) wf = ws = 1.0f;
        const float wide = std::max(wf, ws), hf = wf * a, hs = ws * b;  // each screen's height at the shared scale
        blitz_tall_ratio = wide / (hf + hs);
        blitz_ds_second_on_top = swapped.load() ? 0 : 1;
        if (second_h.load() > 0) blitz_ds_second_ratio = (float)second_w.load() / (float)second_h.load();
        blitz_ds_split = (swapped.load() ? hf : hs) / (hf + hs);
        blitz_ds_first_width = wf / wide;
        blitz_ds_second_width = ws / wide;
    }

    struct Badge {
        bool on = false;
        int screen = 0;      // 0 the first window, 1 the second
        float x = 0, y = 0;  // on that screen: 0-1
        std::string glyph;
    };
    std::array<Badge, 3> badges;
    std::mutex badges_mutex;
}

// The game's picture is on two screens right now.
extern "C" int blitz_ds_active(void) { return have_second.load() ? 1 : 0; }

// The second window's size in pixels (ds_stylus.cpp lays its wheel out for it). 0 with no second screen.
extern "C" int blitz_ds_second_size(int* w, int* h) {
    *w = second_w.load();
    *h = second_h.load();
    return have_second.load() && *w > 0 && *h > 0 ? 1 : 0;
}

extern "C" volatile int blitz_ds_game_bottom;  // tall_view.cpp: Settings → DS → Game Screen Bottom

// The screen the game's on, with two screens (Screen Shape's Auto, config.cpp): the top one, or the bottom with Game Screen
// Bottom (Stylus keeps it on top: ds_layout.h). 0 with one screen.
extern "C" int blitz_ds_game_screen_size(int* w, int* h) {
    if (!have_second.load()) return 0;
    const bool top = blitz_ds_screen_mode == blitz::ds_layout::Stylus || blitz_ds_game_bottom == 0;
    const bool first = top == swapped.load();  // swapped: the first window is the upper screen
    *w = first ? first_w.load() : second_w.load();
    *h = first ? first_h.load() : second_h.load();
    return *w > 0 && *h > 0 ? 1 : 0;
}

namespace {
    // Which display each window is on (Android's ids, from BlitzActivity: the [ds] mode lines say it); -1 unknown.
    std::atomic<int> display_first{-1}, display_second{-1};
}

// The share of the picture's width a screen shows (1: all of it; under a wide screen, the narrower one shows its middle).
extern "C" float blitz_ds_width_share(int first_window) { return first_window ? blitz_ds_first_width : blitz_ds_second_width; }

// The UI's window (the first) is this share of the picture, from this height (0-1), during play.
extern "C" int blitz_ds_first_part(float* top, float* bottom) {
    if (!have_second.load()) return 0;
    float split = blitz_ds_split;
    *top = blitz_ds_second_on_top ? split : 0.0f;
    *bottom = blitz_ds_second_on_top ? 1.0f : split;
    return 1;
}

// The vertical view multiplier the two screens call for, against the game's 4:3.
extern "C" float blitz_ds_k(void) { return (4.0f / 3.0f) / blitz_tall_ratio; }

// A receiver's icon: where it is, on either screen, for taps; the second screen's are also drawn here. k = 0-2; on false
// clears it.
extern "C" void blitz_ds_badge(int k, int on, int screen, float x, float y, const char* glyph) {
    std::lock_guard lock{badges_mutex};
    if (k < 0 || k >= (int)badges.size()) return;
    badges[(size_t)k].on = on != 0;
    badges[(size_t)k].screen = screen;
    badges[(size_t)k].x = x;
    badges[(size_t)k].y = y;
    if (glyph != nullptr) badges[(size_t)k].glyph = glyph;
}

// Stylus in play: the picture's on the second window and nothing of it on the first (tall_view.cpp), so a receiver's icon goes
// over there. 1 and that window's size, or 0.
extern "C" int blitz_ds_icons_on_second(int* w, int* h) {
    // The game on the second window: Stylus in play, Controller (the first window has the touch controller) and Game +
    // Companion (the first has the drive board; the icons get their own layer on the second, recompui::ds_icons_set). They
    // showed on the lower screen in both (the team's Duo, 2026-11-27).
    const int screens = blitz_ds_screen_mode;
    if (!have_second.load() || blitz_ds_mode != 3 || !((screens == 2 && !blitz_ds_panel_first) || screens == 3 || screens == 1)) return 0;
    *w = second_w.load();
    *h = second_h.load();
    return *w > 0 && *h > 0;
}

namespace blitz { void ds_screens_next(); }  // config.cpp: the next DS Screens mode

// ---- The drive -------------------------------------------------------------------------------------------------------

namespace {
    // Every finished play of the current drive, and how the last drive ended. Fed once per play by play_log.cpp; the whole
    // game goes to blitz.log as [drive] lines too. The score and the next snap are read live (blitz_ds_read_state), so
    // they're right at the game's first play select and after a save state.
    struct PlayRow {
        std::string before;  // "2nd & 7", as it was at the snap
        std::string word;    // "pass", "run", "incomplete", ...
        std::string gain;    // "+12", "-3", "0", or empty when yards don't apply
        const char* ink;     // the gain's colour
        std::string where;   // "own 35", as it was at the snap (the companion styles)
    };
    struct Drive {
        std::string team, result, short_result;
        int plays = 0, yards = 0, seconds = 0;
    };
    std::string pending_end;  // play_log.cpp's word for how this play ended a drive (blitz_ds_drive_end)
    std::mutex drive_mutex;
    Drive drive, last_drive;
    int drive_side = -1, drive_start = 0, drive_clock_start = 0, last_clock = -1, last_quarter = -1;
    std::vector<PlayRow> rows;
    std::string snap_situation;  // the next snap, as play select showed it
    std::atomic<int> drive_scroll{0};  // plays back from the newest, on the second screen's list

    std::string escape_rml(const std::string& s) {
        std::string o;
        for (char c : s) {
            if (c == '<') o += "&lt;";
            else if (c == '>') o += "&gt;";
            else if (c == '&') o += "&amp;";
            else o += (char)toupper((unsigned char)c);
        }
        return o;
    }

    void end_drive(const std::string& how) {
        if (drive.team.empty() || drive.plays == 0) return;
        drive.result = how;
        drive.short_result = pending_end;
        fprintf(stderr, "[drive] %s: %d plays, %d yds, %d:%02d, %s\n", drive.team.c_str(), drive.plays, drive.yards, drive.seconds / 60, drive.seconds % 60, how.c_str());
        last_drive = drive;
    }

    // plays.log's words, for a person.
    std::string shown_result(const std::string& result) {
        return result.rfind("score or special", 0) == 0 ? "Score" : result;
    }

    // "2nd & 7 at own 35": the first part.
    std::string down_part(const std::string& situation) {
        size_t at = situation.find(" at ");
        return at == std::string::npos ? situation : situation.substr(0, at);
    }
    std::string where_part(const std::string& situation) {
        size_t at = situation.find(" at ");
        return at == std::string::npos ? std::string() : situation.substr(at + 4);
    }

    PlayRow make_row(const std::string& before, const std::string& result, bool has_gain, int gain, int kind) {
        PlayRow row{down_part(before), shown_result(result), "", "#b8c4da", where_part(before)};
        if (result.find("pass") != std::string::npos) row.word = "Pass";
        else if (result.find("sack") != std::string::npos) row.word = "Sack";
        else if (result.find("run") != std::string::npos) row.word = "Run";
        else if (result == "no gain") row.word = "No gain";
        if (kind == 4) {
            row.word = "Touchdown";
            row.gain = "TD";
            row.ink = "#f6d400";
        }
        else if (has_gain && gain != 0) {
            row.gain = (gain > 0 ? "+" : "") + std::to_string(gain);
            row.ink = gain > 0 ? "#45e04a" : "#ff6a3d";
        }
        else if (has_gain) row.gain = "0";
        return row;
    }

    std::string how_it_ended(const std::string& result, int kind, bool turnover) {
        if (pending_end == "TD") return "Touchdown";
        if (pending_end == "FG") return "Field goal";
        if (pending_end == "MISSED FG") return "Missed field goal";
        if (pending_end == "SAFETY") return "Safety";
        if (pending_end == "PUNT") return "Punt";
        if (pending_end == "DOWNS") return "Turnover on downs";
        if (pending_end == "INT") return "Interception";
        if (pending_end == "FUMBLE") return "Fumble";
        if (pending_end == "END HALF") return "End of half";
        if (turnover) return "Change of possession";
        if (kind == 4) return "Touchdown";            // the next snap is an extra point
        if (kind == 1) return "Score";                // the next snap is a kickoff
        return shown_result(result);
    }

    // ---- The game so far, for the companion styles (2026-12-23; docs/BLITZ_DS.md "Companion styles") ----
    // One entry a play, from what play_log.cpp already says of it (blitz_ds_play, blitz_ds_drive_end, blitz_ds_play_score):
    // nothing here is read that the drive board doesn't already trust, except the score after each play.
    struct GamePlay {
        int side = -1;               // the offense at the snap
        std::string team;            // its letters
        std::string before;          // the snap: "3rd & 6 at own 35", "kickoff", "extra point"
        int down = 0;                // its down, 0 for a kickoff or an extra point
        int snap_spot = 0;           // yards from the offense's own goal line at the snap
        int snap_kind = 0;           // 0 scrimmage, 1 kickoff, 4 extra point
        bool has_gain = false;       // a gain that means something: the same side kept the ball, or scored a touchdown
        int gain = 0;
        bool first_down = false, touchdown = false, turnover = false, punt = false, downs = false, field_goal = false, safety = false;
        bool missed_kick = false;    // a field goal no good (the companion log; play_log.cpp calls it downs)
        bool incomplete = false;
        bool two_try = false;        // an extra point gone for two (the companion log, else its two points)
        bool touchback = false;      // a kickoff that wasn't returned (play_log.cpp's "touchback")
        // The other side scored a touchdown on this snap from scrimmage. A takeaway (an interception or a fumble returned) unless
        // it came on 4th down, which is most likely a punt returned (the game doesn't say which: play_log.cpp has no flag for it).
        bool defense_td = false;
        bool takeaway_td = false;
        int scored[2] = {0, 0};      // points each side got on it
        int points[2] = {0, 0};      // the score after it
        int quarter = 0, clock = 0, at = 0;  // after it (game_seconds)
        int next_side = 0, next_spot = 0, next_kind = 0;
        float chance = 0.5f;         // player 1's team's chance to win after it (win_chance)
    };
    std::vector<GamePlay> game_plays;     // drive_mutex
    std::string game_teams;               // whose game game_plays is
    int snap_side = -1, snap_spot = 0, snap_kind = 0;  // the next snap, from the last play's end or play select
    std::string side_team[2];             // each side's letters, as last seen
    int pending_points[2] = {-1, -1}, pending_next_down = 0;
    std::atomic<int> plays_ended{0};       // plays the game has given a result for, this run (the tracker: is the last snap's in?)
    std::atomic<int64_t> last_play_ms{0};  // when the last play ended: the result cards
    // Where this game's history begins (drive_mutex): a game picked up mid-way (Save & Quit's pick-up, a save state, the app
    // started again) has nothing before it, so Game Flow's line starts there at the chance then, not flat from the kickoff
    // (the team's Duo, 2026-12-24: 17-0 after Q1 and the line still at 55%). track_at -1: not seen yet.
    int track_at = -1, track_quarter = 0, track_clock = 0;
    float track_chance = 0.5f;
    bool track_from_kickoff() { return track_at <= 5; }

    // The board after each play, so a rewind (Redo Play, a save state) takes off only what it undid.
    struct BoardStep {
        int at;  // game_seconds
        std::vector<PlayRow> rows;
        Drive drive, last_drive;
        int drive_side, drive_start, drive_clock_start;
        std::string snap_situation;
        size_t game_count;  // game_plays then
        int snap_side, snap_spot, snap_kind;
    };
    std::vector<BoardStep> board_steps;

    // After a load there's no last play to show until the next one has run: what's recorded is play select coming back.
    std::atomic<bool> clip_stale{false};
    void forget_drives(const char* why) {
        fprintf(stderr, "[drive] %s: starting over\n", why);
        rows.clear();
        drive = Drive{};
        last_drive = Drive{};
        drive_side = -1;
        snap_situation.clear();
        board_steps.clear();
        game_plays.clear();
        snap_side = -1;
        last_quarter = -1;
        last_clock = -1;
        track_at = -1;
        blitz_ds_clip_restart = 1;
        clip_stale = true;
    }

    int game_seconds(int quarter, int clock_seconds) { return quarter * 120 + (120 - clock_seconds); }  // 2:00 quarters

    void rewind_drives(int quarter, int clock_seconds) {
        const int now = game_seconds(quarter, clock_seconds);
        while (!board_steps.empty() && board_steps.back().at > now) board_steps.pop_back();
        if (board_steps.empty()) {  // a new game, or further back than this remembers
            forget_drives("the clock went back");
            return;
        }
        const BoardStep& b = board_steps.back();
        rows = b.rows;
        drive = b.drive;
        last_drive = b.last_drive;
        drive_side = b.drive_side;
        drive_start = b.drive_start;
        drive_clock_start = b.drive_clock_start;
        snap_situation = b.snap_situation;
        if (game_plays.size() > b.game_count) game_plays.resize(b.game_count);
        snap_side = b.snap_side;
        snap_spot = b.snap_spot;
        snap_kind = b.snap_kind;
        blitz_ds_clip_restart = 1;
        clip_stale = true;
        fprintf(stderr, "[drive] rewound: %d plays on the board, %d in the game\n", (int)rows.size(), (int)game_plays.size());
    }

    // Is this moment earlier than the last we saw? A new game, a save state or Redo Play.
    // Not a quarter's end: the clock runs out and is set again a moment before the quarter's number changes.
    bool time_went_back(int quarter, int clock_seconds) {
        if (last_quarter < 0) return false;
        if (quarter < last_quarter) return true;
        return quarter == last_quarter && clock_seconds > last_clock && last_clock != 0;
    }
}

extern "C" void blitz_ds_drive_end(const char* how) {
    std::lock_guard lock{drive_mutex};
    pending_end = how != nullptr ? how : "";
}

extern "C" void blitz_ds_play_score(int points0, int points1, int next_down) {
    std::lock_guard lock{drive_mutex};
    pending_points[0] = points0;
    pending_points[1] = points1;
    pending_next_down = next_down;
}

extern "C" int blitz_port_side(int port);
extern "C" int blitz_touch_port(void);  // savestate.cpp: the player a touch plays for

namespace {
    // Player 1's side (the one taps play for), or side 0 with nobody on either.
    int p1_side() {
        const int side = blitz_port_side(blitz_touch_port());
        return side == 0 || side == 1 ? side : 0;
    }

    // Seconds of play left in the game: 2:00 quarters; an overtime period counts only its own clock.
    int seconds_left(int quarter, int clock_seconds) { return quarter >= 4 ? clock_seconds : (3 - std::clamp(quarter, 0, 3)) * 120 + clock_seconds; }

    // Player 1's team's chance to win (Game Flow; docs/BLITZ_DS.md has the formula). A plain model, not fitted to Blitz games:
    // the lead plus what the ball is worth to whoever has it, against how much the score can still swing in the time left.
    //   ball = 2 + 4 * spot / 100 points for the team with it at scrimmage (2 at its own goal line, 6 at the other), 2.5 for
    //          the side receiving a kickoff, 1 for an extra point's kicking side
    //   swing = 13 * sqrt(seconds left / 480) + 1.5 points (a whole game's 8 minutes: about two scores)
    //   chance = 1 / (1 + exp(-1.6 * (lead + ball) / swing))
    float win_chance(int lead, int left, bool p1_ball, int spot, int kind) {
        float ball = kind == 1 ? 2.5f : kind == 4 ? 1.0f : 2.0f + 4.0f * (float)std::clamp(spot, 0, 100) / 100.0f;
        if (kind == 1) p1_ball = !p1_ball;  // a kickoff: the side with "the ball" kicks it away
        const float swing = 13.0f * std::sqrt((float)std::max(left, 0) / 480.0f) + 1.5f;
        const float x = ((float)lead + (p1_ball ? ball : -ball)) / swing;
        return 1.0f / (1.0f + std::exp(-1.6f * x));
    }

    int down_of(const std::string& situation) {
        return !situation.empty() && situation[0] >= '1' && situation[0] <= '4' ? situation[0] - '0' : 0;
    }

    std::string spot_words(int spot, int off);  // below: "KC 35", in team letters

    // A kickoff's end in words: where the side with the ball next has it, in team letters. Where the return started isn't read.
    std::string kickoff_words(const GamePlay& g) {
        const int other = g.side < 0 ? 0 : 1 - g.side;
        if (g.scored[other] >= 6) return "returned for a TOUCHDOWN";
        if (g.side >= 0 && g.scored[g.side] >= 6) return "kicking side's TOUCHDOWN";
        const std::string at = spot_words(g.next_spot, g.next_side & 1);
        if (g.next_kind != 0) return "then " + std::string(g.next_kind == 4 ? "the extra point" : "a kickoff");
        if (g.touchback) return "touchback to " + at;
        if (g.next_side != other) return "kicking side recovers at " + at;  // an onside kick recovered
        return "returned to " + at;
    }

    const char* try_name(const GamePlay& g) { return g.two_try || g.scored[0] == 2 || g.scored[1] == 2 ? "2-point try" : "Extra point"; }

    // A play in words, for Game Flow's ticker: "1st & 10 at own 25: +12", "3rd & 6 at opp 38: TOUCHDOWN".
    std::string play_words(const GamePlay& g) {
        std::string head = g.snap_kind == 1 ? "Kickoff" : g.snap_kind == 4 ? try_name(g) : g.before;
        std::string what;
        const int other = g.side < 0 ? 0 : 1 - g.side;
        if (g.snap_kind == 4) what = g.scored[0] + g.scored[1] > 0 ? "good" : "no good";  // either side: the game's offense can be the receivers by then
        else if (g.snap_kind == 1) what = kickoff_words(g);
        else if (g.touchdown) what = "TOUCHDOWN";
        else if (g.takeaway_td) what = "TURNOVER, TOUCHDOWN";
        else if (g.side >= 0 && g.scored[other] >= 6) what = "returned for a TOUCHDOWN";
        else if (g.field_goal) what = "FIELD GOAL";
        else if (g.safety) what = "SAFETY";
        else if (g.turnover) what = "TURNOVER";
        else if (g.punt) what = "punt";
        else if (g.missed_kick) what = "field goal no good";
        else if (g.downs) what = "stopped on downs";
        else if (g.incomplete) what = "incomplete";
        else if (g.has_gain) what = g.gain == 0 ? "no gain" : (g.gain > 0 ? "+" : "") + std::to_string(g.gain);
        if (g.first_down && !g.touchdown) what += ", FIRST DOWN";
        return what.empty() ? head : head + ": " + what;
    }

    // ---- The companion log's plays, as the boards keep them (companion_log.cpp, docs/COMPANION_LOG.md) ----
    std::string companion_situation(const blitz::companion::Play& p) {
        static const char* const downs[] = {"?", "1st", "2nd", "3rd", "4th"};
        if (p.kind == blitz::companion::PtKickoff) return "kickoff";
        if (p.kind == blitz::companion::PtExtraPoint) return "extra point";
        return std::string(downs[p.down >= 1 && p.down <= 4 ? p.down : 0]) + " & " + (p.spot + p.togo >= 100 ? "goal" : std::to_string(p.togo)) +
               (p.spot > 50 ? " at opp " + std::to_string(100 - p.spot) : " at own " + std::to_string(p.spot));
    }

    // play_log.cpp's result words for a play, for the drive board's rows.
    std::string companion_result(const blitz::companion::Play& p) {
        using namespace blitz::companion;
        if (p.event == EvIncomplete) return "incomplete";
        if (!p.has_gain) return event_name(p.event);
        if (p.event == EvSack) return p.gain == 0 ? "sack" : std::to_string(p.gain > 0 ? p.gain : -p.gain) + " yd sack";
        if (p.gain == 0) return "no gain";
        const std::string yd = std::to_string(p.gain > 0 ? p.gain : -p.gain) + " yd " + (p.event == EvPass ? "pass" : "run");
        return p.gain < 0 ? yd + " for a loss" : yd;
    }

    GamePlay game_play_of(const blitz::companion::Play& p, int me) {
        using namespace blitz::companion;
        GamePlay x;
        x.side = p.side;
        x.team = p.team;
        x.before = companion_situation(p);
        x.down = p.kind == PtNormal ? p.down : 0;
        x.snap_spot = p.spot;
        x.snap_kind = p.kind;
        x.has_gain = p.has_gain;
        x.gain = p.gain;
        x.first_down = p.first_down;
        x.touchdown = p.kind == PtNormal && p.scored[p.side & 1] >= 6;
        x.turnover = p.event == EvInterception || p.event == EvFumbleLost || (p.event == EvTouchdown && p.turnover);
        x.punt = p.event == EvPunt;
        x.downs = p.event == EvDowns;
        x.field_goal = p.event == EvFieldGoal;
        x.missed_kick = p.event == EvFieldGoalMissed;
        x.safety = p.event == EvSafety;
        x.incomplete = p.event == EvIncomplete;
        x.two_try = p.event == EvTwoPoint || p.event == EvTwoPointFailed;
        x.touchback = p.kind == PtKickoff && p.result == 15;
        x.defense_td = p.kind == PtNormal && p.scored[(p.side & 1) ^ 1] >= 6;  // as record_game_play has it
        x.takeaway_td = x.defense_td && p.down != 4;
        for (int s = 0; s < 2; s++) {
            x.scored[s] = p.scored[s];
            x.points[s] = p.score[s];
        }
        x.quarter = p.quarter;
        x.clock = p.clock_after;
        x.at = game_seconds(p.quarter, p.clock_after);
        x.next_side = p.ball_after;
        x.next_spot = p.next_spot;
        x.next_kind = p.next_kind;
        x.chance = win_chance(x.points[me] - x.points[1 - me], seconds_left(p.quarter, p.clock_after), p.ball_after == me, p.next_spot, p.next_kind);
        return x;
    }

    // play_log.cpp's word for how a play ended the drive (blitz_ds_drive_end's list), from the log's event.
    std::string companion_ending(const blitz::companion::Play& p) {
        using namespace blitz::companion;
        if (p.scored[0] >= 6 || p.scored[1] >= 6) return "TD";
        switch (p.event) {
            case EvFieldGoal: return "FG";
            case EvFieldGoalMissed: return "MISSED FG";
            case EvSafety: return "SAFETY";
            case EvPunt: return "PUNT";
            case EvDowns: return "DOWNS";
            case EvInterception: return "INT";
            case EvFumbleLost: return "FUMBLE";
            default: return "";
        }
    }

    size_t log_taken = 0;  // drive_mutex: how many of the log's plays (markers too) game_plays has

    // play_log.cpp's play, into game_plays (drive_mutex held), before the drive board moves on to the next snap.
    // from_log: the companion log has it (companion_play below), so its words stand: its result comes from the game's own
    // counters, and it knows a play a save state was loaded in the middle of. Else what play_log.cpp says.
    void play_just_ended() { last_play_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    void record_game_play(const char* result, const char* situation, int offense_side, int spot, int kind, int quarter, int clock_seconds, int turnover, int has_gain, int gain, bool from_log) {
        (void)situation;
        const int kicks_seen = blitz_kickoff_seen(nullptr);
        if (from_log) {
            // The log's own word on it, and on a free extra point just before it (no play end of its own).
            const blitz::companion::Game log = blitz::companion::current();
            const int me = p1_side();
            for (; log_taken < log.plays.size(); log_taken++) {
                if (log.plays[log_taken].marker()) continue;
                game_plays.push_back(game_play_of(log.plays[log_taken], me));
                fprintf(stderr, "[game] %s (chance %.2f)\n", play_words(game_plays.back()).c_str(), game_plays.back().chance);
            }
            while (game_plays.size() > 400) game_plays.erase(game_plays.begin());
            kicks_before_this_kickoff = kicks_seen;  // the next kickoff's hook hasn't fired yet
            play_just_ended();
            return;
        }
        if (snap_side < 0) return;  // the first we've seen of this game: no snap to speak of
        GamePlay g;
        g.side = snap_side;
        g.before = snap_situation;
        g.down = snap_kind == 0 ? down_of(snap_situation) : 0;
        g.snap_spot = snap_spot;
        g.snap_kind = snap_kind;
        g.points[0] = std::max(pending_points[0], 0);
        g.points[1] = std::max(pending_points[1], 0);
        const GamePlay* prev = game_plays.empty() ? nullptr : &game_plays.back();
        for (int s = 0; s < 2; s++) g.scored[s] = prev != nullptr ? std::max(0, g.points[s] - prev->points[s]) : 0;
        {
            // A kickoff's side is who kicked, from the kick's hook: the game's offense after an extra point is already the
            // receivers (Mac, 2026-12-24: "kicking side's ball on ARI 10" after a plain kickoff to ARI).
            static int kicks_counted = -1;
            int kicker = -1;
            const int kicks = blitz_kickoff_seen(&kicker);
            if (g.snap_kind == 1 && kicks != kicks_counted && kicker >= 0) g.side = kicker;
            kicks_counted = kicks;
            kicks_before_this_kickoff = kicks;  // the next kickoff's hook hasn't fired yet
        }
        const int off = g.side;
        g.touchdown = g.snap_kind == 0 && g.scored[off] >= 6;
        g.field_goal = pending_end == "FG" && g.scored[off] == 3;
        g.safety = pending_end == "SAFETY";
        g.punt = pending_end == "PUNT";
        g.downs = pending_end == "DOWNS";
        // Only interceptions and lost fumbles are turnovers: play_log.cpp's turnover flag is a change of hands at scrimmage
        // (since 2026-12-24 never on a kickoff), and a punt or a turnover on downs has its own word.
        g.turnover = g.snap_kind == 0 && turnover != 0 && (pending_end == "INT" || pending_end == "FUMBLE");
        g.incomplete = std::string(result) == "incomplete";
        g.touchback = std::string(result) == "touchback";
        g.defense_td = g.snap_kind == 0 && g.scored[off ^ 1] >= 6;
        g.takeaway_td = g.defense_td && g.down != 4;
        if (g.snap_kind == 0 && g.touchdown) {
            g.has_gain = true;
            g.gain = 100 - g.snap_spot;
        }
        else if (g.snap_kind == 0 && has_gain != 0 && turnover == 0 && offense_side == off) {
            g.has_gain = true;
            g.gain = gain;
        }
        g.first_down = g.snap_kind == 0 && turnover == 0 && kind == 0 && offense_side == off && pending_next_down == 1 && !g.punt;
        g.quarter = quarter;
        g.clock = clock_seconds;
        g.at = game_seconds(quarter, clock_seconds);
        g.next_side = offense_side;
        g.next_spot = spot;
        g.next_kind = kind;
        g.team = side_team[off];
        const int me = p1_side();
        g.chance = win_chance(g.points[me] - g.points[1 - me], seconds_left(quarter, clock_seconds), offense_side == me, spot, kind);
        game_plays.push_back(g);
        if (game_plays.size() > 400) game_plays.erase(game_plays.begin());
        play_just_ended();
        fprintf(stderr, "[game] %s (chance %.2f)\n", play_words(g).c_str(), g.chance);
    }

    // BLITZ_DS_DEMO=1: a made-up first half so far (14-7), for working on the companion styles without playing one.
    void demo_game(const char* team0, const char* team1) {
        struct P { int side, spot, kind, down; const char* before; int gain; bool has_gain, first, td, punt, inc; int p0, p1, q, clock; };
        static const P script[] = {
            {1, 25, 1, 0, "kickoff", 0, false, false, false, false, false, 0, 0, 0, 120},
            {0, 25, 0, 1, "1st & 30 at own 25", 14, true, false, false, false, false, 0, 0, 0, 112},
            {0, 39, 0, 2, "2nd & 16 at own 39", 21, true, true, false, false, false, 0, 0, 0, 103},
            {0, 60, 0, 1, "1st & 30 at opp 40", 40, true, false, true, false, false, 7, 0, 0, 95},
            {1, 25, 0, 1, "1st & 30 at own 25", 0, false, false, false, false, true, 7, 0, 0, 90},
            {1, 25, 0, 2, "2nd & 30 at own 25", 8, true, false, false, false, false, 7, 0, 0, 82},
            {1, 33, 0, 3, "3rd & 22 at own 33", -4, true, false, false, false, false, 7, 0, 0, 74},
            {1, 29, 0, 4, "4th & 26 at own 29", 0, false, false, false, true, false, 7, 0, 0, 68},
            {0, 30, 0, 1, "1st & 30 at own 30", 6, true, false, false, false, false, 7, 0, 1, 110},
            {0, 36, 0, 2, "2nd & 24 at own 36", 0, false, false, false, false, true, 7, 0, 1, 104},
            {0, 36, 0, 3, "3rd & 24 at own 36", 3, true, false, false, false, false, 7, 0, 1, 96},
            {0, 39, 0, 4, "4th & 21 at own 39", 0, false, false, false, true, false, 7, 0, 1, 90},
            {1, 20, 0, 1, "1st & 30 at own 20", 34, true, true, false, false, false, 7, 0, 1, 82},
            {1, 54, 0, 1, "1st & 30 at opp 46", 46, true, false, true, false, false, 7, 7, 1, 71},
            {0, 25, 0, 1, "1st & 30 at own 25", 12, true, false, false, false, false, 7, 7, 1, 62},
            {0, 37, 0, 2, "2nd & 18 at own 37", 63, true, false, true, false, false, 14, 7, 1, 50},
        };
        game_plays.clear();
        track_at = 0;
        const int me = p1_side();
        for (const P& p : script) {
            GamePlay g;
            g.side = p.side;
            g.team = p.side == 0 ? team0 : team1;
            g.before = p.before;
            g.down = p.down;
            g.snap_spot = p.spot;
            g.snap_kind = p.kind;
            g.has_gain = p.has_gain;
            g.gain = p.gain;
            g.first_down = p.first;
            g.touchdown = p.td;
            g.punt = p.punt;
            g.incomplete = p.inc;
            g.points[0] = p.p0;
            g.points[1] = p.p1;
            const GamePlay* prev = game_plays.empty() ? nullptr : &game_plays.back();
            for (int s = 0; s < 2; s++) g.scored[s] = prev != nullptr ? std::max(0, g.points[s] - prev->points[s]) : g.points[s];
            g.quarter = p.q;
            g.clock = p.clock;
            g.at = game_seconds(p.q, p.clock);
            g.next_side = p.td || p.punt ? 1 - p.side : p.side;
            g.next_spot = p.td ? 25 : p.punt ? 25 : p.spot + (p.has_gain ? p.gain : 0);
            g.next_kind = p.td ? 1 : 0;
            g.chance = win_chance(g.points[me] - g.points[1 - me], seconds_left(p.q, p.clock), g.next_side == me, g.next_spot, g.next_kind);
            game_plays.push_back(g);
        }
        last_play_ms = 0;
    }
}

// ---- The companion log (companion_log.cpp, docs/COMPANION_LOG.md) -------------------------------------------------------
// After a save state load, a Save & Quit pick-up, Redo Play or an app restart, the game so far comes back from the log (each
// game's own file, which the save state names) instead of starting over or keeping plays the load undid. Only when the log
// replaced its history (companion::reloads); plays as they happen still come through blitz_ds_play.
namespace {
    uint64_t companion_reloads_seen = 0;  // drive_mutex

    // What a load left in the middle of, for the finalists' tracker (update_track, on the main thread).
    struct LoadedSnap {
        bool fresh = false;  // a load the tracker hasn't seen yet
        bool held = false;   // a play from scrimmage was under way (or coming): the down below is its snap
        int side = 0, spot = 0, marker = 0;
        std::string situation;
    };
    std::mutex loaded_mutex;
    LoadedSnap loaded_snap;

    // drive_mutex held. True when the board was rebuilt.
    bool companion_reload() {
        using namespace blitz::companion;
        const uint64_t r = reloads();
        if (r == companion_reloads_seen) return false;
        companion_reloads_seen = r;
        const Game g = current();
        // The players' board (All 14's frozen play, the ball's path) is from the play the load undid. In the middle of a play,
        // its down is the snap's: the game's offense may be the returners' already.
        {
            std::lock_guard lock{loaded_mutex};
            loaded_snap = LoadedSnap{};
            loaded_snap.fresh = true;
            loaded_snap.held = g.have_snap && g.snap_kind == PtNormal;
            loaded_snap.side = g.snap_side;
            loaded_snap.spot = g.snap_spot;
            loaded_snap.marker = g.snap_marker;
            Play top;
            top.kind = g.snap_kind;
            top.down = g.snap_down;
            top.spot = g.snap_spot;
            top.togo = g.snap_marker >= 100 ? 100 - g.snap_spot : g.snap_marker - g.snap_spot;
            loaded_snap.situation = companion_situation(top);
        }
        last_play_ms = 0;  // no result card for a play the load undid
        log_taken = g.plays.size();
        if (g.id.empty()) return false;  // nothing logged (yet): the board's own rewind stands
        game_plays.clear();
        board_steps.clear();
        rows.clear();
        drive = Drive{};
        last_drive = Drive{};
        drive_side = -1;
        game_teams = g.teams[0] + "|" + g.teams[1];
        const int me = p1_side();
        for (const Play& p : g.plays) {
            if (p.marker()) continue;
            game_plays.push_back(game_play_of(p, me));
        }
        // The drive under way: the plays from scrimmage since the ball last changed sides (or a kick or a try).
        const size_t first = blitz::drive_rules::drive_first(g.plays);
        const Play* last = nullptr;
        for (size_t i = first; i < g.plays.size(); i++) {
            const Play& p = g.plays[i];
            if (p.marker()) continue;
            if (drive_side < 0) {
                drive_side = p.side;
                drive_start = p.spot;
                drive_clock_start = game_seconds(p.quarter, p.clock_before >= 0 ? p.clock_before : p.clock_after);
                drive.team = p.team;
            }
            rows.push_back(make_row(companion_situation(p), companion_result(p), p.has_gain, p.gain, p.kind));
            drive.plays++;
            last = &p;
        }
        if (last != nullptr) {
            drive.yards = last->next_spot - drive_start;
            drive.seconds = std::max(0, game_seconds(last->quarter, last->clock_after) - drive_clock_start);
        }
        // Where Game Flow's line starts: the log's own beginning, the kickoff unless its history starts at a loaded point.
        if (!g.since_pickup) {
            track_at = 0;
            track_quarter = 0;
            track_clock = 120;
            track_chance = 0.5f;
        } else {
            const Play* opening = nullptr;
            for (const Play& p : g.plays) {
                if (!p.marker()) { opening = &p; break; }
            }
            track_at = game_seconds(g.seed_quarter, g.seed_clock);
            track_quarter = g.seed_quarter;
            track_clock = g.seed_clock;
            track_chance = win_chance(g.seed_score[me] - g.seed_score[1 - me], seconds_left(g.seed_quarter, g.seed_clock), opening ? opening->side == me : (snap_side == me),
                                      opening ? opening->spot : snap_spot, opening ? opening->kind : snap_kind);
        }
        if (!g.plays.empty()) {
            const Play& p = g.plays.back();
            last_quarter = p.quarter;
            last_clock = p.clock_after;
            // The next snap, as the last play left it (a load mid-play never showed its play select).
            Play next;
            next.kind = p.next_kind;
            next.down = p.next_down;
            next.togo = p.next_togo;
            next.spot = p.next_spot;
            snap_situation = companion_situation(next);
            snap_side = p.ball_after;
            snap_spot = p.next_spot;
            snap_kind = p.next_kind;
            if (drive_side < 0 && p.next_kind == PtNormal) {  // a drive's first snap is next: its first play goes on the board
                drive_side = p.ball_after & 1;
                drive_start = p.next_spot;
                drive_clock_start = game_seconds(p.quarter, p.clock_after);
                drive.team = g.teams[drive_side];
            }
        }
        blitz_ds_clip_restart = 1;
        clip_stale = true;
        blitz_ds_second_dirty = 1;
        fprintf(stderr, "[drive] from the companion log %s: %d plays in the game, %d in this drive%s\n", g.id.c_str(), (int)game_plays.size(),
                (int)rows.size(), g.since_pickup ? " (history since a pick-up)" : "");
        return true;
    }
}

namespace {
    // The companion log's record of the play that just ended (it's written first): false if it hasn't one that matches.
    bool companion_play(blitz::companion::Play& out, int quarter, int clock_seconds, int next_side, int next_spot, int next_kind) {
        const blitz::companion::Game g = blitz::companion::current();
        if (g.plays.empty() || log_taken >= g.plays.size() || g.plays.back().marker()) return false;
        const blitz::companion::Play& p = g.plays.back();
        if (p.quarter != quarter || p.clock_after != clock_seconds || p.ball_after != next_side || p.next_spot != next_spot || p.next_kind != next_kind) return false;
        out = p;
        return true;
    }
}

// play_log.cpp, once per play: the state describes the next snap. result: what just happened.
extern "C" void blitz_ds_play(const char* result, const char* situation, int offense_side, const char* team, int spot, int kind, int quarter, int clock_seconds, int turnover, int has_gain, int gain, int played) {
    std::lock_guard lock{drive_mutex};
    plays_ended++;
    if (getenv("BLITZ_DS_MAP_LOG") != nullptr) fprintf(stderr, "[companion] result in at %lld ms\n", (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    if (time_went_back(quarter, clock_seconds)) rewind_drives(quarter, clock_seconds);
    last_quarter = quarter;
    last_clock = clock_seconds;

    if (team != nullptr && (offense_side == 0 || offense_side == 1)) side_team[offense_side] = team;
    // A load the panel hasn't caught up with: the log's history has this play in it already.
    if (companion_reload() && !game_plays.empty()) {
        play_just_ended();
        return;
    }
    blitz::companion::Play logged;
    const bool from_log = companion_play(logged, quarter, clock_seconds, offense_side, spot, kind);
    std::string log_result;
    if (from_log) {
        // play_log.cpp works out a change of hands and the drive's end from the play before, which a load doesn't bring back.
        turnover = logged.kind == blitz::companion::PtNormal && kind == 0 && logged.ball_after != logged.side ? 1 : 0;
        const std::string ending = companion_ending(logged);
        if (!ending.empty() || pending_end != "END HALF") pending_end = ending;
        has_gain = logged.has_gain ? 1 : 0;
        gain = logged.gain;
        log_result = turnover ? "change of possession" : logged.has_gain ? companion_result(logged) : result;
        result = log_result.c_str();
        if (logged.kind == blitz::companion::PtNormal) {
            snap_situation = companion_situation(logged);
            if (drive_side < 0) {  // the first play after a load with no history
                drive_side = logged.side;
                drive_start = logged.spot;
                drive_clock_start = game_seconds(quarter, logged.clock_before >= 0 ? logged.clock_before : clock_seconds);
                drive.team = logged.team;
            }
        }
    }
    if (snap_kind != played) {  // the snap the last play left never came (a half's end): this is a kickoff
        snap_kind = played;
        snap_situation = played == 1 ? "kickoff" : played == 4 ? "extra point" : snap_situation;
        if (played == 1) snap_side = offense_side ^ 1;  // the kick's hook has the last word (record_game_play)
    }
    record_game_play(result, situation, offense_side, spot, kind, quarter, clock_seconds, turnover, has_gain, gain, from_log);
    const bool same_drive = blitz::drive_rules::goes_on(played, drive_side, offense_side, kind, turnover != 0);
    if (blitz::drive_rules::counts(played, drive_side)) {
        rows.push_back(make_row(snap_situation, result, has_gain != 0 && !turnover, gain, kind));
        if (rows.size() > 40) rows.erase(rows.begin());
        drive.plays++;
        drive.seconds = std::max(0, game_seconds(quarter, clock_seconds) - drive_clock_start);
        if (same_drive) drive.yards = spot - drive_start;
        else if (kind == 4) drive.yards = 100 - drive_start;  // the rest of the way
        fprintf(stderr, "[drive] play %d: %s -> %s\n", drive.plays, snap_situation.c_str(), result);
    }
    if (!same_drive) {
        end_drive(how_it_ended(result, kind, turnover));
        drive = Drive{};
        drive.team = team;
        drive_side = kind == 0 ? offense_side : -1;  // a kickoff or extra point isn't a drive's first snap
        drive_start = spot;
        drive_clock_start = game_seconds(quarter, clock_seconds);
        rows.clear();
    }
    snap_situation = situation;
    snap_side = offense_side;
    snap_spot = spot;
    snap_kind = kind;
    drive_scroll = 0;
    board_steps.push_back({game_seconds(quarter, clock_seconds), rows, drive, last_drive, drive_side, drive_start, drive_clock_start, snap_situation,
                           game_plays.size(), snap_side, snap_spot, snap_kind});
    if (board_steps.size() > 64) board_steps.erase(board_steps.begin());
}

// ---- Companion Style (2026-12-23, a test build for the team's Duo; docs/BLITZ_DS.md "Companion styles") ---------------------

namespace {
    // The three finalists (2026-12-24, build/mockups/finalists) come after the first five, in the toggle's order.
    enum Style { StyleClassic = 0, StyleScoreboard = 1, StyleMap = 2, StyleBroadcast = 3, StyleFlow = 4, StyleChains = 5, StyleAll14 = 6, StyleBooth = 7, StyleCount = 8 };
    const char* const style_names[StyleCount] = {"Classic", "Scoreboard", "Coach's Map", "Broadcast", "Game Flow", "Chains", "All 14", "The Booth"};
    bool is_finalist(int s) { return s == StyleChains || s == StyleAll14 || s == StyleBooth; }
    int fin_footer_hit(float ux, float uy, int full);  // below: every style's footer buttons
    bool a14_switch_hit(float ux, float uy, int full);  // below: All 14's CLIP switch
    std::atomic<bool> board_drawn{false};            // a style's board is up (a game's on), not the title
    std::atomic<bool> all14_clip{false};             // All 14: the last play's clip beside the map between plays (Settings)
    // The five the owner kept (2026-12-24), in the order STYLE, R2 at play select and Settings go through them. The other three are
    // still here but not offered; a saved one becomes the nearest of the five (style_kept).
    constexpr int style_order[] = {StyleScoreboard, StyleBroadcast, StyleChains, StyleAll14, StyleFlow};
    // Classic's drive list is the only one that scrolls back through a whole drive: a low-profile handheld (an RG DS) can still have it.
    bool classic_offered() {
        static const bool lean = getenv("BLITZ_LEAN") != nullptr;
        return lean;
    }
    int style_kept(int s) {
        switch (s) {
            case StyleClassic: return classic_offered() ? StyleClassic : StyleScoreboard;
            case StyleMap: return StyleAll14;
            case StyleBooth: return StyleBroadcast;
            default: return s >= 0 && s < StyleCount ? s : (int)StyleScoreboard;
        }
    }
    std::atomic<int> companion_style{StyleScoreboard};  // as saved (Settings → DS → Companion Style)
    std::atomic<int> style_drawn{StyleScoreboard};        // what the board drew last: Coach's Map falls back to Scoreboard at times
    std::atomic<bool> low_profile{false};            // ds_set_quality's low profile: no map
    // The clip's place on the board, in the board's units (1080 high), when a style places it; w 0: Classic's own places.
    std::atomic<int> clip_x{0}, clip_y{0}, clip_w{0}, clip_h{0};
    // Coach's Map: where player 1's three receivers' dots are on the board (0-1 of it), for a tap to throw to one.
    std::mutex map_mutex;
    struct MapDot { bool on = false; float x = 0, y = 0; };
    std::array<MapDot, 3> map_targets{};
    bool map_p1_throws = false;  // map_mutex
}

namespace blitz {
    void ds_companion_style_set(int style) {
        const int s = style_kept(style);
        companion_style = s;
        blitz_ds_second_dirty = 1;
        fprintf(stderr, "[ds] companion style=%s\n", style_names[s]);
    }
    const char* ds_companion_style_name(int style) { return style_names[std::clamp(style, 0, (int)StyleCount - 1)]; }
    // receiver_targets.cpp: Coach's Map is on the board, so player 1's receiver buttons throw (its dots press them).
    // All 14 too: its receivers wear the same buttons and taps throw the same way.
    bool ds_map_showing() { return (style_drawn.load() == StyleMap || style_drawn.load() == StyleAll14) && blitz_ds_active() != 0; }
    // config.cpp: the toggle's cycle, and what a saved style is now.
    int ds_companion_style_kept(int style) { return style_kept(style); }
    bool ds_companion_classic_offered() { return classic_offered(); }
    int ds_companion_style_after(int style) {
        const int n = (int)std::size(style_order), at = (int)(std::find(style_order, style_order + n, style_kept(style)) - style_order);
        if (at == n) return style_order[0];                     // Classic (a low-profile handheld): back to the first
        if (at + 1 < n) return style_order[at + 1];
        return classic_offered() ? (int)StyleClassic : style_order[0];
    }
    void ds_style_next();  // config.cpp
    void ds_all14_clip_next();  // config.cpp
    void ds_all14_clip_set(bool on) {
        all14_clip = on;
        blitz_ds_second_dirty = 1;
    }
}

// ---- Taps ------------------------------------------------------------------------------------------------------------

namespace blitz {
    bool hints_for_upper_screen(std::string& title, std::string& body_rml);  // hints.cpp
    void hints_touched();                                                      // hints.cpp
    uint8_t* monitor_rdram();    // dev_monitor.cpp
    float late_frames();         // fps_counter.cpp: the share of those frames that came late
    float fps_last_second();     // fps_counter.cpp: the game's latest frame rate, 0 if not known
}
extern "C" int blitz_play_mode(void);     // savestate.cpp: 1 play select, 2 a play
extern "C" int blitz_savestate_settling(void);  // savestate.cpp: a state loaded in the last seconds
extern "C" int blitz_replay_count(void);  // rt64_blitz_replay.cpp

namespace {
    constexpr uint16_t btn_a = 0x8000, btn_b = 0x4000, btn_z = 0x2000, btn_up = 0x0800, btn_down = 0x0400, btn_left = 0x0200, btn_right = 0x0100;
    constexpr uint16_t receiver_buttons[3] = {0x0002, 0x0004, 0x0001};  // C-left, C-down, C-right
    constexpr int tile_most_steps = 8;  // the farthest tile is 4 moves away: past this the game isn't moving (a wrong address)

    std::atomic<int> tile_goal{-1};           // walking the cursor there, then pressing A
    std::atomic<int> tile_wait{0};            // reads to hold off between presses
    std::atomic<int> tile_steps{0};
    std::atomic<int> tile_last_at{-1};
    std::atomic<int> tile_stuck{0};
    std::atomic<uint32_t> injected{0};        // buttons to press for the next few reads
    std::atomic<int> injected_reads{0};

    void press(uint16_t buttons, int reads = 4) {
        injected = buttons;
        injected_reads = reads;
    }
}
namespace blitz {
    void ds_press(uint16_t buttons, int reads) { press(buttons, reads); }  // savestate.cpp: Start as the app goes away
}
namespace {

    // Play select's cursor, from its brackets as they're drawn (tall_view.cpp). In the game's 2D space: tiles at x 6, 89,
    // 172 and 263, 346, 429, 83 wide; y 294, 198, 102 at their tops, 96 tall; a bracket sits 3 left of its tile.
    using Stamp = std::chrono::steady_clock;
    struct Bracket {
        std::atomic<float> x{0}, y{0};
        std::atomic<int64_t> when{0};
    };
    Bracket brackets[2];  // the grid's left and right halves
    std::atomic<int64_t> picking_since{0};  // when this play select came up

    int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(Stamp::now().time_since_epoch()).count(); }

    // The tile a side's cursor is on, 0-8 across then down, or -1 with no bracket up: the help page, or already picked.
    int read_cursor(int side) {
        const Bracket& b = brackets[side];
        if (now_ms() - b.when.load() > 250) return -1;
        int col = (int)((b.x.load() + 3.0f - (side == 0 ? 6.0f : 263.0f) + 41.5f) / 83.0f);
        int row = (int)((294.0f - b.y.load() + 48.0f) / 96.0f);
        return col >= 0 && col <= 2 && row >= 0 && row <= 2 ? row * 3 + col : -1;
    }
}

extern "C" void blitz_ds_bracket(float x, float y) {
    Bracket& b = brackets[x >= 250.0f ? 1 : 0];
    b.x = x;
    b.y = y;
    b.when = now_ms();
}

// Which tile, on the game's 4:3 picture (x, y 0-1, from the top): that half's 0-8, or -1. side: which half it's in.
static int tile_at(float x, float y, int* side) {
    float gx = x * 512.0f, gy = 384.0f - y * 384.0f;
    *side = gx >= 256.0f ? 1 : 0;
    int col = (int)((gx - (*side ? 263.0f : 6.0f)) / 83.0f);
    int row = (int)((294.0f - gy) / 96.0f);
    if (gx < (*side ? 263.0f : 6.0f) || gy > 294.0f || col > 2 || row > 2) return -1;
    return row * 3 + col;
}

namespace blitz {
    void dev_open_menu(const std::string& tab);  // controllers.cpp: opens Settings, from any thread
    void replay_open();                          // replay_screen.cpp
    bool replay_is_open();
    bool touch_controls_showing();               // touch_controls.cpp
    bool stylus_showing();                       // ds_stylus.cpp
    bool stylus_on_second();                     // ds_stylus.cpp: the wheel's on the second window
    void stylus_second_touch(int action, int64_t id, float x, float y);
    void post_status(const std::string& msg);    // notices.cpp: a toast
    void ds_touch_mark(float x, float y);        // ds_touch.cpp
    void ds_touch_result(int kind);
    int ds_touch_route_at(float x, float y, bool replay, int my_side);
    void ds_touch_update(SDL_Window* window, bool routes, bool replay, int my_side);
    void ds_backdrop_update(SDL_Window* window, bool want, const char* line);  // ds_touch.cpp: line under the title, "" none

    constexpr int tap_did_something = 1, tap_refused = 2;  // ds_touch_result: yellow, orange
    static std::atomic<bool> upper_touched{false};  // a tap from up there: BLITZ_ONE_TOUCH was wrong about this device
    static std::atomic<float> second_mark_x{0}, second_mark_y{0};
    static std::atomic<int64_t> second_mark_until{0};

    // The ring where a finger came down, before anything can refuse it (ds_touch.cpp; the second window's is in its panel).
    // Not over the stylus tiles or the on-screen controls, which light up for themselves. Potato Mode's one screen has it
    // too: that's where a touch that seems to do nothing needs to show it arrived (DualStack's one surface, GammaOS's menus).
    static void tap_mark(int screen, float x, float y) {
        static const bool lean = getenv("BLITZ_LEAN") != nullptr;
        if ((!have_second.load() && !lean) || stylus_showing() || touch_controls_showing()) return;
        if (screen == 0) {
            ds_touch_mark(x, y);
            return;
        }
        second_mark_x = x;
        second_mark_y = y;
        second_mark_until = now_ms() + 350;
    }

    // Nobody's playing the other half of the game: player 1 can be told where his plays are, and its header is free.
    static bool alone_in_game() {
        const int my_side = blitz_port_side(blitz_touch_port());
        if (my_side != 0 && my_side != 1) return false;
        for (int port = 1; port < 4; port++) {
            if (blitz_port_side(port) == 1 - my_side) return false;
        }
        return true;
    }

    // Settings and Replay, on the screen with touch, at play select: an upper screen with no touch of its own (an RG DS's:
    // BLITZ_ONE_TOUCH, BlitzActivity.java) can't reach the board's. Drawn on the first window, so only when that's the lower,
    // and in the other half's header (ds_touch.cpp), so only when nobody's using that.
    static bool lower_routes() {
        static const bool no_upper_touch = getenv("BLITZ_ONE_TOUCH") != nullptr;
        return no_upper_touch && !upper_touched.load() && have_second.load() && !swapped.load() && blitz_play_mode() == 1 && !replay_is_open() &&
               !recompui::is_context_capturing_input() && !touch_controls_showing() && alone_in_game();
    }

    // Replay's button only when it has something to open (replay_screen.cpp's own test): under 800 MB of RAM never.
    static bool replay_route() { return blitz_replay_count() >= 8; }

    // A tap, from a finger or a mouse. screen 0: the first window; 1: the second. x, y 0-1 on that screen. Any thread.
    void ds_tap(int screen, float x, float y) {
        hints_touched();  // a tip on the upper screen goes at any touch on either (hints.cpp)
        if ((screen == 0) == swapped.load()) upper_touched = true;
        tap_mark(screen, x, y);
        if (!have_second.load() || recompui::is_context_capturing_input()) return;
        int mode = blitz_play_mode();
        // The tiles have the first window. In a live play a touch on the other is for the icons over the picture there.
        // Since 1.0.9 the wheel can be on the second window (the bottom screen where the first is the top one, ds_layout.h).
        if (stylus_showing() && (screen == (stylus_on_second() ? 1 : 0) || mode != 2)) return;
        bool lower = (screen == 0) != swapped.load();
        fprintf(stderr, "[ds] tap screen %d (%s) at %.3f,%.3f, moment %d\n", screen, lower ? "lower" : "upper", x, y, mode);
        // REPLAY, beside SETTINGS (panel_drive), or a tap on the last play itself: Instant Replay.
        const int board = blitz_ds_panel_first ? 0 : 1;  // the screen the drive board's on (tall_view.cpp)
        const float full_units = 1080.0f * (float)(board == 0 ? first_w.load() : second_w.load()) / (float)std::max(board == 0 ? first_h.load() : second_h.load(), 1);
        // The clip (panel_drive): the top right corner, or the left third.
        const bool clip_on = blitz_ds_clip_show != 0, corner = clip_on && blitz_ds_clip_right != 0;
        const float edge = full_units, ux = x * full_units, uy = y * 1080.0f;
        // A companion style places the clip itself (clip_w), and its last play's box is there to tap whether or not it's playing.
        const int cw = clip_w.load();
        const bool on_clip = cw > 0 ? ux >= (float)clip_x.load() && ux < (float)(clip_x.load() + cw) && uy >= (float)clip_y.load() && uy < (float)(clip_y.load() + clip_h.load())
                                    : clip_on && (corner ? ux >= full_units - 436.0f * 4.0f / 3.0f && y < 436.0f / 1080.0f : ux < full_units / 3.0f);
        // The board is up on its screen: not only at play select, and in Companion during a play too (the bottom screen's board on
        // a Duo, the second window). Both Screens and Stylus have the picture there in a play.
        const bool board_up = mode != 2 || blitz_ds_panel_first || (blitz_ds_screen_mode == ds_layout::Companion && blitz_ds_mode == 2);
        // Coach's Map in a live play: a tap on one of player 1's receivers throws to him, through his button (as an icon's tap).
        if (screen == board && board_up && mode == 2 && (style_drawn.load() == StyleMap || style_drawn.load() == StyleAll14)) {
            std::lock_guard lock{map_mutex};
            int best = -1;
            float best_d = 0.0f;
            for (int k = 0; k < 3; k++) {
                const MapDot& d = map_targets[(size_t)k];
                if (!d.on) continue;
                const float dx = (d.x - x) * full_units / 1080.0f, dy = d.y - y;  // in screen heights
                const float dd = dx * dx + dy * dy;
                if (dd < 0.09f * 0.09f && (best < 0 || dd < best_d)) {
                    best = k;
                    best_d = dd;
                }
            }
            if (best >= 0 && map_p1_throws) {
                press(receiver_buttons[best]);
                fprintf(stderr, "[ds] tap: map receiver %d\n", best);
                ds_touch_result(tap_did_something);
                return;
            }
            if (best >= 0) {
                fprintf(stderr, "[ds] tap: map receiver %d, but player 1's quarterback hasn't the ball\n", best);
                ds_touch_result(tap_refused);
                return;
            }
        }
        // The title's one button (panel_settings): a device may have no key that opens Settings.
        if (screen == board && board_up && !board_drawn.load()) {
            if (ux >= edge - 236.0f && ux <= edge && y > 0.91f) {
                fprintf(stderr, "[ds] tap: settings\n");
                ds_touch_result(tap_did_something);
                dev_open_menu("general");
                return;
            }
        }
        else if (screen == board && board_up) {
            // Every style's footer: four big buttons across the bottom (fin_footer).
            const int hit = fin_footer_hit(ux, uy, (int)std::lround(full_units));
            if (hit != 0) {
                static const char* names[5] = {"", "replay", "settings", "screens", "style"};
                if (hit < 0) return;  // between them
                fprintf(stderr, "[ds] tap: %s\n", names[hit]);
                ds_touch_result(tap_did_something);
                if (hit == 1) replay_open();
                else if (hit == 2) dev_open_menu("general");
                else if (hit == 3) blitz::ds_screens_next();
                else blitz::ds_style_next();
                return;
            }
            // All 14's CLIP switch, at the right of the field's title row.
            if (style_drawn.load() == StyleAll14 && a14_switch_hit(ux, uy, (int)std::lround(full_units))) {
                fprintf(stderr, "[ds] tap: All 14 clip\n");
                ds_touch_result(tap_did_something);
                blitz::ds_all14_clip_next();
                return;
            }
            if (on_clip) {
                fprintf(stderr, "[ds] tap: replay\n");
                ds_touch_result(tap_did_something);
                replay_open();
                return;
            }
        }
        // The drive's list, on the board: its top half goes back, its bottom half forward.
        if (screen == board && blitz_play_select_on_screen() && style_drawn.load() == StyleClassic && y > 0.42f && y < 0.92f) {
            bool up = y < 0.67f;
            drive_scroll = up ? drive_scroll.load() + 1 : std::max(0, drive_scroll.load() - 1);
            fprintf(stderr, "[ds] tap: drive list %s\n", up ? "back" : "forward");
            ds_touch_result(tap_did_something);
            return;
        }
        // The board's own screen takes no tile taps: with Companion Screen Always Bottom play select is on the other one.
        if (screen == board && board_up && blitz_ds_screen_mode == ds_layout::Companion) return;
        const bool picture_here = (screen == 0) == (blitz_ds_mode == 2);  // rt64 2: the picture's on the first window
        if (mode == 1 && lower && picture_here) {  // play select's on the lower screen, whichever window that is (tall_view.cpp)
            if (touch_controls_showing()) return;  // no controller: the on-screen ones are playing
            // The upper screen's buttons, down here where they can be reached.
            if (lower_routes()) {
                const int route = ds_touch_route_at(x, y, replay_route(), blitz_port_side(blitz_touch_port()));
                if (route != 0) {
                    fprintf(stderr, "[ds] tap: %s, from the lower screen\n", route == 1 ? "replay" : route == 3 ? "flip" : route == 4 ? "page" : "settings");
                    ds_touch_result(tap_did_something);
                    if (route == 1) replay_open();
                    else if (route == 3) press(btn_b, 6);  // Jump flips the plays here (game_moment.cpp)
                    else if (route == 4) press(btn_z, 6);  // the next page, as Turbo
                    else dev_open_menu("general");
                    return;
                }
            }
            // The game's 4:3 picture, centred on this screen whatever its shape.
            float w = (float)(screen == 0 ? first_w.load() : second_w.load()), h = (float)(screen == 0 ? first_h.load() : second_h.load());
            float picture_w = std::min(w, h * 4.0f / 3.0f), picture_h = std::min(h, w * 3.0f / 4.0f);
            float gx = picture_w > 0.0f ? (x * w - (w - picture_w) * 0.5f) / picture_w : x;
            float gy = picture_h > 0.0f ? (y * h - (h - picture_h) * 0.5f) / picture_h : y;
            if (gx < 0.0f || gx > 1.0f || gy < 0.0f || gy > 1.0f) return;
            int side = 0, my_side = blitz_port_side(blitz_touch_port());
            int tile = tile_at(gx, gy, &side);
            // Player 1's half only: only his buttons are pressed here, and the other half's plays are named differently, so
            // a pick from there would lock in one he never saw. Alone in the game he's told where his are. Not for a finger
            // resting on the right edge (team): that's only when the right half is the opponent's, so a player on that side
            // has its whole third column, which gets here as his own half.
            if (side != my_side) {
                fprintf(stderr, "[ds] tap: the other side's half (player 1 is on side %d)\n", my_side);
                if (alone_in_game() && !(side == 1 && x >= 0.86f)) {
                    ds_touch_result(tap_refused);
                    post_status(my_side == 0 ? "Your plays are on the left" : "Your plays are on the right");
                }
                return;
            }
            if (tile < 0) {
                if (gy < 0.225f) {  // the header: next page, as Turbo
                    press(btn_z, 6);
                    fprintf(stderr, "[ds] tap: next page\n");
                    ds_touch_result(tap_did_something);
                }
                return;
            }
            tile_steps = 0;
            tile_stuck = 0;
            tile_last_at = -1;
            tile_goal = tile;
            ds_touch_result(tap_did_something);
            fprintf(stderr, "[ds] tap: tile %d, cursor at %d (bracket %.0f,%.0f, %lld ms ago)\n", tile, read_cursor(side), brackets[side].x.load(), brackets[side].y.load(), (long long)(now_ms() - brackets[side].when.load()));
            return;
        }
        if (mode == 2) {
            if (screen == 0 && touch_controls_showing()) return;  // the on-screen stick and buttons have this screen
            if (lower && x >= 0.86f) return;  // the right edge is for resting a finger on (team)
            // Whoever's icon is nearest, on the screen tapped, within about its own size.
            std::lock_guard lock{badges_mutex};
            int best = -1;
            float best_d = 0.012f;
            float aspect = 0.75f;
            for (int k = 0; k < 3; k++) {
                const Badge& b = badges[(size_t)k];
                if (!b.on || b.screen != screen) continue;
                float dx = b.x - x, dy = (b.y - y) * aspect;
                float d = dx * dx + dy * dy;
                if (d < best_d) {
                    best_d = d;
                    best = k;
                }
            }
            if (best >= 0) {
                press(receiver_buttons[best]);
                fprintf(stderr, "[ds] tap: receiver %d\n", best);
                ds_touch_result(tap_did_something);
            }
            else {
                for (const Badge& b : badges) fprintf(stderr, "[ds] tap missed: icon %s screen %d at %.3f,%.3f\n", b.on ? "on" : "off", b.screen, b.x, b.y);
            }
        }
    }

    // Game thread, player 1's read (controllers.cpp): what taps are pressing.
    void ds_input_read(uint16_t* buttons) {
        // Play select: L has no job in this game, nor C-Up and C-Down there, so they go through the drive on the second
        // screen. On a PlayStation-style pad, L1 back and R1 (C-Down) forward.
        constexpr uint16_t back_buttons = 0x0020 | 0x0008, forward_buttons = 0x0004;  // L, C-Up; C-Down
        static uint16_t scroll_held = 0;
        if (have_second.load() && blitz_play_mode() == 1) {
            uint16_t now = *buttons & (back_buttons | forward_buttons);
            if ((now & back_buttons) && !(scroll_held & back_buttons)) drive_scroll = drive_scroll.load() + 1;
            if ((now & forward_buttons) && !(scroll_held & forward_buttons) && drive_scroll.load() > 0) drive_scroll = drive_scroll.load() - 1;
            scroll_held = now;
            *buttons &= (uint16_t)~(back_buttons | forward_buttons);
        }
        else {
            scroll_held = 0;
        }
        int reads = injected_reads.load();
        if (reads > 0) {
            *buttons |= (uint16_t)injected.load();
            injected_reads = reads - 1;
            return;
        }
        int goal = tile_goal.load();
        if (goal < 0) return;
        if (blitz_play_mode() != 1) {
            fprintf(stderr, "[ds] tile tap dropped: play select has gone\n");
            tile_goal = -1;
            return;
        }
        // A press, then a release, a step at a time.
        int wait = tile_wait.load();
        if (wait > 0) {
            tile_wait = wait - 1;
            return;
        }
        int side = blitz_port_side(blitz_touch_port());
        int at = side == 0 || side == 1 ? read_cursor(side) : -1;
        tile_wait = 8;
        if (at < 0) {
            // No bracket: the help page, which A closes, once: the grid takes a moment to come up, and a second A then
            // would pick whatever tile the cursor starts on. If it never comes, the tap's dropped.
            int stuck = tile_stuck.load();
            if (stuck >= 20) {
                fprintf(stderr, "[ds] tile tap dropped: no cursor on screen\n");
                tile_goal = -1;
                return;
            }
            // Only if this play select's grid hasn't been up: once it has, no brackets means the player hid his cursor (Up
            // from the top row), and A would lock in a play he can't see. Down brings it back, then it walks as ever.
            bool grid_seen = side >= 0 && side <= 1 && brackets[side].when.load() >= picking_since.load();
            if (grid_seen) {
                if (stuck % 4 == 0) {
                    fprintf(stderr, "[ds] cursor hidden: Down, to bring it back\n");
                    press(btn_down);
                }
            }
            else if (stuck == 0) {
                fprintf(stderr, "[ds] no cursor yet: A, for the help page\n");
                press(btn_a);
            }
            tile_stuck = stuck + 1;
            return;
        }
        // A step that didn't move it: the game wasn't listening (a slow device). Longer presses, then give up, and never A:
        // that would lock in whichever tile it's on.
        int steps = tile_steps.load();
        if (at != goal && at == tile_last_at.load() && steps >= tile_most_steps) {
            fprintf(stderr, "[ds] tile tap dropped: the cursor won't reach tile %d\n", goal);
            tile_goal = -1;
            return;
        }
        bool repeat = at == tile_last_at.load();
        tile_steps = steps + 1;
        tile_last_at = at;
        if (at == goal) {
            fprintf(stderr, "[ds] tile %d picked\n", goal);
            tile_goal = -1;
            press(btn_a);
            return;
        }
        int ar = at / 3, ac = at % 3, gr = goal / 3, gc = goal % 3;
        press(ar < gr ? btn_down : ar > gr ? btn_up : ac < gc ? btn_right : btn_left, repeat ? 8 : 4);
    }
}

// The second screen's look: the Blitz '27 house style (ui_theme.cpp, docs/design/redesign): midnight ground with the teal
// grid, dark glass panels with a cyan rim, Barlow Condensed italic in Blitz yellow, the red focus bar for what's now.
// Sizes in dp, 1080 to the screen's height, 1440 across on a 4:3 screen.
namespace {
    constexpr const char* ground = "position:absolute;left:0;right:0;top:0;bottom:0;background-color:#020712;";
    constexpr const char* display = "font-family:Barlow Condensed;font-style:italic;font-weight:800;";

    std::string ui_art(const char* name) { return std::string("?/blitz/ui/") + name; }  // ui_kit.cpp loads them

    std::string grid() {
        return "<div style=\"position:absolute;left:0;right:0;top:0;bottom:0;opacity:0.22;decorator:image(" + ui_art("grid_tile") + " repeat);\"></div>";
    }

    std::string text_at(int left, int top, int width, const char* align, int size, const char* color, const char* extra, const std::string& text) {
        char style[260];
        snprintf(style, sizeof(style), "position:absolute;left:%ddp;top:%ddp;width:%ddp;text-align:%s;font-size:%ddp;line-height:%ddp;color:%s;%s", left, top, width, align, size, size, color, extra);
        return std::string("<div style=\"") + style + "\">" + escape_rml(text) + "</div>";
    }

    // One line, whatever the screen: the size at which this text fits, by the font's average letter width (in font sizes).
    int fit_size(const std::string& text, int width, int most, float letter) {
        const int fits = text.empty() ? most : (int)((float)width / ((float)text.size() * letter));
        return std::clamp(fits, 20, most);
    }

#if BLITZ_MODERN
    // A .wms as RGBA, the right way up: types 8 and 19 (RGBA5551, 19 with a 4-bit alpha after), 16 (4-bit index), 0 (8-bit).
    bool wms_rgba(const std::vector<uint8_t>& d, std::vector<char>& out, uint32_t& w, uint32_t& h) {
        if (d.size() < 32) return false;
        auto be32 = [&](size_t o) { return (uint32_t)d[o] << 24 | (uint32_t)d[o + 1] << 16 | (uint32_t)d[o + 2] << 8 | d[o + 3]; };
        const uint32_t type = be32(4);
        w = be32(8);
        h = be32(12);
        if (w == 0 || h == 0 || w > 1024 || h > 1024) return false;
        const size_t n = (size_t)w * h;
        const uint8_t* p = d.data() + 32;
        const size_t room = d.size() - 32;
        auto c5551 = [&](size_t o) { return (uint16_t)(p[o] << 8 | p[o + 1]); };
        const size_t pad = (n + 7) & ~(size_t)7;
        if ((type == 8 && room < 2 * n) || (type == 19 && room < 2 * n) || (type == 16 && room < n / 2 + 32) || (type == 0 && room < pad + 512)) return false;
        if (type != 8 && type != 19 && type != 16 && type != 0) return false;
        out.resize(n * 4);
        for (size_t i = 0; i < n; i++) {
            uint16_t v = type == 16 ? c5551(n / 2 + 2 * ((p[i / 2] >> (i % 2 ? 0 : 4)) & 15)) : type == 0 ? c5551(pad + 2 * (size_t)p[i]) : c5551(2 * i);
            size_t row = i / w, col = i % w, at = (d[3] & 2 ? (h - 1 - row) * w + col : i) * 4;  // flag 2: stored upside down
            out[at] = (char)(((v >> 11) & 31) * 255 / 31);
            out[at + 1] = (char)(((v >> 6) & 31) * 255 / 31);
            out[at + 2] = (char)(((v >> 1) & 31) * 255 / 31);
            out[at + 3] = (char)(v & 1 ? 255 : 0);
        }
        return true;
    }

    std::mutex primary_mutex;
    std::map<uint32_t, std::string> primaries;
    std::map<uint32_t, float> logo_aspects;  // width over height of each logo read (team_logo)
    float team_logo_aspect(int side) {
        uint8_t* rdram = blitz::monitor_rdram();
        if (rdram == nullptr) return 2.0f;
        uint32_t id = (uint32_t)MEM_W(0, (gpr)(int32_t)(0x802E9408u + (uint32_t)side * 0x64 + 0x5C));
        std::lock_guard lock{primary_mutex};
        auto it = logo_aspects.find(id);
        return it != logo_aspects.end() && it->second > 0.2f && it->second < 6.0f ? it->second : 2.0f;
    }
    void remember_primary(uint32_t id, const std::vector<char>& rgba) {
        std::map<uint32_t, std::array<uint64_t, 4>> buckets;  // 4 bits a channel: sum r, g, b, count
        for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
            const int r = (uint8_t)rgba[i], g = (uint8_t)rgba[i + 1], b = (uint8_t)rgba[i + 2], a = (uint8_t)rgba[i + 3];
            const int hi = std::max({r, g, b}), lo = std::min({r, g, b});
            if (a < 160 || hi - lo < 48 || hi < 48) continue;  // see-through, grey, white or near black
            auto& k = buckets[(uint32_t)((r >> 4) << 8 | (g >> 4) << 4 | (b >> 4))];
            k[0] += r; k[1] += g; k[2] += b; k[3]++;
        }
        const std::array<uint64_t, 4>* best = nullptr;
        for (const auto& [key, v] : buckets) if (best == nullptr || v[3] > (*best)[3]) best = &v;
        if (best == nullptr || (*best)[3] < 20) return;
        char hex[8];
        snprintf(hex, sizeof(hex), "#%02x%02x%02x", (int)((*best)[0] / (*best)[3]), (int)((*best)[1] / (*best)[3]), (int)((*best)[2] / (*best)[3]));
        std::lock_guard lock{primary_mutex};
        primaries[id] = hex;
    }

    // This game's logo for a side, as the play select's: the copy of the team's record (Pro Bowl art included). "" if none.
    std::string team_logo(int side) {
        static std::set<uint32_t> ready, failed;
        uint8_t* rdram = blitz::monitor_rdram();
        if (rdram == nullptr || blitz::original_game()) return "";
        uint32_t id = (uint32_t)MEM_W(0, (gpr)(int32_t)(0x802E9408u + (uint32_t)side * 0x64 + 0x5C));
        if ((id >> 24) != 0x0A || (id & 0xFFFFFF) == 0 || failed.count(id)) return "";
        char src[32];
        snprintf(src, sizeof(src), "?/dslogo%06X.png", id & 0xFFFFFF);
        if (!ready.count(id)) {
            std::vector<char> rgba;
            uint32_t w = 0, h = 0;
            auto file = blitz::rom_file_at((int32_t)(id & 0xFFFFFF) - 1);
            if (!file || !wms_rgba(*file, rgba, w, h)) {
                fprintf(stderr, "[ds] no logo for file %06X\n", id & 0xFFFFFF);
                failed.insert(id);
                return "";
            }
            recompui::queue_image_from_bytes_rgba32(src, rgba, w, h);
            ready.insert(id);
            remember_primary(id, rgba);
            // The shape the game draws it at: the header's size at +16 and +20 (64x64 for the 128x85 logos: square on the
            // play select, stretched half again on the drive board when the stored shape was used; the team, 2026-11-27).
            auto be = [&](size_t o) { return (uint32_t)(*file)[o] << 24 | (uint32_t)(*file)[o + 1] << 16 | (uint32_t)(*file)[o + 2] << 8 | (*file)[o + 3]; };
            const uint32_t draw_w = file->size() >= 24 ? be(16) : 0, draw_h = file->size() >= 24 ? be(20) : 0;
            const bool drawn = draw_w > 0 && draw_h > 0 && draw_w <= 1024 && draw_h <= 1024;
            if (w > 0 && h > 0) {
                std::lock_guard lock{primary_mutex};
                logo_aspects[id] = drawn ? (float)draw_w / (float)draw_h : (float)w / (float)h;
            }
            fprintf(stderr, "[ds] logo %06X: %ux%u stored, drawn %ux%u\n", id & 0xFFFFFF, w, h, draw_w, draw_h);
        }
        return src;
    }

    // A team's primary colour for the drive strip's end zones (team, 2026-11-26): the commonest strong colour in its logo, so
    // any pack's teams have one. "" until the logo's been read, or for a logo of only white, black and greys.
    std::string team_color(int side) {
        uint8_t* rdram = blitz::monitor_rdram();
        if (rdram == nullptr || blitz::original_game()) return "";
        team_logo(side);  // reads it, the first time: Scoreboard and Broadcast draw no logos, and had the stand-in colours
        uint32_t id = (uint32_t)MEM_W(0, (gpr)(int32_t)(0x802E9408u + (uint32_t)side * 0x64 + 0x5C));
        std::lock_guard lock{primary_mutex};
        auto it = primaries.find(id);
        return it != primaries.end() ? it->second : "";
    }

    // The logo's pixels, for On Air (below).
    bool logo_pixels(int side, std::vector<uint8_t>& rgba, int& w, int& h, float& aspect) {
        uint8_t* rdram = blitz::monitor_rdram();
        if (team_logo(side).empty()) return false;  // reads its colour and shape too
        const uint32_t id = (uint32_t)MEM_W(0, (gpr)(int32_t)(0x802E9408u + (uint32_t)side * 0x64 + 0x5C));
        auto file = blitz::rom_file_at((int32_t)(id & 0xFFFFFF) - 1);
        std::vector<char> px;
        uint32_t pw = 0, ph = 0;
        if (!file || !wms_rgba(*file, px, pw, ph)) return false;
        rgba.assign(px.begin(), px.end());
        w = (int)pw;
        h = (int)ph;
        aspect = team_logo_aspect(side);
        return true;
    }
#else
    bool logo_pixels(int, std::vector<uint8_t>&, int&, int&, float&) { return false; }
    std::string team_logo(int) { return ""; }
    std::string team_color(int) { return ""; }
    float team_logo_aspect(int) { return 2.0f; }
#endif

    std::string image_at(const std::string& name, int left, int top, int width, int height) {
        return "<img src=\"" + ui_art(name.c_str()) + "\" style=\"position:absolute;left:" + std::to_string(left) + "dp;top:" + std::to_string(top) + "dp;width:" + std::to_string(width) + "dp;height:" + std::to_string(height) + "dp;\"/>";
    }

    // The football by the team with the ball (assets/ui/football_*.png, 4:3), in place of the word BALL (2026-12-24). The size
    // whose pixels are nearest what this screen draws for `w` units (1080 to the panel's height).
    std::string football_src(int w) {
        const int high = blitz_ds_panel_first ? first_h.load() : second_h.load();
        const int px = high > 0 ? w * high / 1080 : w;
        int best = 24;
        for (int size : {32, 48, 96}) if (std::abs(size - px) < std::abs(best - px)) best = size;
        return ui_art(("football_" + std::to_string(best)).c_str());
    }
    std::string football_at(int cx, int cy, int w) {
        const int h = w * 3 / 4;
        return "<img src=\"" + football_src(w) + "\" style=\"position:absolute;left:" + std::to_string(cx - w / 2) + "dp;top:" + std::to_string(cy - h / 2) + "dp;width:" +
               std::to_string(w) + "dp;height:" + std::to_string(h) + "dp;\"/>";
    }
    // "LAR <football> own 23": a line of text with the football after the team that has it.
    std::string football_line(int left, int top, int width, const char* align, int size, const char* color, const char* extra, const std::string& team, const std::string& after = "") {
        const int w = size * 6 / 5, h = w * 3 / 4;
        std::string o = text_at(left, top, width, align, size, color, extra, team);
        const std::string icon = "<img src=\"" + football_src(w) + "\" style=\"width:" + std::to_string(w) + "dp;height:" + std::to_string(h) + "dp;margin-left:" + std::to_string(size / 3) +
                                 "dp;margin-right:" + std::to_string(size / 3) + "dp;vertical-align:-" + std::to_string(size / 12) + "dp;\"/>" + escape_rml(after);
        return o.insert(o.size() - 6, icon);  // before </div>
    }

    std::string box_at(int left, int top, int width, int height, const std::string& rest) {
        return "<div style=\"position:absolute;left:" + std::to_string(left) + "dp;top:" + std::to_string(top) + "dp;width:" + std::to_string(width) + "dp;height:" + std::to_string(height) + "dp;" + rest + "\"></div>";
    }

    // The house's nine-piece art (ui_kit.cpp's panels), corners cw by ch units.
    std::string frame_at(const std::string& art, int left, int top, int width, int height, int cw, int ch) {
        std::string o;
        const int mid_w = width - 2 * cw, mid_h = height - 2 * ch;
        o += image_at(art + ".tl", left, top, cw, ch) + image_at(art + ".t", left + cw, top, mid_w, ch) + image_at(art + ".tr", left + cw + mid_w, top, cw, ch);
        o += image_at(art + ".l", left, top + ch, cw, mid_h) + image_at(art + ".c", left + cw, top + ch, mid_w, mid_h) + image_at(art + ".r", left + cw + mid_w, top + ch, cw, mid_h);
        o += image_at(art + ".bl", left, top + ch + mid_h, cw, ch) + image_at(art + ".b", left + cw, top + ch + mid_h, mid_w, ch) + image_at(art + ".br", left + cw + mid_w, top + ch + mid_h, cw, ch);
        return o;
    }

    // Framed glass with the teal grid in it, as every panel in the house style.
    std::string glass_at(int left, int top, int width, int height) {
        return frame_at("panel_frame", left, top, width, height, 24, 24) +
               "<div style=\"position:absolute;left:" + std::to_string(left + 6) + "dp;top:" + std::to_string(top + 6) + "dp;width:" + std::to_string(width - 12) + "dp;height:" + std::to_string(height - 12) + "dp;opacity:0.5;decorator:image(" + ui_art("grid_tile") + " repeat);\"></div>";
    }

    // Stylus's wheel and tiles on the second window, the bottom screen where the game's own window is the top one (1.0.9,
    // ds_layout.h): the same layout ds_stylus.cpp draws on the first window (its units: 1080 high, `full` across), as RML.
    std::string panel_stylus(int full) {
        blitz::StylusView v;
        if (!blitz::stylus_view(v)) return "";
        auto i = [](float f) { return (int)std::lround(f); };
        std::string o = std::string("<div style=\"") + ground + "\">" + grid();
        o += text_at(0, 26, full, "center", 84, "#ffe14a", display, v.heading);
        o += image_at("rule_flame", 40, 122, std::max(0, full - 80), 6);
        if (v.fan && v.r > 0.0f) {
            o += "<img src=\"?/blitz/stylus_fan" + std::to_string(v.lit + 1) + "\" style=\"position:absolute;left:" + std::to_string(i(v.cx - v.r)) +
                 "dp;top:" + std::to_string(i(v.cy - v.r)) + "dp;width:" + std::to_string(i(2.0f * v.r)) + "dp;height:" + std::to_string(i(v.r)) + "dp;\"/>";
            const float size = v.r * 0.36f, reach = v.r * 0.64f;
            for (int k = 0; k < 3; k++) {
                const float a = (-60.0f + 60.0f * (float)k) / 57.29578f;
                const float x = v.cx + std::sin(a) * reach, y = v.cy - std::cos(a) * reach;
                o += text_at(i(x - size), i(y - size * 0.6f), i(2.0f * size), "center", i(size), k == v.lit ? "#ffe14a" : "#ffffff",
                             "font-family:promptfont;", v.glyphs[(size_t)k]);
            }
        }
        for (const blitz::StylusTileView& t : v.tiles) {
            // ui_kit.cpp's panel as ds_stylus.cpp has it: the frame (16 corners), the teal grid in it, chrome brackets outside.
            const int x = i(t.x), y = i(t.y), w = i(t.w), h = i(t.h), c = 26;
            o += frame_at(t.hot ? "panel_frame_hot" : "panel_frame", x, y, w, h, 16, 16);
            o += "<div style=\"position:absolute;left:" + std::to_string(x + 6) + "dp;top:" + std::to_string(y + 6) + "dp;width:" + std::to_string(w - 12) +
                 "dp;height:" + std::to_string(h - 12) + "dp;decorator:image(" + ui_art("grid_tile") + " repeat);\"></div>";
            o += image_at("chrome_corner_tl", x - 5, y - 5, c, c) + image_at("chrome_corner_tr", x + w + 5 - c, y - 5, c, c) +
                 image_at("chrome_corner_bl", x - 5, y + h + 5 - c, c, c) + image_at("chrome_corner_br", x + w + 5 - c, y + h + 5 - c, c, c);
            if (!t.icon.empty()) {  // START's triangle (ds_stylus.cpp), drawn rather than a word
                const int mark = i(t.h * 0.9f);
                o += "<img src=\"" + t.icon + "\" style=\"position:absolute;left:" + std::to_string(x + (w - mark) / 2) + "dp;top:" +
                     std::to_string(y + (h - mark) / 2) + "dp;width:" + std::to_string(mark) + "dp;height:" + std::to_string(mark) + "dp;\"/>";
                continue;
            }
            const int size = i(t.size), block = size + (t.small.empty() ? 0 : 48), top = i(t.y + (t.h - (float)block) * 0.5f);
            o += text_at(i(t.x), top, i(t.w), "center", size, t.hot ? "#ffe14a" : "#ffffff", display, t.word);
            if (!t.small.empty()) o += text_at(i(t.x), top + size + 14, i(t.w), "center", 34, "#8feff5", "text-transform:lowercase;", t.small);
        }
        return o + "</div>";
    }

    // The second screen's way into Settings, bottom right: a handheld may have no key for it (ds_tap).
    std::string panel_settings(int full) {
        return box_at(full - 236, 1010, 212, 56, "background-color:#0d1a3a;border-width:2dp;border-color:#8feff561;border-radius:4dp;") +
               text_at(full - 236, 1038 - 17, 212, "center", 34, "#b8c4da", display, "Settings");
    }

    std::string panel_title(int full) {
        const int logo_w = std::min(1100, full * 85 / 100);
        return std::string("<div style=\"") + ground + "\">" + grid() +
               // BRANDING: BLITZ '27 lockup on the second screen
               "<img src=\"" + ui_art("logo27_lockup") + "\" style=\"position:absolute;left:" + std::to_string((full - logo_w) / 2) + "dp;top:" + std::to_string(473 - logo_w * 96 / 738) + "dp;width:" + std::to_string(logo_w) + "dp;height:" + std::to_string(logo_w * 96 / 738) + "dp;\"/>"
               "<div style=\"position:absolute;left:0;right:0;top:530dp;text-align:center;font-size:" + std::to_string(std::min(190, full / 5)) + "dp;color:#f6d400;" + display + "\">BLITZ DS</div>" + panel_settings(full) + "</div>";
    }

    struct LiveState {
        char team[2][8];
        int points[2];
        int quarter, clock_seconds, offense;
        char clock[24], situation[48];
        int spot, marker, kind;
        int valid;
    };

    // The game's over: the fourth quarter (or an overtime) ran out on the last play with one side ahead, and no try to come. The
    // game keeps a next down in memory all the same (the boards said "1ST & 30" under "RAMS WIN!", Mac 2026-12-24). drive_mutex.
    bool game_over(const LiveState& live) {
        return live.valid && live.quarter >= 3 && live.clock_seconds == 0 && live.kind != 4 && live.points[0] != live.points[1] &&
               !game_plays.empty() && game_plays.back().clock == 0 && game_plays.back().quarter == live.quarter;
    }
    std::string winner(const LiveState& live) { return live.team[live.points[1] > live.points[0] ? 1 : 0]; }

    // The field, as a strip: where this drive began, where the ball is, and the line to gain. Offense always going right.
    // left and width in dp; goes from yard 0 to 100 between two end zones.
    std::string field_strip(int left, int top, int width, int height, const LiveState& live, bool in_drive, int start) {
        const int zone = width * 8 / 100, field_left = left + zone, field_w = width - 2 * zone;
        auto x_of = [&](int yard) { return field_left + field_w * std::clamp(yard, 0, 100) / 100; };
        std::string o;
        o += box_at(left - 3, top - 3, width + 6, height + 6, "background-color:#8feff5b2;");
        o += box_at(field_left, top, field_w, height, "background-color:#14682c;");
        // Before a kickoff the spot is still the last play's until the kick is set up (fin_moment too).
        const int spot = live.kind == 1 && live.spot != 40 && live.spot != 60 ? 60 : live.spot;
        // The end zones in the teams' colours (team_color): the offense's own on the left, the defense's on the right. A white
        // or grey logo (Calgary's) has none: steel, the same whichever end is theirs.
        const std::string own = team_color(live.offense & 1), theirs = team_color((live.offense & 1) ^ 1);
        o += box_at(left, top, zone, height, "background-color:" + (own.empty() ? std::string("#4a5a76") : own) + ";");
        o += box_at(left + width - zone, top, zone, height, "background-color:" + (theirs.empty() ? std::string("#4a5a76") : theirs) + ";");
        for (int yard = 10; yard <= 90; yard += 10) {
            o += box_at(x_of(yard) - 1, top, yard == 50 ? 4 : 2, height, "background-color:#ffffff8c;");
        }
        // The ground this drive has covered.
        const int ball = x_of(spot);
        if (in_drive && live.kind == 0 && spot != start) {
            const int from = std::min(x_of(start), ball), span = std::abs(ball - x_of(start));
            o += box_at(from, top + height / 2 - 11, span, 22, live.spot > start ? "background-color:#8feff5d0;" : "background-color:#ff6a3dd0;");
        }
        if (live.kind == 0 && live.marker < 100) o += box_at(x_of(live.marker) - 3, top - 8, 6, height + 16, "background-color:#ffa21f;");
        o += box_at(ball - 3, top - 8, 6, height + 16, "background-color:#ffffff;");
        o += football_at(ball, top + height / 2, height * 7 / 8);
        return o;
    }

    // with_clip: the last play runs on the left, 720 of the 1080-high units wide (RT64 draws it under this), and all of
    // this fits beside it. full: this screen's width in those units. Type is placed by its centre line: every text box is
    // exactly its font size tall, so top = centre - size / 2.
    constexpr int ds_corner_h = 436;  // the corner clip's height, in the panel's 1080: down to the field strip (rt64: 436/1080)
    std::string board_footer(int full);
    std::string panel_drive(bool with_clip, int full, const LiveState& live) {
        std::lock_guard lock{drive_mutex};
        // Where RT64 draws the last play (rt64_present_queue.cpp), as the team laid it out (2026-11-02): in Both Screens the tall
        // clip in the left third, the board in the rest; in Game + Companion and Stylus (blitz_ds_clip_right 1) a 4:3 clip in
        // the top right corner, the board the whole screen with only its top rows (score, down, field) stopping short of it.
        const bool corner = with_clip && blitz_ds_clip_right != 0;
        const int clip_w = full / 3, corner_w = ds_corner_h * 4 / 3;
        const int left = with_clip && !corner ? clip_w : 0, width = full - left;
        const int pad = with_clip ? 24 : 44, inner = width - 2 * pad, x0 = left + pad, edge = left + width;
        const int top_w = corner ? width - corner_w - 12 : width, top_inner = top_w - 2 * pad, top_edge = left + top_w;
        const bool wide = inner > 1000;  // room for the numbers beside the plays
        std::string o;
        if (corner) {  // the ground everywhere but the corner, which RT64 has drawn
            const int cx = full - corner_w;
            o += box_at(0, ds_corner_h, full, 1080 - ds_corner_h, "background-color:#020712;") + box_at(0, 0, cx, ds_corner_h, "background-color:#020712;");
            o += "<div style=\"position:absolute;left:0;right:0;top:" + std::to_string(ds_corner_h) + "dp;bottom:0;\">" + grid() + "</div>";
            o += "<div style=\"position:absolute;left:0;width:" + std::to_string(cx) + "dp;top:0;height:" + std::to_string(ds_corner_h) + "dp;\">" + grid() + "</div>";
            o += box_at(cx - 4, 0, 4, ds_corner_h + 4, "background-color:#8feff5b2;") + box_at(cx - 4, ds_corner_h, corner_w + 4, 4, "background-color:#8feff5b2;");
            o += box_at(cx + (corner_w - 240) / 2, ds_corner_h - 50, 240, 46, "background-color:#b3101e;");
            o += text_at(cx + (corner_w - 240) / 2, ds_corner_h - 50 + 6, 240, "center", 34, "#ffe14a", display, "Last play");
        }
        else if (with_clip) {
            o += box_at(left, 0, width, 1080, "background-color:#020712;");
            o += "<div style=\"position:absolute;left:" + std::to_string(left) + "dp;width:" + std::to_string(width) + "dp;top:0;bottom:0;\">" + grid() + "</div>";
            o += box_at(left - 4, 0, 4, 1080, "background-color:#8feff5b2;");
            const int tag_w = std::min(300, clip_w), tag_x = (clip_w - tag_w) / 2;
            o += box_at(tag_x, 860, tag_w, 60, "background-color:#b3101e;");
            o += text_at(tag_x, 869, tag_w, "center", 42, "#ffe14a", display, "Last play");
            o += box_at(0, 930, left, 150, "background-color:#020712;");  // under the buttons
        }
        else {
            o += std::string("<div style=\"") + ground + "\">" + grid() + "</div>";
        }

        // The score, on the bevelled plate; the team with the ball in yellow.
        constexpr int plate_h = 152, plate_mid = 78;
        const int name_w = with_clip ? 110 : 330, points_w = with_clip ? 72 : 170, off = live.offense & 1;  // room for the clock, on one line
        // As wide as the panels under it, so their sides line up (team, 2026-11-26: it ran out to the screen's edge).
        o += frame_at("header_bevel", x0, 0, top_inner, plate_h, 44, 37);
        const int name_size = with_clip ? 56 : 88, points_size = with_clip ? 70 : 104, clock_size = with_clip ? 34 : 56;
        // Each team's logo, over a bar on the one with the ball; its letters if there's no logo.
        for (int side = 0; side < 2; side++) {
            const std::string logo = team_logo(side);
            const int slot_x = side == 0 ? x0 + 8 : top_edge - pad - 8 - name_w;
            if (logo.empty()) {
                o += text_at(slot_x, plate_mid - name_size / 2, name_w, side == 0 ? "left" : "right", name_size, off == side ? "#ffe14a" : "#ffffff", display, live.team[side]);
                continue;
            }
            // The logo's own shape (it was stretched to twice its height), as big as fits the slot.
            const float aspect = team_logo_aspect(side);
            int logo_h = plate_h - 52, logo_w = (int)(logo_h * aspect);
            if (logo_w > name_w) { logo_w = name_w; logo_h = (int)(name_w / aspect); }
            const int logo_top = 18 + ((plate_h - 52) - logo_h) / 2;
            o += "<img src=\"" + logo + "\" style=\"position:absolute;left:" + std::to_string(slot_x + (name_w - logo_w) / 2) + "dp;top:" + std::to_string(logo_top) + "dp;width:" + std::to_string(logo_w) + "dp;height:" + std::to_string(logo_h) + "dp;\"/>";
            if (off == side) o += box_at(slot_x + name_w / 4, plate_h - 30, name_w / 2, 6, "background-color:#ffe14a;");
        }
        o += text_at(x0 + name_w, plate_mid - points_size / 2, points_w, "center", points_size, "#ffffff", display, std::to_string(live.points[0]));
        o += text_at(top_edge - pad - name_w - points_w, plate_mid - points_size / 2, points_w, "center", points_size, "#ffffff", display, std::to_string(live.points[1]));
        o += text_at(x0 + name_w + points_w, plate_mid - clock_size / 2, top_inner - 2 * name_w - 2 * points_w, "center", clock_size, "#8feff5", (std::string(display) + "white-space:nowrap;").c_str(), live.clock);

        // What's next, big, between the game's own cursor brackets.
        const std::string down = down_part(live.situation), where = where_part(live.situation);
        const int hero_size = fit_size(down, top_inner - 90, with_clip ? 112 : 136, 0.46f);  // EXTRA POINT, on one line
        o += image_at("selector_cap_l.t", x0, 172, 36, 42) + image_at("selector_cap_l.c", x0, 214, 36, 76) + image_at("selector_cap_l.b", x0, 290, 36, 42);
        o += image_at("selector_cap_r.t", top_edge - pad - 36, 172, 36, 42) + image_at("selector_cap_r.c", top_edge - pad - 36, 214, 36, 76) + image_at("selector_cap_r.b", top_edge - pad - 36, 290, 36, 42);
        o += text_at(x0, 226 - hero_size / 2, top_inner, "center", hero_size, "#f6d400", (std::string(display) + "white-space:nowrap;").c_str(), down);
        o += football_line(x0, 304 - 21, top_inner, "center", 42, "#ffffff", display, live.team[off], where);

        // The field.
        const bool in_drive = drive.plays > 0;
        o += field_strip(x0, 356, top_inner, 66, live, in_drive, drive_start);

        // The drive's numbers: across, or down the side on a wide screen.
        char clock_text[16];
        snprintf(clock_text, sizeof(clock_text), "%d:%02d", drive.seconds / 60, drive.seconds % 60);
        const struct { const char* name; std::string value; } stats[3] = {{"Plays", std::to_string(drive.plays)}, {"Yards", std::to_string(drive.yards)}, {"Time", clock_text}};
        const int top_y = 446, bottom_y = 924, side_w = wide ? 340 : 0;
        for (int i = 0; i < 3; i++) {
            const int stat_w = wide ? side_w : (inner - 24) / 3, stat_h = wide ? (bottom_y - top_y - 24) / 3 : 136;
            const int x = wide ? x0 : x0 + i * (stat_w + 12), y = wide ? top_y + i * (stat_h + 12) : top_y;
            o += glass_at(x, y, stat_w, stat_h);
            const int label_mid = y + 26, value_mid = y + stat_h / 2 + 16;
            o += text_at(x, label_mid - 13, stat_w, "center", 26, "#8feff5", "font-weight:700;", stats[i].name);
            o += text_at(x, value_mid - 37, stat_w, "center", 74, "#ffffff", display, stats[i].value);
        }

        // Every play of it, newest at the bottom; C-Up and C-Down, or a tap, go through a long one.
        const int list_x = wide ? x0 + side_w + 12 : x0, list_w = wide ? inner - side_w - 12 : inner;
        const int list_y = wide ? top_y : 596, list_h = bottom_y - list_y;
        constexpr int head_h = 66, row_h = 78;
        const int fits = (list_h - head_h - 8) / row_h;
        const int total = (int)rows.size(), shown = std::min(total, fits);
        const int most_back = std::max(0, total - shown);
        const int back = std::clamp(drive_scroll.load(), 0, most_back);
        drive_scroll = back;
        const int first = total - shown - back;
        o += glass_at(list_x, list_y, list_w, list_h);
        o += text_at(list_x + 28, list_y + 36 - 15, list_w / 2, "left", 30, "#8feff5", "font-weight:700;", "This drive");
        if (most_back > 0) {
            char where_in[48];
            snprintf(where_in, sizeof(where_in), "%s%d-%d of %d%s", first > 0 ? "\xE2\x96\xB2 " : "", first + 1, first + shown, total, back > 0 ? " \xE2\x96\xBC" : "");
            o += text_at(list_x + list_w / 2, list_y + 36 - 15, list_w / 2 - 28, "right", 30, "#ffe14a", "font-weight:700;", where_in);
        }
        o += image_at("rule_chrome", list_x + 28, list_y + 56, list_w - 56, 6);
        int y = list_y + head_h;
        const int chip_w = with_clip ? 204 : 260, gain_w = 130, row_x = list_x + 24, row_w = list_w - 48;
        for (int i = first; i < first + shown; i++) {
            const PlayRow& row = rows[(size_t)i];
            const int mid = y + row_h / 2;
            if (i != first) o += box_at(row_x, y - 1, row_w, 2, "background-color:#8feff53d;");
            o += box_at(row_x, mid - 26, chip_w, 52, "background-color:#0d1a3a;border-width:2dp;border-color:#8feff53d;border-radius:4dp;");
            const int chip_size = fit_size(row.before, chip_w - 12, 34, 0.56f);
            o += text_at(row_x, mid - chip_size / 2, chip_w, "center", chip_size, "#b8c4da", "font-weight:700;white-space:nowrap;", row.before);
            const int word_w = row_w - chip_w - gain_w - 24, word_size = fit_size(row.word, word_w, 54, 0.48f);
            o += text_at(row_x + chip_w + 20, mid - word_size / 2, word_w, "left", word_size, "#ffffff", (std::string(display) + "white-space:nowrap;").c_str(), row.word);
            o += text_at(row_x + row_w - gain_w, mid - 30, gain_w, "right", 60, row.ink, display, row.gain);
            y += row_h;
        }
        if (rows.empty()) {
            o += text_at(list_x + 28, list_y + head_h + (list_h - head_h) / 2 - 28, list_w - 56, "center", with_clip ? 44 : 56, "#b8c4da", display, "First play of the drive");
        }

        // A hint (hints.cpp) over the drive's list, where nothing of the play select is covered (team, 2026-11-26).
        {
            std::string hint_title, hint_body;
            if (blitz::hints_for_upper_screen(hint_title, hint_body)) {
                o += box_at(list_x, list_y, list_w, list_h, "background-color:#0b1530;border-radius:6dp;");  // solid: the list under it doesn't show through
                o += glass_at(list_x, list_y, list_w, list_h);
                o += box_at(list_x + 4, list_y + 4, 8, list_h - 8, "background-color:#f6d400;");
                o += text_at(list_x + 36, list_y + 22, list_w - 72, "left", with_clip ? 26 : 30, "#8feff5", "font-weight:700;letter-spacing:2dp;", "TIP");
                o += text_at(list_x + 36, list_y + 60, list_w - 72, "left", with_clip ? 46 : 56, "#f6d400", display, hint_title);
                o += "<div style=\"position:absolute;left:" + std::to_string(list_x + 36) + "dp;top:" + std::to_string(list_y + (with_clip ? 124 : 138)) + "dp;width:" +
                     std::to_string(list_w - 72) + "dp;font-size:" + std::to_string(with_clip ? 34 : 40) + "dp;line-height:1.3;color:#f2f2f2;\">" + hint_body + "</div>";
            }
        }

        // How the last one went, while this one's young.
        if (!last_drive.team.empty() && rows.size() <= 2) {
            char line[80];
            snprintf(line, sizeof(line), with_clip ? "Last: %s, %d plays, %d yds" : "Last drive: %s, %d plays, %d yds, ", last_drive.team.c_str(), last_drive.plays, last_drive.yards);
            // Beside the clip, the ending in the team's short words (PUNT, DOWNS, INT, FUMBLE, TD, FG, SAFETY, END HALF).
            const std::string last_text = with_clip ? std::string(line) + (last_drive.short_result.empty() ? "" : ", " + last_drive.short_result) : line + last_drive.result;
            const int last_size = fit_size(last_text, list_w - 56, with_clip ? 24 : 30, 0.56f);
            std::string t, body;
            if (!blitz::hints_for_upper_screen(t, body)) o += text_at(list_x + 28, bottom_y - 30 - last_size / 2, list_w - 56, "left", last_size, "#b8c4da", "font-weight:700;white-space:nowrap;", last_text);
        }
        return o + board_footer(full);
    }

    // ---- Companion styles (2026-12-23, a test build for the team's Duo; docs/BLITZ_DS.md "Companion styles") -----------------
    // Each one fixed in place: the same boxes at play select and in a play, only their numbers change. 1080 units high, `full`
    // across (1440 on a Duo's 4:3 bottom screen); the mockups (build/mockups, 960x720) times 1.5. No full-screen ground: the
    // clip's hole is left clear, as RT64 draws the clip under this (rt64 0061, blitz_ds_clip_box).

    constexpr const char* label_style = "font-weight:700;letter-spacing:2dp;";
    constexpr const char* steel = "#b8c4da";
    constexpr const char* cyan = "#8feff5";
    constexpr const char* yellow = "#ffe14a";
    constexpr const char* orange = "#ffa21f";

    struct Hole { int x = 0, y = 0, w = 0, h = 0; };

    // The ground, around a hole (w 0: none).
    std::string ground_around(int full, const Hole& h) {
        const char* g = "background-color:#020712;";
        if (h.w <= 0) return box_at(0, 0, full, 1080, g);
        return box_at(0, 0, full, h.y, g) + box_at(0, h.y + h.h, full, 1080 - h.y - h.h, g) + box_at(0, h.y, h.x, h.h, g) +
               box_at(h.x + h.w, h.y, full - h.x - h.w, h.h, g);
    }

    std::string panel_box(int x, int y, int w, int h, const char* border = "#355975", int border_w = 2) {
        return box_at(x, y, w, h, std::string("background-color:#0b1530;border-width:") + std::to_string(border_w) + "dp;border-color:" + border + ";border-radius:6dp;");
    }

    // The buttons along the bottom of every style: REPLAY, SETTINGS, SCREENS, STYLE (fin_footer, the finalists': the team, 2026-12-24).
    // Everything else ends above them.
    std::string board_footer(int full);
    constexpr int board_top = 295, board_bottom = 917;  // where a style's own part begins and ends (Chains', y(262) to y(815))

    const char* quarter_long(int q) {
        static const char* names[] = {"1st quarter", "2nd quarter", "3rd quarter", "4th quarter", "Overtime", "2nd overtime", "3rd overtime"};
        return names[std::clamp(q, 0, 6)];
    }
    const char* quarter_short(int q) {
        static const char* names[] = {"Q1", "Q2", "Q3", "Q4", "OT", "OT2", "OT3"};
        return names[std::clamp(q, 0, 6)];
    }
    std::string clock_of(int seconds) {
        char b[16];
        snprintf(b, sizeof(b), "%d:%02d", std::max(seconds, 0) / 60, std::max(seconds, 0) % 60);
        return b;
    }
    // Where a picked-up game's history starts: "Q2 1:23" (drive_mutex).
    std::string pickup_words() { return std::string(quarter_short(track_quarter)) + " " + clock_of(track_clock); }

    // "own 35" / "opp 42" (play_log.cpp's words) in team letters, for the offense `off`: "KC 35", "BUF 42", "the 50".
    std::string spot_words(const std::string& where, int off) {
        if (where.empty()) return "";
        const int yard = atoi(where.c_str() + std::min<size_t>(where.size(), 4));
        if (yard == 50) return "the 50";
        const bool own = where.rfind("own", 0) == 0;
        const std::string& t = side_team[(own ? off : 1 - off) & 1];
        return (t.empty() ? std::string(own ? "own" : "opp") : t) + " " + std::to_string(yard);
    }
    // A spot in yards from the offense's own goal line, the same way.
    std::string spot_words(int spot, int off) {
        if (spot == 50) return "the 50";
        return spot_words(std::string(spot < 50 ? "own " : "opp ") + std::to_string(spot < 50 ? spot : 100 - spot), off);
    }

    // A gain's colour: big ones yellow, losses orange, none steel.
    const char* gain_ink(const PlayRow& row) {
        if (row.gain == "TD") return yellow;
        if (row.gain.empty() || row.gain == "0") return steel;
        const int g = atoi(row.gain.c_str());
        return g >= 20 ? yellow : g > 0 ? "#ffffff" : "#ff6a3d";
    }

    // The score across the top: each team's letters and points (yellow with the ball), `middle` between, the clock
    // beside the right team's score. Coach's Map's; the styles offered have fin_top.
    std::string score_bar(int x0, int y, int w, int h, const LiveState& live, const std::string& middle) {
        const int off = live.offense & 1, mid = y + h / 2;
        std::string o = panel_box(x0, y, w, h);
        const char* ink[2] = {off == 0 ? yellow : "#ffffff", off == 1 ? yellow : "#ffffff"};
        const int team_size = 51;
        const std::string p0 = std::to_string(live.points[0]), p1 = std::to_string(live.points[1]);
        o += text_at(x0 + 30, mid - team_size / 2, 260, "left", team_size, ink[0], display, std::string(live.team[0]) + " " + p0);
        o += football_at(off == 0 ? x0 + 262 : x0 + w - 262, mid, 56);
        o += text_at(x0 + w - 30 - 260, mid - team_size / 2, 260, "right", team_size, ink[1], display, std::string(live.team[1]) + " " + p1);
        o += text_at(x0 + w - 30 - 260 - 190, mid - 14, 64, "right", 27, steel, label_style, quarter_short(live.quarter));
        o += text_at(x0 + w - 30 - 260 - 110, mid - 14, 100, "left", 27, steel, label_style, clock_of(live.clock_seconds));
        const int mid_w = w - 2 * 330 - 160, mid_size = fit_size(middle, mid_w, 60, 0.46f);
        o += text_at(x0 + 330, mid - mid_size / 2, mid_w, "center", mid_size, "#ffffff", (std::string(display) + "white-space:nowrap;").c_str(), middle);
        return o;
    }

    // NEXT SNAP, the down big and where the ball is, in a block `w` wide from (x, y). `big`: the down's size at most.
    std::string next_snap(int x, int y, int w, const LiveState& live, int big, const char* align) {
        const bool over = down_part(live.situation) == "Final";
        const std::string down = over ? winner(live) + " wins" : down_part(live.situation), where = where_part(live.situation);
        const int size = fit_size(down, w, big, 0.47f);
        std::string o = text_at(x, y, w, align, 27, steel, label_style, over ? "Final" : "Next snap");
        o += text_at(x, y + 40, w, align, size, yellow, (std::string(display) + "white-space:nowrap;").c_str(), down);
        if (!where.empty()) o += text_at(x, y + 40 + size + 12, w, align, std::max(40, big * 5 / 16), cyan, display, "Spot " + spot_words(where, live.offense & 1));
        return o;
    }

    // The last play, in a box: what Scoreboard's clip box says while there's no clip to run (in a play, before the first).
    std::string last_play_box(const Hole& h) {
        std::string o = panel_box(h.x, h.y, h.w, h.h);
        o += text_at(h.x, h.y + 28, h.w, "center", 27, steel, label_style, "Last play");
        if (game_plays.empty()) return o + text_at(h.x, h.y + h.h / 2 - 25, h.w, "center", 50, steel, display, "\xE2\x80\x94");
        const GamePlay& g = game_plays.back();
        std::string big, small;
        bool has_it = false;  // `small` is the team that took the ball
        if (g.snap_kind == 4) big = g.scored[g.side & 1] > 0 ? "Good" : "No good", small = try_name(g);
        else if (g.touchdown) big = "Touchdown", small = g.team;
        else if (g.snap_kind == 1) big = "Kickoff", small = kickoff_words(g);
        else if (g.defense_td) big = "Touchdown", small = side_team[(g.side & 1) ^ 1] + (g.takeaway_td ? ", on a turnover" : ", on the return");
        else if (g.field_goal) big = "Field goal", small = g.team;
        else if (g.safety) big = "Safety";
        else if (g.turnover) big = "Turnover", small = side_team[(g.side & 1) ^ 1], has_it = true;
        else if (g.punt) big = "Punt";
        else if (g.missed_kick) big = "No good", small = "Field goal";
        else if (g.downs) big = "On downs", small = side_team[(g.side & 1) ^ 1], has_it = true;
        else if (g.incomplete) big = "Incomplete";
        else if (g.has_gain) big = g.gain == 0 ? "No gain" : (g.gain > 0 ? "+" : "") + std::to_string(g.gain), small = g.first_down ? "First down" : "";
        const int size = fit_size(big, h.w - 40, 126, 0.48f);
        o += text_at(h.x, h.y + h.h / 2 - size / 2 - 10, h.w, "center", size, big[0] == '-' ? "#ff6a3d" : yellow, display, big);
        if (has_it) o += football_line(h.x, h.y + h.h / 2 + size / 2 + 4, h.w, "center", 42, "#ffffff", display, small);
        else if (!small.empty()) o += text_at(h.x, h.y + h.h / 2 + size / 2 + 4, h.w, "center", 42, "#ffffff", display, small);
        return o;
    }

    std::string plays_of(int n) { return std::to_string(n) + (n == 1 ? " play" : " plays"); }

    // The clip's own shape inside a style's place for it: 4:3 in Companion and Stylus, tall (2:3) in Both Screens, whose
    // picture is the two screens' (blitz_ds_clip_right). RT64 stretches the frames over the hole, so the hole has to have it.
    Hole clip_hole(const Hole& box) {
        if (blitz_ds_screen_mode != 0) return box;
        const int w = std::min(box.w, box.h * 2 / 3);
        return Hole{box.x + (box.w - w) / 2, box.y, w, box.h};
    }
    std::string clip_sides(const Hole& box, const Hole& hole) {  // what's left of the place beside a tall clip
        std::string o;
        if (hole.x > box.x) {
            o += box_at(box.x, box.y, hole.x - box.x, box.h, "background-color:#0b1530;");
            o += box_at(hole.x + hole.w, box.y, box.x + box.w - hole.x - hole.w, box.h, "background-color:#0b1530;");
        }
        return o + box_at(box.x - 3, box.y - 3, box.w + 6, box.h + 6, "border-width:3dp;border-color:#355975;border-radius:4dp;");
    }

    // A hint card (hints.cpp) over the lower half of a board, the buttons left clear. On two screens the game's own screen
    // never shows one, so every style has to.
    std::string hint_card(int full) {
        std::string title, body;
        if (!blitz::hints_for_upper_screen(title, body)) return "";
        const int x = 36, y = 600, w = full - 72, h = board_bottom - 600;
        std::string o = box_at(x, y, w, h, "background-color:#0b1530;border-width:3dp;border-color:#b8c4da;border-radius:12dp;");
        o += box_at(x + 3, y + 12, 8, h - 24, "background-color:#f6d400;");
        o += text_at(x + 36, y + 24, w - 72, "left", 28, "#8feff5", "font-weight:700;letter-spacing:2dp;", "TIP");
        o += text_at(x + 36, y + 62, w - 72, "left", 56, "#f6d400", display, title);
        return o + "<div style=\"position:absolute;left:" + std::to_string(x + 36) + "dp;top:" + std::to_string(y + 140) + "dp;width:" + std::to_string(w - 72) +
               "dp;font-size:38dp;line-height:1.3;color:#f2f2f2;\">" + body + "</div>";
    }

    // This game's numbers for one side, from game_plays (drive_mutex held).
    struct SideStats { int plays = 0, yards = 0, first_downs = 0, third_att = 0, third_conv = 0, longest = 0, turnovers = 0; };
    std::array<SideStats, 2> game_stats() {
        std::array<SideStats, 2> st{};
        for (const GamePlay& g : game_plays) {
            if (g.side < 0 || g.snap_kind != 0) continue;
            SideStats& s = st[(size_t)(g.side & 1)];
            s.plays++;
            if (g.has_gain) {
                s.yards += g.gain;
                s.longest = std::max(s.longest, g.gain);
            }
            if (g.first_down) s.first_downs++;
            if (g.down == 3) {
                s.third_att++;
                if (g.first_down || g.touchdown) s.third_conv++;
            }
            if (g.turnover || g.takeaway_td) s.turnovers++;  // interceptions and lost fumbles only: not kickoffs, punts, downs
        }
        return st;
    }

    // ---- Coach's Map (mockups MapPresnap, MapLive) ----------------------------------------------------------------------
    // Every player from above over a green window about 40 yards long, the offense always going right. The RML is written when
    // the down, the window or the header changes; the dots (b0-b13), the ball carrier's glow (b14), the open man's ring and word
    // (b15, b16) and player 1's receivers' buttons (b17-b19) only move, by id (ds_panel_move), about 20 times a second.
    constexpr int map_x = 36, map_y = 162, map_h = 762;
    constexpr int map_movers = 20;

    struct MapView {
        int spot = -1, marker = 0, kind = 0, offense = -1;  // the down this window is for
        float dir = 0.0f;        // the offense's way along the game's x (+1, -1)
        float right = 1.0f;      // +1: the offense's right is +z (down the map), -1: -z
        float half = 12.0f;      // yards across from the middle shown above and below
        float u0 = 0.0f, len = 40.0f;  // the window: yards from the offense's goal line at its left, and its length
        float shift = 0.0f;      // yards the window paged after the ball carrier this down
        bool checked = false;    // the camera's right checked at the snap (BLITZ_DS_MAP_LOG)
        int64_t moved_at = 0;
        std::string rml;
        std::array<recompui::DsMover, map_movers> movers{};
    };
    MapView map_view;

    // Yards from the offense's own goal line, and across from the field's middle, for the game's x and z.
    float map_u(const MapView& v, float x) { return (v.dir * x + 390.0f) / 7.8f; }
    float map_v(const MapView& v, float z) { return v.right * z / 7.8f; }

    std::string panel_map_rml(int full, const LiveState& live, const blitz::MapSnapshot& m, const MapView& v, bool live_play) {
        const int edge = full, mw = full - 2 * map_x;
        const float scale = (float)mw / v.len;  // units a yard
        auto ux = [&](float u) { return map_x + (int)((u - v.u0) * scale); };
        std::string o = ground_around(full, Hole{});
        // The header: the down, or LIVE in a play.
        const std::string down = down_part(live.situation), where = where_part(live.situation);
        const std::string middle = (live_play ? "Live \xC2\xB7 " : "") + down + (where.empty() ? "" : " \xC2\xB7 " + spot_words(where, live.offense & 1));
        o += score_bar(map_x, 36, mw, 108, live, middle);
        // The field window: green, its yard lines every 5 and numbers every 10, the end zones where it reaches them.
        o += "<div style=\"position:absolute;left:" + std::to_string(map_x) + "dp;top:" + std::to_string(map_y) + "dp;width:" + std::to_string(mw) +
             "dp;height:" + std::to_string(map_h) + "dp;background-color:#14682c;border-radius:12dp;\"></div>";
        const std::string own = team_color(m.offense), theirs = team_color(m.offense ^ 1);
        if (v.u0 < 0.0f) o += box_at(map_x, map_y, std::min(mw, ux(0.0f) - map_x), map_h, "background-color:" + (own.empty() ? std::string("#4a5a76") : own) + "b0;");
        if (v.u0 + v.len > 100.0f) {
            const int zx = std::max(map_x, ux(100.0f));
            o += box_at(zx, map_y, map_x + mw - zx, map_h, "background-color:" + (theirs.empty() ? std::string("#4a5a76") : theirs) + "b0;");
        }
        for (int yard = 0; yard <= 100; yard += 5) {
            if ((float)yard < v.u0 || (float)yard > v.u0 + v.len) continue;
            const int x = ux((float)yard);
            o += box_at(x - 1, map_y, yard % 10 == 0 ? 3 : 2, map_h, yard % 10 == 0 ? "background-color:#ffffff59;" : "background-color:#ffffff26;");
            if (yard % 10 == 0 && yard > 0 && yard < 100) o += text_at(x - 45, map_y + 14, 90, "center", 33, "#ffffffa0", display, std::to_string(yard <= 50 ? yard : 100 - yard));
        }
        // The line of scrimmage (blue) and the line to gain (orange).
        if (live.kind == 0 || live.kind == 4) {
            const int lx = ux((float)live.spot);
            o += box_at(lx - 3, map_y, 6, map_h, "background-color:#4aa3ff;");
            o += text_at(lx + 12, map_y + map_h - 48, 200, "left", 27, "#ffffff", label_style, "Line");
            if (live.kind == 0 && live.marker < 100 && (float)live.marker <= v.u0 + v.len) {
                const int fx = ux((float)live.marker);
                o += box_at(fx - 4, map_y, 8, map_h, "background-color:#ffa21f;");
                // Near the far edge the label goes on the line's other side (it was cut off at the window's edge).
                if (fx + 14 + 200 > map_x + mw) o += text_at(fx - 14 - 260, map_y + map_h - 48, 260, "right", 27, orange, label_style, "First down");
                else o += text_at(fx + 14, map_y + map_h - 48, 260, "left", 27, orange, label_style, "First down");
            }
        }
        // The movers, hidden until they're placed. Below the dots: the carrier's glow and the open man's ring.
        auto mover = [&](int id, const std::string& style, const std::string& inner) {
            return "<div id=\"b" + std::to_string(id) + "\" style=\"display:none;position:absolute;" + style + "\">" + inner + "</div>";
        };
        o += mover(14, "width:78dp;height:78dp;margin-left:-39dp;margin-top:-39dp;border-radius:39dp;background-color:#ffe14a59;border-width:4dp;border-color:#ffe14ad0;", football_at(68, 4, 48));  // the football at the carrier's shoulder
        o += mover(15, "width:104dp;height:104dp;margin-left:-52dp;margin-top:-52dp;border-radius:52dp;border-width:6dp;border-color:#8feff5;", "");
        o += mover(16, "width:300dp;height:40dp;margin-left:50dp;margin-top:34dp;font-size:39dp;line-height:40dp;color:#8feff5;font-family:Barlow Condensed;font-style:italic;font-weight:800;", "OPEN");
        for (int i = 0; i < 14; i++) {
            const bool offense = (i / 7) == m.offense;
            o += mover(i, std::string("width:39dp;height:39dp;margin-left:-19dp;margin-top:-19dp;border-radius:19dp;border-width:4dp;border-color:#020712;background-color:") +
                              (offense ? yellow : steel) + ";", "");
        }
        for (int k = 0; k < 3; k++) {
            o += mover(17 + k, "width:66dp;height:66dp;margin-left:-33dp;margin-top:-90dp;border-radius:33dp;background-color:#020712;border-width:4dp;border-color:#ffe14a;"
                               "text-align:center;line-height:60dp;font-family:promptfont;font-size:40dp;color:#ffe14a;", m.glyphs[(size_t)k]);
        }
        return o + board_footer(full);
    }

    // Coach's Map's panel for now, and its movers. false: not now (no players to show): the caller falls back to Scoreboard.
    bool panel_map(int full, const LiveState& live, std::string& rml, std::array<recompui::DsMover, map_movers>& movers) {
        blitz::MapSnapshot m;
        if (!blitz::map_snapshot(m) || !live.valid) return false;
        MapView& v = map_view;
        const bool live_play = m.phase == 2 && !m.whistled;
        // A new down: the way the offense goes and its right, its window.
        if (v.spot != live.spot || v.offense != m.offense || v.kind != live.kind || v.marker != live.marker) {
            v = MapView{};
            v.spot = live.spot;
            v.offense = m.offense;
            v.kind = live.kind;
            v.marker = live.marker;
        }
        if (m.phase == 1 || v.dir == 0.0f) {
            float dir = m.downfield;
            if (dir == 0.0f) {  // not seen at the line: whichever way puts the line of scrimmage nearer the offense
                float mean = 0.0f;
                for (int i = 0; i < 7; i++) mean += m.x[(size_t)(m.offense * 7 + i)] / 7.0f;
                const float los = (float)live.spot * 7.8f - 390.0f;
                dir = std::fabs(los - mean) <= std::fabs(-los - mean) ? 1.0f : -1.0f;
            }
            v.dir = dir;
            // The offense's right, across the map (down when it goes right): +z when it goes +x, so right = dir. Seen on the Mac
            // 2026-12-23 from the camera behind the offense at the line (the picture's x grows with z there), and the button
            // glyphs then read left to right from the top, as on the game's own picture. The camera swings during the fly-in and
            // the hint cards, so it isn't asked every frame; BLITZ_DS_MAP_LOG says when it disagrees at the snap.
            v.right = dir;
        }
        if (m.phase == 2 && !v.checked && v.kind == 0) {  // a kickoff's camera isn't behind anyone
            v.checked = true;
            float zs = 0, ss = 0, n = 0;
            for (int i = 0; i < 14; i++) if (std::isfinite(m.sx[(size_t)i])) { zs += m.z[(size_t)i]; ss += m.sx[(size_t)i]; n += 1; }
            float cov = 0;
            if (n > 1) for (int i = 0; i < 14; i++) if (std::isfinite(m.sx[(size_t)i])) cov += (m.z[(size_t)i] - zs / n) * (m.sx[(size_t)i] - ss / n);
            static const bool map_log = getenv("BLITZ_DS_MAP_LOG") != nullptr;
            if (map_log && cov != 0.0f && (cov > 0) != (v.right > 0)) fprintf(stderr, "[map] the camera has the offense's right the other way at the snap\n");
        }
        // How far across to show: everyone, in steps of 3 yards, never less than 12 either way nor more than 27; it only grows in
        // a down, so the window doesn't breathe.
        float most = 0.0f;
        for (int i = 0; i < 14; i++) most = std::max(most, std::fabs(map_v(v, m.z[(size_t)i])));
        const float want = std::clamp(std::ceil((most + 3.0f) / 3.0f) * 3.0f, 12.0f, 27.0f);
        if (want > v.half) v.half = want;
        const int mw = full - 2 * map_x;
        const float scale = std::min((float)mw / 40.0f, (float)map_h / (2.0f * v.half));
        v.len = (float)mw / scale;
        v.u0 = (float)live.spot - v.len * 0.3f;
        // A long run or a return leaves the window: it pages after the ball carrier, 10 yards at a time (the document, its yard
        // lines, changes only then, not every frame); a new down starts it at the spot again.
        if ((m.phase == 2 || m.phase == 3) && m.owner >= 0 && m.owner < 14) {
            const float ou = map_u(v, m.x[(size_t)m.owner]);
            if (ou > v.u0 + v.len * 0.85f) v.shift = std::max(v.shift, std::ceil((ou - (v.u0 + v.len * 0.85f)) / 10.0f) * 10.0f);
            else if (ou < v.u0 + v.len * 0.1f) v.shift = std::min(v.shift, -std::ceil((v.u0 + v.len * 0.1f - ou) / 10.0f) * 10.0f);
        }
        v.u0 += v.shift;
        rml = panel_map_rml(full, live, m, v, live_play);
        // The movers, in shares of the board (its units: 1080 high, `full` across).
        auto at = [&](float u, float across, recompui::DsMover& d) {
            const float x = (float)map_x + std::clamp((u - v.u0) * scale, 10.0f, (float)mw - 10.0f);
            const float y = (float)map_y + (float)map_h * 0.5f + std::clamp(across * scale, -(float)map_h * 0.5f + 10.0f, (float)map_h * 0.5f - 10.0f);
            d = {true, x / (float)full, y / 1080.0f};
        };
        movers = {};
        for (int i = 0; i < 14; i++) at(map_u(v, m.x[(size_t)i]), map_v(v, m.z[(size_t)i]), movers[(size_t)i]);
        if ((m.phase == 2 || m.phase == 3) && m.owner >= 0) movers[14] = movers[(size_t)m.owner];
        // The open man: of the offense's three targets while the passer holds the ball, the one with the most room to the nearest defender.
        if (live_play && m.passer >= 0) {
            int best = -1;
            float room = 0.0f;
            for (int k = 0; k < 3; k++) {
                const int r = m.targets[(size_t)k];
                if (r < 0 || r > 13 || r / 7 != m.offense) continue;
                float nearest = 1e9f;
                for (int d = 0; d < 7; d++) {
                    const int j = (m.offense ^ 1) * 7 + d;
                    const float dx = (m.x[(size_t)r] - m.x[(size_t)j]) / 7.8f, dz = (m.z[(size_t)r] - m.z[(size_t)j]) / 7.8f;
                    nearest = std::min(nearest, std::sqrt(dx * dx + dz * dz));
                }
                if (nearest > room) { room = nearest; best = r; }
            }
            if (best >= 0 && room >= 2.0f) {
                movers[15] = movers[(size_t)best];
                movers[16] = movers[(size_t)best];
            }
        }
        // Player 1's receivers wear their buttons: at the line when he has the offense, and while his passer has the ball.
        const bool p1_offense = blitz_port_side(blitz_touch_port()) == m.offense;
        const bool tags = (m.phase == 1 && (p1_offense || m.p1_offense_presnap)) || (live_play && m.p1_throws);
        std::lock_guard lock{map_mutex};
        map_p1_throws = live_play && m.p1_throws;
        for (int k = 0; k < 3; k++) {
            const int r = m.targets[(size_t)k];
            const bool on = tags && r >= 0 && r <= 13;
            if (on) movers[(size_t)(17 + k)] = movers[(size_t)r];
            map_targets[(size_t)k] = {on, on ? movers[(size_t)r].x : 0.0f, on ? movers[(size_t)r].y : 0.0f};
        }
        // BLITZ_DS_MAP_LOG=1: the dots once a second (shares of the board), for checking the map without looking at it.
        static const bool map_log = getenv("BLITZ_DS_MAP_LOG") != nullptr;
        static int64_t logged_at = 0;
        if (map_log && now_ms() - logged_at >= 1000) {
            logged_at = now_ms();
            std::string line;
            char one[48];
            for (int i = 0; i < 20; i++) {
                if (!movers[(size_t)i].on) continue;
                snprintf(one, sizeof(one), " b%d=%.2f,%.2f", i, movers[(size_t)i].x, movers[(size_t)i].y);
                line += one;
            }
            fprintf(stderr, "[map] phase %d off %d dir %.0f right %.0f spot %d owner %d passer %d p1_throws %d half %.0f:%s\n", m.phase, m.offense, v.dir, v.right, v.spot, m.owner, m.passer, m.p1_throws ? 1 : 0, v.half, line.c_str());
        }
        return true;
    }

    // ---- The three finalists (2026-12-24: Chains, All 14, The Booth; build/mockups/finalists, docs/BLITZ_DS.md) ----------
    // Laid out in the mockups' own units, 1280 x 960: x scaled to this board's width, y by 1080 / 960, type by the smaller.
    // All three keep the score, possession, clock and the footer in the same places; only the middle changes with the moment.

    struct MU {
        int full;
        float sx;
        explicit MU(int f) : full(f), sx((float)f / 1280.0f) {}
        int x(float m) const { return (int)std::lround(m * sx); }
        static int y(float m) { return (int)std::lround(m * 1.125f); }
        int f(float m) const { return std::max(12, (int)std::lround(m * std::min(1.125f, sx))); }
    };

    constexpr const char* fin_panel = "#0b1530";
    constexpr const char* fin_panel2 = "#0d1a3a";
    constexpr const char* fin_edge = "#355975";
    constexpr const char* fin_red = "#b3101e";
    constexpr const char* fin_blue = "#419aff";
    constexpr const char* fin_white = "#ffffff";

    // One line of text centred on (cx, cy), or starting / ending at cx, no wider than maxw (mockup units). head: the display
    // face (Barlow Condensed); else the body face.
    std::string mtext(const MU& u, float cx, float cy, float maxw, float size, const char* ink, bool head, const std::string& t, const char* align = "center") {
        if (t.empty()) return "";
        const int w = std::max(20, u.x(maxw));
        const int s = fit_size(t, w, u.f(size), head ? 0.5f : 0.66f);
        const int left = std::string(align) == "center" ? u.x(cx) - w / 2 : std::string(align) == "left" ? u.x(cx) : u.x(cx) - w;
        return text_at(left, MU::y(cy) - s / 2, w, align, s, ink, head ? (std::string(display) + "white-space:nowrap;").c_str() : "font-weight:500;white-space:nowrap;", t);
    }

    // A box in mockup units.
    std::string mbox(const MU& u, float x, float y, float w, float h, const std::string& rest) {
        return box_at(u.x(x), MU::y(y), std::max(1, u.x(x + w) - u.x(x)), std::max(1, MU::y(y + h) - MU::y(y)), rest);
    }

    std::string corners_at(int x, int y, int w, int h) {
        const int c = 30;
        return image_at("chrome_corner_tl", x - 4, y - 4, c, c) + image_at("chrome_corner_tr", x + w + 4 - c, y - 4, c, c) +
               image_at("chrome_corner_bl", x - 4, y + h + 4 - c, c, c) + image_at("chrome_corner_br", x + w + 4 - c, y + h + 4 - c, c, c);
    }

    // The house's panel: navy, a steel rim; chrome: the corner brackets too.
    std::string mframe(const MU& u, float x, float y, float w, float h, bool chrome, const char* fill = fin_panel, const char* rim = fin_edge, int rim_w = 2) {
        std::string o = mbox(u, x, y, w, h, std::string("background-color:") + fill + ";border-width:" + std::to_string(rim_w) + "dp;border-color:" + rim + ";border-radius:6dp;");
        if (chrome) {
            const int l = u.x(x), t = MU::y(y);
            o += corners_at(l, t, u.x(x + w) - l, MU::y(y + h) - t);
        }
        return o;
    }

    // The football as a mover's inner RML (it's placed by its centre: margins).
    std::string ball_mover(int id, int w) {
        const int h = w * 3 / 4;
        return "<div id=\"b" + std::to_string(id) + "\" style=\"display:none;position:absolute;width:" + std::to_string(w) + "dp;height:" + std::to_string(h) +
               "dp;margin-left:-" + std::to_string(w / 2) + "dp;margin-top:-" + std::to_string(h / 2) + "dp;\">" + football_at(w / 2, h / 2, w) + "</div>";
    }

    // Who plays a side: P1-P4, or CPU.
    std::string side_player(int side) {
        for (int port = 0; port < 4; port++) if (blitz_port_side(port) == side) return "P" + std::to_string(port + 1);
        return "CPU";
    }

    // The score across the top (mockup header()): each side's logo, letters, points; the quarter and clock between. ball: the
    // side with possession, -1 none (before the kickoff, halftime).
    std::string fin_header(const MU& u, const LiveState& live, int ball, const char* period) {
        std::string o = mframe(u, 20, 18, 1240, 156, true);
        for (int i = 0; i < 2; i++) {
            const float v = i ? 1280.0f : 0.0f, k = i ? -1.0f : 1.0f;
            const bool owns = ball == i;
            const char* ink = owns ? yellow : fin_white;
            const std::string color = team_color(i);  // under each half, as on the score bugs
            o += mbox(u, i ? 813.0f : 48.0f, 163, 419, 7, "background-color:" + (color.empty() ? std::string("#4a5a76") : color) + ";");
            const std::string logo = team_logo(i);
            if (!logo.empty()) {
                const float aspect = team_logo_aspect(i);
                int lh = MU::y(96), lw = (int)((float)lh * aspect);
                if (lw > u.x(118)) { lw = u.x(118); lh = (int)((float)lw / aspect); }
                o += "<img src=\"" + logo + "\" style=\"position:absolute;left:" + std::to_string(u.x(v + 76 * k) - lw / 2) + "dp;top:" + std::to_string(MU::y(91) - lh / 2) +
                     "dp;width:" + std::to_string(lw) + "dp;height:" + std::to_string(lh) + "dp;\"/>";
            }
            o += mtext(u, v + 184 * k, 78, 116, 62, ink, true, live.team[i]);
            if (owns) o += football_at(u.x(v + 184 * k), MU::y(133), std::min(u.x(54), 60));
            else o += mtext(u, v + 181 * k, 132, 110, 24, steel, false, side_player(i));
            o += mtext(u, v + 335 * k, 94, 160, 134, ink, true, std::to_string(live.points[i]));
        }
        o += mframe(u, 640 - 169, 29, 338, 134, false, "#020712");
        o += mtext(u, 640, 65, 300, 32, cyan, true, period);
        o += mtext(u, 640, 123, 300, 76, fin_white, true, clock_of(live.clock_seconds));
        return o;
    }

    const char* period_words(int q) {
        static const char* names[] = {"1st quarter", "2nd quarter", "3rd quarter", "4th quarter", "Overtime", "2nd overtime", "3rd overtime"};
        return names[std::clamp(q, 0, 6)];
    }

    // The row under the score: the style's name, whose moment this is, and a tag (PLAY SELECT, LIVE, ...).
    std::string fin_id_row(const MU& u, const char* name, const std::string& context, const std::string& tag, bool red) {
        std::string o = mtext(u, 24, 219, 210, 46, cyan, true, name, "left");
        o += mbox(u, 244, 200, 3, 37, std::string("background-color:") + fin_edge + ";");
        o += mtext(u, 270, 219, 770, 33, fin_white, true, context, "left");
        if (!tag.empty()) {
            o += mbox(u, 1058, 197, 199, 42, std::string("background-color:") + (red ? fin_red : "#020712") + ";border-width:2dp;border-color:" + (red ? fin_red : cyan) + ";border-radius:5dp;");
            o += mtext(u, 1157.5f, 218, 180, 28, red ? fin_white : cyan, true, tag);
        }
        return o;
    }

    // The footer: four big buttons, REPLAY, SETTINGS, SCREENS, STYLE (the mockups' three, and SCREENS: the team's, 2026-11-27).
    // ds_tap has their places (fin_footer_hit).
    constexpr float fin_foot_y = 838.0f, fin_foot_h = 104.0f, fin_foot_w = 301.0f, fin_foot_gap = 12.0f;
    std::string fin_footer(const MU& u) {
        static const char* words[4] = {"Replay", "Settings", "Screens", "Style"};
        std::string o;
        for (int i = 0; i < 4; i++) {
            const float x = 20.0f + (float)i * (fin_foot_w + fin_foot_gap);
            o += mframe(u, x, fin_foot_y, fin_foot_w, fin_foot_h, false, fin_panel2);
            o += mbox(u, x + 18, fin_foot_y + 5, fin_foot_w - 36, 2, "background-color:#59728c;");
            o += mtext(u, x + fin_foot_w / 2, fin_foot_y + 52, fin_foot_w - 30, 46, i == 3 ? cyan : i == 0 ? yellow : fin_white, true, words[i]);
        }
        return o;
    }

    std::string board_footer(int full) { return fin_footer(MU(full)); }

    // Which footer button a tap at (ux, uy), board units, is on: 1 REPLAY, 2 SETTINGS, 3 SCREENS, 4 STYLE; 0 none, -1 the
    // footer's row between them.
    int fin_footer_hit(float ux, float uy, int full) {
        const MU u(full);
        if (uy < (float)MU::y(fin_foot_y) || uy > (float)MU::y(fin_foot_y + fin_foot_h) + 8.0f) return 0;
        for (int i = 0; i < 4; i++) {
            const float x = 20.0f + (float)i * (fin_foot_w + fin_foot_gap);
            if (ux >= (float)u.x(x) - 6.0f && ux <= (float)u.x(x + fin_foot_w) + 6.0f) return i + 1;
        }
        return -1;
    }

    // Three tiles across (mockup triplet()): a label and a value each.
    struct Tile { std::string label, value; const char* ink = "#ffffff"; };
    std::string fin_tiles(const MU& u, const std::array<Tile, 3>& t, float top = 670.0f, float h = 145.0f) {
        std::string o;
        for (int i = 0; i < 3; i++) {
            const float x = 20.0f + 418.0f * (float)i;
            o += mframe(u, x, top, 404, h, false, fin_panel2);
            o += mtext(u, x + 202, top + h * 0.245f, 374, 25, steel, false, t[(size_t)i].label);
            o += mtext(u, x + 202, top + h * 0.67f, 365, (float)(int)(h * 0.51f), t[(size_t)i].ink, true, t[(size_t)i].value);
        }
        return o;
    }

    // ---- What the three read of a play: the tracker (map_snapshot, as Coach's Map reads it) -------------------------------
    // One down at a time: the line, the snap, the ball's carrier through the play, the whistle. Positions in yards from the snap
    // offense's own goal line (u) and across from the field's middle (v, + to the offense's right).
    struct PlayTrack {
        int spot = -1, marker = 0, kind = -1, offense = -1;  // the down at the line
        float dir = 0.0f;               // the offense's way along the game's x; 0 not known
        int phase = 0;
        bool whistled = false;
        bool snapped = false;           // this down's snap was seen
        int snap_spot = 0, snap_marker = 0, snap_kind = 0, snap_offense = 0;
        float snap_dir = 1.0f;
        std::string snap_situation;
        float ball_u = -1.0f;           // the ball's carrier now (or last seen), -1 none yet
        bool ret = false;               // the other side has it: a return (a kickoff's, a punt's, an interception's)
        float catch_u = -1.0f;          // where it changed hands: not read yet (always -1, see the return log line)
        int plays_before = 0;           // plays_ended at its snap: more since, and its result is in
        bool incomplete = false;        // whistled dead as an incomplete pass (the game's result word)
        bool frozen = false;            // the whistle's been seen (the last play's copy taken)
        std::vector<std::array<float, 2>> path;                    // the ball's carrier, every 100 ms
        std::array<std::vector<std::array<float, 2>>, 3> routes;  // player 1's three targets, every 100 ms
        std::array<std::array<float, 2>, 14> pos{};
        std::array<std::array<std::array<float, 2>, 2>, 14> trail{};  // each player's last two spots, 200 ms apart
        int trail_n = 0;
        int64_t sampled_at = 0, trail_at = 0;
        std::array<int, 3> targets{-1, -1, -1};
        std::array<std::string, 3> glyphs;
        bool p1_throws = false, p1_offense_presnap = false;
        int owner = -1;
        float half = 12.0f;             // yards across shown either side of the middle (All 14); only grows in a down
        // A kickoff's kicking side from where the players stand (-1 not known): its seven in one line across, the receivers
        // spread deep. The game's offense isn't that until the kick after a safety (Mac, 2026-12-24: the free kick by
        // side 0 read side 1, the side that scored, at the line), so the boards had the kick and the return backwards.
        int kick_side = -1;
        int kick_count = -1;            // blitz_kickoff_seen()'s count at the snap: the kick's hook fires after it
        int kick_logged = 0;
        bool have = false;              // map_snapshot answered this tick
    };
    PlayTrack trk, last_play;           // the down now; the last one whistled (All 14 freezes it)
    bool last_play_on = false;
    int clock_most = 0;                 // the longest clock seen: a quarter's length (halftime, the kickoff)

    float trk_u(float dir, float x) { return (dir * x + 390.0f) / 7.8f; }

    float trk_v(float dir, float z) { return dir * z / 7.8f; }

    LoadedSnap held;                    // the snap of the play a load came back in the middle of, until it's over

    // The game's word on the play just whistled dead (its result, 5: an incomplete pass; companion_log.cpp).
    int game_result() {
        uint8_t* rdram = blitz::monitor_rdram();
        return rdram == nullptr ? 0 : MEM_W(0, (gpr)(int32_t)0x802EA514);
    }
    bool play_incomplete() { return game_result() == 5; }

    void update_track(const LiveState& now, bool picking) {
        LiveState live = now;
        clock_most = std::max(clock_most, live.clock_seconds);
        if (live.kind != 1) kicks_before_this_kickoff = blitz_kickoff_seen(nullptr);
        blitz::MapSnapshot m;
        {
            std::lock_guard lock{loaded_mutex};
            if (loaded_snap.fresh) {
                loaded_snap.fresh = false;
                held = loaded_snap;
                trk = PlayTrack{};
                last_play = PlayTrack{};
                last_play_on = false;
            }
        }
        trk.have = blitz::map_snapshot(m);
        if (!trk.have) return;
        const bool hold = held.held && m.phase == 2 && !picking && !trk.snapped;
        if (hold) {
            live.offense = held.side;
            live.spot = held.spot;
            live.marker = held.marker;
            live.kind = 0;
            snprintf(live.situation, sizeof(live.situation), "%s", held.situation.c_str());
        }
        if (picking || m.phase == 1 || trk.frozen) held.held = false;
        const int off = live.offense & 1;
        const bool same_down = trk.spot == live.spot && trk.marker == live.marker && trk.kind == live.kind && trk.offense == off;
        // A new down: the game has confirmed the next one. A play in progress keeps its snap, whatever the game says meanwhile.
        // Back at the line after a snap is a new down too, the same spot or not: after an incomplete pass the strip kept the dead
        // play through the next down, and that down wasn't followed at all (the team's Duo, 2026-12-24).
        if ((!same_down && (!trk.snapped || trk.frozen || picking || m.phase == 1)) || (trk.snapped && m.phase == 1)) {
            trk = PlayTrack{};
            trk.have = true;
            trk.spot = live.spot;
            trk.marker = live.marker;
            trk.kind = live.kind;
            trk.offense = off;
        }
        trk.phase = m.phase;
        trk.whistled = m.whistled;
        // Which way the offense goes: at the line from its quarterback (receiver_targets.cpp), else from where the sides stand.
        if (m.phase == 1 || trk.dir == 0.0f || (live.kind == 1 && !trk.snapped)) {
            float mean[2] = {0.0f, 0.0f};
            for (int i = 0; i < 14; i++) mean[i / 7] += m.x[(size_t)i] / 7.0f;
            float dir = 0.0f;
            if (live.kind == 1) {  // a kickoff: toward the receivers
                if (!trk.snapped) {
                    if (trk.kick_logged == 0) {
                        trk.kick_logged = 1;
                        fprintf(stderr, "[companion] kickoff at the line: the game's offense %d, spot %d, phase %d\n", off, live.spot, m.phase);
                    }
                    // Once the kick's hook has fired for this kickoff, its side is the kicker (the game's offense is the
                    // receivers by then, Mac 2026-12-24); before, the game's offense is.
                    int side = -1;
                    const int count = blitz_kickoff_seen(&side);
                    const int was = trk.kick_side;
                    if (count != kicks_before_this_kickoff && side >= 0) trk.kick_side = side;
                    if (trk.kick_side >= 0 && trk.kick_side != was && trk.kick_side != off)
                        fprintf(stderr, "[companion] kickoff: the kick says side %d kicks; the game's offense reads %d\n", trk.kick_side, off);
                }
                const int k = trk.kick_side >= 0 ? trk.kick_side : off;
                dir = mean[k ^ 1] >= mean[k] ? 1.0f : -1.0f;
            }
            else if (m.downfield != 0.0f && !hold) dir = m.downfield;
            else {
                const float los = (float)live.spot * 7.8f - 390.0f;
                dir = std::fabs(los - mean[off]) <= std::fabs(-los - mean[off]) ? 1.0f : -1.0f;
            }
            if (!trk.snapped) trk.dir = dir;
        }
        const bool live_now = m.phase == 2 && !m.whistled;
        if (live_now && !trk.snapped) {
            trk.snapped = true;
            trk.plays_before = plays_ended.load();
            trk.snap_spot = trk.spot;
            trk.snap_marker = trk.marker;
            trk.snap_kind = trk.kind;
            trk.snap_offense = trk.offense;
            if (trk.kind == 1 && trk.kick_side >= 0 && trk.kick_side != trk.offense) {
                // The game's spot is from the other side's goal then.
                trk.snap_offense = trk.kick_side;
                trk.snap_spot = 100 - trk.spot;  // the game's spot is the receivers' then (a free kick after a safety: their 40)
                fprintf(stderr, "[companion] kickoff snap: side %d kicks from its %d (the game's spot %d for side %d)\n", trk.snap_offense, trk.snap_spot, trk.spot, trk.offense);
            }
            trk.snap_dir = trk.dir == 0.0f ? 1.0f : trk.dir;
            trk.snap_situation = live.situation;
            if (trk.kind == 1 && getenv("BLITZ_DS_MAP_LOG") != nullptr) {
                std::string xs;
                for (int i = 0; i < 14; i++) xs += (i == 7 ? " |" : "") + std::string(" ") + std::to_string((int)std::lround((m.x[(size_t)i] + 390.0f) / 7.8f));
                fprintf(stderr, "[companion] kickoff snap: the game's spot %d for side %d, kicker %d; players' yards from the field's left end:%s\n", live.spot, live.offense & 1, trk.snap_offense, xs.c_str());
            }
        }
        if (trk.snapped && trk.snap_kind == 1) {
            // The kick's own word on who kicked (onside_assist.cpp's hook, as the kick's decided): if the board had the other
            // side, turn the play around (the yards are the other side's then).
            int side = -1;
            const int count = blitz_kickoff_seen(&side);
            if (trk.kick_count < 0) trk.kick_count = count;
            else if (count != trk.kick_count) {
                trk.kick_count = count;
                if (side >= 0 && side != trk.snap_offense && !trk.ret) {
                    fprintf(stderr, "[companion] kickoff: the kick says side %d kicked; the board had side %d (turned around)\n", side, trk.snap_offense);
                    trk.snap_offense = side;
                    trk.snap_dir = -trk.snap_dir;
                    trk.snap_spot = 100 - trk.snap_spot;
                    trk.path.clear();
                }
            }
        }
        const float dir = trk.snapped ? trk.snap_dir : (trk.dir == 0.0f ? 1.0f : trk.dir);
        for (int i = 0; i < 14; i++) trk.pos[(size_t)i] = {trk_u(dir, m.x[(size_t)i]), trk_v(dir, m.z[(size_t)i])};
        // A kickoff's ball isn't followed: the game's owner record stays the kicking side's man the whole way (Mac,
        // 2026-12-24: record 3 from the kick to the whistle of a 40 yard return by the other side). So no carrier, no
        // return and no path on a kickoff; the boards say what the game says once it's over.
        const bool kick_play = (trk.snapped ? trk.snap_kind : live.kind) == 1;
        trk.owner = kick_play ? -1 : m.owner;
        if (kick_play) trk.ball_u = -1.0f;
        else if (m.owner >= 0 && m.owner < 14) trk.ball_u = trk.pos[(size_t)m.owner][0];
        else if (!trk.snapped) trk.ball_u = (float)trk.spot;
        trk.p1_throws = m.p1_throws;
        trk.p1_offense_presnap = m.p1_offense_presnap;
        if (live_now || m.phase == 1) {
            trk.targets = m.targets;
            trk.glyphs = m.glyphs;
        }
        float most = 0.0f;
        for (int i = 0; i < 14; i++) most = std::max(most, std::fabs(trk.pos[(size_t)i][1]));
        trk.half = std::max(trk.half, std::clamp(std::ceil((most + 3.0f) / 3.0f) * 3.0f, 12.0f, 27.0f));
        if (live_now && trk.snap_kind == 1 && getenv("BLITZ_DS_MAP_LOG") != nullptr) {
            static int64_t kick_log_at = 0;
            const int64_t t = now_ms();
            if (t - kick_log_at >= 250) {
                kick_log_at = t;
                fprintf(stderr, "[companion] kick: owner %d (side %d) at %.1f, game offense %d\n", m.owner, m.owner >= 0 ? m.owner / 7 : -1, trk.ball_u, m.offense);
            }
        }
        if (live_now) {
            // A return: the ball's with the side that didn't snap it. Where that began is the first spot it was seen there.
            if (!kick_play && m.owner >= 0 && m.owner < 14 && m.owner / 7 != trk.snap_offense && !trk.ret) {
                trk.ret = true;
                // Not kept as the catch: on the Mac's first kickoff (2026-12-24) the owner changed at the receivers' 20 and the
                // whistle read their 13.5, where the game said a 1 yard return to the 8 (the owner seems to change while the
                // kick's in the air). So no "caught at" and no return yards (README fallback): the boards say Return and show
                // the carrier, and the result words come from the game's next spot (kickoff_words). catch_u stays -1.
                fprintf(stderr, "[companion] return: the other side has it at %.1f (snap at %d, kind %d)\n", trk.ball_u, trk.snap_spot, trk.snap_kind);
            }
            const int64_t t = now_ms();
            if (t - trk.sampled_at >= 100) {
                trk.sampled_at = t;
                if (!kick_play && m.owner >= 0 && m.owner < 14 && trk.path.size() < 160) trk.path.push_back(trk.pos[(size_t)m.owner]);
                for (int k = 0; k < 3; k++) {
                    const int r = trk.targets[(size_t)k];
                    if (r >= 0 && r < 14 && trk.routes[(size_t)k].size() < 100) trk.routes[(size_t)k].push_back(trk.pos[(size_t)r]);
                }
            }
            if (t - trk.trail_at >= 200) {
                trk.trail_at = t;
                for (int i = 0; i < 14; i++) {
                    trk.trail[(size_t)i][1] = trk.trail[(size_t)i][0];
                    trk.trail[(size_t)i][0] = trk.pos[(size_t)i];
                }
                trk.trail_n = std::min(2, trk.trail_n + 1);
            }
        }
        // Live again after what looked like the whistle: the play goes on, so the last play's copy waits for its real end.
        if (trk.frozen && live_now) {
            trk.frozen = false;
            fprintf(stderr, "[companion] live again after the whistle: ball at %.1f\n", trk.ball_u);
        }
        // An incomplete pass goes back to the line, wherever the ball came down. Only until the play's result is in: the game's word
        // can read 5 again as the next down is set up.
        if (trk.snapped && trk.snap_kind == 0 && !live_now && !trk.incomplete && plays_ended.load() == trk.plays_before && play_incomplete()) {
            trk.incomplete = true;
            last_play.incomplete = last_play.incomplete || trk.frozen;
        }
        if (trk.incomplete) trk.ball_u = (float)trk.snap_spot;
        if (trk.snapped && !trk.frozen && (m.whistled || m.phase != 2)) {
            trk.frozen = true;
            if (getenv("BLITZ_DS_MAP_LOG") != nullptr) fprintf(stderr, "[companion] whistle at %lld ms, result %d\n", (long long)now_ms(), game_result());
            last_play = trk;
            last_play_on = true;
            fprintf(stderr, "[companion] whistle: ball at %.1f (snap at %d)%s%s\n", trk.ball_u, trk.snap_spot, trk.ret ? ", returned" : "", trk.incomplete ? ", incomplete" : "");
        }
    }

    // The moment, as the three boards see it.
    struct Moment {
        bool picking = false, presnap = false, live = false, after = false, in_play = false;
        bool kickoff = false, extra = false, ret = false, pregame = false, halftime = false, over = false;
        int me = 0;        // player 1's side
        int att = 0;       // the side going right: the offense, or a kickoff's receivers
        int kick = -1;     // a kickoff's kicking side
        int off = 0;       // the down's offense (a kickoff's kicking side)
        int kind = 0;
        bool flip = false;  // the board's yards are the receivers' (a kickoff): 100 - u
        std::string situation;  // the down this is about
        int ball = -1;      // the header's possession: -1 none (before the game, halftime, a kick in the air)
        int spot = 0;       // the down's spot in `off`'s yards
    };

    // Who kicks the coming kickoff (drive_mutex). The game's offense isn't reliable before the kick (after an extra point it
    // reads the receivers, after a safety the side that scored, Mac 2026-12-24), so: the kick's hook once it's fired for this
    // kickoff, else the rule (the side that scored kicks; after a safety the side scored on), else the game's offense.
    int kicker_guess(const LiveState& live) {
        if (trk.have && trk.kind == 1 && trk.kick_side >= 0) return trk.kick_side;
        for (size_t i = game_plays.size(); i > 0; i--) {
            const GamePlay& g = game_plays[i - 1];
            if (g.snap_kind == 4) continue;  // the try after the score
            if (g.snap_kind != 0) break;     // a kickoff since: no rule to go by
            const int s = g.scored[0] > 0 ? 0 : g.scored[1] > 0 ? 1 : -1;
            if (s < 0) break;
            return g.safety ? s ^ 1 : s;
        }
        return live.offense & 1;
    }

    Moment fin_moment(const LiveState& live, bool picking) {
        Moment mo;
        mo.picking = picking;
        mo.me = p1_side();
        // Once the game has said what a play came to, the boards are about the next down: its spot, and what the play gained.
        // Till then (the whistle just gone) they hold the play.
        const bool snapped = trk.have && trk.snapped;
        const bool settled = snapped && trk.plays_before != plays_ended.load();
        mo.in_play = snapped && !settled;
        mo.live = mo.in_play && trk.phase == 2 && !trk.whistled;
        mo.after = snapped && !mo.live;
        mo.presnap = !picking && !mo.in_play && trk.have && trk.phase == 1;
        mo.kind = mo.in_play ? trk.snap_kind : live.kind;
        const bool kick_fixed = !mo.in_play && live.kind == 1 && kicker_guess(live) != (live.offense & 1);
        mo.off = mo.in_play ? trk.snap_offense : kick_fixed ? kicker_guess(live) : (live.offense & 1);
        mo.spot = mo.in_play ? trk.snap_spot : kick_fixed ? 100 - live.spot : live.spot;
        // Until the game has set the kick up its spot is still the last play's (a field goal's 89, Mac 2026-12-24): the kicking
        // spot is the receivers' 40.
        if (!mo.in_play && live.kind == 1 && live.spot != 40 && live.spot != 60) mo.spot = 60;
        mo.situation = mo.in_play && !trk.snap_situation.empty() ? trk.snap_situation : std::string(live.situation);
        mo.kickoff = mo.kind == 1;
        mo.extra = mo.kind == 4;
        mo.kick = mo.kickoff ? mo.off : -1;
        mo.att = mo.kickoff ? mo.off ^ 1 : mo.off;
        mo.flip = mo.kickoff;
        mo.ret = mo.in_play && trk.ret;
        const bool full_clock = clock_most > 0 && live.clock_seconds >= clock_most - 1;
        bool scrimmage_seen = false;
        for (const GamePlay& g : game_plays) scrimmage_seen = scrimmage_seen || g.snap_kind == 0;
        mo.pregame = !mo.in_play && live.kind == 1 && live.quarter == 0 && live.points[0] == 0 && live.points[1] == 0 && full_clock && !scrimmage_seen;
        mo.halftime = !mo.in_play && live.kind == 1 && live.quarter == 2 && full_clock;
        mo.over = !mo.in_play && game_over(live);
        mo.ball = mo.pregame || mo.halftime || mo.over ? -1 : mo.ret ? (mo.off ^ 1) : mo.kickoff ? -1 : mo.off;
        return mo;
    }

    // Yards on the board's frame: the offense's, or (a kickoff) the receivers'.
    float fin_u(const Moment& mo, float u) { return mo.flip ? 100.0f - u : u; }

    // A spot (yards from `side`'s own goal) as the mockups say it: "MTN 33", "THE 50".
    std::string fin_spot(float u, int side) { return spot_words(std::clamp((int)std::lround(u), 0, 100), side & 1); }

    std::string yards_words(int n) { return n == 1 || n == -1 ? std::to_string(std::abs(n)) + " yard" : std::to_string(std::abs(n)) + " yds"; }
    std::string signed_yds(int n) { return n == 0 ? std::string("No gain") : (n > 0 ? "+" : "-") + std::to_string(std::abs(n)) + " yds"; }

    // A play's gain, as the tiles say it: "+5 YDS", "NO GAIN", "TD", "—".
    std::string gain_text(const GamePlay& g) {
        if (g.touchdown) return "TD";
        if (g.incomplete) return "Incomplete";
        if (g.has_gain) return signed_yds(g.gain);
        if (g.field_goal) return "Field goal";
        if (g.missed_kick) return "No good";
        if (g.safety) return "Safety";
        if (g.punt) return "Punt";
        if (g.turnover) return "Turnover";
        if (g.downs) return "On downs";
        return "\xE2\x80\x94";
    }
    const char* gain_tint(const GamePlay& g) { return g.touchdown || (g.has_gain && g.gain > 0) ? yellow : g.has_gain && g.gain < 0 ? orange : fin_white; }

    // The lead, from `me`'s side: {label, value, ink}.
    Tile lead_tile(const LiveState& live, int me) {
        const int d = live.points[me] - live.points[me ^ 1];
        if (d == 0) return {"Score", "Tied", fin_white};
        return {std::string(live.team[me]) + (d > 0 ? " leads" : " trails"), "By " + std::to_string(std::abs(d)), d > 0 ? cyan : fin_white};
    }
    // What the score would be if `side` scored `pts`, from `me`'s side.
    Tile if_tile(const LiveState& live, int side, int pts, const char* what, int me) {
        const int a = live.points[side] + pts, b = live.points[side ^ 1];
        const int lead_side = a > b ? side : side ^ 1;
        const std::string label = std::string("If ") + live.team[side] + " " + what;
        if (a == b) return {label, "Tied", fin_white};
        return {label, std::string(live.team[lead_side]) + " by " + std::to_string(std::abs(a - b)), lead_side == me ? cyan : orange};
    }
    // What `side` needs to go ahead: {label, value, ink}. A field goal 3, a touchdown 6 before the try (every rule set loaded).
    Tile needs_tile(const LiveState& live, int side) {
        const int d = live.points[side ^ 1] - live.points[side];
        if (d < 0) return {std::string(live.team[side]) + " leads", "By " + std::to_string(-d), cyan};
        const char* v = d == 0 ? "Any score" : d <= 2 ? "A FG" : d == 3 ? "FG ties" : d <= 6 ? "A TD" : d <= 8 ? "TD + try" : d <= 16 ? "2 scores" : "3 scores";
        return {std::string(live.team[side]) + " needs", v, orange};
    }

    // The next snap's to-go: marker - spot; 100 or more: goal.
    Tile convert_tile(int spot, int marker, int off, bool as_spot) {
        if (marker >= 100) return {"To end zone", yards_words(100 - spot), orange};
        if (as_spot) return {"Line to gain", fin_spot((float)marker, off), orange};
        return {"To convert", yards_words(marker - spot), orange};
    }

    // The trailing plays of one side's drive in game_plays (drive_mutex): the scrimmage snaps since it last got the ball.
    // skip_try: step over an extra point at the end first (a scoring drive).
    std::vector<const GamePlay*> drive_run(int side, bool skip_try) {
        std::vector<const GamePlay*> run;
        size_t i = game_plays.size();
        if (skip_try) while (i > 0 && game_plays[i - 1].snap_kind == 4) i--;
        while (i > 0) {
            const GamePlay& g = game_plays[i - 1];
            if (g.snap_kind != 0 || (g.side & 1) != side) break;
            run.insert(run.begin(), &g);
            i--;
            if (run.size() > 1 && (g.turnover || g.punt || g.downs || g.missed_kick)) { run.erase(run.begin()); break; }  // it ended an earlier drive
        }
        return run;
    }
    int run_yards(const std::vector<const GamePlay*>& run) {
        int y = 0;
        for (const GamePlay* g : run) if (g->has_gain) y += g->gain;
        return y;
    }

    // The scoring play the board holds through the try and the kickoff (until the return ends); -1 none.
    int score_hold_index(const LiveState& live, const Moment& mo) {
        if (game_plays.empty()) return -1;
        const bool kick_or_try_next = (!mo.in_play && (live.kind == 1 || live.kind == 4)) || (mo.in_play && mo.extra) || (mo.in_play && mo.kickoff && mo.live);
        if (!kick_or_try_next) return -1;
        int i = (int)game_plays.size() - 1;
        while (i >= 0 && game_plays[(size_t)i].snap_kind == 4) i--;
        if (i < 0) return -1;
        const GamePlay& g = game_plays[(size_t)i];
        if (g.scored[0] + g.scored[1] < 2) return -1;
        return i;
    }

    // The words for how a play went, for a headline: "FIRST DOWN", "ONE YARD SHORT", "55-YARD GAIN".
    std::string result_headline(const GamePlay& g, const LiveState& live) {
        if (g.snap_kind == 1) return "Kickoff";
        if (g.snap_kind == 4) return g.scored[0] + g.scored[1] > 0 ? "Try good" : "Try no good";
        if (g.touchdown) return "Touchdown";
        if (g.defense_td) return "Touchdown";
        if (g.field_goal) return "Field goal";
        if (g.safety) return "Safety";
        if (g.turnover) return "Turnover";
        if (g.punt) return "Punt";
        if (g.missed_kick) return "No good";
        if (g.downs) return "Stopped on downs";
        if (g.first_down) return "First down";
        const int gain = g.has_gain ? g.gain : 0;
        const int to_go = live.marker - live.spot;
        const int next_down = down_of(live.situation);
        if ((live.offense & 1) == (g.side & 1) && live.kind == 0 && next_down >= 2 && live.marker < 100 && to_go >= 1 && to_go <= 3) {
            static const char* words[] = {"", "One yard short", "Two yards short", "Three yards short"};
            return words[to_go];
        }
        if (g.incomplete) return "Incomplete";
        if (gain >= 15) return std::to_string(gain) + "-yard gain";
        if (gain > 0) return "Gain of " + std::to_string(gain);
        if (gain < 0) return "Loss of " + std::to_string(-gain);
        return "No gain";
    }

    std::string ordinal_down(int d) {
        static const char* names[] = {"", "First down", "Second down", "Third down", "Fourth down"};
        return names[std::clamp(d, 0, 4)];
    }

    // "4th & 1 at the MTN 33" for the next snap.
    std::string next_down_words(const LiveState& live) {
        if (live.kind == 1) return std::string(live.team[kicker_guess(live) ^ 1]) + " receives the kickoff";
        if (live.kind == 4) return std::string(live.team[live.offense & 1]) + " tries the extra point";
        const std::string where = where_part(live.situation);
        return down_part(live.situation) + (where.empty() ? "" : " at the " + spot_words(where, live.offense & 1));
    }

    // ---- Chains (mockup chains()): the down huge, the chains strip, three numbers --------------------------------------------
    // The strip runs from the snap (or the prior snap, at play select) to the ball, the line to gain in orange. In a play the ball
    // and the bar move by id (b0 the ball; b1, b2 the bar ahead of the snap and behind it, each in a box that clips it), so the
    // document's parsed again only when the numbers change.
    struct StripView { float u0 = 0, len = 12; int left = 0, width = 0, top = 0, height = 0; float from = -1; float ball = -1; };
    StripView chains_strip;  // the strip as last laid out, for the movers

    int strip_step(float len) { return len <= 12.5f ? 1 : len <= 24.5f ? 2 : len <= 50.5f ? 5 : 10; }

    // A window `len` yards long holding every one of these yards, two yards spare at each end where it can.
    void fit_window(StripView& s, std::initializer_list<float> yards, float least) {
        float lo = 1e9f, hi = -1e9f;
        for (float y : yards) {
            if (y < 0.0f) continue;
            lo = std::min(lo, y);
            hi = std::max(hi, y);
        }
        if (hi < lo) { lo = 20.0f; hi = 30.0f; }
        const float span = hi - lo + 4.0f;
        static const float lens[] = {12, 20, 30, 40, 50, 100};
        s.len = 100;
        for (float l : lens) if (l >= std::max(span, least)) { s.len = l; break; }
        s.u0 = std::clamp(std::floor((lo + hi) * 0.5f - s.len * 0.5f), 0.0f, 100.0f - s.len);
    }

    // The top every style has: the score, then the style's name, whose moment it is and the tag. down: the down and the spot too,
    // for a board that doesn't always show them. note: after it all.
    std::string fin_top(const MU& u, const LiveState& live, const Moment& mo, const char* name, bool down = false, const char* note = "") {
        std::string c;
        if (mo.pregame) c = std::string(live.team[0]) + " vs " + live.team[1];
        else if (mo.halftime) c = "Halftime";
        else if (mo.over) c = winner(live) + " wins";
        else if (mo.kickoff) c = std::string(live.team[mo.kick]) + " kick coverage  /  " + live.team[mo.kick ^ 1] + " return";
        else if (mo.extra) c = std::string(live.team[mo.off]) + " extra point";
        else {
            c = std::string(live.team[mo.me]) + (mo.off == mo.me ? " offense" : " defense");
            if (down) c += "  /  " + down_part(mo.situation) + "  /  " + fin_spot((float)mo.spot, mo.off);
        }
        if (mo.halftime || mo.over) c += note;
        return fin_header(u, live, mo.ball, mo.over ? "Final" : mo.halftime ? "Halftime" : period_words(live.quarter)) +
               fin_id_row(u, name, c, mo.live ? "Live" : mo.picking ? "Play select" : mo.after ? "Whistle" : mo.over ? "Final" : mo.halftime ? "Halftime" : "Pre-snap", mo.live);
    }

    std::string panel_chains(int full, const LiveState& live, bool picking, bool movers_ok, std::vector<recompui::DsMover>& movers) {
        std::lock_guard lock{drive_mutex};
        const Moment mo = fin_moment(live, picking);
        const MU u(full);
        std::string o = ground_around(full, Hole{});
        o += fin_top(u, live, mo, "Chains");
        const int me = mo.me, att = mo.att;

        // The hero: the down, or the return's yards.
        const GamePlay* last = game_plays.empty() ? nullptr : &game_plays.back();
        std::string big, right_label, right_value;
        const float snap_u = (float)mo.spot;
        const int marker = mo.in_play ? trk.snap_marker : live.marker;
        float ball_u = mo.in_play && trk.ball_u >= 0.0f ? trk.ball_u : (float)mo.spot;
        // Text that follows the ball changes four times a second at most (a new document each time).
        static int64_t text_at_ms = 0;
        static float ball_text_u = -1.0f;
        if (!mo.live || now_ms() - text_at_ms >= 250 || ball_text_u < 0.0f) {
            text_at_ms = now_ms();
            ball_text_u = ball_u;
        }
        const float shown_u = mo.live ? ball_text_u : ball_u;
        const int ret_side = mo.off ^ 1;
        if (mo.pregame) { big = "Kickoff"; right_label = "Receiving"; right_value = live.team[(live.offense & 1) ^ 1]; }
        else if (mo.over) { big = "Final"; right_label = "Winner"; right_value = winner(live); }
        else if (mo.halftime) { big = "Halftime"; right_label = "Gets the 2nd half"; right_value = live.team[(live.offense & 1) ^ 1]; }
        else if (mo.ret) {
            // The returner's yards: from where it changed hands, in his way (the snap offense's yards run the other way).
            const int yds = (int)std::lround(trk.catch_u - shown_u);
            big = trk.catch_u >= 0.0f ? signed_yds(yds) : "Return";
            right_label = "Returner at";
            right_value = fin_spot(100.0f - shown_u, ret_side);
        }
        else if (mo.kickoff) { big = "Kickoff"; right_label = "Receiving"; right_value = live.team[mo.off ^ 1]; }
        else if (mo.extra) { big = "Extra point"; right_label = "Try"; right_value = live.team[mo.off]; }
        else {
            big = down_part(mo.situation);
            right_label = "Spot";
            right_value = fin_spot(mo.in_play ? shown_u : (float)mo.spot, mo.off);
        }
        o += mframe(u, 20, 262, 1240, 186, true);
        o += mtext(u, 415, 355, 698, 149, yellow, true, big);
        o += mbox(u, 815, 285, 3, 139, std::string("background-color:") + fin_edge + ";");
        o += mtext(u, 1034, 308, 344, 27, cyan, false, right_label);
        o += mtext(u, 1034, 387, 352, 80, fin_white, true, right_value);

        // The strip (or, at halftime, the score by quarter in its place).
        const float sb = 466, sv = 186;
        if (mo.halftime) {
            o += mframe(u, 20, sb, 1240, sv, true);
            uint8_t* rdram = blitz::monitor_rdram();
            const int periods = std::max(4, live.quarter + 1);
            const float col = 900.0f / (float)(periods + 1);
            for (int p = 0; p <= periods; p++) {
                const float cx = 320.0f + col * ((float)p + 0.5f);
                o += mtext(u, cx, sb + 34, col, 25, steel, false, p == periods ? std::string("T") : p < 4 ? "Q" + std::to_string(p + 1) : std::string("OT"));
                for (int s = 0; s < 2; s++) {
                    int v = live.points[s];
                    if (p < periods && rdram != nullptr) v = MEM_W(0, (gpr)(int32_t)(0x802EA43Cu + (uint32_t)s * 0x1C + (uint32_t)std::min(p, 6) * 4));
                    const bool later = p < periods && p > live.quarter;
                    o += mtext(u, cx, sb + 88 + 62 * s, col, 54, later ? "#26324d" : p == periods ? yellow : fin_white, true, later ? std::string("\xE2\x80\x94") : std::to_string(v));
                }
            }
            for (int s = 0; s < 2; s++) o += mtext(u, 60, sb + 88 + 62 * s, 220, 54, s == me ? yellow : fin_white, true, live.team[s], "left");
        }
        else {
            // The yards in the board's way (a kickoff: the receivers'), the window holding what this moment has.
            float from = -1.0f;      // the blue line
            std::string from_word;
            float target = -1.0f;    // the orange line
            std::string target_word;
            if (mo.kickoff) {
                from = 100.0f - (float)mo.spot;  // the tee, in the receivers' yards
                from_word = "Kick";
            }
            else if (mo.in_play && mo.ret && trk.catch_u >= 0.0f) { from = trk.catch_u; from_word = "Catch"; }
            else if (mo.in_play) {
                from = snap_u; from_word = "Snap";
                if (!mo.ret) { target = marker >= 100 ? 100.0f : (float)marker; target_word = marker >= 100 ? "Goal line" : "First down"; }
            }
            else {
                // At play select: the prior snap, when it was this side's and near enough to show.
                if (last != nullptr && last->snap_kind == 0 && (last->side & 1) == (live.offense & 1) && live.kind == 0 && std::abs(last->snap_spot - live.spot) <= 15 && last->snap_spot != live.spot) {
                    from = (float)last->snap_spot;
                    from_word = "Previous snap";
                }
                else { from = (float)live.spot; from_word = "Snap"; }
                if (live.kind == 0) { target = live.marker >= 100 ? 100.0f : (float)live.marker; target_word = live.marker >= 100 ? "Goal line" : "First down"; }
            }
            const float bu = mo.kickoff ? (mo.ret ? 100.0f - ball_u : -1.0f) : ball_u;
            // The window: fixed for a down (laid out at its line); it pages only if the ball leaves it.
            static StripView win;
            static std::string win_key;
            const std::string key = std::to_string(live.spot) + "|" + std::to_string(marker) + "|" + std::to_string(mo.kind) + "|" + std::to_string(mo.off) + "|" +
                                    std::to_string((int)from) + "|" + std::to_string(mo.ret);
            if (key != win_key) {
                win_key = key;
                if (mo.kickoff) { win.len = from > 0.0f && from + 6.0f > 40.0f && from + 6.0f <= 50.0f ? 50.0f : 40.0f; win.u0 = 0; }  // the receivers' end
                else fit_window(win, {from, target, bu}, 12);
            }
            if (bu >= 0.0f && (bu < win.u0 + 0.5f || bu > win.u0 + win.len - 0.5f)) fit_window(win, {from, bu}, win.len);
            const float L = win.len, U0 = win.u0;
            const float fl = 20, fw = 1240, x0 = 88, xw = 1104;
            auto X = [&](float yard) { return x0 + xw * (yard - U0) / L; };
            o += mbox(u, fl, sb, fw, sv, "background-color:#13552c;");
            for (int i = 0; i < 10; i += 2) o += mbox(u, fl + fw * (float)i / 10.0f, sb, fw / 10.0f, sv, "background-color:#14682c;");
            const int step = strip_step(L);
            for (int yard = (int)U0; yard <= (int)(U0 + L); yard++) {
                if (yard < 0 || yard > 100) continue;
                const float x = X((float)yard);
                if (x < fl + 4 || x > fl + fw - 4) continue;
                if (yard % step == 0) {
                    o += mbox(u, x - 1, sb, 2, sv, "background-color:#75ac88;");
                    const int label = yard <= 50 ? yard : 100 - yard;
                    const bool is_target = target >= 0.0f && (int)target == yard;
                    o += mtext(u, x, sb + 150, 80, 36, is_target ? orange : fin_white, true, yard == 0 || yard == 100 ? std::string("G") : std::to_string(label));
                }
                else o += mbox(u, x - 1, sb + 8, 2, 11, "background-color:#bbdabe;");
            }
            if (target >= 0.0f && target >= U0 && target <= U0 + L) {
                o += mbox(u, X(target) - 4.5f, sb, 9, sv - 57, std::string("background-color:") + orange + ";");
                const float tw = 174;
                const float tx = std::clamp(X(target) - (from >= 0.0f && from > target ? tw + 8 : -8), fl + 6, fl + fw - tw - 6);
                o += mbox(u, tx, sb + 6, tw, 42, std::string("background-color:#020712;border-width:2dp;border-color:") + orange + ";border-radius:5dp;");
                o += mtext(u, tx + tw / 2, sb + 27, tw - 14, 28, orange, true, target_word);
            }
            if (from >= 0.0f && from >= U0 && from <= U0 + L) {
                o += mbox(u, X(from) - 3.5f, sb, 7, sv - 57, std::string("background-color:") + fin_blue + ";");
                const float tw = from_word.size() > 6 ? 228.0f : 136.0f;
                const bool left_of = target >= 0.0f && target > from;  // keep it clear of the orange tag
                const float tx = std::clamp(left_of ? X(from) - tw + 50 : X(from) - tw / 2, fl + 6, fl + fw - tw - 6);
                o += mbox(u, tx, sb + 6, tw, 42, std::string("background-color:#020712;border-width:2dp;border-color:") + cyan + ";border-radius:5dp;");
                o += mtext(u, tx + tw / 2, sb + 27, tw - 14, 28, cyan, true, from_word);
            }
            if (mo.ret && mo.kickoff) {
                // RETURN rides over the ball: drawn with the ball below (a mover in a play).
            }
            o += image_at("chrome_corner_tl", u.x(fl) - 4, MU::y(sb) - 4, 30, 30) + image_at("chrome_corner_tr", u.x(fl + fw) + 4 - 30, MU::y(sb) - 4, 30, 30) +
                 image_at("chrome_corner_bl", u.x(fl) - 4, MU::y(sb + sv) + 4 - 30, 30, 30) + image_at("chrome_corner_br", u.x(fl + fw) + 4 - 30, MU::y(sb + sv) + 4 - 30, 30, 30);
            // The bar and the ball. Movers when the board's on the second window (b0 ball, b1 ahead, b2 behind); else drawn here.
            const float bar_y = sb + 87;
            const int bar_h = MU::y(21) + 10;
            const bool show_ball = bu >= 0.0f;
            const float bx = show_ball ? std::clamp(X(bu), fl + 20, fl + fw - 20) : 0.0f;
            const bool bar = show_ball && from >= 0.0f;
            const float fx = from >= 0.0f ? std::clamp(X(from), fl, fl + fw) : 0.0f;
            chains_strip = StripView{U0, L, u.x(fl), u.x(fw), MU::y(sb), MU::y(sv), from, bu};
            const std::string bar_style = std::string("background-color:") + yellow + ";border-width:5dp;border-color:#020712;";
            if (movers_ok) {
                // The bar as short pieces (b1..b32), laid end to end from the blue line to the ball, the last one ending at
                // the ball. Movers only place and show elements (no width), and the second window's panel doesn't clip
                // (overflow:hidden drew the whole bar on the Mac), so no cut-off long bar. A piece is no longer than half the
                // ball, so the last one's overlap never shows past the blue line.
                constexpr int pieces = 32;
                const int seg = std::max(1, u.x(35));
                const std::string seg_style = std::string("background-color:") + yellow + ";border-top-width:5dp;border-bottom-width:5dp;border-color:#020712;";
                for (int k = 0; k < pieces; k++)
                    o += "<div id=\"b" + std::to_string(k + 1) + "\" style=\"display:none;position:absolute;width:" + std::to_string(seg + 2) + "dp;height:" + std::to_string(bar_h) +
                         "dp;margin-top:-" + std::to_string(bar_h / 2) + "dp;" + seg_style + "\"></div>";
                o += ball_mover(0, u.x(78));
                movers.assign(pieces + 1, recompui::DsMover{});
                if (show_ball) {
                    const float ball_px = (float)u.x(bx), from_px = (float)u.x(fx), y = (float)MU::y(bar_y) / 1080.0f;
                    movers[0] = {true, ball_px / (float)full, y};
                    const float d = std::fabs(ball_px - from_px);
                    const int n = bar && d >= 2.0f ? std::min(pieces, (int)std::ceil(d / (float)seg)) : 0;
                    const bool ahead = ball_px > from_px;
                    for (int k = 0; k < n; k++) {
                        float left = ahead ? from_px + (float)(k * seg) : from_px - (float)((k + 1) * seg);
                        if (k == n - 1) left = ahead ? ball_px - (float)(seg + 2) : ball_px;  // each piece 2 wider: no seams
                        movers[k + 1] = {true, left / (float)full, y};
                    }
                }
                else movers[0] = {true, -1.0f, -1.0f};  // one mover on, or the panel isn't drawn (ds_draw_hook)
            }
            else if (show_ball) {
                if (bar && std::fabs(bx - fx) > 1.0f) {
                    const int l = u.x(std::min(bx, fx)), w = std::abs(u.x(bx) - u.x(fx));
                    o += box_at(l, MU::y(bar_y) - bar_h / 2, w, bar_h, bar_style);
                }
                o += football_at(u.x(bx), MU::y(bar_y), u.x(78));
            }
            if (mo.ret && mo.kickoff && show_ball) {
                const float tw = 148, tx = std::clamp(X(bu) - tw / 2, fl + 6, fl + fw - tw - 6);
                o += mbox(u, tx, sb + 6, tw, 42, std::string("background-color:#020712;border-width:2dp;border-color:") + yellow + ";border-radius:5dp;");
                o += mtext(u, tx + tw / 2, sb + 27, tw - 14, 28, yellow, true, "Return");
            }
        }

        // Three numbers.
        std::array<Tile, 3> t;
        if (mo.pregame) t = {Tile{"Kicking", live.team[live.offense & 1], fin_white}, Tile{"Receiving", live.team[(live.offense & 1) ^ 1], yellow}, Tile{"Player 1", live.team[me], cyan}};
        else if (mo.ret) {
            const float now_u = 100.0f - shown_u;  // the returner's own yards
            const Tile caught = trk.catch_u >= 0.0f ? Tile{"Caught at", fin_spot(100.0f - trk.catch_u, ret_side), fin_white} : Tile{"Returning", live.team[ret_side], fin_white};
            const Tile mid = now_u < 50.0f ? Tile{"To midfield", yards_words(50 - (int)std::lround(now_u)), yellow} : Tile{"To end zone", yards_words(100 - (int)std::lround(now_u)), yellow};
            t = {caught, mid, needs_tile(live, ret_side)};
        }
        else if (mo.over) t = {Tile{live.team[0], std::to_string(live.points[0]), fin_white}, lead_tile(live, me), Tile{live.team[1], std::to_string(live.points[1]), fin_white}};
        else if (mo.kickoff || mo.halftime) t = {lead_tile(live, me), if_tile(live, mo.kickoff ? mo.att : (live.offense & 1) ^ 1, 3, "makes a FG", me), if_tile(live, mo.kickoff ? mo.att : (live.offense & 1) ^ 1, 6, "scores a TD", me)};
        else if (mo.extra) t = {lead_tile(live, me), Tile{"The try", live.team[mo.off], fin_white}, Tile{"Then", std::string(live.team[mo.off]) + " kicks off", fin_white}};
        else if (mo.in_play) t = {Tile{"Snap", fin_spot(snap_u, mo.off), fin_white}, convert_tile((int)snap_u, marker, mo.off, true), lead_tile(live, mo.off)};
        else if (att == me && last != nullptr && last->snap_kind == 0 && (last->side & 1) == att && drive.plays > 0)
            t = {Tile{"Last play", gain_text(*last), gain_tint(*last)}, convert_tile(live.spot, live.marker, att, false), Tile{"This drive", std::to_string(drive.yards) + (std::abs(drive.yards) == 1 ? " yard" : " yds"), fin_white}};
        else t = {lead_tile(live, me), if_tile(live, att, 3, "makes a FG", me), if_tile(live, att, 6, "scores a TD", me)};
        // "Trails" from the offense's side in a play, as the mockup's VLT TRAILS BY 3.
        o += fin_tiles(u, t);
        return o + fin_footer(u);
    }

    // Scoreboard (mockup Scoreboard): NEXT SNAP huge beside the last play's clip, the field, the drive's totals, its last four plays as
    // cards. Nothing moves.
    std::string panel_scoreboard(bool clip, int full, const LiveState& live, bool picking, Hole& hole) {
        std::lock_guard lock{drive_mutex};
        const MU u(full);
        const int x0 = u.x(20), inner = u.x(1260) - x0, hero = 330;
        const Hole box{x0 + inner - hero * 4 / 3, board_top, hero * 4 / 3, hero};  // 4:3, as the corner clip (the picture squeezed into the clip's frames)
        hole = clip ? clip_hole(box) : box;
        std::string o = ground_around(full, clip ? hole : Hole{});
        o += fin_top(u, live, fin_moment(live, picking), "Scoreboard");
        const int left_w = box.x - x0 - 18;
        o += panel_box(x0, board_top, left_w, hero) + corners_at(x0, board_top, left_w, hero);
        o += next_snap(x0 + 40, board_top + 32, left_w - 80, live, 160, "left");
        if (!clip) o += last_play_box(box);
        else o += clip_sides(box, hole);
        o += field_strip(x0 + 3, 646, inner - 6, 72, live, drive.plays > 0, drive_start);
        // The drive's last four plays, oldest on the left; empty cards stay where they are.
        const int card_w = (inner - 3 * 15) / 4, cy = 780, ch = board_bottom - cy;
        const int total = (int)rows.size(), first = std::max(0, total - 4);
        for (int k = 0; k < 4; k++) {
            const int x = x0 + k * (card_w + 15), i = first + k;
            o += panel_box(x, cy, card_w, ch);
            if (i >= total) {
                o += text_at(x, cy + ch / 2 - 25, card_w, "center", 50, "#26324d", display, "\xE2\x80\x94");
                continue;
            }
            const PlayRow& row = rows[(size_t)i];
            const std::string head = row.before + (row.where.empty() ? "" : " \xC2\xB7 " + spot_words(row.where, drive_side < 0 ? live.offense & 1 : drive_side));
            const int head_size = fit_size(head, card_w - 36, 27, 0.5f);
            o += text_at(x + 21, cy + 22, card_w - 36, "left", head_size, steel, (std::string(label_style) + "white-space:nowrap;").c_str(), head);
            const std::string value = row.gain.empty() ? row.word : row.gain;
            const int value_size = fit_size(value, card_w - 36, row.gain.empty() ? 42 : 66, 0.48f);
            o += text_at(x + 21, cy + 92 - value_size / 2, card_w - 36, "left", value_size, gain_ink(row), display, value);
        }
        char note[96];
        if (drive.plays > 0) snprintf(note, sizeof(note), "Drive \xC2\xB7 %s \xC2\xB7 %d yds \xC2\xB7 %s", plays_of(drive.plays).c_str(), drive.yards, clock_of(drive.seconds).c_str());
        else if (!last_drive.team.empty()) snprintf(note, sizeof(note), "Last drive: %s, %s, %d yds, %s", last_drive.team.c_str(), plays_of(last_drive.plays).c_str(), last_drive.yards, last_drive.result.c_str());
        else snprintf(note, sizeof(note), "First play of the drive");
        const int note_size = fit_size(note, inner - 24, 28, 0.73f);
        o += text_at(x0 + 12, 748 - note_size / 2, inner - 24, "left", note_size, steel, (std::string(label_style) + "white-space:nowrap;").c_str(), note);
        return o + board_footer(full);
    }

    // Broadcast (mockups BroadcastAfter, BroadcastSelect): the last play's clip big on the left over this game's numbers; on the
    // right, for about 4 s after each play, how it went, and otherwise the next snap, the field and this drive.
    std::string panel_broadcast(bool clip, int full, const LiveState& live, bool picking, Hole& hole) {
        std::lock_guard lock{drive_mutex};
        const MU u(full);
        const int x0 = u.x(20), inner = u.x(1260) - x0;
        const int left_w = std::min(470, inner * 36 / 100), right_x = x0 + left_w + 18, right_w = inner - left_w - 18;
        const Hole box{x0, board_top, left_w, left_w * 3 / 4};
        hole = clip ? clip_hole(box) : box;
        std::string o = ground_around(full, clip ? hole : Hole{});
        // For ~4 s after a play the right has how it went, and the next down goes up beside the style's name.
        const int64_t since = now_ms() - last_play_ms.load();
        const bool card = !game_plays.empty() && since >= 0 && since < 4000;
        o += fin_top(u, live, fin_moment(live, picking), "Broadcast", card);
        if (!clip) o += last_play_box(box);
        else o += clip_sides(box, hole);
        // THIS GAME: both teams side by side.
        {
            const int gy = box.y + box.h + 18, gh = board_bottom - gy;
            o += panel_box(x0, gy, left_w, gh);
            const std::array<SideStats, 2> st = game_stats();
            const int col = 100, c1 = x0 + left_w - 24 - col, c0 = c1 - col;
            o += text_at(x0 + 24, gy + 22, 300, "left", 27, steel, label_style, track_at < 0 || track_from_kickoff() ? std::string("This game") : "Since " + pickup_words());
            o += text_at(c0, gy + 18, col, "right", 36, "#ffffff", display, live.team[0]);
            o += text_at(c1, gy + 18, col, "right", 36, "#ffffff", display, live.team[1]);
            auto third = [](const SideStats& s) { return std::to_string(s.third_conv) + "/" + std::to_string(s.third_att); };
            const struct { const char* name; std::string a, b; } lines[] = {
                {"Yards", std::to_string(st[0].yards), std::to_string(st[1].yards)},
                {"First downs", std::to_string(st[0].first_downs), std::to_string(st[1].first_downs)},
                {"3rd down", third(st[0]), third(st[1])},
                {"Longest play", std::to_string(st[0].longest), std::to_string(st[1].longest)},
                {"Turnovers", std::to_string(st[0].turnovers), std::to_string(st[1].turnovers)},
            };
            const int row_h = (gh - 68) / 5;
            // One line each: on a narrower screen (the AYN Thor's 1240x1080) "Longest play" wrapped onto the row below. It's
            // about 223 wide at 30, and may run 38 into the first number's column (the numbers are at its right).
            const int name_w = c0 - x0 - 24 + 38, name_size = std::clamp(30 * name_w / 223, 18, 30);
            for (int i = 0; i < 5; i++) {
                const int y = gy + 62 + i * row_h;
                o += text_at(x0 + 24, y + (30 - name_size) / 2, name_w, "left", name_size, "#ffffff", "white-space:nowrap;", lines[i].name);
                o += text_at(c0, y, col, "right", 30, "#ffffff", "font-weight:700;", lines[i].a);
                o += text_at(c1, y, col, "right", 30, "#ffffff", "font-weight:700;", lines[i].b);
            }
        }
        // The right: the result card, else the next snap.
        const int ry = board_top, rh = 240;
        if (card) {
            const GamePlay& g = game_plays.back();
            o += panel_box(right_x, ry, right_w, rh, yellow, 4);
            o += text_at(right_x + 36, ry + 20, 300, "left", 27, steel, label_style, "Last play");
            std::string big, line;
            bool has_it = false;  // `line` is the team that took the ball
            if (g.snap_kind == 4) big = std::string(try_name(g)) + (g.scored[g.side & 1] > 0 ? " good" : " no good");
            else if (g.touchdown) big = "Touchdown", line = g.team + (g.has_gain ? " \xC2\xB7 " + std::to_string(g.gain) + " yds" : "");
            else if (g.snap_kind == 1) big = "Kickoff", line = kickoff_words(g);
            else if (g.defense_td) big = "Touchdown", line = side_team[(g.side & 1) ^ 1] + (g.takeaway_td ? " \xC2\xB7 on the turnover" : " \xC2\xB7 on the return");
            else if (g.field_goal) big = "Field goal", line = g.team;
            else if (g.safety) big = "Safety";
            else if (g.turnover) big = "Turnover", line = side_team[(g.side & 1) ^ 1], has_it = true;
            else if (g.punt) big = "Punt";
            else if (g.missed_kick) big = "Field goal no good";
            else if (g.downs) big = "Turnover on downs";
            else if (g.incomplete) big = "Incomplete";
            else if (g.has_gain) {
                big = g.gain == 0 ? "No gain" : (g.gain > 0 ? "+" : "") + std::to_string(g.gain);
                if (g.first_down) big += " \xC2\xB7 first down";
                if (g.gain != 0) line = "From " + spot_words(g.snap_spot, g.side & 1) + " to " + spot_words(g.next_spot, g.next_side & 1);
            }
            const int size = fit_size(big, right_w - 72, 100, 0.47f);
            o += text_at(right_x + 36, ry + 58, right_w - 72, "left", size, big[0] == '-' ? "#ff6a3d" : yellow, (std::string(display) + "white-space:nowrap;").c_str(), big);
            if (has_it) o += football_line(right_x + 36, ry + 70 + size, right_w - 72, "left", 42, "#ffffff", display, line);
            else if (!line.empty()) o += text_at(right_x + 36, ry + 70 + size, right_w - 72, "left", 36, "#ffffff", "", line);
        }
        else {
            o += panel_box(right_x, ry, right_w, rh) + corners_at(right_x, ry, right_w, rh);
            o += next_snap(right_x + 36, ry + 22, right_w - 72, live, 112, "left");
        }
        o += field_strip(right_x + 3, ry + rh + 24, right_w - 6, 72, live, drive.plays > 0, drive_start);
        // THIS DRIVE: its plays, newest at the bottom.
        {
            const int dy = ry + rh + 120, dh = board_bottom - dy;
            o += panel_box(right_x, dy, right_w, dh);
            char head[96];
            snprintf(head, sizeof(head), "This drive \xC2\xB7 %s \xC2\xB7 %d yds \xC2\xB7 %s", plays_of(drive.plays).c_str(), drive.yards, clock_of(drive.seconds).c_str());
            o += text_at(right_x + 30, dy + 22, right_w - 60, "left", 27, steel, (std::string(label_style) + "white-space:nowrap;").c_str(), head);
            const int row_h = 50, fits = (dh - 70) / row_h, total = (int)rows.size(), shown = std::min(fits, total);
            for (int k = 0; k < shown; k++) {
                const PlayRow& row = rows[(size_t)(total - shown + k)];
                const int y = dy + 66 + k * row_h;
                const std::string what = row.before + (row.where.empty() ? "" : " \xC2\xB7 " + spot_words(row.where, drive_side < 0 ? live.offense & 1 : drive_side));
                o += text_at(right_x + 30, y, right_w - 220, "left", 32, "#ffffff", "white-space:nowrap;", what);
                const std::string value = row.gain.empty() ? row.word : row.gain;
                o += text_at(right_x + right_w - 230, y - 2, 200, "right", 36, gain_ink(row), display, value);
            }
            if (total == 0) o += text_at(right_x, dy + dh / 2 - 21, right_w, "center", 42, steel, display, "First play of the drive");
        }
        return o + board_footer(full);
    }

    // Game Flow: player 1's team's chance to win across the game so far, a step for each play, each score marked; the score by
    // quarter; the last plays in words. Redrawn only when a play ends or the clock moves (ds_panel_set skips the rest).
    std::string panel_flow(int full, const LiveState& live, bool picking) {
        std::lock_guard lock{drive_mutex};
        const MU u(full);
        const int x0 = u.x(20), inner = u.x(1260) - x0;
        const int me = p1_side();
        std::string o = ground_around(full, Hole{});
        o += fin_top(u, live, fin_moment(live, picking), "Game Flow", true);
        // The chart.
        const int cx = x0, cy = board_top, cw = inner, ch = 336;
        o += panel_box(cx, cy, cw, ch) + corners_at(cx, cy, cw, ch);
        const int px = cx + 110, py = cy + 116, pw = cw - 110 - 40, ph = ch - 116 - 50;
        int last_q = std::max(3, live.quarter);
        for (const GamePlay& g : game_plays) last_q = std::max(last_q, g.quarter);
        const int total_s = (last_q + 1) * 120;
        auto gx = [&](int at) { return px + (int)((int64_t)pw * std::clamp(at, 0, total_s) / total_s); };
        auto gy = [&](float chance) { return py + (int)((float)ph * (1.0f - std::clamp(chance, 0.0f, 1.0f))); };
        // Quarters, the middle line and the scale.
        for (int q = 0; q <= last_q; q++) {
            if (q > 0) o += box_at(gx(q * 120) - 1, py, 2, ph, "background-color:#ffffff26;");
            o += text_at(gx(q * 120), py + ph + 12, gx((q + 1) * 120) - gx(q * 120), "center", 27, steel, label_style, quarter_short(q));
        }
        o += box_at(px, gy(0.5f) - 1, pw, 2, "background-color:#ffffff40;");
        o += text_at(cx + 10, gy(1.0f) - 14, 90, "right", 27, steel, label_style, "100%");
        o += text_at(cx + 10, gy(0.5f) - 14, 90, "right", 27, steel, label_style, "50%");
        o += text_at(cx + 10, gy(0.0f) - 14, 90, "right", 27, steel, label_style, "0%");
        // The line: flat between plays, a step at each.
        const std::string mine = side_team[me].empty() ? std::string(live.team[me]) : side_team[me];
        // From the kickoff at the opening chance, or (a game picked up mid-way) from where its history starts at the chance then,
        // the axis before it left empty.
        const bool from_kickoff = track_at < 0 || track_from_kickoff();
        float chance = from_kickoff ? win_chance(0, 480, false, 25, 1) : track_chance;
        int at = from_kickoff ? 0 : track_at;
        const char* line_ink = "background-color:#ffe14a;";
        if (!from_kickoff) {
            o += box_at(gx(at) - 1, py, 2, ph, "background-color:#8feff580;");
            o += text_at(gx(at) + 8, py + 4, 260, "left", 24, cyan, label_style, "Picked up here");
        }
        for (const GamePlay& g : game_plays) {
            const int x1 = gx(at), x2 = gx(g.at), y1 = gy(chance), y2 = gy(g.chance);
            if (x2 > x1) o += box_at(x1, y1 - 2, x2 - x1 + 2, 5, line_ink);
            if (y2 != y1) o += box_at(x2 - 2, std::min(y1, y2) - 2, 5, std::abs(y2 - y1) + 4, line_ink);
            chance = g.chance;
            at = std::max(at, g.at);
        }
        const int now_at = game_seconds(live.quarter, live.clock_seconds);
        if (gx(now_at) > gx(at)) o += box_at(gx(at), gy(chance) - 2, gx(now_at) - gx(at) + 2, 5, line_ink);
        // Each score: a dot on the line, and what it was.
        for (const GamePlay& g : game_plays) {
            int side = -1;
            for (int s = 0; s < 2; s++) if (g.scored[s] >= 2) side = s;
            if (side < 0) continue;
            const bool ours = side == me;
            const char* what = g.scored[side] >= 6 ? "TD" : g.scored[side] == 3 ? "FG" : "S";
            const int x = gx(g.at), y = gy(g.chance);
            o += box_at(x - 12, y - 12, 24, 24, std::string("border-radius:12dp;border-width:3dp;border-color:#020712;background-color:") + (ours ? yellow : steel) + ";");
            const bool above = ours || y + 18 + 27 > py + ph + 8;  // clear of the quarters' names
            o += text_at(x - 40, above ? y - 44 : y + 18, 80, "center", 27, ours ? yellow : steel, display, what);
        }
        // The title and the chance now.
        const int pct = (int)std::lround(chance * 100.0f);
        o += text_at(cx + 30, cy + 14, 230, "left", 80, pct >= 50 ? yellow : "#ffffff", display, std::to_string(pct) + "%");
        o += text_at(cx + 230, cy + 36, cw - 260, "left", 42, steel, display, mine + " chance to win");
        // The score by quarter (the game's own count, 0x802EA43C), and the total.
        {
            const int tx = x0, ty = cy + ch + 18, tw = 610, th = board_bottom - ty;
            o += panel_box(tx, ty, tw, th);
            const int periods = std::max(4, last_q + 1), col = (tw - 150 - 30) / (periods + 1);
            o += text_at(tx + 24, ty + 22, 420, "left", 27, steel, label_style, "Score by quarter");
            uint8_t* rdram = blitz::monitor_rdram();
            for (int p = 0; p <= periods; p++) {
                const int x = tx + 150 + p * col;
                o += text_at(x, ty + 66, col, "center", 27, steel, label_style, p == periods ? "T" : p < 4 ? std::to_string(p + 1) : std::string(p == 4 ? "OT" : "OT" + std::to_string(p - 3)));
                for (int s = 0; s < 2; s++) {
                    int v = live.points[s];
                    if (p < periods && rdram != nullptr) v = MEM_W(0, (gpr)(int32_t)(0x802EA43Cu + (uint32_t)s * 0x1C + (uint32_t)std::min(p, 6) * 4));
                    if (p < periods && p > live.quarter) { o += text_at(x, ty + 114 + s * 74, col, "center", 51, "#26324d", display, "\xE2\x80\x94"); continue; }
                    o += text_at(x, ty + 114 + s * 74, col, "center", 51, p == periods ? (s == (live.offense & 1) ? yellow : "#ffffff") : "#ffffff", display, std::to_string(v));
                }
            }
            for (int s = 0; s < 2; s++) o += text_at(tx + 24, ty + 114 + s * 74, 130, "left", 51, s == me ? yellow : "#ffffff", display, live.team[s]);
        }
        // The last three plays, newest first.
        {
            const int kx = x0 + 628, ky = cy + ch + 18, kw = x0 + inner - kx, kh = board_bottom - ky;
            o += panel_box(kx, ky, kw, kh);
            o += text_at(kx + 24, ky + 22, 300, "left", 27, steel, label_style, "Last plays");
            const int n = std::min<int>(3, (int)game_plays.size());
            // One size for all three, by the longest: a long one ran out of the box ("4th & 12 at own 42: stopped on downs").
            int size = 40;
            for (int k = 0; k < n; k++) size = std::min(size, fit_size(play_words(game_plays[game_plays.size() - 1 - (size_t)k]), kw - 154, 40, 0.6f));
            for (int k = 0; k < n; k++) {
                const GamePlay& g = game_plays[game_plays.size() - 1 - (size_t)k];
                const int y = ky + 74 + k * 62;
                const std::string words = play_words(g);
                o += text_at(kx + 24, y, 100, "left", 40, g.side == me ? yellow : steel, display, g.team);
                o += text_at(kx + 130, y + (40 - size) / 2, kw - 154, "left", size, k == 0 ? "#ffffff" : "#c9d2e3", "white-space:nowrap;", words);
            }
            if (n == 0) o += text_at(kx, ky + kh / 2 - 21, kw, "center", 42, steel, display, "No plays yet");
        }
        return o + board_footer(full);
    }

    // ---- All 14 (mockup all14()): every player from above, the attacking side always going right ---------------------------
    // Yellow dots: the side with the ball (a kickoff's receivers); white crosses: the other. Player 1's receivers wear their
    // buttons (rows below, in button order, with their depth from the snap). Live, the players and short trails move by id;
    // after the whistle the play freezes, the ball's path and the receivers' with it, until the next one.
    constexpr int a14_movers = 59;  // 0-13 players, 14 the carrier's glow, 15 the ball, 16-18 the buttons, 19-46 trails, 47-58 the ball's
    constexpr float a14_top = 322.0f, a14_h = 332.0f, a14_x0 = 80.0f, a14_xw = 1120.0f;

    struct A14Window { float u0 = 0, len = 28; float half = 12; bool flip = false; int key_spot = -1, key_kind = -1, key_off = -1; float shift = 0; };
    A14Window a14_win;

    // fw: the field's width, 1240 or less (the clip beside it).
    std::string a14_field_rml(const MU& u, const A14Window& w, float snap, float target, bool kick, float fw) {
        std::string o = mbox(u, 20, a14_top, fw, a14_h, "background-color:#12542e;");
        const float xw = fw - 120.0f, right = 20.0f + fw;
        auto X = [&](float yard) { return a14_x0 + xw * (yard - w.u0) / w.len; };
        if (w.u0 + w.len > 100.0f) { const float zx = X(100.0f); o += mbox(u, zx, a14_top, right - zx, a14_h, "background-color:#16314c;"); }
        if (w.u0 < 0.0f) { const float zx = X(0.0f); o += mbox(u, 20, a14_top, zx - 20, a14_h, "background-color:#16314c;"); }
        const float yard_w = xw / w.len;  // mockup units a yard
        const int numbers_every = yard_w < 22.0f ? 10 : 5;
        for (int n = (int)std::ceil(w.u0); n <= (int)(w.u0 + w.len); n++) {
            if (n < 0 || n > 100) continue;
            const float x = X((float)n);
            if (x < 24 || x > right - 4) continue;
            if (n % 5 == 0) {
                o += mbox(u, x - 1, a14_top, 2, a14_h, "background-color:#55996b;");
                if (n % numbers_every == 0) o += mtext(u, x, a14_top + a14_h - 20, 60, 25, "#a8cfac", true, n == 0 || n == 100 ? std::string("G") : std::to_string(n <= 50 ? n : 100 - n));
            }
            else if (yard_w >= 22.0f) {
                o += mbox(u, x - 1, a14_top + 107, 2, 9, "background-color:#a8cfac;");
                o += mbox(u, x - 1, a14_top + 217, 2, 9, "background-color:#a8cfac;");
            }
        }
        if (snap >= w.u0 && snap <= w.u0 + w.len) o += mbox(u, X(snap) - 3, a14_top, 6, a14_h, std::string("background-color:") + fin_blue + ";");
        if (!kick && target >= w.u0 && target <= w.u0 + w.len) o += mbox(u, X(target) - 3.5f, a14_top, 7, a14_h, std::string("background-color:") + orange + ";");
        return o;
    }

    // A player, as RML at (x, y) board units, or as a mover's element (id >= 0, placed by its centre).
    std::string a14_token(int id, bool ball_side, int x, int y) {
        const int r = ball_side ? 19 : 20;
        std::string style = "position:absolute;width:" + std::to_string(2 * r) + "dp;height:" + std::to_string(2 * r) + "dp;border-radius:" + std::to_string(r) +
                            "dp;border-width:4dp;border-color:#020712;";
        style += ball_side ? std::string("background-color:") + yellow + ";" : "background-color:#ffffff;text-align:center;font-weight:700;font-size:34dp;line-height:30dp;color:#0b1530;";
        const std::string inner = ball_side ? "" : "\xC3\x97";
        if (id >= 0) return "<div id=\"b" + std::to_string(id) + "\" style=\"display:none;" + style + "margin-left:-" + std::to_string(r) + "dp;margin-top:-" + std::to_string(r) + "dp;\">" + inner + "</div>";
        return "<div style=\"" + style + "left:" + std::to_string(x - r) + "dp;top:" + std::to_string(y - r) + "dp;\">" + inner + "</div>";
    }
    std::string a14_crumb(int id, const char* ink, int size, int x, int y) {
        std::string style = "position:absolute;width:" + std::to_string(size) + "dp;height:" + std::to_string(size) + "dp;border-radius:" + std::to_string(size / 2) + "dp;background-color:" + ink + ";";
        if (id >= 0) return "<div id=\"b" + std::to_string(id) + "\" style=\"display:none;" + style + "margin-left:-" + std::to_string(size / 2) + "dp;margin-top:-" + std::to_string(size / 2) + "dp;\"></div>";
        return "<div style=\"" + style + "left:" + std::to_string(x - size / 2) + "dp;top:" + std::to_string(y - size / 2) + "dp;\"></div>";
    }
    std::string a14_badge(int id, const std::string& glyph, int x, int y) {
        std::string style = "position:absolute;width:72dp;height:72dp;border-radius:36dp;background-color:#020712;border-width:5dp;border-color:#8feff5;"
                            "text-align:center;line-height:62dp;font-family:promptfont;font-size:40dp;color:#ffffff;";
        if (id >= 0) return "<div id=\"b" + std::to_string(id) + "\" style=\"display:none;" + style + "margin-left:-36dp;margin-top:-36dp;\">" + glyph + "</div>";
        return "<div style=\"" + style + "left:" + std::to_string(x - 36) + "dp;top:" + std::to_string(y - 36) + "dp;\">" + glyph + "</div>";
    }

    // false: no players to show (no snapshot): Chains stands in.
    // clip: there's a clip to run beside the map; out, it runs (at `hole`).
    constexpr float a14_switch_x = 1096.0f, a14_switch_w = 158.0f;
    bool a14_switch_hit(float ux, float uy, int full) {
        const MU u(full);
        return ux >= (float)u.x(a14_switch_x) - 10.0f && ux <= (float)u.x(1262) && uy >= (float)MU::y(255) && uy <= (float)MU::y(a14_top) + 6.0f;
    }

    // Where a scrimmage play ended, in the snap offense's yards: what the game made of it, so the picture agrees with "Stopped
    // at". -1: it doesn't say (a kick at goal).
    float a14_end(const GamePlay& g) {
        if (g.touchdown || g.field_goal) return 100.0f;
        if (g.incomplete) return (float)g.snap_spot;
        if (g.defense_td || g.safety) return 0.0f;
        if (g.next_kind != 0) return -1.0f;
        return (float)((g.next_side & 1) == (g.side & 1) ? g.next_spot : 100 - g.next_spot);
    }

    Tile a14_end_tile(const GamePlay& g) {
        if (g.touchdown || g.defense_td) return {"Result", "Touchdown", yellow};
        if (g.field_goal || g.missed_kick || g.safety || g.next_kind != 0) return {"Result", gain_text(g), yellow};
        return {g.incomplete ? "Back at" : (g.next_side & 1) == (g.side & 1) ? "Stopped at" : std::string(side_team[g.next_side & 1]) + " starts at", fin_spot((float)g.next_spot, g.next_side), yellow};
    }

    bool panel_all14(int full, const LiveState& live, bool picking, bool movers_ok, bool& clip, Hole& hole, std::string& rml, std::vector<recompui::DsMover>& movers) {
        if (!movers_ok) return false;
        std::lock_guard lock{drive_mutex};
        const Moment mo = fin_moment(live, picking);
        const MU u(full);
        const int me = mo.me;
        // Which play's on the field: the one in progress (or at the line), or the last one frozen at its whistle.
        const bool frozen = !mo.in_play && !mo.presnap && last_play_on;
        const PlayTrack& p = frozen ? last_play : trk;
        if (!frozen && !mo.in_play && !mo.presnap && !trk.have) return false;
        const bool kick = frozen ? p.snap_kind == 1 : mo.kickoff;
        const int off = frozen ? p.snap_offense : mo.off;
        const int att = kick ? off ^ 1 : off;
        const bool flip = kick;
        const float snap = (float)(frozen || mo.in_play ? p.snap_spot : mo.spot);
        const int marker = frozen || mo.in_play ? p.snap_marker : live.marker;
        const float target = marker >= 100 ? 100.0f : (float)marker;
        auto du = [&](float yard) { return flip ? 100.0f - yard : yard; };
        // The window: for a down, laid out at its line; pages 10 yards after the ball if it leaves.
        A14Window& w = a14_win;
        const int key_spot = frozen ? -100 - p.snap_spot : (int)snap;
        if (w.key_spot != key_spot || w.key_kind != (kick ? 1 : 0) || w.key_off != off) {
            w = A14Window{};
            w.key_spot = key_spot;
            w.key_kind = kick ? 1 : 0;
            w.key_off = off;
            if (kick) {  // from the receivers' goal line to past the kickers' line
                w.u0 = 0.0f;
                w.len = std::clamp(du(snap) + 8.0f, 46.0f, 100.0f);
            }
            else {
                // The gain line inside it with room to spare (Blitz's first downs can be 30 yards: 1st & 30).
                w.len = std::clamp((target - snap + 5.0f) / 0.62f, 28.0f, 60.0f);
                w.u0 = snap - w.len * 0.35f;
            }
        }
        w.half = std::max(w.half, p.half);
        // The clip beside the map, between plays: its own shape (4:3 while the picture's on one screen, else the tall one).
        clip = clip && frozen && all14_clip.load() && !game_plays.empty();
        float field_w = 1240.0f;
        if (clip) {
            const int ch = MU::y(a14_top + a14_h) - MU::y(a14_top), cw = blitz_ds_clip_right != 0 ? ch * 4 / 3 : ch * 2 / 3;
            hole = Hole{u.x(1260) - cw, MU::y(a14_top), cw, ch};
            field_w = (float)hole.x / u.sx - 14.0f - 20.0f;
        }
        // The last play, whole: from the snap to where the game says it ended, with the way there.
        const GamePlay* shown_play = frozen && !kick && !game_plays.empty() && game_plays.back().snap_kind == 0 && game_plays.back().snap_spot == p.snap_spot ? &game_plays.back() : nullptr;
        // A kickoff's ball isn't followed (see track_frame): only where the return ended is known, from the game's next spot.
        const GamePlay* shown_kick = frozen && kick && !game_plays.empty() && game_plays.back().snap_kind == 1 && game_plays.back().next_kind == 0 ? &game_plays.back() : nullptr;
        const float end_u = shown_play != nullptr ? a14_end(*shown_play)
                          : shown_kick != nullptr ? (float)((shown_kick->next_side & 1) == (off & 1) ? shown_kick->next_spot : 100 - shown_kick->next_spot)
                                                  : -1.0f;
        if (shown_kick != nullptr) {
            const float d = du(end_u);
            if (d > w.u0 + w.len - 3.0f) w.len = std::min(d + 5.0f, 108.0f) - w.u0;
        }
        if (frozen && !kick) {
            float lo = snap, hi = snap;
            for (const auto& q : p.path) { lo = std::min(lo, q[0]); hi = std::max(hi, q[0]); }
            const float last_u = end_u >= 0.0f ? end_u : p.ball_u;
            if (last_u >= 0.0f) { lo = std::min(lo, last_u); hi = std::max(hi, last_u); }
            const float len = std::clamp((target - snap + 5.0f) / 0.62f, 28.0f, 60.0f);
            const float l = std::min(snap - len * 0.35f, lo - 4.0f), h = std::max(snap + len * 0.65f, hi + 4.0f);
            w.u0 = l;
            w.len = h - l;
        }
        const float ball_d = p.ball_u >= 0.0f ? du(p.ball_u) : -1.0f;
        if (ball_d >= 0.0f && !(frozen && !kick)) {
            if (ball_d > w.u0 + w.len * 0.9f) w.u0 += std::ceil((ball_d - (w.u0 + w.len * 0.9f)) / 10.0f) * 10.0f;
            else if (ball_d < w.u0 + w.len * 0.08f) w.u0 -= std::ceil((w.u0 + w.len * 0.08f - ball_d) / 10.0f) * 10.0f;
        }
        // Board units for a spot: x from the yards in the board's way, y from across (flipped with the yards on a kickoff).
        const float fx0 = (float)u.x(a14_x0), fxw = (float)u.x(a14_x0 + field_w - 120.0f) - fx0;
        const float fy_mid = (float)MU::y(a14_top + a14_h * 0.5f), fy_half = (float)MU::y(a14_h * 0.5f) - 24.0f;
        auto at = [&](const std::array<float, 2>& q, float& x, float& y) {
            x = fx0 + fxw * (du(q[0]) - w.u0) / w.len;
            x = std::clamp(x, (float)u.x(28), (float)u.x(20.0f + field_w - 8.0f));
            y = fy_mid + std::clamp((flip ? -q[1] : q[1]) / w.half, -1.0f, 1.0f) * fy_half;
        };

        std::string o = ground_around(full, clip ? hole : Hole{});
        o += fin_top(u, live, mo, "All 14", false, "  /  the last snap");

        // The title bar: what this picture is, and which way it goes.
        const GamePlay* last = game_plays.empty() ? nullptr : &game_plays.back();
        std::string left, right;
        if (frozen && last != nullptr) {
            left = last->snap_kind == 1 ? std::string("Kickoff") : gain_text(*last);
            right = last->snap_kind == 1 ? kickoff_words(*last) : result_headline(*last, live);
            if (right == left || right.starts_with("Gain of") || right.starts_with("Loss of") || right.ends_with("-yard gain")) right.clear();  // the number's there
        }
        else if (mo.kickoff) {
            left = mo.ret && trk.catch_u >= 0.0f ? "Kickoff    /    " + signed_yds((int)std::lround(trk.catch_u - trk.ball_u)) : std::string("Kickoff");
            right = std::string(live.team[att]) + "  /  " + (mo.ret ? fin_spot(100.0f - trk.ball_u, att) : std::string("Receiving"));
        }
        else {
            const std::string where = where_part(mo.situation);
            left = down_part(mo.situation) + (where.empty() ? "" : "    /    " + spot_words(where, mo.off));
        }
        o += mframe(u, 20, 262, 1240, 60, false);
        const bool legend = att != me || kick;
        o += mtext(u, 47, 291, legend ? 480 : 600, 44, fin_white, true, left, "left");
        o += mtext(u, 1078, 291, legend ? 236 : 400, 32, yellow, true, right, "right");
        // CLIP: the last play's clip beside the map between plays, on or off (ds_tap: a14_switch_hit).
        {
            const bool on = all14_clip.load();
            const int sy = MU::y(291), sw = 62, sh = 34, sx = u.x(a14_switch_x + a14_switch_w) - 16 - sw;
            o += mbox(u, a14_switch_x, 266, a14_switch_w, 51, std::string("background-color:#020712;border-width:2dp;border-color:") + (on ? cyan : "#59728c") + ";border-radius:5dp;");
            o += mtext(u, a14_switch_x + 14, 291, 74, 28, on ? cyan : steel, true, "Clip", "left");
            o += box_at(sx, sy - sh / 2, sw, sh, std::string("border-radius:17dp;background-color:") + (on ? "#8bee35" : "#26324d") + ";");
            o += box_at(on ? sx + sw - sh + 4 : sx + 4, sy - sh / 2 + 4, sh - 8, sh - 8, std::string("border-radius:13dp;background-color:") + (on ? "#020712" : "#b8c4da") + ";");
        }
        if (legend) {
            o += box_at(u.x(566) - 17, MU::y(291) - 17, 34, 34, std::string("border-radius:17dp;border-width:4dp;border-color:#020712;background-color:") + yellow + ";");
            o += mtext(u, 598, 291, 90, 28, yellow, true, live.team[att], "left");
            o += a14_token(-1, false, u.x(710), MU::y(291));
            o += mtext(u, 741, 291, 90, 28, fin_white, true, live.team[att ^ 1], "left");
        }

        // The field.
        A14Window shown = w;
        o += a14_field_rml(u, shown, du(snap), du(target), kick, field_w);
        const int glow_r = 36;
        movers.assign(a14_movers, recompui::DsMover{});
        if (frozen) {
            // The last play, still: its path, the receivers' (cyan), and everyone where the whistle found him.
            float x, y;
            for (size_t k = 0; k < 3; k++) for (size_t i = 0; i < p.routes[k].size(); i += 2) { at(p.routes[k][i], x, y); o += a14_crumb(-1, "#8feff5b0", 9, (int)x, (int)y); }
            for (const auto& q : p.path) { at(q, x, y); o += a14_crumb(-1, yellow, 12, (int)x, (int)y); }
            for (int i = 0; i < 14; i++) {
                at(p.pos[(size_t)i], x, y);
                o += a14_token(-1, (i / 7) == att, (int)x, (int)y);
            }
            // The ball where the play ended: the game's spot, across from where its carrier was.
            float across = p.owner >= 0 && p.owner < 14 ? p.pos[(size_t)p.owner][1] : p.path.empty() ? 0.0f : p.path.back()[1];
            const bool dead = shown_play != nullptr ? shown_play->incomplete : p.incomplete;
            if (dead) across = 0.0f;
            else if (end_u >= 0.0f && (shown_kick != nullptr || (shown_play != nullptr && shown_play->punt))) {  // the returner has it by then: across from the pile he's in
                float sum = 0.0f;
                int close_by = 0;
                for (const auto& q : p.pos) if (std::fabs(q[0] - end_u) < 4.0f) { sum += q[1]; close_by++; }
                if (close_by > 0) across = sum / (float)close_by;
                else if (shown_kick != nullptr) across = 0.0f;
            }
            const float at_u = dead ? snap : end_u >= 0.0f ? end_u : kick ? -1.0f : p.ball_u;
            if (!dead && !kick && end_u >= 0.0f && !p.path.empty()) {  // the rest of the way, if the trail stops short of it
                const std::array<float, 2> from = p.path.back();
                const float gap = end_u - from[0];
                const int n = std::min(40, (int)(std::fabs(gap) / 1.5f));
                for (int i = 1; i <= n; i++) { at({from[0] + gap * (float)i / (float)(n + 1), from[1] + (across - from[1]) * (float)i / (float)(n + 1)}, x, y); o += a14_crumb(-1, yellow, 12, (int)x, (int)y); }
            }
            if (at_u >= 0.0f) {
                at({at_u, across}, x, y);
                if (!dead) o += box_at((int)x - glow_r, (int)y - glow_r, 2 * glow_r, 2 * glow_r, "border-radius:36dp;border-width:4dp;border-color:#ffe14a;background-color:#ffe14a44;");
                o += football_at((int)x, (int)y, 48);
            }
            movers.clear();
        }
        else {
            // Live (or at the line): everything moves by id. Below the dots: trails, the ball's, the carrier's glow.
            for (int i = 0; i < 28; i++) o += a14_crumb(19 + i, "#b8c4da80", 10, 0, 0);
            for (int i = 0; i < 12; i++) o += a14_crumb(47 + i, yellow, 12, 0, 0);
            o += "<div id=\"b14\" style=\"display:none;position:absolute;width:72dp;height:72dp;margin-left:-36dp;margin-top:-36dp;border-radius:36dp;border-width:4dp;border-color:#ffe14a;background-color:#ffe14a44;\"></div>";
            for (int i = 0; i < 14; i++) o += a14_token(i, (i / 7) == att, 0, 0);
            o += ball_mover(15, 48);
            for (int k = 0; k < 3; k++) o += a14_badge(16 + k, trk.glyphs[(size_t)k], 0, 0);
            float x, y;
            auto share = [&](float bx, float by) { return recompui::DsMover{true, bx / (float)full, by / 1080.0f}; };
            for (int i = 0; i < 14; i++) { at(trk.pos[(size_t)i], x, y); movers[(size_t)i] = share(x, y); }
            if (mo.live) {
                for (int i = 0; i < 14; i++) for (int k = 0; k < std::min(2, trk.trail_n); k++) {
                    at(trk.trail[(size_t)i][(size_t)k], x, y);
                    movers[(size_t)(19 + i * 2 + k)] = share(x, y);
                }
                const size_t n = trk.path.size();
                for (size_t k = 0; k < 12 && k < n; k++) { at(trk.path[n - 1 - k], x, y); movers[47 + k] = share(x, y); }
            }
            if (trk.incomplete) {
                at({(float)trk.snap_spot, 0.0f}, x, y);
                movers[15] = share(x, y);
            }
            else if (trk.owner >= 0 && trk.owner < 14) {
                movers[14] = movers[(size_t)trk.owner];
                movers[15] = movers[(size_t)trk.owner];
            }
            // Player 1's receivers wear their buttons: at the line when he has the offense, and while his passer has the ball.
            const bool p1_off = blitz_port_side(blitz_touch_port()) == mo.off;
            const bool tags = !kick && ((mo.presnap && (p1_off || trk.p1_offense_presnap)) || (mo.live && trk.p1_throws));
            std::lock_guard mlock{map_mutex};
            map_p1_throws = mo.live && trk.p1_throws;
            for (int k = 0; k < 3; k++) {
                const int r = trk.targets[(size_t)k];
                const bool on = tags && r >= 0 && r <= 13;
                if (on) movers[(size_t)(16 + k)] = movers[(size_t)r];
                map_targets[(size_t)k] = {on, on ? movers[(size_t)r].x : 0.0f, on ? movers[(size_t)r].y : 0.0f};
            }
        }
        o += image_at("chrome_corner_tl", u.x(20) - 4, MU::y(a14_top) - 4, 30, 30) + image_at("chrome_corner_tr", u.x(20.0f + field_w) + 4 - 30, MU::y(a14_top) - 4, 30, 30) +
             image_at("chrome_corner_bl", u.x(20) - 4, MU::y(a14_top + a14_h) + 4 - 30, 30, 30) + image_at("chrome_corner_br", u.x(20.0f + field_w) + 4 - 30, MU::y(a14_top + a14_h) + 4 - 30, 30, 30);
        if (clip) o += box_at(hole.x - 3, hole.y - 3, hole.w + 6, hole.h + 6, "border-width:3dp;border-color:#355975;border-radius:4dp;");

        // Below: the receivers by button (live, player 1's passer), else three numbers.
        const bool rows = mo.live && !kick && trk.p1_throws;
        if (rows) {
            // Depth from the snap, never a promise: past the sticks says where he is, not that he's open. Four times a second.
            static int64_t rows_at = 0;
            static std::array<int, 3> depth{};
            if (now_ms() - rows_at >= 250) {
                rows_at = now_ms();
                for (int k = 0; k < 3; k++) {
                    const int r = trk.targets[(size_t)k];
                    depth[(size_t)k] = r >= 0 && r < 14 ? (int)std::lround(trk.pos[(size_t)r][0] - snap) : 0;
                }
            }
            for (int k = 0; k < 3; k++) {
                const float x = 20.0f + 418.0f * (float)k;
                const int d = depth[(size_t)k];
                o += mframe(u, x, 671, 404, 144, false);
                o += a14_badge(-1, trk.glyphs[(size_t)k], u.x(x + 66), MU::y(742));
                const bool past = (float)(snap + (float)d) >= target;
                const std::string note = past ? (marker >= 100 ? "In the end zone" : "Past the sticks") : "";
                o += mtext(u, x + 244, note.empty() ? 742 : 723, 255, 58, d < 1 ? fin_white : cyan, true, (d > 0 ? "+" : d < 0 ? "-" : "") + std::to_string(std::abs(d)) + " yds");
                if (!note.empty()) o += mtext(u, x + 244, 781, 255, 24, cyan, false, note);
            }
        }
        else {
            std::array<Tile, 3> t;
            if (mo.pregame) t = {Tile{"Kicking", live.team[live.offense & 1], fin_white}, Tile{"Receiving", live.team[(live.offense & 1) ^ 1], yellow}, Tile{"Player 1", live.team[me], cyan}};
            else if (frozen && last != nullptr && last->snap_kind == 0) t = {Tile{"Snap", fin_spot((float)last->snap_spot, last->side), fin_white}, a14_end_tile(*last),
                                                                             Tile{"Next", mo.over ? std::string("Final") : live.kind == 0 ? down_part(live.situation) : live.kind == 1 ? std::string("Kickoff") : std::string("Extra point"), orange}};
            else if (shown_kick != nullptr) t = {Tile{"Kicking", live.team[att ^ 1], fin_white},
                                                 Tile{shown_kick->touchback ? "Touchback to" : (shown_kick->next_side & 1) == (att & 1) ? "Returned to" : "Recovered at", fin_spot((float)shown_kick->next_spot, shown_kick->next_side), yellow},
                                                 Tile{"Next", mo.over ? std::string("Final") : live.kind == 0 ? down_part(live.situation) : live.kind == 1 ? std::string("Kickoff") : std::string("Extra point"), orange}};
            else if (kick) {
                // The coverage team ahead of the ball (nearer the receivers' goal than the ball is... no: past it, toward the
                // kicking side's end), and the returner. Four times a second.
                static int64_t kick_at = 0;
                static int ahead = 0;
                static float ret_at = -1.0f;
                if (now_ms() - kick_at >= 250) {
                    kick_at = now_ms();
                    ahead = 0;
                    const float bd = trk.ball_u >= 0.0f ? du(trk.ball_u) : 0.0f;
                    for (int i = 0; i < 7; i++) if (du(trk.pos[(size_t)(mo.kick * 7 + i)][0]) > bd) ahead++;
                    ret_at = trk.ball_u;
                }
                const Tile caught = mo.ret && trk.catch_u >= 0.0f ? Tile{"Caught at", fin_spot(100.0f - trk.catch_u, att), fin_white} : Tile{"Receiving", live.team[att], fin_white};
                const Tile where = mo.ret ? Tile{"Returner", fin_spot(100.0f - ret_at, att), yellow} : Tile{"Kicking", live.team[att ^ 1], yellow};
                t = {caught, where, mo.ret ? Tile{std::string(live.team[att ^ 1]) + " to beat", std::to_string(ahead) + " of 7", fin_white} : lead_tile(live, me)};
            }
            else if (mo.in_play) t = {Tile{"Snap", fin_spot(snap, mo.off), fin_white}, convert_tile((int)snap, marker, mo.off, true), lead_tile(live, mo.off)};
            else {
                const Tile drive_tile = drive.plays > 0 ? Tile{std::string(live.team[att]) + " drive", signed_yds(drive.yards), yellow} : Tile{std::string(live.team[att]) + " drive", "New", fin_white};
                t = {drive_tile, convert_tile(live.spot, live.marker, att, false), needs_tile(live, att)};
            }
            o += fin_tiles(u, t, 671, 144);
        }
        rml = o + fin_footer(u);
        return true;
    }

    // ---- The Booth (mockup booth()): the last play's clip, the headline, and the drive or the score's arithmetic ------------
    // The clip (2:3) loops at play select; at the snap it gives way to the last play's card, dimmed, as the play runs. A result
    // shows for up to 4 s with the next down under it, and a new snap ends it; a score's card holds through the try and the
    // kickoff until the return ends. Nothing in it moves by itself: the document changes with the clock and the moment.
    constexpr float booth_clip_x = 20, booth_clip_y = 263, booth_clip_w = 368, booth_clip_h = 552;

    std::string booth_bars(const MU& u, const std::vector<const GamePlay*>& run, bool last_yellow) {
        std::string o;
        const int count = std::max<int>(1, std::min<int>(8, (int)run.size()));
        const size_t first = run.size() > 8 ? run.size() - 8 : 0;
        const float slot = 799.0f / (float)count;
        for (int i = 0; i < count && first + (size_t)i < run.size(); i++) {
            const GamePlay& g = *run[first + (size_t)i];
            const int val = g.touchdown ? (g.has_gain ? g.gain : 0) : g.has_gain ? g.gain : 0;
            const bool newest = first + (size_t)i == run.size() - 1;
            const char* ink = newest && last_yellow ? yellow : val < 0 ? orange : cyan;
            const float cx = 434.0f + ((float)i + 0.5f) * slot, bw = slot * 0.76f;
            const float h = val > 0 ? std::min(140.0f, (float)val * 3.0f) : 8.0f;  // the tallest label stays under the heading
            o += mbox(u, cx - bw / 2, 785 - h, bw, h, std::string("background-color:") + (val == 0 ? steel : ink) + ";");
            o += mtext(u, cx, 752 - h, slot, 42, newest && last_yellow ? yellow : fin_white, true, val == 0 ? std::string("0") : (val > 0 ? "+" : "") + std::to_string(val));
        }
        return o;
    }

    // clip_ok: there's a clip to run; clip: it runs now (at play select, with no score held).
    std::string panel_booth(int full, const LiveState& live, bool picking, bool clip_ok, bool& clip, Hole& hole) {
        std::lock_guard lock{drive_mutex};
        const Moment mo = fin_moment(live, picking);
        const MU u(full);
        hole = Hole{u.x(booth_clip_x), MU::y(booth_clip_y), u.x(booth_clip_x + booth_clip_w) - u.x(booth_clip_x), MU::y(booth_clip_y + booth_clip_h) - MU::y(booth_clip_y)};
        const int hold = score_hold_index(live, mo);
        clip = clip_ok && picking && hold < 0 && !game_plays.empty();  // after a pick-up the clip memory holds the launch's screens
        std::string o = ground_around(full, clip ? hole : Hole{});
        const int me = mo.me;
        o += fin_header(u, live, mo.ball, mo.over ? "Final" : mo.halftime ? "Halftime" : period_words(live.quarter));
        std::string context;
        if (mo.pregame) context = std::string(live.team[0]) + " vs " + live.team[1];
        else if (mo.halftime) context = "Halftime";
        else if (mo.over) context = winner(live) + " wins";
        else if (mo.kickoff) context = std::string(live.team[mo.kick]) + " kick coverage  /  " + live.team[mo.kick ^ 1] + " return";
        else if (mo.extra) context = std::string(live.team[mo.off]) + " extra point";
        else context = std::string(live.team[me]) + (mo.off == me ? " offense" : " defense");
        o += fin_id_row(u, "The Booth", context, mo.live ? "Live" : mo.picking ? "Play select" : mo.after ? "Whistle" : mo.over ? "Final" : mo.halftime ? "Halftime" : "Pre-snap", mo.live);

        const GamePlay* last = game_plays.empty() ? nullptr : &game_plays.back();
        const GamePlay* scored = hold >= 0 ? &game_plays[(size_t)hold] : nullptr;
        int scorer = -1, scored_pts = 0;
        if (scored != nullptr) {
            scorer = scored->scored[0] >= scored->scored[1] ? 0 : 1;
            for (size_t i = (size_t)hold; i < game_plays.size(); i++) scored_pts += game_plays[i].scored[scorer];
        }

        // The left: the clip, the score's card, or the last play's card.
        const float cx = booth_clip_x, cy = booth_clip_y, cw = booth_clip_w, ch = booth_clip_h;
        if (scored != nullptr) {
            o += mframe(u, cx, cy, cw, ch, true, fin_panel2);
            o += mbox(u, cx + 15, cy + 12, cw - 30, 42, "background-color:#020712;");
            o += mtext(u, cx + cw / 2, cy + 33, cw - 40, 30, cyan, true, "Last score");
            const std::string logo = team_logo(scorer);
            if (!logo.empty()) {
                const float aspect = team_logo_aspect(scorer);
                int lh = MU::y(150), lw = (int)((float)lh * aspect);
                if (lw > u.x(300)) { lw = u.x(300); lh = (int)((float)lw / aspect); }
                o += "<img src=\"" + logo + "\" style=\"position:absolute;left:" + std::to_string(u.x(cx + cw / 2) - lw / 2) + "dp;top:" + std::to_string(MU::y(cy + 154) - lh / 2) + "dp;width:" +
                     std::to_string(lw) + "dp;height:" + std::to_string(lh) + "dp;\"/>";
            }
            o += mtext(u, cx + cw / 2, cy + 320, cw - 30, 167, yellow, true, "+" + std::to_string(scored_pts));
            o += mtext(u, cx + cw / 2, cy + 423, cw - 30, 51, fin_white, true, live.team[scorer]);
            std::string how = scored->field_goal || (scored->scored[scorer] == 3) ? "Field goal" : scored->scored[scorer] == 2 ? "Safety" : "TD";
            if (how == "TD") {
                const GamePlay* try_play = (size_t)hold + 1 < game_plays.size() ? &game_plays[(size_t)hold + 1] : nullptr;
                if (try_play == nullptr) how = "TD  /  try next";
                else how = try_play->scored[scorer] >= 2 ? "TD  +  2 points" : try_play->scored[scorer] == 1 ? "TD  +  extra point" : "TD  /  try no good";
            }
            o += mbox(u, cx + 15, cy + ch - 56, cw - 30, 42, "background-color:#020712;");
            o += mtext(u, cx + cw / 2, cy + ch - 35, cw - 40, 29, fin_white, true, how);
        }
        else {
            if (clip) o += box_at(hole.x - 3, hole.y - 3, hole.w + 6, hole.h + 6, "border-width:3dp;border-color:#355975;border-radius:4dp;");
            else {
                // No clip to run (in a play, or none kept): the last play's team and gain, the same frame.
                o += mframe(u, cx, cy, cw, ch, false, fin_panel2);
                const int side = last != nullptr ? (last->side & 1) : (live.offense & 1);
                const std::string logo = team_logo(side);
                if (!logo.empty()) {
                    const float aspect = team_logo_aspect(side);
                    int lh = MU::y(170), lw = (int)((float)lh * aspect);
                    if (lw > u.x(300)) { lw = u.x(300); lh = (int)((float)lw / aspect); }
                    o += "<img src=\"" + logo + "\" style=\"position:absolute;left:" + std::to_string(u.x(cx + cw / 2) - lw / 2) + "dp;top:" + std::to_string(MU::y(cy + 220) - lh / 2) +
                         "dp;width:" + std::to_string(lw) + "dp;height:" + std::to_string(lh) + "dp;\"/>";
                }
                else o += mtext(u, cx + cw / 2, cy + 220, cw - 40, 120, fin_white, true, live.team[side]);
                if (last != nullptr) o += mtext(u, cx + cw / 2, cy + 380, cw - 40, 96, gain_tint(*last), true, last->snap_kind == 1 ? std::string("Kickoff") : gain_text(*last));
                if (mo.live) o += mbox(u, cx, cy, cw, ch, "background-color:#020712a0;border-radius:6dp;");  // dimmed while the play runs
            }
            // The bands over it: what it is, and the gain.
            o += mbox(u, cx, cy, cw, 53, "background-color:#020712;");
            o += mbox(u, cx, cy + ch - 53, cw, 53, "background-color:#020712;");
            static const bool lean = getenv("BLITZ_LEAN") != nullptr;
            const int secs = (int)std::lround((float)blitz_ds_clip_frames * (lean ? 0.125f : 0.0625f));
            char top[48];
            if (clip) snprintf(top, sizeof(top), "Last play    /    %02d sec", secs);
            else snprintf(top, sizeof(top), mo.live ? "Last play    /    held" : "Last play");
            o += mtext(u, cx + cw / 2, cy + 26, cw - 30, 30, cyan, true, top);
            const std::string bottom = last == nullptr ? std::string("First play") : std::string(live.team[last->side & 1]) + "    " + (last->snap_kind == 1 ? std::string("kickoff") : gain_text(*last));
            o += mtext(u, cx + cw / 2, cy + ch - 26, cw - 30, 35, fin_white, true, bottom);
        }
        o += image_at("chrome_corner_tl", u.x(cx) - 4, MU::y(cy) - 4, 30, 30) + image_at("chrome_corner_tr", u.x(cx + cw) + 4 - 30, MU::y(cy) - 4, 30, 30) +
             image_at("chrome_corner_bl", u.x(cx) - 4, MU::y(cy + ch) + 4 - 30, 30, 30) + image_at("chrome_corner_br", u.x(cx + cw) + 4 - 30, MU::y(cy + ch) + 4 - 30, 30, 30);

        // The headline: a score held, a result for 4 s (a new snap ends it), else the down.
        std::string small, big, sub;
        const int64_t since = now_ms() - last_play_ms.load();
        const bool result = last != nullptr && !mo.live && since >= 0 && since < 4000 && !mo.presnap;
        if (mo.pregame) { small = "Kickoff"; big = std::string(live.team[0]) + " vs " + live.team[1]; sub = next_down_words(live); }
        else if (mo.halftime) { small = std::string(live.team[0]) + " " + std::to_string(live.points[0]) + "   /   " + live.team[1] + " " + std::to_string(live.points[1]); big = "Halftime"; sub = next_down_words(live) + " to start the half"; }
        else if (scored != nullptr) {
            const int before_me = hold > 0 ? game_plays[(size_t)hold - 1].points[scorer] - game_plays[(size_t)hold - 1].points[scorer ^ 1] : 0;
            const int after_me = live.points[scorer] - live.points[scorer ^ 1];
            const bool td = scored->scored[scorer] >= 6;
            small = std::string(live.team[scorer]) + "   /   " + (td ? (scored->touchdown && scored->has_gain ? std::to_string(scored->gain) + "-yard TD" : std::string("Touchdown")) : scored->scored[scorer] == 3 ? std::string("Field goal") : std::string("Safety"));
            auto state = [](int d) { return d > 0 ? std::to_string(d) + " up" : d < 0 ? std::to_string(-d) + " down" : std::string("level"); };
            if (before_me < 0 && after_me > 0) big = "Lead change";
            else if (after_me == 0) big = "All square";
            else big = td ? "Touchdown" : scored->scored[scorer] == 3 ? "Field goal" : "Safety";
            sub = "From " + state(before_me) + " to " + state(after_me);
        }
        else if (result) {
            const GamePlay& g = *last;
            small = (g.snap_kind == 0 && g.down >= 1 ? ordinal_down(g.down) : std::string(g.snap_kind == 1 ? "Kickoff" : "Try")) + "   /   " + (g.snap_kind == 1 ? kickoff_words(g) : gain_text(g));
            big = result_headline(g, live);
            sub = (live.offense & 1) != me ? std::string(live.team[live.offense & 1]) + " has " + next_down_words(live) : next_down_words(live);
            if (g.snap_kind == 1 || live.kind != 0) sub = next_down_words(live);
        }
        else {
            const int off = mo.off;
            if (mo.kickoff) { small = std::string(live.team[mo.kick]) + "   /   kickoff"; big = "Kickoff"; sub = std::string(live.team[mo.kick ^ 1]) + " receives"; }
            else if (mo.extra) { small = std::string(live.team[off]) + "   /   try"; big = "Extra point"; sub = std::string(live.team[0]) + " " + std::to_string(live.points[0]) + "  -  " + live.team[1] + " " + std::to_string(live.points[1]); }
            else {
                const std::string where = where_part(mo.situation);
                const int marker = mo.in_play ? trk.snap_marker : live.marker;
                small = std::string(live.team[off]) + (where.empty() ? "" : "   /   " + spot_words(where, off));
                big = down_part(mo.situation);
                sub = std::string(live.team[off]) + (marker >= 100 ? " needs the end zone" : " needs the " + spot_words(marker, off));
            }
        }
        o += mframe(u, 407, 263, 853, 244, true);
        o += mtext(u, 833, 316, 771, 34, cyan, true, small);
        o += mtext(u, 833, 396, 771, 102, yellow, true, big);
        o += mtext(u, 833, 474, 756, 33, fin_white, false, sub);

        // The lower right.
        o += mframe(u, 407, 525, 853, 290, false);
        const int att = mo.att;
        if (mo.halftime || mo.pregame) {
            const std::array<SideStats, 2> st = game_stats();
            o += mtext(u, 435, 570, 500, 37, fin_white, true, mo.halftime ? (track_at < 0 || track_from_kickoff() ? std::string("First half") : "Since " + pickup_words()) : std::string("Matchup"), "left");
            const struct { const char* name; std::string a, b; } lines[] = {
                {"Plays", std::to_string(st[0].plays), std::to_string(st[1].plays)},
                {"Yards", std::to_string(st[0].yards), std::to_string(st[1].yards)},
                {"First downs", std::to_string(st[0].first_downs), std::to_string(st[1].first_downs)},
                {"Turnovers", std::to_string(st[0].turnovers), std::to_string(st[1].turnovers)},
            };
            o += mtext(u, 1010, 570, 120, 34, cyan, true, live.team[0]);
            o += mtext(u, 1160, 570, 120, 34, cyan, true, live.team[1]);
            for (int i = 0; i < 4; i++) {
                const float y = 625 + 46.0f * (float)i;
                o += mtext(u, 440, y, 400, 27, steel, false, lines[i].name, "left");
                o += mtext(u, 1010, y, 120, 36, fin_white, true, mo.pregame ? std::string("\xE2\x80\x94") : lines[i].a);
                o += mtext(u, 1160, y, 120, 36, fin_white, true, mo.pregame ? std::string("\xE2\x80\x94") : lines[i].b);
            }
        }
        else if (scored != nullptr) {
            const std::vector<const GamePlay*> run = drive_run(scorer, true);
            char head[64];
            snprintf(head, sizeof(head), "%d play%s    /    %d yds", (int)run.size(), run.size() == 1 ? "" : "s", run_yards(run));
            o += mtext(u, 435, 570, 420, 37, fin_white, true, scored->defense_td || scored->safety || scored->snap_kind != 0 ? "Scoring play" : "Scoring drive", "left");
            if (scored->safety) o += mtext(u, 833, 690, 760, 60, yellow, true, std::string(live.team[scorer]) + " on the safety");
            else if (!scored->defense_td && scored->snap_kind != 0) o += mtext(u, 833, 690, 760, 60, yellow, true, std::string(live.team[scorer]) + " on the kickoff");
            else if (!scored->defense_td) {
                o += mtext(u, 1232, 570, 380, 34, cyan, true, head, "right");
                o += booth_bars(u, run, true);
            }
            else o += mtext(u, 833, 690, 760, 60, yellow, true, std::string(live.team[scorer]) + (scored->takeaway_td ? " on the turnover" : " on the return"));
        }
        else if (att == me && !mo.kickoff && !mo.extra) {
            const std::vector<const GamePlay*> run = drive_run(att, false);
            char head[64];
            const int plays = drive.plays > 0 ? drive.plays : (int)run.size();
            const int yards = drive.plays > 0 ? drive.yards : run_yards(run);
            if (mo.live) {
                // Quiet in a play: how far the drive has come, from where it began to the snap.
                const int start = drive.plays > 0 ? drive_start : live.spot;
                const int snap = mo.spot;
                snprintf(head, sizeof(head), "%s   to   %s", spot_words(start, att).c_str(), spot_words(snap, att).c_str());
                o += mtext(u, 438, 575, 380, 37, fin_white, true, "This drive", "left");
                o += mtext(u, 1226, 575, 420, 35, cyan, true, head, "right");
                o += mbox(u, 440, 615, 787, 98, "background-color:#14682c;");
                for (int i = 0; i <= 10; i++) o += mbox(u, 454 + (float)i * 76, 615, 2, 98, "background-color:#83bd96;");
                auto sx = [&](int yard) { return 454.0f + 760.0f * (float)std::clamp(yard, 0, 100) / 100.0f; };
                if (snap != start) o += mbox(u, std::min(sx(start), sx(snap)), 654, std::fabs(sx(snap) - sx(start)), 21, std::string("background-color:") + (snap > start ? yellow : orange) + ";");
                o += mbox(u, sx(start) - 3, 615, 6, 98, std::string("background-color:") + fin_blue + ";");
                o += football_at(u.x(sx(snap)), MU::y(664), u.x(78));
                o += mtext(u, 576, 763, 229, 27, steel, false, "Start   " + spot_words(start, att));
                char tail[64];
                snprintf(tail, sizeof(tail), "%d yards in %d play%s", yards, plays, plays == 1 ? "" : "s");
                o += mtext(u, 1040, 763, 362, 27, fin_white, false, tail);
            }
            else {
                snprintf(head, sizeof(head), "%d play%s    /    %d yds", plays, plays == 1 ? "" : "s", yards);
                o += mtext(u, 435, 570, 420, 37, fin_white, true, "Current drive", "left");
                o += mtext(u, 1232, 570, 380, 34, cyan, true, head, "right");
                if (run.empty()) o += mtext(u, 833, 700, 760, 50, steel, true, "First play of the drive");
                else o += booth_bars(u, run, true);
            }
        }
        else {
            // The other side has it (or a kickoff's coming): the arithmetic, if it scores.
            const int side = mo.kickoff ? mo.kick ^ 1 : att;
            o += mtext(u, 436, 573, 420, 36, fin_white, true, std::string("If ") + live.team[side] + " scores", "left");
            const int left_s = live.clock_seconds;
            const std::string left_words = live.quarter >= 3 && left_s < 60 ? std::to_string(left_s) + " seconds left" : std::string(quarter_short(live.quarter)) + "   " + clock_of(left_s) + " left";
            o += mtext(u, 1227, 573, 380, 33, cyan, true, left_words, "right");
            o += mbox(u, 832, 611, 3, 172, std::string("background-color:") + fin_edge + ";");
            for (int i = 0; i < 2; i++) {
                const float x = 620.0f + 425.0f * (float)i;
                const int pts = i ? 6 : 3;
                int a[2] = {live.points[0], live.points[1]};
                a[side] += pts;
                const int lead = a[0] > a[1] ? 0 : a[1] > a[0] ? 1 : -1;
                std::string verdict = lead < 0 ? "Tied" : lead == side ? std::string(live.team[side]) + (live.points[side] >= live.points[side ^ 1] ? " still leads" : " leads") : std::string(live.team[lead]) + " still leads";
                if (i == 1 && lead == side) verdict += " before try";
                o += mtext(u, x, 634, 359, 27, steel, false, i ? "Touchdown" : "Field goal");
                o += mtext(u, x, 702, 380, 72, lead == me ? cyan : lead < 0 ? fin_white : orange, true, std::to_string(a[0]) + " \xE2\x80\x93 " + std::to_string(a[1]));
                o += mtext(u, x, 774, 380, 32, lead == me ? cyan : lead < 0 ? fin_white : orange, true, verdict);
            }
        }
        return o + fin_footer(u);
    }

    // During a play: three icons that only ever move (ds_view moves them by id), so it's parsed once.
    std::string panel_badges() {
        std::lock_guard lock{badges_mutex};
        std::string out;
        constexpr float size = 94.0f;  // as on the first screen (receiver_targets.cpp), in 1080-high units
        for (int k = 0; k < (int)badges.size(); k++) {
            char style[360];
            snprintf(style, sizeof(style), "display:none;position:absolute;width:%.0fdp;height:%.0fdp;border-width:3dp;border-color:#ffffffdc;border-radius:%.0fdp;background-color:#080c1cc8;text-align:center;line-height:%.0fdp;font-family:promptfont;font-size:%.0fdp;color:#ffffff;margin-left:-%.0fdp;margin-top:-%.0fdp;",
                     size, size, size * 0.5f, size - 6.0f, size * 0.62f, size * 0.5f, size);
            out += "<div id=\"b" + std::to_string(k) + "\" style=\"";
            out += style;
            out += "\">" + badges[(size_t)k].glyph + "</div>";
        }
        return out;
    }

    // The ring for a tap on the second window (ds_touch.cpp has the first's), in its panel. Not the picture's three icons,
    // which are parsed once.
    std::string second_mark(int full) {
        if (blitz_ds_panel_first || now_ms() >= blitz::second_mark_until.load()) return "";
        constexpr int size = 120;
        return box_at((int)(blitz::second_mark_x.load() * (float)full) - size / 2, (int)(blitz::second_mark_y.load() * 1080.0f) - size / 2, size, size, "border-width:8dp;border-color:#ffffffdc;border-radius:60dp;");
    }

    void log_state(const char* what) { fprintf(stderr, "[ds] %s\n", what); }
}

namespace blitz {
    // For On Air (on_air.cpp): a side's logo as pixels, the shape it's drawn at (width over height) and its colour.
    bool team_logo_pixels(int side, std::vector<uint8_t>& rgba, int& w, int& h, float& aspect) { return logo_pixels(side, rgba, w, h, aspect); }
    std::string team_primary(int side) { return team_color(side); }
#if BLITZ_MODERN
    // The same for a logo's file, with no game on: On Air's preview in Settings.
    bool logo_file_pixels(const std::vector<uint8_t>& file, std::vector<uint8_t>& rgba, int& w, int& h, float& aspect) {
        std::vector<char> px;
        uint32_t pw = 0, ph = 0;
        if (file.size() < 24 || !wms_rgba(file, px, pw, ph) || pw == 0 || ph == 0) return false;
        auto be = [&](size_t o) { return (uint32_t)file[o] << 24 | (uint32_t)file[o + 1] << 16 | (uint32_t)file[o + 2] << 8 | file[o + 3]; };
        const uint32_t draw_w = be(16), draw_h = be(20);
        rgba.assign(px.begin(), px.end());
        w = (int)pw;
        h = (int)ph;
        aspect = draw_w > 0 && draw_h > 0 && draw_w <= 1024 && draw_h <= 1024 ? (float)draw_w / (float)draw_h : (float)pw / (float)ph;
        return true;
    }
#else
    bool logo_file_pixels(const std::vector<uint8_t>&, std::vector<uint8_t>&, int&, int&, float&) { return false; }
#endif

    bool two_screens_setting();  // config.cpp
    void ds_settings_found();    // config.cpp
    void ds_second_seen();       // config.cpp
    void ds_screens_update(SDL_Window* window);  // config.cpp

    namespace {
        std::mutex second_mutex;
        void* second_a = nullptr;
        void* second_b = nullptr;
    }

    // The second screen came or went (Android's surface; the Mac's stand-in). w, h in pixels. Any thread. Used now if
    // the setting allows it (on by default), else when it's turned on.
    void ds_second_screen(void* a, void* b, int w, int h) {
        fprintf(stderr, "[ds] second screen: %s %dx%d\n", a != nullptr ? "on" : "off", w, h);
        std::lock_guard lock{second_mutex};
        second_a = a;
        second_b = b;
        if (a == nullptr) {
            have_second = false;
            blitz_ds_mode = 0;
            blitz_ds_set_window(nullptr, nullptr);
            return;
        }
        second_w = w;
        second_h = h;
        shapes_changed = true;
    }

    void ds_set_swapped(bool on) {
        swapped = on;
        apply_shapes();
        fprintf(stderr, "[ds] upper screen is the %s window\n", on ? "first" : "second");
    }

    // BlitzActivity: the display each window is on (the first, the game's own; the second, the other screen).
    void ds_set_display_ids(int first, int second) {
        display_first = first;
        display_second = second;
        fprintf(stderr, "[ds] windows: the first on display %d, the second on display %d\n", first, second);
    }

    // tall_view.cpp, at each change of which window has what (ds_layout.h): one line that says it all.
    //   [ds] mode=Companion moment=game game=top (display 0, first window) other=bottom (display 2, second window): drive board rt64=2
    void ds_log_layout(const char* mode, const char* moment, const ds_layout::Out& out) {
        const bool first_upper = swapped.load();
        auto where = [&](bool first_window) {
            const bool upper = first_window == first_upper;
            const int id = first_window ? display_first.load() : display_second.load();
            char b[96];
            if (id >= 0) snprintf(b, sizeof(b), "%s (display %d, %s window)", upper ? "top" : "bottom", id, first_window ? "first" : "second");
            else snprintf(b, sizeof(b), "%s (%s window)", upper ? "top" : "bottom", first_window ? "first" : "second");
            return std::string(b);
        };
        if (out.rt64 == 1) {
            fprintf(stderr, "[ds] mode=%s moment=%s game=both screens: %s and %s rt64=1\n", mode, moment, where(true).c_str(), where(false).c_str());
            return;
        }
        const bool game_first = out.rt64 == 2;
        const int screens = blitz_ds_screen_mode;
        const char* other = "drive board";
        if (game_first) {  // the second window's panel
            if (screens == ds_layout::Stylus && out.stylus_second) other = "stylus wheel in a play, else the drive board";
        }
        else if (!out.panel_first) {  // the first window's own
            other = screens == ds_layout::Stylus ? "stylus wheel" : screens == ds_layout::Controller ? "touch controller" : "BLITZ DS title";
        }
        fprintf(stderr, "[ds] mode=%s moment=%s game=%s other=%s: %s rt64=%d panel_first=%d stylus_second=%d\n", mode, moment,
                where(game_first).c_str(), where(!game_first).c_str(), other, out.rt64, out.panel_first ? 1 : 0, out.stylus_second ? 1 : 0);
        if (screens == ds_layout::Controller && game_first) fprintf(stderr, "[ds] Controller: the touch controller shares the game's window (top) here\n");
    }

    // Tapping the first window. On a Mac, the mouse on either.
    namespace {
        Uint32 second_window = 0;

#if !defined(__APPLE__)
        // Every finger, before anything can refuse it, where touch is in question: what the panel reports out to its edges,
        // and whether a stretch with no tap lines had any touch at all. Down, then how far it went when it lifts. [ds] tap
        // lines are what became of them.
        void touch_raw(const SDL_Event* e) {
            if (e->type != SDL_FINGERDOWN && e->type != SDL_FINGERMOTION && e->type != SDL_FINGERUP) return;
            static const bool lean = getenv("BLITZ_LEAN") != nullptr;
            if (!have_second.load() && !lean) return;
            static bool down = false;
            static SDL_FingerID finger = 0;
            static float low_x = 0, high_x = 0, low_y = 0, high_y = 0;
            static Uint32 since = 0;
            const SDL_TouchFingerEvent& f = e->tfinger;
            if (e->type == SDL_FINGERDOWN) {
                fprintf(stderr, "[touch raw] down %.3f,%.3f finger %lld\n", f.x, f.y, (long long)f.fingerId);
                hints_touched();  // the lower screen's touches send a tip away too
                if (down && f.fingerId != finger) return;  // the first finger's the one followed
                down = true;
                finger = f.fingerId;
                low_x = high_x = f.x;
                low_y = high_y = f.y;
                since = f.timestamp;
                return;
            }
            if (!down || f.fingerId != finger) return;
            low_x = std::min(low_x, f.x);
            high_x = std::max(high_x, f.x);
            low_y = std::min(low_y, f.y);
            high_y = std::max(high_y, f.y);
            if (e->type == SDL_FINGERUP) {
                fprintf(stderr, "[touch raw] up: x %.3f-%.3f, y %.3f-%.3f, %u ms\n", low_x, high_x, low_y, high_y, (unsigned)(f.timestamp - since));
                down = false;
            }
        }
#endif

        // Taps the event watch saw, handled on the main thread (ds_update). An SDL event watch runs with SDL's own locks held
        // (its watcher lock; the joystick lock too, for a pad's event from Android's UI thread), so it must never wait on the
        // UI lock: the draw holds that while it asks SDL about controllers (touch_only's SDL_NumJoysticks, a pad's profile).
        // On an RG DS with two screens, a pad press in Settings froze the game that way (2026-11-15): the present thread in
        // the draw waited for the joystick lock, Android's UI thread (a pad release) held it and waited for the watcher lock,
        // and SDL's thread held that here, waiting for the UI lock.
        struct PendingTap { int screen; float x, y; bool mouse; };
        std::mutex pending_taps_mutex;  // held only to push or swap
        std::vector<PendingTap> pending_taps;

        int tap_watch(void*, SDL_Event* e) {
#if !defined(__APPLE__)
            touch_raw(e);
            if (e->type == SDL_FINGERDOWN) {
                std::lock_guard lock{pending_taps_mutex};
                pending_taps.push_back({0, e->tfinger.x, e->tfinger.y, false});
            }
#else
            // The wheel on the second window (ds_layout.h): the mouse there is its finger, held and moved too.
            if (second_window != 0 && (e->type == SDL_MOUSEBUTTONDOWN || e->type == SDL_MOUSEBUTTONUP || e->type == SDL_MOUSEMOTION)) {
                const bool motion = e->type == SDL_MOUSEMOTION;
                const Uint32 id = motion ? e->motion.windowID : e->button.windowID;
                const bool held_left = motion ? (e->motion.state & SDL_BUTTON_LMASK) != 0 : e->button.button == SDL_BUTTON_LEFT;
                if (id == second_window && held_left && (motion ? e->motion.which : e->button.which) != SDL_TOUCH_MOUSEID) {
                    SDL_Window* win = SDL_GetWindowFromID(id);
                    int w = 0, h = 0;
                    if (win != nullptr) SDL_GetWindowSize(win, &w, &h);
                    if (w > 0 && h > 0) {
                        const float x = (float)(motion ? e->motion.x : e->button.x) / w, y = (float)(motion ? e->motion.y : e->button.y) / h;
                        stylus_second_touch(e->type == SDL_MOUSEBUTTONDOWN ? 0 : motion ? 1 : 2, 0, x, y);
                    }
                }
            }
            if (e->type == SDL_MOUSEBUTTONDOWN && e->button.button == SDL_BUTTON_LEFT && e->button.which != SDL_TOUCH_MOUSEID) {
                SDL_Window* win = SDL_GetWindowFromID(e->button.windowID);
                if (win == nullptr) return 1;
                int w = 0, h = 0;
                SDL_GetWindowSize(win, &w, &h);
                if (w > 0 && h > 0) {
                    std::lock_guard lock{pending_taps_mutex};
                    pending_taps.push_back({e->button.windowID == second_window ? 1 : 0, (float)e->button.x / w, (float)e->button.y / h, true});
                }
            }
#endif
            return 1;
        }

        // Main thread (ds_update): what tap_watch used to do on the spot.
        void handle_pending_taps() {
            std::vector<PendingTap> taps;
            {
                std::lock_guard lock{pending_taps_mutex};
                if (pending_taps.empty()) return;
                taps.swap(pending_taps);
            }
            for (const PendingTap& t : taps) {
                if (!have_second.load() || !ultramodern::is_game_started() || recompui::is_context_capturing_input()) {
                    if (!t.mouse) tap_mark(0, t.x, t.y);  // one screen, or a menu's: still felt
                    continue;
                }
                ds_tap(t.screen, t.x, t.y);
            }
        }
    }

    // A Mac test: a second window above the game's (BLITZ_DS=1). Screens are as big as the first window.
    void ds_window_created(SDL_Window* window) {
        SDL_AddEventWatch(tap_watch, nullptr);
#if defined(__APPLE__) && !defined(BLITZ_IOS)
        if (getenv("BLITZ_DS") == nullptr) return;
        int w = 0, h = 0, x = 0, y = 0;
        SDL_GetWindowSize(window, &w, &h);
        SDL_GetWindowPosition(window, &x, &y);
        int gap = 70;
        y = std::max(40, y);
        int second_width = w, second_height = h;  // BLITZ_DS_SECOND=WxH: a differently sized screen
        if (const char* size = getenv("BLITZ_DS_SECOND")) sscanf(size, "%dx%d", &second_width, &second_height);
        SDL_Window* second = SDL_CreateWindow("BLITZ DS: upper screen", x, y, second_width, second_height, SDL_WINDOW_METAL | SDL_WINDOW_ALLOW_HIGHDPI);
        SDL_SetWindowPosition(window, x, y + second_height + gap);
        if (second == nullptr) {
            fprintf(stderr, "[ds] no second window: %s\n", SDL_GetError());
            return;
        }
        SDL_MetalView view = SDL_Metal_CreateView(second);
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        SDL_GetWindowWMInfo(second, &info);
        int pw = w, ph = h;
        SDL_GetWindowSizeInPixels(second, &pw, &ph);
        second_window = SDL_GetWindowID(second);
        ds_second_screen(info.info.cocoa.window, SDL_Metal_GetLayer(view), pw, ph);
#else
        (void)window;
#endif
    }

    // The live command DSSTACK (the dev kit): the Mac test's two windows one above the other at one size, as the Duo is
    // held, sized so both fit on the screen (width: as asked, else the game window's, smaller if they wouldn't fit).
    namespace { std::atomic<int> stack_wanted{-1}; }
    void ds_stack_request(int width) { stack_wanted = width < 0 ? 0 : width; }
    void ds_stack_apply(SDL_Window* first) {  // the main thread, each loop (main.cpp window_size_update)
        int width = stack_wanted.exchange(-1);
        if (width < 0 || first == nullptr) return;
#if defined(__APPLE__) && !defined(BLITZ_IOS)
        SDL_Window* second = second_window != 0 ? SDL_GetWindowFromID(second_window) : nullptr;
        if (second == nullptr) {
            fprintf(stderr, "[ds] DSSTACK: no second window (BLITZ_DS=1)\n");
            return;
        }
        // Each window keeps its own shape and the two their sizes to each other (a wide upper screen over a 4:3 lower one:
        // BLITZ_DS_SECOND), scaled together to fit the screen; `width`, if given, is the lower window's.
        int w = 0, h = 0, sw = 0, sh = 0;
        SDL_GetWindowSize(first, &w, &h);
        SDL_GetWindowSize(second, &sw, &sh);
        if (w <= 0 || h <= 0) { w = 900; h = 675; }
        if (sw <= 0 || sh <= 0) { sw = w; sh = h; }
        int display = SDL_GetWindowDisplayIndex(first);
        SDL_Rect usable{0, 0, 1440, 900};
        SDL_GetDisplayUsableBounds(display < 0 ? 0 : display, &usable);
        const int title = 28, gap = title + 8;  // the lower window's title bar, and a hinge's worth
        float f = width > 0 ? (float)width / (float)w : 1.0f;
        f = std::min(f, (float)(usable.h - title - gap) / (float)(h + sh));
        f = std::min(f, (float)(usable.w - 24) / (float)std::max(w, sw));
        const int lw = std::max(160, (int)(w * f)), lh = std::max(120, (int)(h * f));
        const int uw = std::max(160, (int)(sw * f)), uh = std::max(90, (int)(sh * f));
        const int cx = usable.x + 12 + std::max(lw, uw) / 2, y = usable.y + title;
        if (SDL_GetWindowFlags(first) & SDL_WINDOW_MAXIMIZED) SDL_RestoreWindow(first);
        SDL_SetWindowSize(second, uw, uh);
        SDL_SetWindowPosition(second, cx - uw / 2, y);
        SDL_SetWindowSize(first, lw, lh);
        SDL_SetWindowPosition(first, cx - lw / 2, y + uh + gap);
        int pw = uw, ph = uh;
        SDL_GetWindowSizeInPixels(second, &pw, &ph);
        void* a = nullptr;
        void* b = nullptr;
        {
            std::lock_guard lock{second_mutex};
            a = second_a;
            b = second_b;
        }
        if (a != nullptr) ds_second_screen(a, b, pw, ph);
        fprintf(stderr, "[ds] DSSTACK: upper %dx%d over lower %dx%d, centred on %d, the game's below\n", uw, uh, lw, lh, cx);
#endif
    }

    namespace { int first_w_now = 0, first_h_now = 0; }

    long host_total_memory_mb() {
#if defined(__ANDROID__)
        struct sysinfo info;
        if (sysinfo(&info) == 0) return (long)(((uint64_t)info.totalram * info.mem_unit) >> 20);
#endif
        return 0;
    }

    // What this run's been limited to: the Graphics tab's Apply brings the saved choices back, so they're held every tick.
    namespace {
        ultramodern::renderer::Resolution res_cap = ultramodern::renderer::Resolution::Auto;
        bool no_msaa = false, capped_rr = false;
        // What ds_set_quality chose, before any saved limits: a change of screen count starts again from these.
        ultramodern::renderer::Resolution quality_cap = ultramodern::renderer::Resolution::Auto;
        bool quality_no_msaa = false;

        // The resolution and antialiasing the player chose, before any limit: Settings' Apply, or a second screen, starts from them.
        ultramodern::renderer::GraphicsConfig chosen{};
        bool chosen_known = false;

        int res_rank(ultramodern::renderer::Resolution r) {
            using ultramodern::renderer::Resolution;
            return r == Resolution::Original ? 0 : r == Resolution::Original2x ? 1 : 2;
        }

        void hold_caps() {
            using namespace ultramodern::renderer;
            GraphicsConfig c = get_graphics_config();
            static GraphicsConfig held{};
            if (!chosen_known || c.res_option != held.res_option || c.msaa_option != held.msaa_option) {
                chosen = c;
                chosen_known = true;
            }
            bool change = false;
            bool exact = false;
#ifdef __ANDROID__
            // Potato Mode's two screens, or a recipe's scale (BlitzRecipe.java): Two-Screen Sharpness says exactly, and nothing steps it.
            // 1x is the original resolution, the setup the team called almost there; the others are 2x at that scale (blitz_2x_scale).
            static const bool lean = getenv("BLITZ_LEAN") != nullptr, recipe_scale = getenv("BLITZ_RECIPE_SCALE") != nullptr;
            if (lean && (have_second.load() || recipe_scale)) {
                exact = true;
                const Resolution want = potato_scale() <= 1.0 ? Resolution::Original : Resolution::Original2x;
                if (c.res_option != want) { c.res_option = want; change = true; }
            }
#endif
            if (!exact) {
                // A cap saved at the original resolution still leaves two screens free to choose more.
                const Resolution cap = have_second.load() && res_cap == Resolution::Original ? Resolution::Original2x : res_cap;
                if (res_rank(c.res_option) > res_rank(cap)) { c.res_option = cap; change = true; }
            }
            if (no_msaa && c.msaa_option != Antialiasing::None) { c.msaa_option = Antialiasing::None; change = true; }
            if (capped_rr && c.rr_option != RefreshRate::Original) { c.rr_option = RefreshRate::Original; change = true; }
            if (change) {
                fprintf(stderr, "[ds] quality limits held\n");
                set_graphics_config(c);
            }
            held = c;
        }
    }

    // BLITZ DS protects smoothness (team). The first guess comes from memory; if play still can't hold its frame rate it
    // steps down by itself (ds_update). All for this run: the Graphics tab's saved choices aren't touched.
    // BLITZ_DS_PROFILE=low|mid|high overrides the guess, BLITZ_DS_FPS_FLOOR=<fps> the rate it holds to.
    // 2x, not original: the two screens share the game's lines, so original is half of them per screen, and the
    // scoreboard can't be read (Mac, 2026-10-31).
    void ds_set_quality() {
        using namespace ultramodern::renderer;
        static bool done = false;  // comes back with the screen after the app's been away
        if (done) return;
        done = true;
        long mb = host_total_memory_mb();
        const char* env = getenv("BLITZ_DS_PROFILE");
        const bool lean = getenv("BLITZ_LEAN") != nullptr;
        std::string profile = env != nullptr ? env : lean ? "low" : mb <= 0 ? "high" : mb < 2500 ? "low" : mb < 5000 ? "mid" : "high";
        fprintf(stderr, "[ds] quality profile %s (%ld MB)\n", profile.c_str(), mb);
        low_profile = profile == "low";  // Coach's Map is off there (Scoreboard stands in)
        // Auto over two screens takes both panels' lines: 12x on a Surface Duo, 13 fps. 4x with MSAA held ~29 there (the team's sweep,
        // 2026-11-26: 8x 22, 6x 25 with or without MSAA). BLITZ_DS_RES_MAX=<n> overrides; GFX dsmax=N live (rt64 0043).
        {
            const char* cap = getenv("BLITZ_DS_RES_MAX");
            blitz_ds_res_max = cap != nullptr ? atoi(cap) : 3;  // 4x dipped below the guard in real play (team, 11-27)
        }
        // The first thing to go when a frame rate won't hold (hold_frame_rate), but on from 800 MB: an RG DS (950 MB) has
        // ~290 MB free in a game and the clip takes ~47 MB (the team wants it there, 2026-11-02). It was off in the low profile.
        blitz_ds_clip_enabled = (mb > 0 && mb < 800) ? 0 : 1;
        if (profile == "high") return;
        // About 1 GB of RAM: original resolution on its one screen (2x was too slow). Two screens go by Sharpness (hold_caps).
        res_cap = lean && mb > 0 && mb < 1500 ? Resolution::Original : Resolution::Original2x;  // 1 GB: every texture counts
        if (getenv("BLITZ_SAFE_START") != nullptr) res_cap = Resolution::Original;  // BlitzActivity.safeStartCheck: for this launch only
        no_msaa = true;
        capped_rr = true;
        quality_cap = res_cap;
        quality_no_msaa = no_msaa;
    }

#ifdef __ANDROID__
    // How sharp this device plays, kept in <app folder>/gfx_limits.txt and stepped by quality_ladder.h: down at once when play is too
    // slow, up one step at a later launch once it's been smooth, and measured again when the renderer gets faster. A line per screen
    // count and Potato Mode or not; to pin the most, "1 0 0 2" or "2 0 0 2".
    static quality::Line quality_line;
    static quality::Watch quality_watch;
    static quality::Limits quality_limits;
    static std::filesystem::path limits_file() { return recomp::get_config_path() / "gfx_limits.txt"; }
    static void save_quality() {
        std::vector<std::string> lines;
        {
            std::ifstream f{limits_file()};
            quality::Line other;
            for (std::string line; std::getline(f, line);) {
                if (quality::read(line, other) && (other.screens != quality_line.screens || other.lean != quality_line.lean)) lines.push_back(line);
            }
        }
        lines.push_back(quality::write(quality_line));
        std::ofstream f{limits_file()};
        for (const std::string& line : lines) f << line << '\n';
    }
    // The step's own limits, for hold_caps.
    static void draw_at(int step) {
        using ultramodern::renderer::Resolution;
        // 720 lines on a screen with no more than that, or on two: the step below it.
        if (step == quality::Three && !quality_limits.three) step = quality::Twice;
        res_cap = step == quality::Original ? Resolution::Original : step == quality::Twice ? Resolution::Original2x : Resolution::Auto;
        if (res_rank(res_cap) > res_rank(quality_cap)) res_cap = quality_cap;
        no_msaa = quality_no_msaa || step != quality::Smooth;
        blitz_one_res_max = step == quality::Three ? 3 : 0;
    }
    static const char* step_name(int step) {
        static const char* const names[] = {"original resolution", "2x", "720 lines", "the screen's resolution", "the screen's resolution with antialiasing"};
        return step >= 0 && step <= quality::Smooth ? names[step] : "?";
    }
    static void load_quality(int screens, int screen_lines, bool recipe) {
        using namespace ultramodern::renderer;
        const bool lean = getenv("BLITZ_LEAN") != nullptr, test = getenv("BLITZ_DS_PROFILE") != nullptr, safe = getenv("BLITZ_SAFE_START") != nullptr;
        quality_limits.resolution = std::min(res_rank(chosen.res_option), res_rank(quality_cap));
        quality_limits.antialiasing = chosen.msaa_option != Antialiasing::None && !quality_no_msaa;
        quality_limits.three = screens == 1 && screen_lines > 720;
        quality_watch = quality::Watch{};
        quality_line = quality::Line{};
        quality::Line l;
        std::ifstream f{limits_file()};
        for (std::string line; std::getline(f, line);) {
            if (quality::read(line, l) && l.screens == screens && l.lean == (lean ? 1 : 0)) quality_line = l;
        }
        quality_line.screens = screens;
        quality_line.lean = lean ? 1 : 0;
        if (test) quality_line.step = quality::Smooth;
        const std::string before = quality::write(quality_line);
        const int step = quality::launch(quality_line, quality_limits, !lean && !test && !safe && !recipe);
        draw_at(step);
        if (!test && !safe && !recipe) save_quality();
        fprintf(stderr, "[gfx] quality: %s%s (%d screens, lean %d, %d lines; was \"%s\", now \"%s\")\n", step_name(step),
                quality_line.trying >= 0 ? ", being tried" : "", screens, lean ? 1 : 0, screen_lines, before.c_str(), quality::write(quality_line).c_str());
    }
#endif

    // Too slow during play: one step down, and a while to see if it helped. Never back up in a run.
    static void hold_frame_rate(bool playing, [[maybe_unused]] int screen_lines = 0, [[maybe_unused]] bool recipe = false) {
        using namespace ultramodern::renderer;
        using clock = std::chrono::steady_clock;
#ifdef __ANDROID__
        // Per screen count: a second screen can arrive after the first tick, and it mustn't play by the one-screen line.
        static int loaded_screens = 0;
        const int screens = have_second.load() ? 2 : 1;
        if (loaded_screens != screens) {
            if (!chosen_known) {
                chosen = get_graphics_config();
                chosen_known = true;
            }
            load_quality(screens, screen_lines, recipe);
            if (loaded_screens != 0) {  // from what the player chose, not from the other count's limits
                GraphicsConfig c = get_graphics_config();
                c.res_option = chosen.res_option;
                c.msaa_option = chosen.msaa_option;
                set_graphics_config(c);
            }
            loaded_screens = screens;
        }
#endif
        hold_caps();
        static const float floor_fps = getenv("BLITZ_DS_FPS_FLOOR") ? (float)atof(getenv("BLITZ_DS_FPS_FLOOR")) : 26.0f;
        static clock::time_point next = clock::now() + std::chrono::seconds(30);
        static int slow = 0;
        if (!playing || clock::now() < next) return;
        if (blitz_savestate_settling()) {  // a state's just loaded: its stall isn't the game's speed
            slow = 0;
            return;
        }
        next = clock::now() + std::chrono::seconds(5);
        float fps = fps_last_second();
        if (fps <= 0.0f) return;
#ifdef __ANDROID__
        if (!blitz_ds_clip_enabled) {
            const int was = quality_watch.step(quality_line);
            if (!quality_watch.check(quality_line, quality_limits, fps, floor_fps, late_frames())) return;
            const int now = quality_watch.step(quality_line);
            save_quality();
            if (now == was) {
                fprintf(stderr, "[gfx] quality: %s plays smoothly\n", step_name(now));
                return;
            }
            next = clock::now() + std::chrono::seconds(30);
            draw_at(now);
            hold_caps();
            fprintf(stderr, "[ds] too slow (%.1f fps) at %s: %s\n", fps, step_name(was), step_name(now));
            return;
        }
#endif
        slow = fps < floor_fps ? slow + 1 : 0;
        if (slow < 3) return;
        slow = 0;
        next = clock::now() + std::chrono::seconds(30);
        GraphicsConfig c = get_graphics_config();
        if (blitz_ds_clip_enabled) {
            blitz_ds_clip_enabled = 0;
            fprintf(stderr, "[ds] too slow (%.1f fps): last-play clip off\n", fps);
        }
        else if (c.msaa_option != Antialiasing::None) {
            no_msaa = true;
            fprintf(stderr, "[ds] too slow (%.1f fps): antialiasing off\n", fps);
        }
        else if (c.res_option == Resolution::Auto) {
            res_cap = Resolution::Original2x;
            fprintf(stderr, "[ds] too slow (%.1f fps): resolution 2x\n", fps);
        }
        else if (c.res_option == Resolution::Original2x) {
            res_cap = Resolution::Original;
            fprintf(stderr, "[ds] too slow (%.1f fps): original resolution, the last step\n", fps);
        }
        hold_caps();
    }

#ifdef __ANDROID__
    // A run recipe (BlitzRecipe.java), every UI tick in Potato Mode. Its name for a moment, once a game's up to show it over (a
    // status before that is dropped) and past its first frames. ram_panels=1: the RAM pass on panels and menus, the field as chosen.
    static void recipe_update() {
        static bool shown = getenv("BLITZ_RECIPE_SHOW") == nullptr;
        static int wait_ticks = 90;
        if (!shown && ultramodern::is_game_started() && --wait_ticks <= 0) {
            shown = true;
            post_status(getenv("BLITZ_RECIPE_SHOW"));
        }
        static const bool ram_panels = [] { const char* v = getenv("BLITZ_RECIPE_RAM_PANELS"); return v != nullptr && v[0] == '1'; }();
        if (!ram_panels) return;
        static const int field_mode = potato_frame_copy();
        static int last_mode = -1;
        const int mode = blitz_field_up != 0 ? field_mode : 1;
        if (mode != last_mode) {
            last_mode = mode;
            blitz_rt64_render_to_ram(mode);
            fprintf(stderr, "[recipe] RAM pass mode %d (0 when read, 1 always, 2 never): %s\n", mode, blitz_field_up != 0 ? "the field" : "a panel or menu");
        }
    }
#endif

    // Every UI tick (main.cpp).
    void ds_update(SDL_Window* window) {
        if (window == nullptr) return;
        handle_pending_taps();
#ifdef __ANDROID__
        static int splash_ticks = 0;
        if (splash_ticks < 45 && ++splash_ticks == 45) host_hide_splash();
        // The UI ticks whatever the renderer's doing. Frames over a whole 5 s window mean the game's running: a crash on the first
        // draw would have ended the process by now. Presents mean they're reaching the screen: a surface RT64 can't present to lets
        // the game swap at full rate behind a black one, and 30 is more than a stuck GPU's queues can pass off. Setup's screens
        // before the game (Potato Mode's first run too) count: they're the renderer's frames reaching the screen.
        static bool drew = false;
        if (!drew && (fps_last_second() >= 1.0f || firstrun_ui::shown()) && first_presents() >= 30) {
            drew = true;
            host_first_frame();
        }
#endif
        ds_screens_update(window);
        // The picture's edges (rt64_vi_renderer.cpp, platform/rt64-patches/0032): on two screens, and Potato Mode's one, the game's
        // border columns and a short scissor showed as a line down each side (team, RG DS). 6 px of 1024: about a 1% zoom.
        {
            static const bool lean_trim = getenv("BLITZ_LEAN") != nullptr;
            static const int trim_env = getenv("BLITZ_EDGE_TRIM") ? atoi(getenv("BLITZ_EDGE_TRIM")) : -1;
            blitz_edge_trim_px = trim_env >= 0 ? trim_env : (have_second.load() || lean_trim) ? 6 : 0;
        }
        const bool routes = lower_routes();
        ds_touch_update(window, routes, routes && replay_route(), blitz_port_side(blitz_touch_port()));
        // The loading screens and menus with the game on the other screen: this one has the BLITZ DS title, not black. Under it,
        // while the game boots (started, nothing presented yet): LOADING; on the title and the attract (phase 0 or 7, as
        // hints.cpp reads it) once it's drawing: PRESS START (team: a slow handheld looked hung).
        {
            const char* line = "";
            bool booting = false;
#ifdef __ANDROID__
            const bool started = ultramodern::is_game_started();
            booting = started && first_presents() == 0;
            if (booting) line = "LOADING THE GAME... A FEW SECONDS";
            else if (started && drew && !recompui::is_prompt_open()) {
                if (uint8_t* rdram = monitor_rdram()) {
                    const int32_t ph = MEM_W(0, (gpr)(int32_t)0x802EA420);
                    if (ph == 0 || ph == 7) line = "PRESS START";
                }
            }
#endif
            ds_backdrop_update(window, have_second.load() && (booting || (blitz_ds_mode == 3 && !blitz_ds_panel_first && !stylus_showing() &&
                                                                          !replay_is_open() && !touch_controls_showing())), line);
        }
        // Potato mode's one screen gets the limits too (BlitzLauncher.lean).
        static const bool lean = getenv("BLITZ_LEAN") != nullptr;
        static const bool recipe_run = getenv("BLITZ_RECIPE_NAME") != nullptr;
        if (lean) {
            ds_set_quality();
            hold_caps();
            static bool copy_set = false;
            if (!copy_set) {
                copy_set = true;
                blitz_rt64_render_to_ram(potato_frame_copy());
#ifdef __ANDROID__
                // What this run does: a safe start is one screen, whatever Settings saved (BlitzLauncher.launchDisplay).
                fprintf(stderr, "[potato] two screens %d, sharpness %.2fx, frame copy %d, GPU waits %s\n", two_screens_setting() && getenv("BLITZ_SAFE_START") == nullptr ? 1 : 0, potato_scale(), potato_frame_copy(), potato_narrow_waits() ? "narrow" : "full");
#endif
            }
#ifdef __ANDROID__
            recipe_update();
#endif
        }
        {
            std::lock_guard lock{second_mutex};
            if (second_a != nullptr) ds_second_seen();
            bool want = second_a != nullptr && two_screens_setting();
            if (want && !have_second.load()) {
                SDL_GetWindowSizeInPixels(window, &first_w_now, &first_h_now);
                first_w = first_w_now;
                first_h = first_h_now;
                apply_shapes();
                blitz_ds_set_window(second_a, second_b);
                ds_settings_found();
                have_second = true;
                fprintf(stderr, "[ds] two screens on\n");
                if (const char* panels = getenv("BLITZ_ONE_TOUCH")) fprintf(stderr, "[ds] touch panels: %s; Settings and Replay on the lower screen at play select\n", panels);
                ds_set_quality();
            }
            else if (!want && have_second.load()) {
                have_second = false;
                blitz_ds_mode = 0;
                blitz_ds_set_window(nullptr, nullptr);
                fprintf(stderr, "[ds] two screens off\n");
            }
        }
#ifdef __ANDROID__
        static bool second_seen = false;
        if (have_second.load()) second_seen = true;
        // One screen on a handheld holds its frame rate the same way, starting from the saved settings.
        if (!have_second.load()) {
            static bool logged = false;
            if (!logged) {
                logged = true;
                blitz_ds_clip_enabled = 0;
                auto c = ultramodern::renderer::get_graphics_config();
                fprintf(stderr, "[gfx] saved: resolution %d (0 original, 1 2x, 2 auto), antialiasing %d, refresh %d\n", (int)c.res_option, (int)c.msaa_option, (int)c.rr_option);
            }
            // A Potato Mode run that's had two screens (one gone for a moment is no reason to step down) and a recipe's run don't
            // step at all: Sharpness or the recipe chose, and a slow experiment mustn't be saved for the runs after it.
            int screen_w = 0, screen_lines = 0;
            SDL_GetWindowSizeInPixels(window, &screen_w, &screen_lines);
            hold_frame_rate(blitz_play_mode() == 2 && !replay_is_open() && !recipe_run && !(lean && second_seen), std::min(screen_w, screen_lines), recipe_run);
        }
#endif
        if (!have_second.load()) return;
        if (replay_is_open()) {  // over both screens, with nothing of the panel on it
            blitz_ds_clip_show = 0;
            recompui::ds_panel_set("<div></div>");
            return;
        }
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        if (w != first_w.load() || h != first_h.load() || shapes_changed.exchange(false)) {
            first_w = w;
            first_h = h;
            apply_shapes();
            fprintf(stderr, "[ds] first screen %dx%d, second %dx%d, picture ratio %.3f, upper share %.3f, width shares %.3f / %.3f\n", w, h, second_w.load(), second_h.load(), (float)blitz_tall_ratio, (float)blitz_ds_split, (float)blitz_ds_first_width, (float)blitz_ds_second_width);
        }

        enum class Show { Title, Drive, Play } show = Show::Title;
        if (ultramodern::is_game_started()) {
            if (blitz_tall_aspect_on != 0.0f) show = Show::Play;
            else if (blitz_play_select_on_screen()) show = Show::Drive;
        }
        static Show last = Show::Title;
        static bool first = true;
        if (first || show != last) {
            log_state(show == Show::Play ? "second screen: the picture" : show == Show::Drive ? "second screen: the drive" : "second screen: title");
            // A cut scene mid-play leaves the picture and comes back: only the end of play select starts a new clip.
            if (last == Show::Drive && show != Show::Drive) blitz_ds_clip_restart = 1;
            if (show == Show::Drive) picking_since = now_ms();
            first = false;
            last = show;
        }

        // Between play select and the snap (the camera's fly-in), a cut scene, the kickoff: a game's still on, so the
        // score and the drive stay up. The title's for when there's no game.
        const bool picking = show == Show::Drive;
        LiveState live{};
        if (show != Show::Play && ultramodern::is_game_started()) {
            uint8_t* rdram = monitor_rdram();
            if (rdram != nullptr) {
                blitz_ds_read_state(rdram, &live);
                // BLITZ_DS_DEMO=1: a drive to look at, for working on this panel.
                static const bool demo = getenv("BLITZ_DS_DEMO") != nullptr;
                if (demo && live.valid) {
                    std::lock_guard lock{drive_mutex};
                    live.spot = 58;
                    live.marker = 68;
                    live.kind = 0;
                    live.points[0] = 14;
                    live.points[1] = 7;
                    snprintf(live.situation, sizeof(live.situation), "2nd & 10 at opp 42");
                    rows = {make_row("1st & 30 at own 25", "12 yd pass", true, 12, 0), make_row("2nd & 18 at own 37", "2 yd run for a loss", true, -2, 0),
                            make_row("3rd & 20 at own 35", "23 yd pass", true, 23, 0), make_row("1st & 30 at opp 42", "incomplete", false, 0, 0),
                            make_row("2nd & 30 at opp 42", "no gain", true, 0, 0), make_row("3rd & 30 at opp 42", "6 yd run", true, 6, 0),
                            make_row("4th & 24 at opp 36", "6 yd run for a loss", true, -6, 0)};
                    drive.team = "ARI";
                    drive.plays = 7;
                    drive.yards = 33;
                    drive.seconds = 38;
                    drive_start = 25;
                }
                if (live.valid) {
                    std::lock_guard lock{drive_mutex};
                    if (time_went_back(live.quarter, live.clock_seconds)) rewind_drives(live.quarter, live.clock_seconds);
                    last_quarter = live.quarter;
                    last_clock = live.clock_seconds;
                    // Another game (other teams): the companion styles' game so far starts over.
                    const std::string teams = std::string(live.team[0]) + "|" + live.team[1];
                    if (teams != game_teams) {
                        if (!game_teams.empty()) fprintf(stderr, "[game] new game: %s\n", teams.c_str());
                        game_teams = teams;
                        game_plays.clear();
                        track_at = -1;
                    }
                    // The first we've seen of this game: where its history starts. A new game's kickoff is 0 (and 0-0).
                    if (track_at < 0 && game_plays.empty()) {
                        const int me = p1_side();
                        const int at = game_seconds(live.quarter, live.clock_seconds);
                        track_at = at <= 5 && live.points[0] == 0 && live.points[1] == 0 ? 0 : at;
                        track_quarter = live.quarter;
                        track_clock = live.clock_seconds;
                        track_chance = win_chance(live.points[me] - live.points[1 - me], seconds_left(live.quarter, live.clock_seconds), (live.offense & 1) == me, live.spot, live.kind);
                        fprintf(stderr, "[game] history starts at %s %d:%02d (%d-%d), chance %.2f\n", quarter_short(live.quarter), live.clock_seconds / 60, live.clock_seconds % 60, live.points[0], live.points[1], track_chance);
                    }
                    side_team[0] = live.team[0];
                    side_team[1] = live.team[1];
                    if (picking) {
                        snap_situation = live.situation;
                        snap_side = live.offense & 1;
                        snap_spot = live.spot;
                        snap_kind = live.kind;
                    }
                    if (demo && game_plays.empty()) demo_game(live.team[0], live.team[1]);
                    companion_reload();  // companion log: the game so far, after a load or a pick-up
                }
            }
        }
        // This screen's width, in the panels' units.
        int full = second_h.load() > 0 ? 1080 * second_w.load() / second_h.load() : 1440;
        if (blitz_ds_panel_first && first_h.load() > 0) full = 1080 * first_w.load() / first_h.load();
        // A narrow or portrait screen has no room for the clip and the drive side by side, and RT64 only draws it on the second.
        // Since 1.0.9 the board's clip is drawn on the first window too (rt64 0056, blitz_ds_clip_first): Companion's play select
        // on a Duo, its first window the upper screen.
        // Companion Style (2026-12-23): what the board is now. Coach's Map needs the board on the second window (its dots move there
        // by id), players on the field (not play select) and more than the low profile; otherwise Scoreboard stands in.
        // In a return the game's offense is already the returners, its spot still the punters': "4TH & 30 · SF 23" for LAR's own
        // 23. The boards that read the game's words get the spot the right way round (the finalists keep the snap: update_track).
        {
            blitz::companion::Game snap;
            if (live.valid && !picking && blitz::companion::snap(snap) && snap.snap_kind == 0 && live.kind == 0 && live.spot == snap.snap_spot && (live.offense & 1) != snap.snap_side &&
                !is_finalist(companion_style.load())) {
                const std::string where = where_part(live.situation);
                if (where.size() > 4) snprintf(live.situation, sizeof(live.situation), "%s at %s %s", down_part(live.situation).c_str(), where[1] == 'w' ? "opp" : "own", where.substr(4).c_str());
                if (companion_style.load() != StyleMap) {  // the map keeps its down's window
                    live.spot = 100 - live.spot;
                    live.marker = 100;  // no line to gain in a return
                }
            }
        }
        {
            std::lock_guard lock{drive_mutex};
            if (game_over(live)) snprintf(live.situation, sizeof(live.situation), "Final");
        }
        board_drawn = live.valid != 0;
        int style = companion_style.load();
        std::string map_rml;
        std::array<recompui::DsMover, map_movers> map_moves{};
        if (style == StyleMap && (low_profile.load() || picking || blitz_ds_panel_first || !live.valid || !panel_map(full, live, map_rml, map_moves))) style = StyleScoreboard;
        // The finalists (2026-12-24): the tracker reads the play for all three. All 14 needs what Coach's Map needs (the board on
        // the second window, more than the low profile, players to show); Chains stands in otherwise.
        std::string fin_rml;
        std::vector<recompui::DsMover> fin_moves;
        bool fin_movers = false;
        // A clip's to be had: at play select, and for a few seconds after a play ends until then.
        const int64_t since_play = now_ms() - last_play_ms.load();
        const bool just_over = since_play >= 0 && since_play < 5000 && blitz_play_mode() == 2;
        if (blitz_play_mode() == 2 && !blitz_savestate_settling()) clip_stale = false;
        const bool have_clip = !clip_stale.load() && live.valid && blitz_ds_clip_enabled && blitz_ds_clip_frames > 0 && full >= 1200;
        bool a14_clip = have_clip && (picking || just_over);
        Hole a14_hole;
        // Whatever the style: a play that began under another one was only half there after a switch.
        if (live.valid && show != Show::Play) update_track(live, picking);
        if (style == StyleAll14) {
            if (low_profile.load() || blitz_ds_panel_first || !live.valid || !panel_all14(full, live, picking, true, a14_clip, a14_hole, fin_rml, fin_moves)) {
                style = StyleChains;
                a14_clip = false;
            }
            else fin_movers = !fin_moves.empty();
        }
        if (style == StyleChains && live.valid) {
            fin_rml = panel_chains(full, live, picking, !blitz_ds_panel_first, fin_moves);
            fin_movers = !fin_moves.empty();
        }
        if (live.valid && style != style_drawn.load()) {
            const int want = companion_style.load();
            fprintf(stderr, "[ds] companion board: %s%s\n", style_names[style], style != want ? (want == StyleAll14 ? " (standing in for All 14)" : " (standing in for Coach's Map)") : "");
            style_drawn = style;
        }
        if (style != StyleMap && style != StyleAll14) {
            std::lock_guard lock{map_mutex};
            map_targets = {};
            map_p1_throws = false;
        }
        // Scoreboard and Broadcast also run it for a few seconds after a play ends, until play select.
        // All 14 decided for itself (panel_all14).
        const bool after_play = just_over && (style == StyleScoreboard || style == StyleBroadcast);
        bool clip = style == StyleAll14 ? a14_clip : (picking || after_play) && have_clip && style != StyleMap && style != StyleFlow && style != StyleChains;
        blitz_ds_clip_show = clip ? 1 : 0;
        // The board for now in the chosen style; it places the clip (blitz_ds_clip_box) when it isn't Classic.
        auto board = [&]() -> std::string {
            Hole hole;
            std::string o;
            switch (style) {
                case StyleScoreboard: o = panel_scoreboard(clip, full, live, picking, hole); break;
                case StyleBroadcast: o = panel_broadcast(clip, full, live, picking, hole); break;
                case StyleFlow: o = panel_flow(full, live, picking); break;
                case StyleMap: o = map_rml; break;
                case StyleAll14: o = fin_rml; if (clip) hole = a14_hole; break;
                case StyleChains: o = fin_rml; break;
                case StyleBooth: {
                    bool used = false;
                    o = panel_booth(full, live, picking, clip, used, hole);
                    blitz_ds_clip_show = used ? 1 : 0;
                    break;
                }
                default: o = panel_drive(clip, full, live); break;
            }
            if (style != StyleClassic) o += hint_card(full);  // Classic has its own place for one
            clip_x = hole.x;
            clip_y = hole.y;
            clip_w = hole.w;
            clip_h = hole.h;
            blitz_ds_clip_box[0] = (float)hole.x / (float)full;
            blitz_ds_clip_box[1] = (float)hole.y / 1080.0f;
            blitz_ds_clip_box[2] = (float)hole.w / (float)full;
            blitz_ds_clip_box[3] = (float)hole.h / 1080.0f;
            return o;
        };
        // Game + Companion and Stylus: the clip's a 4:3 one, kept while the picture's on one screen, in the corner. Both Screens:
        // the tall one, in the left third. A switch starts it over, so neither shape shows in the other's place.
        {
            const int corner = blitz_ds_screen_mode != 0 ? 1 : 0;
            if (corner != blitz_ds_clip_right) {
                blitz_ds_clip_right = corner;
                blitz_ds_clip_restart = 1;
            }
        }
        // Stylus in play has the icons too, over the picture on this window. Nothing else of a panel shows there.
        int stylus_w = 0, stylus_h = 0;
        const bool stylus_icons = blitz_ds_icons_on_second(&stylus_w, &stylus_h) != 0;
        blitz_ds_second_icons = stylus_icons ? 1 : 0;
        if (stylus_on_second()) {  // Stylus's wheel on the bottom screen, the second window (ds_layout.h)
            const std::string wheel = panel_stylus(full);
            if (!wheel.empty()) {
                recompui::ds_panel_set(wheel);
                recompui::ds_panel_move(nullptr, 0);
            }
        }
        else if (stylus_icons && blitz_ds_panel_first) {  // Game + Companion: the board stays the panel, the icons on their own layer
            if (live.valid) recompui::ds_panel_set(board() + second_mark(full));
            else recompui::ds_panel_set(panel_title(full) + second_mark(full));
            recompui::ds_icons_set(panel_badges());
            std::lock_guard lock{badges_mutex};
            std::array<recompui::DsMover, 3> movers;
            for (size_t k = 0; k < badges.size(); k++) {
                movers[k] = {badges[k].on && badges[k].screen == 1, badges[k].x, badges[k].y};
            }
            recompui::ds_panel_move(movers.data(), (int)movers.size());
        }
        else if (show == Show::Play || stylus_icons) {
            recompui::ds_panel_set(panel_badges());
            std::lock_guard lock{badges_mutex};
            std::array<recompui::DsMover, 3> movers;
            for (size_t k = 0; k < badges.size(); k++) {
                movers[k] = {badges[k].on && badges[k].screen == 1, badges[k].x, badges[k].y};
            }
            recompui::ds_panel_move(movers.data(), (int)movers.size());
        }
        else if (live.valid) {
            const std::string rml = board() + second_mark(full);
            static std::string last_rml;
            const bool changed = rml != last_rml;
            if (changed) last_rml = rml;
            recompui::ds_panel_set(rml);
            // Coach's Map's dots: moved by id about 20 times a second, and at once after a new document (which hides them).
            // Chains' ball and bar and All 14's players the same way.
            if (style == StyleMap || fin_movers) {
                static int64_t moved_at = 0;
                const int64_t t = now_ms();
                if (changed || t - moved_at >= 50) {
                    moved_at = t;
                    if (style == StyleMap) recompui::ds_panel_move(map_moves.data(), (int)map_moves.size());
                    else recompui::ds_panel_move(fin_moves.data(), (int)fin_moves.size());
                    blitz_ds_second_dirty = 1;
                }
            }
        }
        else recompui::ds_panel_set(panel_title(full) + second_mark(full));

        // Still called with stepping off: it loads the limits and holds the caps. In Potato Mode Sharpness chose, as a recipe does.
        hold_frame_rate(show == Show::Play && !recipe_run && !lean, h, recipe_run);

        using clock = std::chrono::steady_clock;
        static clock::time_point next = clock::now() + std::chrono::seconds(5);
        static uint64_t frames_before = 0;
        if (clock::now() >= next) {
            uint64_t frames = blitz_ds_second_frames;
            fprintf(stderr, "[ds] second screen %.1f fps, last draw %.1f ms, %llu failures, mode %d, clip %d frames\n", (double)(frames - frames_before) / 5.0, (double)blitz_ds_second_ms, (unsigned long long)blitz_ds_second_failures, (int)blitz_ds_mode, (int)blitz_ds_clip_frames);
            frames_before = frames;
            next = clock::now() + std::chrono::seconds(5);
        }
    }
}
