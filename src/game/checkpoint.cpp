// Resume an interrupted game (both apps; Settings → General → Resume Interrupted Games (Experimental),
// off by default). The team's design (STATUS.md): saving is a choice, and a crash asks before recovering.
//   - Quitting the game from the pause menu (YES to "ARE YOU SURE?") asks "SAVE THIS GAME?"; quitting
//     the app mid-game asks "Save this game?" (blitz_quit_prompt). Yes keeps the checkpoint as saved.
//   - After a crash the checkpoint is still an autosave; the next launch asks "Recover last game?"
//     (blitz::checkpoint_startup_prompt). Discard deletes it.
//   - A saved checkpoint is restored when the same teams meet again: the VS screen says "RESUMING ..."
//     and the first-play tutorial tips are skipped.
//
// Before every play the game situation goes to <app folder>/checkpoint.bin: score by quarter, clock,
// quarter, possession, down, spot, kicker of the opening kickoff, play kind, team stats and the
// on-fire state. A game that ends normally deletes it. If the app crashed (or was quit mid-game), the
// next game between the same two teams on the same sides starts from that situation instead of the
// opening kickoff, once: the checkpoint is used up when it is restored.
//
// Hooks (blitz2000.toml; the game loop is ovl_a_func_802FEF08, team+ tp_game_process, with the same
// code at these addresses; research in docs/SAVE_STATES.md and build/analysis/checkpoint):
//   0x802FF684  game init, after every init write and before any process is spawned: restore here,
//               so the scoreboard and clock processes start from the restored values
//   0x802FF8E8  top of the per-play loop: the state is exactly "the next play": save
//   0x80302138  game over: delete
//   0x80303690  the clock process's loop: it keeps the clock in s0 and only ever stores it, so a
//               restored clock is handed to it here, once
#include "../main/platform_compat.h"
#include <cstdint>
#include <cstdio>
#include <atomic>
#include <cstring>
#include <mutex>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "recomp.h"
#include "util/file.h"
#include "recompui/config.h"
#include "recompui/recompui.h"
#include "ultramodern/ultramodern.hpp"
#include "blitz_savestate.h"

extern "C" void blitz_redo_play_top(uint8_t* rdram);  // savestate.cpp
extern "C" void blitz_redo_clear();
extern "C" void blitz_autopilot_play_top(uint8_t* rdram);   // autopilot.cpp
extern "C" void blitz_autopilot_game_over(uint8_t* rdram);
extern "C" void blitz_playoff_game_over(uint8_t* rdram);  // playoff.cpp
// companion_log.cpp: the companion's play history (docs/COMPANION_LOG.md)
extern "C" void blitz_companion_game_init(uint8_t* rdram);
extern "C" void blitz_companion_play_top(uint8_t* rdram);
extern "C" void blitz_companion_game_over(uint8_t* rdram);
extern "C" void blitz_record_reminder_play_top(uint8_t* rdram);  // record_reminder.cpp
extern "C" void blitz_record_reminder_over(uint8_t* rdram);
extern "C" void blitz_clip_info_over(void);  // clip_info.cpp
extern "C" int blitz_playoff_vs(uint8_t* rdram, recomp_context* ctx);
namespace blitz { bool autopilot_engaged(); }
#if BLITZ_ENGINE_ORIGINAL
namespace blitz { bool playoffs_only_mode(); }  // adv_mode.cpp: a league pak's Season is its bracket
#endif

namespace blitz {
    void post_notice(const std::string& msg);  // notices.cpp
    std::vector<int32_t> ot_checkpoint_words();                  // house_rules.cpp: the game's overtime (college_ot.h)
    void ot_checkpoint_restore(const std::vector<int32_t>& w);
}

