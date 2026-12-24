// Autopilot (Settings → Rules → Autopilot, the live command AUTOPILOT; docs/AUTOPILOT.md): the CPU plays both sides of a
// normal Arcade game, with the normal gameplay camera, from the kickoff through halftime to the final whistle, for
// watching and for recording footage. The attract demo can't do this: its clock never runs.
//
// How: the game keeps a bit per controller port with a human in it (0x802EA418; bits 0-1 the left team, 2-3 the right).
// With none, it plays both sides itself as it does in the attract demo, but as a real game (phase 2): its own init then
// turns the first-play tutorial tips off (ovl_a 0x802FF1B4: 0x80283C24 = 0, 0x803344DC = 2), play select doesn't wait
// for a pick on either side, and the records loop at the end of each quarter (0x80301FA4) credits no player.
//   - The VS screen (house_rules.cpp's hook, main 0x8024B880): the bits are kept and cleared, before game init reads them.
//   - The top of each play (checkpoint.cpp's hook, ovl_a 0x802FF8E8): turned on mid-game, the bits are cleared there;
//     turned off, they're put back there, and the players take over from that play on.
//   - Controllers (dev_input.cpp get_input): while it plays, nothing a controller, phone or touch does reaches the game
//     (so a stray press can't join a player in or pause the game mid-recording). Start on any of them asks "Stop
//     Autopilot?" (the app's own prompt). The Settings menu (Select, Esc) works as ever, and so does its toggle.
//   - Screens that wait (between quarters: tips, halftime stats; after the final whistle: final stats): A after 8 s, then
//     every 3 s, until the game moves on. The game itself then goes back to the title and its attract loop (phase 0),
//     which is where Autopilot lets go.
//   - Back to Back (Loop): from the title, the attract loop or the main menu it sets up the next Arcade game itself: Start
//     at the title (recognised by its art, gfx_ext.cpp; Start during the boot screens opens the Controller Pak menu, which
//     gets B), A on the main menu ("MAIN MENU"'s sprite), Left + A through Arcade's menu and Controller Select (player 1 on
//     the left team), a random team at team select, a random opponent from Choose CPU Opponent's list, no Pick Your Crew
//     panel (crew.cpp), and a random stadium unless Rules → Stadium names one. Outside game mode 0 it presses nothing.
//   - The empty ports' "PRESS START" / "TO JOIN IN" bars aren't drawn while it plays (gfx_ext.cpp: their rectangles
//     become no-ops).
//   - Autopilot Skill (Rules, AUTOPILOT): the game's skill function (ovl_a 0x80324660, every play) gives each side of a
//     game with no humans its own team's CPU skill (drone_base, team +0x0C) and none of the score catch-up a game with a
//     human gets, so a 3 v 6 pairing stays lopsided all game (build/research/AUTOPILOT_LOPSIDED.md). A hook at the
//     function's common exit (0x80324FB4) rewrites the two levels (0x802EA548[2]) while Autopilot plays: Even (both at
//     the teams' average), Even + Catch-Up (the game's one-player rubber band around that level, the leader in the
//     human's place), or Teams' (the game's own). Not in Original 1999 (the game as it shipped).
// Only Arcade games: a Season or Tournament game (game mode 1 or 2; Blitz Party is a Tournament) is never played by it,
// and while it plays the Controller Pak isn't written (controller_pak.cpp refuses a write that would change it), nor is
// the checkpoint for Resume Interrupted Games (checkpoint.cpp).
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <random>
#include <sstream>
#include <string>

#include "recomp.h"
#include "recompui/config.h"
#include "recompui/recompui.h"
#include "ultramodern/ultramodern.hpp"

namespace blitz {
    void post_status(const std::string& msg);  // notices.cpp: a toast
    uint8_t* monitor_rdram();                  // dev_monitor.cpp
    bool original_game();                      // adv_mode.cpp: Original 1999
    void tsbar_skill_exit(uint8_t* rdram);     // team_select_bar.cpp: the CPU difficulty's log line
    bool ot_college_now(uint8_t* rdram);       // house_rules.cpp: in a college overtime
    bool playoff_watch_game(uint8_t* rdram);   // playoff.cpp: this game is a bracket game set to Watch
}
extern "C" int blitz_opp_choosing_side(void);  // opponent_select.cpp: the CPU side whose list is open, or -1
extern "C" int64_t blitz_landmark_age_ms(int which);  // gfx_ext.cpp: 0 the title, 1 the main menu, 2 the Controller Pak menu

