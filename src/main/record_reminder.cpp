// Record Reminder (Settings → Media, off by default; the team, 2026-12-30): on the matchup screen, with no clip being recorded, the
// game holds and asks "Record this game?". Yes starts Creator Mode's clip there, as the announcer reads the matchup, and it
// saves by itself once the final stats have been up a few seconds (docs/RECORDER.md "Record Reminder").
//
// The game's thread only says what happened (the hooks: house_rules.cpp's at the matchup screen, checkpoint.cpp's); the
// question and the clip are the UI tick's. The hold is Settings' own (settings_hold.cpp), as player 1's notice has.
//
// The player's in charge of the clip: one stopped or thrown away by hand isn't started again. A phone's clip ends when the
// app goes to the background (recorder::app_background): on the way back the rest of the game they said yes to gets a clip of its own.
#include <atomic>
#include <chrono>
#include <cstdio>

#include "recomp.h"

#include "recompui/recompui.h"
#include "recorder.h"
#include "ultramodern/ultramodern.hpp"

extern "C" int blitz_app_in_background(void);  // savestate.cpp

namespace blitz {
    uint8_t* monitor_rdram();                    // dev_monitor.cpp
    bool media_setting_bool(const char* id, bool fallback);  // media.cpp
    bool media_settings_open();                  // media.cpp
    bool replay_is_open();                       // replay_screen.cpp
    extern std::atomic_bool replay_pause_menu;   // replay.cpp: the game's pause menu is up
}

namespace {
    constexpr uint32_t phase_addr = 0x802EA420, mode_addr = 0x8028B998;  // 0 the title, 1 menus, 2 a game, 3 between quarters; 3 the Play Editor
    constexpr int64_t after_whistle_ms = 12000;  // "... WIN!" for about five seconds, then the final stats
    constexpr int64_t left_ms = 1000;            // out of the game this long: it was left
    constexpr int64_t matchup_ms = 60000;        // the matchup screen and the loading after it are never this long

    // Said by the game's thread, taken on the UI tick.
    std::atomic_bool said_matchup{false}, said_play{false}, said_over{false};

    // The UI tick's own.
    int64_t ask_since = 0;    // the matchup screen is up and the question hasn't been answered (0: nothing to ask)
    bool up = false;          // our question is the prompt that's up
    bool closing = false;     // we close it: its No isn't the player's
    unsigned session = 0;     // a question's buttons act only for the question they were made with
    bool wanted = false;      // yes was said for this game, and nobody has taken over its clip since
    bool mine = false;        // the clip being recorded was started here
    bool on_field = false;    // from the first play to the whistle
    int64_t since = 0;        // when yes was said
    int64_t end_at = 0;       // after the whistle: when to stop
    int64_t away_since = 0;   // out of a game since

    int64_t now_ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    int32_t rd(uint8_t* rdram, uint32_t addr) { return MEM_W(0, (gpr)(int32_t)addr); }

    void finish(const char* why) {
        if (mine) blitz::recorder::stop(why);
        mine = wanted = false;
        end_at = 0;
    }

    void close_ours() {
        if (!up) return;
        closing = true;
        if (recompui::is_prompt_open()) recompui::close_prompt();
        closing = false;
        up = false;
    }

    void ask() {
        const unsigned s = ++session;
        up = true;
        recompui::open_choice_prompt(
            "Record this game?",
            "You're not recording. Record starts a clip here and saves it by itself after the final stats. "
            "To stop being asked, turn off Record Reminder in Settings \xE2\x86\x92 Media.",
            "Record", "Not This Game",
            [s] {
                if (s != session) return;
                up = false;
                wanted = true;
                since = now_ms();
                fprintf(stderr, "[record] reminder: record this game\n");
            },
            [s] {
                if (s != session || closing) return;
                up = false;
                fprintf(stderr, "[record] reminder: not this game\n");
            },
            recompui::ButtonStyle::Primary, recompui::ButtonStyle::Secondary, false);
        fprintf(stderr, "[record] reminder: the matchup screen, and no clip is being recorded\n");
    }
}

extern "C" {
    // The matchup screen comes up (house_rules.cpp, main 0x8024B880).
    void blitz_record_reminder_matchup(uint8_t* rdram) {
        if (rd(rdram, phase_addr) != 7 && rd(rdram, mode_addr) != 3) said_matchup = true;
    }

    // Top of each play, the kickoff first (checkpoint.cpp).
    void blitz_record_reminder_play_top(uint8_t* rdram) {
        if (rd(rdram, phase_addr) == 2) said_play = true;
    }

    // The final whistle (checkpoint.cpp).
    void blitz_record_reminder_over(uint8_t*) { said_over = true; }
}

namespace blitz {
    // settings_hold.cpp: the game held while the question is up.
    bool record_reminder_holding() { return up; }

    // Every UI tick, before settings_hold_update.
    void record_reminder_update() {
        const int64_t now = now_ms();
        if (said_over.exchange(false)) {
            on_field = false;
            if (mine) end_at = now + after_whistle_ms;
        }
        if (said_matchup.exchange(false)) {
            finish("Record Reminder: the next game");
            on_field = false;
            ask_since = now;
        }
        if (said_play.exchange(false)) {
            if (end_at != 0) finish("Record Reminder: another game");  // a save state loaded after the whistle
            on_field = true;
            ask_since = 0;  // too late to ask
        }

        if (up && !recompui::is_prompt_open()) up = false;  // closed by Back: not this game
        if (up && !ultramodern::is_game_started()) close_ours();
        if (ask_since != 0 && !up) {
            if (recorder::active() || !media_setting_bool("record_reminder", false) || !recorder::available() || now - ask_since > matchup_ms) ask_since = 0;
            else if (!recompui::is_prompt_open() && !recompui::is_keyboard_open() && !media_settings_open() && !replay_is_open() && !blitz_app_in_background()) {
                ask_since = 0;
                ask();
            }
        }
        if (!wanted && !mine) return;

        // Left before the end (quit to the menus or the title): what there is, saved. The matchup screen is still the menus' phase.
        uint8_t* rdram = monitor_rdram();
        const int phase = rdram != nullptr ? rd(rdram, phase_addr) : 0;
        const bool coming = !on_field && end_at == 0;  // the matchup screen, on the way to the kickoff
        if (phase == 2 || phase == 3 || (coming && phase == 1 && now - since < matchup_ms)) away_since = 0;
        else if (away_since == 0) away_since = now;
        else if (now - away_since > left_ms) {
            away_since = 0;
            on_field = false;
            finish("Record Reminder: the game was left");
            return;
        }

        const bool recording = recorder::active();
        if (mine && !recording) {
            // Ended by something else. The app in the background: go on when it's back. The player, or trouble (no space,
            // no picture; the recorder has said so): not again this game.
            mine = false;
            if (end_at != 0 || !recorder::ended_in_background()) wanted = false;
            end_at = 0;
        }
        if (recording) {
            if (!mine) wanted = false;  // the player started one
            else if (end_at != 0 && now >= end_at) finish("Record Reminder: the final stats");
            return;
        }
        if (!wanted || up || end_at != 0 || away_since != 0 || blitz_app_in_background() || replay_pause_menu.load() || media_settings_open()) return;
        if (recorder::status() != "idle") return;  // the last clip's still being finished
        mine = recorder::start(recorder::options_from_env());
        if (!mine) wanted = false;  // it has said why
    }
}