namespace {
    constexpr uint32_t magic = 0x424C4350;  // "BLCP"
    constexpr uint32_t version = 2;  // 2: a "saved" word and the team abbreviations in the header
#if BLITZ_TEAMPLUS
    constexpr uint32_t flavour = 2026;
#elif BLITZ_MODERN
    constexpr uint32_t flavour = 2027;  // Modern on the original game
#else
    constexpr uint32_t flavour = 2000;
#endif
    constexpr uint32_t phase = 0x802EA420, quarter = 0x802EA424, game_clock = 0x802EA428;
    constexpr uint32_t team_slot = 0x802EA434, points = 0x802EA43C, game_mode = 0x8028B998;
    // Word ranges saved and restored, in order.
    struct Range { uint32_t addr, words; };
    constexpr Range ranges[] = {
        {0x802EA424, 1},   // quarter
        {0x802EA43C, 14},  // points [2 sides][7 periods]
        {0x802EA478, 4},   // opening kicker side, offense, offense copies (0x480, 0x484)
        {0x802EA48C, 1},   // ball spot
        {0x802EA498, 2},   // down, first-down marker
        {0x802EA508, 1},   // play kind
        {0x802EA540, 2},   // on fire, per side
        {0x802EA578, 1},   // passer rotation (2 humans on a side)
        {0x802CA7D0, 0x48},// team stats, both sides (0x90 bytes each)
    };

#if BLITZ_TEAMPLUS
    constexpr uint32_t abbr[2] = {0x802E9448, 0x802E94AC};
#else
    constexpr uint32_t abbr[2] = {0x802E9458, 0x802E94BC};
#endif
    constexpr int head_words = 10;  // magic, version, flavour, mode, slot0, slot1, clock, saved, abbr0, abbr1
    // After the ranges (1.1.0 beta 1.1): the overtime block, ot_magic, its word count, then the words (house_rules.cpp).
    // Older apps read only up to the ranges, so the file stays version 2 both ways.
    constexpr uint32_t ot_magic = 0x4F545354;  // "OTST"

    std::mutex file_mutex;              // the game thread saves, the UI thread marks or discards
    std::atomic<bool> in_progress{false};  // a checkpointed game is being played right now

    int32_t rd(uint8_t* rdram, uint32_t a) { return MEM_W(0, (gpr)(int32_t)a); }
    void wr(uint8_t* rdram, uint32_t a, int32_t v) { MEM_W(0, (gpr)(int32_t)a) = v; }

    std::filesystem::path file() { return recompui::file::get_app_folder_path() / "checkpoint.bin"; }

    bool enabled() {
        return std::get<bool>(recompui::config::get_general_config().get_option_value("experimental_resume"));
    }

    struct Checkpoint {
        uint32_t mode = 0, slot0 = 0, slot1 = 0, clock = 0, saved = 0;
        char team[2][5] = {};
        std::vector<int32_t> words;
        std::vector<int32_t> ot;  // the overtime block (empty: a file from before it)

        int quarter() const { return words.empty() ? 0 : words[0]; }
        int score(int side) const {
            int t = 0;
            for (int q = 0; q < 7; q++) t += words[1 + side * 7 + q];
            return t;
        }
    };

    bool read_checkpoint(Checkpoint& cp) {
        std::lock_guard lock{file_mutex};
        std::ifstream f{file(), std::ios::binary};
        if (!f) return false;
        uint32_t head[head_words];
        if (!f.read(reinterpret_cast<char*>(head), sizeof(head))) return false;
        if (head[0] != magic || head[1] != version || head[2] != flavour) return false;
        cp.mode = head[3];
        cp.slot0 = head[4];
        cp.slot1 = head[5];
        cp.clock = head[6];
        cp.saved = head[7];
        memcpy(cp.team[0], &head[8], 4);
        memcpy(cp.team[1], &head[9], 4);
        size_t n = 0;
        for (const Range& r : ranges) n += r.words;
        cp.words.resize(n);
        if (!f.read(reinterpret_cast<char*>(cp.words.data()), n * 4)) return false;
        uint32_t ot_head[2];
        if (f.read(reinterpret_cast<char*>(ot_head), sizeof(ot_head)) && ot_head[0] == ot_magic && ot_head[1] <= 64) {
            cp.ot.resize(ot_head[1]);
            if (!f.read(reinterpret_cast<char*>(cp.ot.data()), cp.ot.size() * 4)) cp.ot.clear();
        }
        return true;
    }