namespace {
    constexpr uint32_t humans = 0x802EA418;     // a bit per port with a human (0-1 left team, 2-3 right)
    constexpr uint32_t phase = 0x802EA420;      // 0 title and attract, 1 menus, 2 a game, 3 between quarters, 4 leaving
    constexpr uint32_t quarter = 0x802EA424;
    constexpr uint32_t game_mode = 0x8028B998;  // 0 Arcade, 1 Tournament, 2 Season, 3 Play Editor
    constexpr uint32_t tips_a = 0x80283C24, tips_b = 0x803344DC;  // the first-play tips (0, 2: none, as the attract demo)
    // Rules → Stadium's flags (house_rules.cpp): Day, Night, Snow, Old day, Old night, Old snow.
    constexpr uint32_t stadiums[] = {0x80282F38, 0x80282F3C, 0x80282F40, 0x80282F44, 0x80282F48, 0x80282F4C};
    constexpr const char* tab = "rules";

    enum Want { Off = 0, On = 1, Loop = 2 };
    std::atomic<int> want{Off};            // the setting, or the live command
    std::atomic<bool> engaged{false};      // the CPU is playing this game's both sides; controllers don't reach the game
    std::atomic<bool> watching{false};     // ... for this one game only: a Playoffs game set to Watch (playoff.cpp)
    std::atomic<uint32_t> kept_humans{0};  // the bits cleared, put back when it's turned off mid-game
    std::atomic<bool> ask_stop{false};     // Start was pressed: the UI thread asks
    std::atomic<bool> game_over{false};    // the final whistle went: the screens after it are pressed through
    std::atomic<int> games{0};             // games it has started playing since it was turned on
    std::atomic<int64_t> team_select_at{0};  // ms, the last frame of team select's loop (uniform_picker.cpp)
    std::atomic<bool> trace{getenv("BLITZ_AUTOPILOT_TRACE") != nullptr};

    // ---- Autopilot Skill: the CPU levels while it plays ----
    constexpr uint32_t level = 0x802EA548;          // [2] each side's drone level 0..11, set every play (ovl_a 0x80324660)
    constexpr uint32_t points = 0x802EA43C;         // [2][7] points by quarter
    constexpr uint32_t no_cpu_assist = 0x80282EA8;  // the No CPU Assistance code: no catch-up (as in a game of two humans)
    constexpr uint32_t catchup_table = 0x80283E48;  // main: 3 words per CPU level 3..11; the first, the gap under which a
                                                    // trailing CPU is held at 10 (11 makes every field goal good)
    enum Skill { Even = 0, CatchUp = 1, Teams = 2 };
    std::atomic<int> pending_skill{-1};             // the live command's, set on the UI thread
    std::atomic<uint32_t> skill_logged{0xFFFFFFFF}; // the last levels logged (mode, left, right)

    int64_t now_ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    int32_t rd(uint8_t* rdram, uint32_t a) { return MEM_W(0, (gpr)(int32_t)a); }
    void wr(uint8_t* rdram, uint32_t a, int32_t v) { MEM_W(0, (gpr)(int32_t)a) = v; }
    std::mt19937& rng() {
        static std::mt19937 r{std::random_device{}()};
        return r;
    }

    const char* want_name(int w) { return w == Loop ? "loop" : w == On ? "on" : "off"; }

    // The setting shown in Settings follows the live command (UI thread: autopilot_update).
    std::atomic<int> shown{-1};

    const char* skill_name(int m) { return m == Teams ? "teams" : m == CatchUp ? "catchup" : "even"; }

    int skill_mode() {
        try {
            return (int)std::get<uint32_t>(recompui::config::get_config(tab).get_option_value("autopilot_skill"));
        }
        catch (...) {
            return Even;
        }
    }