    void write_file(const std::vector<uint32_t>& out) {
        std::lock_guard lock{file_mutex};
        std::filesystem::path tmp = file();
        tmp += ".tmp";
        {
            std::ofstream f{tmp, std::ios::binary | std::ios::trunc};
            if (!f.write(reinterpret_cast<const char*>(out.data()), out.size() * 4)) return;
        }
        std::error_code ec;
        blitz::replace_file(tmp, file(), ec);  // atomic: a crash mid-write keeps the previous one
    }

    std::atomic_bool keeping_other{false};  // a kept game for other teams is on disk: leave it alone

    void discard() {
        std::lock_guard lock{file_mutex};
        std::error_code ec;
        std::filesystem::remove(file(), ec);
    }

}

namespace blitz {
    // The game was saved (or deliberately left) on quitting through save states: the autosave
    // checkpoint isn't a crash, so it doesn't ask "Recover last game?" next time.
    void checkpoint_discard_on_quit() {
        in_progress = false;
        if (!keeping_other) discard();
    }
}

namespace {
    // Keep the checkpoint as a deliberate save.
    void mark_saved() {
        std::vector<uint32_t> all;
        {
            std::lock_guard lock{file_mutex};
            std::ifstream f{file(), std::ios::binary | std::ios::ate};
            if (!f) return;
            all.resize((size_t)f.tellg() / 4);
            f.seekg(0);
            if (!f.read(reinterpret_cast<char*>(all.data()), all.size() * 4) || all.size() < head_words) return;
        }
        all[7] = 1;
        write_file(all);
    }

    const char* quarter_name(int q) {
        static const char* names[] = {"1st quarter", "2nd quarter", "3rd quarter", "4th quarter", "overtime", "2nd overtime", "3rd overtime"};
        return names[q >= 0 && q <= 6 ? q : 0];
    }

    std::string describe(const Checkpoint& cp) {
        char buf[160];
        snprintf(buf, sizeof(buf), "%s %d - %d %s, %s, %d:%02d left", cp.team[0], cp.score(0), cp.score(1), cp.team[1],
                 quarter_name(cp.quarter()), (cp.clock >> 16) & 0xFF, (cp.clock >> 8) & 0xFF);
        return buf;
    }

    bool matches(uint8_t* rdram, const Checkpoint& cp) {
        return cp.saved && cp.mode == (uint32_t)rd(rdram, game_mode) && cp.slot0 == (uint32_t)rd(rdram, team_slot) &&
               cp.slot1 == (uint32_t)rd(rdram, team_slot + 4);
    }

    bool restore_pending = false;

    // A Season game while a league pak's Season is its bracket (Playoffs only).
    bool bracket_game(uint8_t* rdram) {
#if BLITZ_ENGINE_ORIGINAL
        return rd(rdram, game_mode) == 2 && blitz::playoffs_only_mode();
#else
        (void)rdram;
        return false;
#endif
    }
    uint32_t restored_clock = 0;

    // Save states put these back with the game (blitz_savestate.h).
    struct Saved {
        bool in_progress, restore_pending;
        uint32_t restored_clock;
    };
    [[maybe_unused]] const bool registered = (blitz::savestate_register(
        "checkpoint",
        [] {
            Saved v{in_progress.load(), restore_pending, restored_clock};
            return blitz::StateBlob((const uint8_t*)&v, (const uint8_t*)&v + sizeof v);
        },
        [](const blitz::StateBlob& b) {
            if (b.size() != sizeof(Saved)) return;
            Saved v;
            std::memcpy(&v, b.data(), sizeof v);
            in_progress = v.in_progress;
            restore_pending = v.restore_pending;
            restored_clock = v.restored_clock;
        }), true);

    // Restart in place (soft_restart.cpp): no game in progress in the boot that follows.
    [[maybe_unused]] const bool checkpoint_soft_reset = blitz::on_soft_reset("checkpoint", [] {
        in_progress = false;
        restore_pending = false;
        restored_clock = 0;
    });
}

namespace blitz {
    // The opponent to force for a resumed game: when a checkpoint exists for this mode and the human
    // side's team, the other side's team (opponent_select.cpp writes it after the CPU pick); else -1.
    int checkpoint_opponent(uint8_t* rdram, int human_side, int human_team) {
        if (!enabled()) return -1;
        Checkpoint cp;
        if (!read_checkpoint(cp) || !cp.saved || cp.mode != (uint32_t)rd(rdram, game_mode)) return -1;
        uint32_t mine = human_side == 0 ? cp.slot0 : cp.slot1, theirs = human_side == 0 ? cp.slot1 : cp.slot0;
        return mine == (uint32_t)human_team ? (int)theirs : -1;
    }
}

extern "C" {
    // Top of the per-play loop.
    void blitz_checkpoint_save(uint8_t* rdram) {
        blitz_redo_play_top(rdram);  // savestate.cpp: Redo Play's snapshot of this play
        blitz_autopilot_play_top(rdram);  // autopilot.cpp: on or off from this play
        blitz_record_reminder_play_top(rdram);  // record_reminder.cpp
        blitz_companion_play_top(rdram);  // companion_log.cpp: the snap, quarter ends
        // An Autopilot game isn't anybody's to resume. Nor is a bracket game (Playoffs only, 1.1.0): "start an Arcade game
        // with the same team" can't pick it up, so no "Recover last game?" after it and no "Your game is saved" on quitting.
        if (rd(rdram, phase) != 2 || !enabled() || blitz::autopilot_engaged() || bracket_game(rdram)) return;
        // A game the player chose to keep waits for its own teams: another game neither replaces nor clears it.
        {
            Checkpoint kept;
            if (read_checkpoint(kept) && kept.saved && !matches(rdram, kept)) {
                keeping_other = true;
                return;
            }
            keeping_other = false;
        }
        auto abbr_word = [&](int side) {
            char t[4] = {};
            for (int i = 0; i < 3; i++) t[i] = (char)MEM_B(0, (gpr)(int32_t)(abbr[side] + i));
            uint32_t w;
            memcpy(&w, t, 4);
            return w;
        };
        std::vector<uint32_t> out = {magic, version, flavour, (uint32_t)rd(rdram, game_mode), (uint32_t)rd(rdram, team_slot),
                                     (uint32_t)rd(rdram, team_slot + 4), (uint32_t)rd(rdram, game_clock), 0u,
                                     abbr_word(0), abbr_word(1)};
        for (const Range& r : ranges)
            for (uint32_t k = 0; k < r.words; k++) out.push_back((uint32_t)rd(rdram, r.addr + 4 * k));
        std::vector<int32_t> ot = blitz::ot_checkpoint_words();
        out.push_back(ot_magic);
        out.push_back((uint32_t)ot.size());
        for (int32_t w : ot) out.push_back((uint32_t)w);
        write_file(out);  // an autosave ("saved" 0) until the player chooses to keep it
        in_progress = true;
    }

    // Game over: nothing to resume.
    void blitz_checkpoint_clear(uint8_t* rdram) {
        blitz_redo_clear();  // game over: nothing to redo
        blitz_autopilot_game_over(rdram);
        blitz_playoff_game_over(rdram);  // Playoffs: a bracket game's result
        blitz_record_reminder_over(rdram);  // record_reminder.cpp
        blitz_clip_info_over();  // the clip's name: "Final"
        blitz_companion_game_over(rdram);  // companion_log.cpp: the final
        in_progress = false;
        if (!keeping_other) discard();
    }

    // Game init, before the scoreboard and clock processes start.
    void blitz_checkpoint_restore(uint8_t* rdram) {
        blitz_redo_clear();  // a new game: Redo Play starts from its first play
        blitz_companion_game_init(rdram);  // companion_log.cpp: a new game's history (or a resumed one's, from here)
        restore_pending = false;
        if (rd(rdram, phase) != 2 || !enabled()) return;
        Checkpoint cp;
        if (!read_checkpoint(cp)) return;
        static const bool any_teams = getenv("BLITZ_CHECKPOINT_ANY_TEAMS") != nullptr;  // tests only
        if (!cp.saved || cp.mode != (uint32_t)rd(rdram, game_mode) ||
            (!any_teams && (cp.slot0 != (uint32_t)rd(rdram, team_slot) || cp.slot1 != (uint32_t)rd(rdram, team_slot + 4)))) {
            return;  // another matchup: keep it for when these teams meet again
        }
        size_t i = 0;
        for (const Range& r : ranges)
            for (uint32_t k = 0; k < r.words; k++) wr(rdram, r.addr + 4 * k, cp.words[i++]);
        wr(rdram, game_clock, (int32_t)cp.clock);
        if (!cp.ot.empty()) blitz::ot_checkpoint_restore(cp.ot);  // blitz_ot_game_init (next) takes it
        restored_clock = cp.clock;
        restore_pending = true;
        discard();  // used once; this game's autosaves take over
        // No first-play tutorial tips (they covered the first play back): the values the game itself
        // uses for the attract demo (0x803344DC = 2 skips every tips reader).
        wr(rdram, 0x803344DC, 2);
        wr(rdram, 0x80283C24, 0);

        // Quarters already played count for the players' records (full-game credit at the end).
        int q = rd(rdram, quarter);
        uint32_t humans = (uint32_t)rd(rdram, 0x802EA418);
        for (int port = 0; port < 4; port++) {
            if (humans & (1u << port)) {
                uint32_t a = 0x802E94F0 + 4 * port;
                wr(rdram, a, rd(rdram, a) | ((1 << (q < 0 ? 0 : q > 6 ? 6 : q)) - 1));
            }
        }
        fprintf(stderr, "[checkpoint] resumed %s\n", describe(cp).c_str());
    }

    // The clock process's loop head: hand it the restored clock once (it caches the clock in s0).
    void blitz_checkpoint_clock(uint8_t* rdram, recomp_context* ctx) {
        if (!restore_pending) return;
        restore_pending = false;
        ctx->r16 = (int32_t)restored_clock;
        wr(rdram, game_clock, (int32_t)restored_clock);  // it stored the full quarter there on its way in
    }

    // Tests only (live command "CLOCK 0x0200" = 0:02, dev_input.cpp): the running clock set as a restore sets it.
    void blitz_checkpoint_test_clock(uint32_t clock) {
        restored_clock = clock;
        restore_pending = true;
    }
}