    void engage(uint8_t* rdram, const char* where) {
        uint32_t h = (uint32_t)rd(rdram, humans) & 0xF;
        if (h != 0) kept_humans = h;
        wr(rdram, humans, 0);
        wr(rdram, tips_a, 0);
        wr(rdram, tips_b, 2);
        game_over = false;
        skill_logged = 0xFFFFFFFF;  // the first play's levels are logged
        if (!engaged.exchange(true)) {
            int n = ++games;
            fprintf(stderr, "[autopilot] on (%s): the CPU plays both sides (humans were %X), game %d\n", where, h, n);
            if (watching.load()) blitz::post_status("Playoffs: watching. The CPU plays both sides; Start takes over.");
            else if (n == 1 && !getenv("BLITZ_QUIET_NOTICES")) blitz::post_status("Autopilot: the CPU plays both sides. Start to stop it.");
        }
    }

    // ---- The buttons it presses (port 0, the game thread reads them in autopilot_input_last) ----
    struct Press {
        uint16_t buttons;
        float x, y;
        int hold_ms, gap_ms;  // held this long, then nothing for gap_ms before the next
    };
    std::atomic<int64_t> press_until{0};
    std::atomic<uint16_t> press_buttons{0};
    std::atomic<float> press_x{0}, press_y{0};
    std::deque<Press> queue;   // UI thread only
    int64_t queue_next = 0;    // ms, when the next queued press may start

    void enqueue(uint16_t buttons, float x = 0, float y = 0, int hold_ms = 120, int gap_ms = 230) {
        queue.push_back({buttons, x, y, hold_ms, gap_ms});
    }
    void run_queue(int64_t t) {
        if (queue.empty() || t < queue_next) return;
        Press p = queue.front();
        queue.pop_front();
        press_buttons = p.buttons;
        press_x = p.x;
        press_y = p.y;
        press_until = t + p.hold_ms;
        queue_next = t + p.hold_ms + p.gap_ms;
    }
    bool pressing(int64_t t) { return !queue.empty() || t < queue_next; }

    // ---- Waiting screens: A after `settle`, then every `every`, while it plays and no play is on ----
    constexpr int64_t settle = 8000, every = 3000;
    int last_phase = -1;
    int64_t phase_since = 0, last_nudge = 0;

    // ---- Back to Back: setting up the next game ----
    int64_t nav_last = 0;          // the last step's time
    int nav_team_lists = 0;        // team select's lists picked from (the player's team, then the opponent)
    int last_opp_side = -2;
    int64_t nav_start_at = 0;      // ms, its last Start at the title
    bool nav_said_wait = false;

    void nav_reset() {
        queue.clear();
        nav_team_lists = 0;
        last_opp_side = -2;
    }

    // One step towards the next game, about every 2.5 s.
    void nav_step(uint8_t* rdram, int p, int64_t t) {
        if (pressing(t) || t - nav_last < 2500 || recompui::is_prompt_open()) return;
        bool team_select = t - team_select_at.load() < 400;
        if (p == 0 || p == 7) {
            // The title's phase: the title, the attract loop and its pages, the main menu, the Controller Pak menu.
            bool title_seen = blitz_landmark_age_ms(0) < 86400000;
            bool main_menu = blitz_landmark_age_ms(1) < 1000, pak_menu = blitz_landmark_age_ms(2) < 1000;
            if (pak_menu) {
                // The Controller Pak menu (Start before the title opens it): straight back out, never A there.
                enqueue(0x4000);
                fprintf(stderr, "[autopilot] next game: the Controller Pak menu: back (B)\n");
            }
            else if (main_menu) {
                // Arcade, the first item, where it is after an Arcade game (from a Season's main menu, A goes there,
                // and Back to Back waits in its menus: below).
                enqueue(0x8000);
                fprintf(stderr, "[autopilot] next game: the main menu: A\n");
            }
            else if (title_seen && t - nav_start_at > 6000) {
                // The title, the attract loop, its pages: Start for the main menu.
                nav_reset();
                nav_start_at = t;
                enqueue(0x1000);
                fprintf(stderr, "[autopilot] next game: Start\n");
            }
        }
        else if (p == 1 && team_select) {
            // The player's list first, then Choose CPU Opponent's (if it's on): a random team on each, then A.
            int opp = blitz_opp_choosing_side();
            if (opp != last_opp_side) {
                last_opp_side = opp;
                nav_team_lists++;
                int n = std::uniform_int_distribution<int>(-15, 16)(rng());
                for (int i = 0; i < (n < 0 ? -n : n); i++) enqueue(n < 0 ? 0x0800 : 0x0400);  // Up or Down
                enqueue(0x8000, 0, 0, 120, 600);
                fprintf(stderr, "[autopilot] next game: %s, %d %s\n", opp >= 0 ? "the opponent" : "a team", n < 0 ? -n : n,
                        n < 0 ? "up" : "down");
            }
            else {
                enqueue(0x8000);  // still here: confirm again
            }
        }
        else if (p == 1) {
            // Arcade's menu (Play, the first item) and Controller Select (player 1 to the left team): Left, then A.
            // Only in Arcade's menus: never in a Season's or a Tournament's (it waits there until it's turned off).
            if (rd(rdram, game_mode) != 0) {
                if (!nav_said_wait) fprintf(stderr, "[autopilot] Back to Back waits: not in Arcade (game mode %d)\n", rd(rdram, game_mode));
                nav_said_wait = true;
                return;
            }
            nav_said_wait = false;
            enqueue(0, -1.0f, 0, 400, 300);
            enqueue(0x8000);
            if (trace.load()) fprintf(stderr, "[autopilot] next game: Left, A (game mode %d)\n", rd(rdram, game_mode));
        }
        nav_last = t;
    }
}