extern "C" {
    void func_80264A20(uint8_t* rdram, recomp_context* ctx);  // the game's YES/NO dialog
    void func_80279670(uint8_t* rdram, recomp_context* ctx);  // text position
    void func_8027A374(uint8_t* rdram, recomp_context* ctx);  // text create (format, args)

    // Pause menu → QUIT GAME → YES (main func_80262D90, before 0x802634DC): "SAVE THIS GAME?" in the
    // game's own dialog. Its text is the "ARE YOU SURE?" string, swapped for the call (same length).
    void blitz_checkpoint_pause_quit(uint8_t* rdram, recomp_context* ctx) {
        in_progress = false;
        if (!enabled() || rd(rdram, phase) != 2) return;
        {
            std::lock_guard lock{file_mutex};
            std::error_code ec;
            if (!std::filesystem::exists(file(), ec)) return;
        }
        constexpr uint32_t text = 0x802AC558;
        static const char ask[24] = "\x1b%dj\x1b%dcSAVE THIS GAME?";
        uint8_t saved_text[24];
        for (int i = 0; i < 24; i++) {
            saved_text[i] = (uint8_t)MEM_B(0, (gpr)(int32_t)(text + i));
            MEM_B(0, (gpr)(int32_t)(text + i)) = (int8_t)ask[i];
        }
        gpr sp = ctx->r29;
        ctx->r29 = sp - 0x20;
        MEM_W(0x10, ctx->r29) = 0x3F800000;  // z 1.0, as the game passes it
        ctx->r4 = 4;
        ctx->r5 = ctx->r30;                 // the pausing player's port
        ctx->r6 = 0x43C00000;               // x 384.0
        ctx->r7 = 0x432C0000;               // y 172.0
        func_80264A20(rdram, ctx);
        ctx->r29 = sp;
        for (int i = 0; i < 24; i++) MEM_B(0, (gpr)(int32_t)(text + i)) = (int8_t)saved_text[i];
        if (ctx->r2 == 1) {
            mark_saved();
            fprintf(stderr, "[checkpoint] saved at quit\n");
        }
        else {
            discard();
        }
    }

    // VS screen (main func_8024C264, before 0x8024C8E4, after the field and stadium lines): a saved
    // game between these teams says it will be resumed. Font, group (0x59, cleared with the screen)
    // and depth are still set from the stadium line.
    void blitz_checkpoint_vs(uint8_t* rdram, recomp_context* ctx) {
        bool playoff_line = blitz_playoff_vs(rdram, ctx) != 0;  // playoff.cpp: PLAYOFFS  <ROUND> where Season's week goes
        if (!enabled()) return;
        Checkpoint cp;
        if (!read_checkpoint(cp) || !matches(rdram, cp)) return;
        char msg[64];
        static const char* q[] = {"1ST QTR", "2ND QTR", "3RD QTR", "4TH QTR", "OVERTIME", "OVERTIME", "OVERTIME"};
        snprintf(msg, sizeof(msg), "\x1b%%dj\x1b%%dcRESUMING  %d-%d  %s", cp.score(0), cp.score(1), q[cp.quarter() >= 0 && cp.quarter() <= 6 ? cp.quarter() : 0]);
        constexpr uint32_t str = 0x80404100;  // free RDRAM next to the opponent label (0x80404000)
        for (size_t i = 0; i <= strlen(msg); i++) MEM_B(0, (gpr)(int32_t)(str + i)) = (int8_t)msg[i];
        gpr regs[5] = {ctx->r2, ctx->r4, ctx->r5, ctx->r6, ctx->r7};
        ctx->r4 = 256;
        ctx->r5 = rd(rdram, game_mode) == 2 || playoff_line ? 96 : 120;  // under the helmets; clear of Season's week line
        ctx->r6 = 0x3FC00000;
        func_80279670(rdram, ctx);
        ctx->r4 = (int32_t)str;
        ctx->r5 = 0xA;                   // centred
        ctx->r6 = (int32_t)0xFFFFFF00;   // yellow
        func_8027A374(rdram, ctx);
        ctx->r2 = regs[0]; ctx->r4 = regs[1]; ctx->r5 = regs[2]; ctx->r6 = regs[3]; ctx->r7 = regs[4];
    }
}

namespace blitz {
    // UI thread, once the game runs: an autosave left by a crash asks before it's kept.
    void checkpoint_startup_prompt() {
        static bool asked = false;
        if (asked || !ultramodern::is_game_started()) return;
        asked = true;
        if (!enabled()) return;
        Checkpoint cp;
        if (!read_checkpoint(cp) || cp.saved) return;
        recompui::open_choice_prompt(
            "Recover last game?",
            "The app closed in the middle of this game. Recover it to pick up from the last play: "
            "start an Arcade game with the same team. (Experimental)",
            "Recover", "Discard", [] { mark_saved(); }, [] { discard(); },
            recompui::ButtonStyle::Success, recompui::ButtonStyle::Danger, false);
        recompui::set_prompt_scoreline(describe(cp));
    }

    // The app's quit prompt (RecompFrontend patch 0004): while a game is being played, quitting keeps it (as
    // savestate.cpp's does, 1.0.3: one question, no "Save this game?"). True when this prompt was shown instead of the
    // usual one.
    bool checkpoint_quit_prompt() {
        if (!enabled() || !in_progress) return false;
        Checkpoint cp;
        bool known = read_checkpoint(cp);
        recompui::open_choice_prompt(
            "Quit Blitz?",
            "Your game is saved. Next time, start an Arcade game with the same team to pick up where you left off. "
            "(Experimental)",
            "Quit", "Keep Playing",
            [] { mark_saved(); ultramodern::quit(); }, [] {},
            recompui::ButtonStyle::Success, recompui::ButtonStyle::Tertiary, false);
        recompui::set_prompt_scoreline(known ? describe(cp) : std::string());
        return true;
    }
}