namespace blitz {
    bool autopilot_engaged() { return engaged.load(); }
    // Back to Back sets up the games: no Pick Your Crew panel (crew.cpp) and no hints while it does.
    bool autopilot_sets_up_games() { return want.load() == Loop; }

    void autopilot_team_select_frame() { team_select_at = now_ms(); }

    void add_autopilot_option(recomp::config::Config& c) {
        c.add_enum_option("autopilot", "Autopilot",
                          "The CPU plays both sides of an Arcade game, from the kickoff to the final whistle, with the "
                          "normal game camera: to watch, or to record footage. <b>On</b>: every Arcade game you start, from "
                          "its VS screen (or from the next play of the game going on now). <b>Back to Back</b>: it sets up "
                          "the games too, one after another with random teams, from the title or the main menu.<br /><br />"
                          "Controllers don't reach the game while it plays, so a stray press can't interrupt. <b>Start</b> "
                          "asks to stop it (the players take over at the next play), or set this to Off. The screens "
                          "between quarters and after the game are pressed through after a few seconds. Arcade only: never "
                          "in Season or Tournament, and nothing is saved to the Controller Pak (no records). Not "
                          "remembered: it's Off at every start.",
                          {{0u, "off", "Off"}, {1u, "on", "On"}, {2u, "loop", "Back to Back"}}, 0u);
        c.add_option_change_callback("autopilot", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                     recomp::config::OptionChangeContext ctx) {
            // Not remembered: the value loaded from rules.json is ignored (the UI tick shows Off again).
            if (ctx != recomp::config::OptionChangeContext::Permanent) return;
            int w = (int)std::get<uint32_t>(cur);
            shown = w;
            if (want.exchange(w) != w) {
                fprintf(stderr, "[autopilot] setting: %s\n", want_name(w));
                if (w == Off) games = 0;
            }
        });
        c.add_enum_option("autopilot_skill", "Autopilot Skill",
                          "How well each side plays while Autopilot plays. Every team has a hidden CPU skill (it sets the "
                          "odds of catches, interceptions and field goals), and with nobody at the controls the game plays "
                          "each side at its own team's, with none of the catch-up it gives a game with a human in it, so "
                          "a strong team can run away with it.<br /><br /><b>Even</b>: both sides play at the same level, "
                          "the average of the two teams'. <b>Even + Catch-Up</b>: the same, and the team that's behind gets "
                          "the game's own catch-up (as the CPU does against a player who leads): it plays better, and the "
                          "leader worse, the bigger the gap and the later in the game. <b>Teams'</b>: each team at its "
                          "own, as the game does.<br /><br />Only while Autopilot plays: games with players are never "
                          "changed. Not in Original 1999.",
                          {{(uint32_t)Even, "even", "Even"}, {(uint32_t)CatchUp, "catchup", "Even + Catch-Up"},
                           {(uint32_t)Teams, "teams", "Teams'"}},
                          (uint32_t)Even);
        // Internal for now (1.0.8): both rows only with the Development rows shown (autopilot_rows_visible).
    }

    // Internal for now (1.0.8): Rules → Autopilot and Autopilot Skill only with the Development rows shown (config.cpp
    // show_development; the About row's seven presses or L2 + R2 held 3 s), the skill row not in Original 1999 either
    // (adv_mode.cpp). Added shown: an option added hidden stays hidden for good. The AUTOPILOT heading comes with them; it
    // can't be taken away again (recompui keeps a section once set), so hiding the rows later leaves it until the next start.
    namespace {
        bool rows_dev = false, rows_original = false;
        void apply_rows() {
            try {
                recomp::config::Config& c = recompui::config::get_config(tab);
                c.update_option_hidden("autopilot", !rows_dev);
                c.update_option_hidden("autopilot_skill", !rows_dev || rows_original);
            }
            catch (const std::exception&) {
                return;  // Rules not built
            }
            if (rows_dev) recompui::config::set_option_section(tab, "autopilot", "AUTOPILOT");
        }
    }
    void autopilot_rows_visible(bool on) {
        rows_dev = on;
        apply_rows();
    }
    void autopilot_original_game(bool original) {
        rows_original = original;
        apply_rows();
    }

    // The live command: "AUTOPILOT on|off|loop|status|trace".
    void autopilot_live(const std::string& args) {
        std::stringstream ss{args};
        std::string what;
        ss >> what;
        if (what == "on") want = On;
        else if (what == "loop") want = Loop;
        else if (what == "off") { want = Off; games = 0; }
        else if (what == "trace") trace = !trace.load();
        else if (what == "skill") {
            // "AUTOPILOT skill even|catchup|teams": Rules → Autopilot Skill (set on the UI thread, autopilot_update).
            std::string v;
            ss >> v;
            int m = v == "even" ? Even : (v == "catchup" || v == "catch-up") ? CatchUp : v == "teams" ? Teams : -1;
            if (m >= 0) pending_skill = m;
            else fprintf(stderr, "[autopilot] skill: even, catchup or teams (not \"%s\")\n", v.c_str());
        }
        uint8_t* rdram = monitor_rdram();
        int skill = pending_skill.load() >= 0 ? pending_skill.load() : skill_mode();
        fprintf(stderr, "[autopilot] %s: want %s, engaged %d, game over %d, games %d, phase %d, humans %X, mode %d, skill %s\n",
                what.c_str(), want_name(want.load()), engaged.load() ? 1 : 0, game_over.load() ? 1 : 0, games.load(),
                rdram ? rd(rdram, phase) : -1, rdram ? rd(rdram, humans) : 0, rdram ? rd(rdram, game_mode) : -1,
                skill_name(skill));
    }

    // Controllers don't reach the game while it plays, or while Back to Back sets up a game.
    bool autopilot_driving() { return engaged.load() || want.load() == Loop; }

    // get_input (dev_input.cpp), each controller read on the game thread. `first`: the controller's own buttons, before
    // anything else adds to them (only Start is looked at); `last`: the buttons the game gets.
    void autopilot_input_first(int port, uint16_t* buttons, float* x, float* y) {
        static uint16_t last[4] = {};
        if (port < 0 || port > 3) return;
        uint16_t now = *buttons;
        bool start = (now & 0x1000) && !(last[port] & 0x1000);
        last[port] = now;
        if (!autopilot_driving()) return;
        if (start) ask_stop = true;
        *buttons = 0;
        *x = 0;
        *y = 0;
    }

    void autopilot_input_last(int port, uint16_t* buttons, float* x, float* y) {
        if (!autopilot_driving()) return;
        *buttons = 0;
        *x = 0;
        *y = 0;
        if (port == 0 && now_ms() < press_until.load()) {
            *buttons = press_buttons.load();
            *x = press_x.load();
            *y = press_y.load();
        }
    }

    // Main thread, about every millisecond (main.cpp).
    void autopilot_update() {
        static bool started = false;
        if (!started) {
            started = true;
            if (const char* e = getenv("BLITZ_AUTOPILOT")) autopilot_live(e);  // tests: BLITZ_AUTOPILOT=on|loop
            if (const char* e = getenv("BLITZ_AUTOPILOT_SKILL")) autopilot_live(std::string("skill ") + e);
        }
        if (int m = pending_skill.exchange(-1); m >= 0) {
            recompui::config::get_config(tab).update_option_value("autopilot_skill", (uint32_t)m);
            fprintf(stderr, "[autopilot] skill setting: %s\n", skill_name(m));
        }
        // The setting shows what's in force (the live command changes it too). Not remembered: Off at each start.
        if (int w = want.load(); shown.load() != w) {
            shown = w;
            recompui::config::get_config(tab).update_option_value("autopilot", (uint32_t)w);
        }
        if (ask_stop.exchange(false) && autopilot_driving() && !recompui::is_prompt_open()) {
            recompui::open_choice_prompt(
                "Stop Autopilot?",
                "The CPU is playing both sides. Stop it, and the players take over from the next play.",
                "Stop Autopilot", "Keep Watching",
                [] {
                    want = Off;
                    watching = false;
                    games = 0;
                    fprintf(stderr, "[autopilot] stopped (Start)\n");
                    if (engaged.load()) blitz::post_status("Autopilot off: you take over at the next play");
                },
                [] {}, recompui::ButtonStyle::Danger, recompui::ButtonStyle::Tertiary, false);
        }
        uint8_t* rdram = monitor_rdram();
        if (rdram == nullptr || !ultramodern::is_game_started()) return;
        int64_t t = now_ms();
        int p = rd(rdram, phase);
        if (p != last_phase) {
            if (engaged.load() || want.load() != Off || trace.load()) {
                fprintf(stderr, "[autopilot] phase %d -> %d (quarter %d, humans %X, game over %d)\n", last_phase, p,
                        rd(rdram, quarter), rd(rdram, humans), game_over.load() ? 1 : 0);
            }
            last_phase = p;
            phase_since = t;
        }
        run_queue(t);
        if (engaged.load()) {
            // The game's back at its title after the final stats: let go (the next game, if any, is Back to Back's).
            if (game_over.load() && (p == 0 || p == 7)) {
                engaged = false;
                watching = false;
                game_over = false;
                nav_reset();
                nav_last = t;
                fprintf(stderr, "[autopilot] back at the title\n");
                return;
            }
            // Pressed through: between quarters, and everything after the final whistle.
            bool waiting_screen = p == 3 || p == 4 || game_over.load();
            if (waiting_screen && t - phase_since > settle && t - last_nudge > every && !pressing(t)) {
                fprintf(stderr, "[autopilot] the screen waits (phase %d): A\n", p);
                enqueue(0x8000);
                last_nudge = t;
            }
            return;
        }
        if (want.load() == Loop) nav_step(rdram, p, t);
        else if (!queue.empty()) nav_reset();
    }
}

extern "C" {
    // The VS screen, after the codes are cleared (house_rules.cpp): an Arcade game about to start.
    void blitz_autopilot_vs_screen(uint8_t* rdram) {
        if (rd(rdram, phase) == 7) return;
        // Playoffs → Watch: this one game, whatever the setting.
        if (want.load() == Off && blitz::playoff_watch_game(rdram)) {
            watching = true;
            fprintf(stderr, "[autopilot] Playoffs: watching this game\n");
        }
        if (want.load() == Off && !watching.load()) return;
        int mode = rd(rdram, game_mode);
        if (mode != 0) {
            fprintf(stderr, "[autopilot] not in this game (game mode %d: only Arcade)\n", mode);
            blitz::post_status("Autopilot plays Arcade games only: this one is yours");
            return;
        }
        engage(rdram, "VS screen");
        // Back to Back: a stadium of its own each game, unless Rules → Stadium names one.
        if (want.load() == Loop && std::get<uint32_t>(recompui::config::get_config(tab).get_option_value("stadium")) == 0) {
            int i = std::uniform_int_distribution<int>(0, (int)std::size(stadiums) - 1)(rng());
            wr(rdram, stadiums[i], 0xF);
            fprintf(stderr, "[autopilot] stadium %d of %zu\n", i, std::size(stadiums));
        }
    }

    // The top of each play (checkpoint.cpp).
    void blitz_autopilot_play_top(uint8_t* rdram) {
        if (rd(rdram, phase) != 2) return;
        int w = watching.load() ? (int)On : want.load();
        if (!engaged.load() && w != Off && rd(rdram, game_mode) == 0) {
            engage(rdram, "mid-game");
        }
        else if (engaged.load() && w == Off) {
            uint32_t h = kept_humans.exchange(0);
            wr(rdram, humans, (int32_t)h);
            engaged = false;
            fprintf(stderr, "[autopilot] off mid-game: humans %X take over\n", h);
        }
        else if (engaged.load() && rd(rdram, humans) != 0) {
            wr(rdram, humans, 0);  // a save state from before brought them back
        }
    }

    // Autopilot Skill: the skill function's common exit (ovl_a 0x80324660 at 0x80324FB4, every play; blitz2000.toml).
    // With no humans (0x802EA418 = 0) the game has just set each side's level to its own team's drone_base (0x80324A58:
    // the team copies' +0x0C) and skipped its catch-up, so the two levels here are the teams' own.
    void blitz_autopilot_skill(uint8_t* rdram) {
        blitz::tsbar_skill_exit(rdram);
        if (!engaged.load() || rd(rdram, humans) != 0) return;
        int a = rd(rdram, level), b = rd(rdram, level + 4);
        bool original = blitz::original_game();
        int mode = original || watching.load() ? Teams : skill_mode();  // a Playoffs Watch: the teams' own, as Simulate's odds
        int l = a, r = b, gap = 0;
        int s0 = 0, s1 = 0;
        for (int q = 0; q < 7; q++) {
            s0 += rd(rdram, points + q * 4);
            s1 += rd(rdram, points + (7 + q) * 4);
        }
        if (mode != Teams) {
            int e = (a + b + 1) / 2;  // the teams' average, half up
            l = r = e;
            // No catch-up in college overtime (team, 2026-12-12): each period is level by construction, and the rubber
            // band handed whoever had the 2nd possession the better level, so those overtimes mostly went their way.
            bool college_ot = blitz::ot_college_now(rdram);
            if (mode == CatchUp && !college_ot && rd(rdram, no_cpu_assist) == 0 && s0 != s1) {
                // The game's own one-player catch-up (0x80324C88, the player ahead), the leader in the player's place and
                // both sides centred on the even level instead of the player's 5 and the CPU's team skill: the gap grows by
                // half per quarter played (to Q4: x2.5); the leader loses gap/4, the trailer gains (gap+2)/4 up to 11, held
                // at 10 while the gap is under the game's threshold for its level (0x80283E48).
                gap = s0 > s1 ? s0 - s1 : s1 - s0;
                int q = rd(rdram, quarter);
                if (q > 3) q = 3;
                gap += gap * q / 2;
                int up = e - gap / 4;
                int down = e + (gap + 2) / 4;
                if (up < 0) up = 0;
                if (down > 11) down = 11;
                int t = e < 3 ? 3 : e > 11 ? 11 : e;
                if (down >= 11 && gap < rd(rdram, catchup_table + (t - 3) * 12)) down = e > 10 ? e : 10;
                (s0 > s1 ? l : r) = up;
                (s0 > s1 ? r : l) = down;
            }
            wr(rdram, level, l);
            wr(rdram, level + 4, r);
        }
        uint32_t key = (uint32_t)mode << 16 | (uint32_t)(l & 0xFF) << 8 | (uint32_t)(r & 0xFF);
        if (skill_logged.exchange(key) != key) {
            fprintf(stderr, "[autopilot] skill: left %d right %d (mode %s%s%s; teams' %d %d; score %d-%d, quarter %d, gap %d)\n",
                    l, r, skill_name(mode), original ? ", Original 1999" : "",
                    mode == CatchUp && blitz::ot_college_now(rdram) ? ", none in college overtime" : "", a, b, s0, s1, rd(rdram, quarter) + 1, gap);
        }
    }

    // Game over (checkpoint.cpp's hook, ovl_a 0x80302138).
    void blitz_autopilot_game_over(uint8_t* rdram) {
        if (!engaged.load()) return;
        game_over = true;
        int s[2] = {0, 0};
        for (int side = 0; side < 2; side++)
            for (int q = 0; q < 7; q++) s[side] += rd(rdram, 0x802EA43C + side * 0x1C + q * 4);
        fprintf(stderr, "[autopilot] final whistle: %d - %d (game %d)\n", s[0], s[1], games.load());
    }
}
