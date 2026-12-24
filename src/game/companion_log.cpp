// The companion log (docs/COMPANION_LOG.md): every play of a game, in its own file, linked to save states.
//
// Hooks, all on the game's thread:
//   blitz_companion_game_init   a game starts (checkpoint.cpp's game-init hook, 0x802FF684): the next play top begins a game
//   blitz_companion_play_top    the top of the per-play loop (checkpoint.cpp, 0x802FF8E8): the snap's state, quarter ends
//   blitz_companion_play_ended  where every play's outcome joins (play_log.cpp, 0x80301E0C): the play, classified and logged
//   blitz_companion_game_over   game over (checkpoint.cpp, 0x80302138)
// and the save state module "companion_log" (Track below), which every snapshot carries: a slot, quit.state, a Redo Play
// snapshot, a test mark, the freeze rescue. savestate.cpp calls blitz_companion_after_restore once a restore's modules are
// back, so a state from before this log (no Track in it) is noticed at once.
#include "../main/platform_compat.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "recomp.h"
#include "util/file.h"
#include "blitz_savestate.h"
#include "companion_log.h"

namespace {
    using namespace blitz::companion;

    constexpr uint32_t a_phase = 0x802EA420, a_quarter = 0x802EA424, a_clock = 0x802EA428, a_slot = 0x802EA434;
    constexpr uint32_t a_points = 0x802EA43C;  // [2][7] per quarter
    constexpr uint32_t a_off_side = 0x802EA47C, a_off_init = 0x802EA480, a_off_turnover = 0x802EA488;
    constexpr uint32_t a_los = 0x802EA48C, a_old_los = 0x802EA490, a_down = 0x802EA498, a_first_down = 0x802EA49C;
    constexpr uint32_t a_play_type = 0x802EA508, a_last_play_type = 0x802EA50C, a_flags = 0x802EA510, a_result = 0x802EA514;
    constexpr uint32_t a_stats = 0x802CA7D0;  // tdata_blocks[2], 0x90 bytes each
#if BLITZ_TEAMPLUS
    constexpr uint32_t a_abbr[2] = {0x802E9448, 0x802E94AC};
#else
    constexpr uint32_t a_abbr[2] = {0x802E9458, 0x802E94BC};
#endif
    constexpr size_t keep_games = 50;                       // files kept in <app folder>/companion
    constexpr uintmax_t keep_bytes = 4u * 1024 * 1024;      // and their total size

    int32_t rd(uint8_t* rdram, uint32_t a) { return MEM_W(0, (gpr)(int32_t)a); }
    std::string abbr(uint8_t* rdram, int side) {
        std::string s;
        for (int i = 0; i < 4; i++) {
            char c = (char)MEM_B(0, (gpr)(int32_t)(a_abbr[side] + i));
            if (c == 0) break;
            s += c;
        }
        return s;
    }

    State read_state(uint8_t* rdram) {
        State s;
        s.phase = rd(rdram, a_phase);
        s.quarter = rd(rdram, a_quarter);
        const int c = rd(rdram, a_clock);
        s.clock = ((c >> 16) & 0xFF) * 60 + ((c >> 8) & 0xFF);
        s.off_side = rd(rdram, a_off_side) & 1;
        s.off_init = rd(rdram, a_off_init) & 1;
        s.off_turnover = rd(rdram, a_off_turnover);
        s.los = rd(rdram, a_los);
        s.old_los = rd(rdram, a_old_los);
        s.down = rd(rdram, a_down);
        s.first_down = rd(rdram, a_first_down);
        s.play_type = rd(rdram, a_play_type);
        s.last_play_type = rd(rdram, a_last_play_type);
        s.flags = (uint32_t)rd(rdram, a_flags);
        s.result = rd(rdram, a_result);
        for (int side = 0; side < 2; side++) {
            int t = 0;
            for (int q = 0; q < 7; q++) t += rd(rdram, a_points + side * 0x1C + q * 4);
            s.score[side] = t;
            for (int w = 0; w < StWords; w++) s.stats[side][w] = rd(rdram, a_stats + (uint32_t)side * 0x90 + (uint32_t)w * 4);
        }
        s.has_stats = true;
        return s;
    }

    int64_t unix_ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }
    std::string wall_text(int64_t ms) {
        time_t t = (time_t)(ms / 1000);
        struct tm tmv {};
#ifdef _WIN32
        localtime_s(&tmv, &t);
#else
        localtime_r(&t, &tmv);
#endif
        char buf[32];
        snprintf(buf, sizeof buf, "%02d:%02d:%02d.%03d", tmv.tm_hour, tmv.tm_min, tmv.tm_sec, (int)(ms % 1000));
        return buf;
    }
    std::string clock_text(int quarter, int seconds) {
        static const char* const quarters[] = {"Q1", "Q2", "Q3", "Q4", "OT1", "OT2", "OT3"};
        char buf[24];
        if (seconds < 0) snprintf(buf, sizeof buf, "%s ?:??", quarters[quarter >= 0 && quarter <= 6 ? quarter : 0]);
        else snprintf(buf, sizeof buf, "%s %d:%02d", quarters[quarter >= 0 && quarter <= 6 ? quarter : 0], seconds / 60, seconds % 60);
        return buf;
    }

    // What a save state carries: which game, which line of it, how far along, and the play in progress's snap.
    struct Track {
        uint32_t magic = 0x434C4F47;  // "CLOG"
        uint32_t version = 1;
        char id[64] = {};
        int32_t seg = 0;
        int32_t count = 0;            // plays (and markers) along the line so far
        int32_t have_snap = 0;
        State snap{};                 // the play in progress, as its top saw it
        int64_t snap_ms = 0;
        int32_t last_quarter = -1;    // the last record's quarter (quarter-end markers)
        int32_t last_score[2] = {-1, -1};  // the score the last record ended on (a try scored with no play end)
        int32_t over = 0;             // game over seen
    };
    static_assert(std::is_trivially_copyable_v<Track>);

    std::mutex mu;                   // everything below
    Track track;
    GameFile cur;                    // the current game's file, as written
    std::vector<Play> history;       // along track.seg, track.count of it
    bool since_pickup = false;
    bool new_game_pending = false;
    bool blob_seen = false;          // a restore brought a Track back
    std::atomic<uint64_t> gen{1}, reload_gen{1};

    // ---- The file, written off the game's thread ----
    std::filesystem::path folder() { return recompui::file::get_app_folder_path() / "companion"; }
    std::filesystem::path file_of(const std::string& id) { return folder() / (id + ".jsonl"); }

    std::mutex wq_mu;
    std::condition_variable wq_cv;
    std::deque<std::pair<std::string, std::string>> wq;  // file id, text
    bool writer_started = false;

    void prune(const std::string& keep) {
        std::error_code ec;
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
        for (const auto& e : std::filesystem::directory_iterator(folder(), ec)) {
            if (e.path().extension() != ".jsonl" || e.path().stem().string() == keep) continue;
            files.emplace_back(e.last_write_time(ec), e.path());
        }
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });  // newest first
        uintmax_t total = 0;
        size_t kept = 1;  // the current game
        for (const auto& [when, path] : files) {
            const uintmax_t size = std::filesystem::file_size(path, ec);
            if (kept < keep_games && total + size <= keep_bytes) {
                kept++;
                total += size;
                continue;
            }
            std::filesystem::remove(path, ec);
            fprintf(stderr, "[companion] pruned %s\n", path.filename().string().c_str());
        }
    }

    void writer() {
        std::string open_id;
        FILE* f = nullptr;
        bool pruned = false;
        for (;;) {
            std::pair<std::string, std::string> job;
            {
                std::unique_lock lock{wq_mu};
                wq_cv.wait_for(lock, std::chrono::seconds(5), [] { return !wq.empty(); });
                if (wq.empty()) {
                    if (f != nullptr) {  // idle: let the file go
                        fclose(f);
                        f = nullptr;
                        open_id.clear();
                    }
                    continue;
                }
                job = std::move(wq.front());
                wq.pop_front();
            }
            if (job.first != open_id || f == nullptr) {
                if (f != nullptr) fclose(f);
                std::error_code ec;
                std::filesystem::create_directories(folder(), ec);
                f = fopen(file_of(job.first).string().c_str(), "ab");
                open_id = f != nullptr ? job.first : "";
                if (f == nullptr) {
                    fprintf(stderr, "[companion] can't write %s\n", file_of(job.first).string().c_str());
                    continue;
                }
                if (!pruned) {
                    prune(job.first);
                    pruned = true;
                }
            }
            bool ok = fwrite(job.second.data(), 1, job.second.size(), f) == job.second.size();
            ok = fflush(f) == 0 && ok;
            ok = fsync(fileno(f)) == 0 && ok;
            if (!ok) fprintf(stderr, "[companion] a write to %s failed\n", job.first.c_str());
        }
    }

    void write_line(const std::string& id, std::string text) {
        if (id.empty()) return;
        std::lock_guard lock{wq_mu};
        if (!writer_started) {
            std::thread(writer).detach();
            writer_started = true;
        }
        wq.emplace_back(id, std::move(text));
        wq_cv.notify_one();
    }

    // ---- The game ----
    void rebuild_history(bool replaced) {
        history = cur.line(track.seg, track.count);
        if ((int)history.size() < track.count) track.count = (int)history.size();  // the file had fewer: carry on from there
        gen++;
        if (replaced) reload_gen++;
    }

    void begin_game(const State& s, const std::string& t0, const std::string& t1, bool pickup, const char* why) {
        static std::mt19937 rng{std::random_device{}()};
        const int64_t now = unix_ms();
        Header h;
        h.id = make_id(now, t0, t1, rng());
        h.teams[0] = t0;
        h.teams[1] = t1;
        h.since = pickup ? "pick-up" : "kickoff";
        h.created = now;
        h.quarter = s.quarter;
        h.clock = s.clock;
        h.score[0] = s.score[0];
        h.score[1] = s.score[1];
        cur = GameFile{};
        cur.head = h;
        cur.valid = true;
        begin_seg(cur, 0, -1, 0);
        track = Track{};
        snprintf(track.id, sizeof track.id, "%s", h.id.c_str());
        track.last_quarter = s.quarter;
        track.last_score[0] = s.score[0];
        track.last_score[1] = s.score[1];
        since_pickup = pickup;
        write_line(h.id, header_line(h));
        rebuild_history(true);
        fprintf(stderr, "[companion] game %s: %s vs %s, history from the %s (%s, %d-%d) (%s)\n", h.id.c_str(), t0.c_str(), t1.c_str(),
                pickup ? "pick-up" : "kickoff", clock_text(s.quarter, s.clock).c_str(), s.score[0], s.score[1], why);
    }

    // A record along the line: a new seg first if the line already has a play here (a load went back, then play went on).
    void append(Play& p) {
        const int n = track.count;
        if (cur.length(track.seg) != n) {
            const int seg = cur.next_seg();
            begin_seg(cur, seg, track.seg, n);
            write_line(track.id, seg_line(seg, track.seg, n));
            fprintf(stderr, "[companion] a new line (seg %d) from play %d of seg %d: the later plays of seg %d stay in the file\n", seg, n,
                    track.seg, track.seg);
            track.seg = seg;
        }
        p.seg = track.seg;
        p.n = n;
        if (!add_play(cur, p)) {
            fprintf(stderr, "[companion] play %d refused (seg %d has %d)\n", n, track.seg, cur.length(track.seg));
            return;
        }
        track.count = n + 1;
        track.last_quarter = p.quarter;
        track.last_score[0] = p.score[0];
        track.last_score[1] = p.score[1];
        write_line(track.id, play_line(p));
        history.push_back(p);
        gen++;
    }

    void marker(int event, const State& s, int quarter) {
        Play p;
        p.event = event;
        p.quarter = quarter;
        p.clock_after = 0;
        p.score[0] = s.score[0];
        p.score[1] = s.score[1];
        p.wall_ms = unix_ms();
        append(p);
        fprintf(stderr, "[companion] play %d: %s @%s\n", p.n, describe(history.back()).c_str(), wall_text(p.wall_ms).c_str());
    }

    bool started() { return track.id[0] != 0; }

    void ensure_game(uint8_t* rdram, const State& s, const char* why) {
        if (new_game_pending) {
            new_game_pending = false;
            const bool fresh = s.quarter == 0 && s.score[0] == 0 && s.score[1] == 0;
            begin_game(s, abbr(rdram, 0), abbr(rdram, 1), !fresh, fresh ? "a new game" : "a resumed game");
            return;
        }
        if (!started()) {
            const bool mid_play = track.have_snap != 0;  // a load in the middle of a play whose game has no file here
            const State snap = track.snap;
            begin_game(mid_play ? snap : s, abbr(rdram, 0), abbr(rdram, 1), true, why);
            if (mid_play) {
                track.have_snap = 1;
                track.snap = snap;
            }
        }
    }

    // The snap's situation, for a record.
    void snap_fields(Play& p, const State& snap) {
        p.kind = snap.play_type;
        p.down = snap.play_type == PtNormal ? snap.down : 0;
        p.spot = snap.los;
        p.togo = snap.play_type != PtNormal ? 0 : snap.first_down >= 100 ? 100 - snap.los : snap.first_down - snap.los;
    }
    void next_fields(Play& p, const State& end) {
        p.ball_after = end.off_side;
        p.next_kind = end.play_type;
        p.next_down = end.play_type == PtNormal ? end.down : 0;
        p.next_spot = end.los;
        p.next_togo = end.play_type != PtNormal ? 0 : end.first_down >= 100 ? 100 - end.los : end.first_down - end.los;
    }

    bool raw_log() {
        static const bool on = getenv("BLITZ_COMPANION_RAW") != nullptr;
        return on;
    }
    void log_raw(const char* where, const State& s) {
        if (!raw_log()) return;
        std::string st;
        for (int side = 0; side < 2; side++) {
            st += side ? " |" : "";
            for (int w = 0; w < StWords; w++) st += " " + std::to_string(s.stats[side][w]);
        }
        fprintf(stderr, "[companion raw] %s phase %d q %d clk %d off %d init %d los %d old %d down %d fd %d tod %d type %d last %d flags 0x%x res %d score %d-%d stats%s\n",
                where, s.phase, s.quarter, s.clock, s.off_side, s.off_init, s.los, s.old_los, s.down, s.first_down, s.off_turnover,
                s.play_type, s.last_play_type, s.flags, s.result, s.score[0], s.score[1], st.c_str());
    }

    std::string stat_changes(const State& a, const State& b) {
        static const struct { int w; const char* name; } named[] = {
            {StFirstDowns, "1st"}, {StTouchdowns, "td"}, {StPassTds, "passtd"}, {StSafeties, "safety"}, {StFgAttempts, "fga"},
            {StFieldGoals, "fg"}, {StExtraPoints, "xp"}, {StTwoPtConvs, "2pt"}, {StTwoPtAttempts, "2pta"}, {StPunts, "punt"},
            {StInterceptions, "int"}, {StFumbles, "fum"}, {StLostFumbles, "lost"}, {StRushes, "rush"}, {StPasses, "att"},
            {StCompletions, "comp"}, {StSacks, "sack"}};
        std::string o;
        for (int side = 0; side < 2; side++)
            for (const auto& n : named) {
                const int d = b.stats[side][n.w] - a.stats[side][n.w];
                if (d != 0) o += " " + std::string(n.name) + "[" + std::to_string(side) + "]" + (d > 0 ? "+" : "") + std::to_string(d);
            }
        return o.empty() ? " none" : o;
    }
}

namespace blitz::companion {
    static void put_snap(Game& g) {  // mu held
        g.have_snap = track.have_snap != 0;
        if (!g.have_snap) return;
        g.snap_side = track.snap.off_side & 1;
        g.snap_kind = track.snap.play_type;
        g.snap_down = track.snap.down;
        g.snap_spot = track.snap.los;
        g.snap_marker = track.snap.first_down;
    }
    bool snap(Game& out) {
        std::lock_guard lock{mu};
        put_snap(out);
        return out.have_snap;
    }
    Game current() {
        std::lock_guard lock{mu};
        Game g;
        g.id = track.id;
        g.teams[0] = cur.head.teams[0];
        g.teams[1] = cur.head.teams[1];
        g.since_pickup = since_pickup;
        g.seed_quarter = cur.head.quarter;
        g.seed_clock = cur.head.clock;
        g.seed_score[0] = cur.head.score[0];
        g.seed_score[1] = cur.head.score[1];
        put_snap(g);
        g.plays = history;
        g.generation = gen.load();
        g.reloads = reload_gen.load();
        return g;
    }
    uint64_t generation() { return gen.load(); }
    uint64_t reloads() { return reload_gen.load(); }
}

namespace {
    // Save states: the Track, and on a restore the history along it.
    [[maybe_unused]] const bool registered = (blitz::savestate_register(
        "companion_log",
        [] {
            std::lock_guard lock{mu};
            return blitz::StateBlob((const uint8_t*)&track, (const uint8_t*)&track + sizeof(Track));
        },
        [](const blitz::StateBlob& b) {
            std::lock_guard lock{mu};
            Track t;
            if (b.size() != sizeof(Track)) return;
            std::memcpy(&t, b.data(), sizeof(Track));
            if (t.magic != Track{}.magic || t.version != Track{}.version) return;
            blob_seen = true;
            new_game_pending = false;
            const std::string id = t.id;
            if (id.empty()) {  // saved before any game was logged (the menus)
                track = t;
                cur = GameFile{};
                since_pickup = false;
                rebuild_history(true);
                return;
            }
            if (id != std::string(track.id) || !cur.valid) {
                std::ifstream f{file_of(id), std::ios::binary};
                std::stringstream ss;
                ss << f.rdbuf();
                GameFile g = parse(ss.str());
                if (!g.valid) {
                    // Its file is gone (pruned, or another device's save): carry on from here with a new game.
                    fprintf(stderr, "[companion] the state's game %s has no log here: history starts at this point\n", id.c_str());
                    // The play in progress keeps its snap: its record is right, and the history starts from it.
                    track = Track{};
                    track.have_snap = t.have_snap;
                    track.snap = t.snap;
                    cur = GameFile{};
                    history.clear();
                    gen++;
                    reload_gen++;
                    return;
                }
                cur = std::move(g);
            }
            track = t;
            track.snap_ms = 0;  // its top was another time: no "seconds after its top" for the play under way
            since_pickup = cur.head.since == "pick-up";
            rebuild_history(true);
            fprintf(stderr, "[companion] restored %s seg %d at play %d (%d in its file's line%s)\n", track.id, track.seg, track.count,
                    cur.length(track.seg), track.have_snap ? ", mid-play" : "");
        }), true);
    [[maybe_unused]] const bool reset_registered = blitz::on_soft_reset("companion_log", [] {
        std::lock_guard lock{mu};
        track = Track{};
        cur = GameFile{};
        history.clear();
        since_pickup = false;
        new_game_pending = false;
        gen++;
        reload_gen++;
    });
}

extern "C" {
    // savestate.cpp, a restore's modules all back. No Track in it: a state from before this log, or from the menus of one.
    void blitz_companion_after_restore() {
        std::lock_guard lock{mu};
        if (!blob_seen) {
            fprintf(stderr, "[companion] a state from before the companion log: history starts at this point\n");
            track = Track{};
            cur = GameFile{};
            history.clear();
            new_game_pending = false;
            gen++;
            reload_gen++;
        }
        blob_seen = false;
    }

    void blitz_companion_game_init(uint8_t* rdram) {
        (void)rdram;
        std::lock_guard lock{mu};
        new_game_pending = true;
    }

    void blitz_companion_play_top(uint8_t* rdram) {
        State s = read_state(rdram);
        if (s.phase != 2) return;
        std::lock_guard lock{mu};
        ensure_game(rdram, s, "a game already under way");
        log_raw("top", s);
        // A try scored with no play end (the free extra point) or anything else that changed the score between plays.
        if (track.last_score[0] >= 0 && (s.score[0] != track.last_score[0] || s.score[1] != track.last_score[1])) {
            Play p;
            const int d0 = s.score[0] - track.last_score[0], d1 = s.score[1] - track.last_score[1];
            const int side = d1 > d0 ? 1 : 0, pts = std::max(d0, d1);
            p.event = pts == 1 ? EvExtraPoint : pts == 2 ? EvTwoPoint : EvPlay;
            p.side = side;
            p.team = abbr(rdram, side);
            p.kind = PtExtraPoint;
            p.quarter = s.quarter;
            p.clock_after = s.clock;
            p.scored[0] = std::max(0, d0);
            p.scored[1] = std::max(0, d1);
            p.score[0] = s.score[0];
            p.score[1] = s.score[1];
            p.how = "scored between plays";
            p.confidence = 1;
            p.wall_ms = unix_ms();
            next_fields(p, s);
            append(p);
            fprintf(stderr, "[companion] play %d: %s @%s\n", p.n, describe(history.back()).c_str(), wall_text(p.wall_ms).c_str());
        }
        // Quarter ends: the top of the next quarter's first play.
        if (track.last_quarter >= 0 && s.quarter > track.last_quarter) {
            for (int q = track.last_quarter; q < s.quarter; q++) marker(q == 1 ? EvHalfEnd : EvQuarterEnd, s, q);
        }
        track.last_quarter = s.quarter;
        track.snap = s;
        track.have_snap = 1;
        track.snap_ms = unix_ms();
    }

    void blitz_companion_play_ended(uint8_t* rdram) {
        State e = read_state(rdram);
        if (e.phase != 2) return;
        std::lock_guard lock{mu};
        ensure_game(rdram, e, "a game already under way");
        log_raw("end", e);
        const bool have_snap = track.have_snap != 0;
        State snap = have_snap ? track.snap : State{};
        if (try_folded(snap, have_snap, e)) {  // the free extra point: no play end of its own, the kickoff right after it
            int points = 0;
            const Call t = classify_folded_try(snap, e, &points);
            Play p;
            p.event = t.event;
            p.side = t.side;
            p.team = abbr(rdram, t.side);
            snap_fields(p, snap);
            p.clock_before = p.clock_after = snap.clock;
            p.quarter = snap.quarter;
            p.scored[t.side] = points;
            p.score[0] = snap.score[0] + p.scored[0];
            p.score[1] = snap.score[1] + p.scored[1];
            p.ball_after = t.side;
            p.next_kind = PtKickoff;
            p.how = t.how;
            p.confidence = t.confidence;
            p.result = -1;
            p.snap_ms = track.snap_ms;
            p.wall_ms = unix_ms();
            append(p);
            fprintf(stderr, "[companion] play %d: %s | %s @%s (no play end of its own: read from the score at the kickoff's end)\n", p.n,
                    describe(p).c_str(), clock_text(snap.quarter, snap.clock).c_str(), wall_text(p.wall_ms).c_str());
            snap = after_folded_try(snap, points);
        }
        const Call c = classify(snap, have_snap, e);
        Play p;
        p.event = c.event;
        p.side = c.side;
        p.team = abbr(rdram, c.side);
        if (have_snap) {
            snap_fields(p, snap);
            p.clock_before = snap.clock;
            p.snap_ms = track.snap_ms;
        }
        else {
            p.kind = e.last_play_type;
            p.spot = e.old_los;
        }
        p.quarter = e.quarter;
        p.clock_after = e.clock;
        p.has_gain = c.has_gain;
        p.gain = c.gain;
        p.first_down = c.first_down;
        p.turnover = c.turnover;
        p.touchdown = c.touchdown;
        p.td_side = c.td_side;
        p.scored[0] = c.scored[0];
        p.scored[1] = c.scored[1];
        p.score[0] = e.score[0];
        p.score[1] = e.score[1];
        p.result = e.result;
        p.flags = e.flags;
        p.confidence = c.confidence;
        p.how = c.how;
        p.wall_ms = unix_ms();
        next_fields(p, e);
        append(p);
        track.have_snap = 0;
        char took[48];
        if (p.snap_ms != 0) snprintf(took, sizeof took, "%.1f s after its top", (double)(p.wall_ms - p.snap_ms) / 1000.0);
        else snprintf(took, sizeof took, "its top was before a load");
        fprintf(stderr, "[companion] play %d: %s | %s -> %s @%s (%s) score %d-%d [res %d flags 0x%x conf %d; stats%s]\n",
                p.n, describe(p).c_str(), clock_text(e.quarter, p.clock_before).c_str(), clock_text(e.quarter, p.clock_after).c_str(),
                wall_text(p.wall_ms).c_str(), took, p.score[0], p.score[1], p.result, p.flags, p.confidence,
                have_snap ? stat_changes(snap, e).c_str() : " (no snap)");
    }

    void blitz_companion_game_over(uint8_t* rdram) {
        State s = read_state(rdram);
        std::lock_guard lock{mu};
        if (!started() || track.over) return;
        if (track.last_quarter >= 0 && s.quarter > track.last_quarter)
            for (int q = track.last_quarter; q < s.quarter; q++) marker(q == 1 ? EvHalfEnd : EvQuarterEnd, s, q);
        // The game has already counted on to the next quarter by now (seen on the Mac: 4 after a regulation game), so the
        // final is the last quarter played.
        const int last = track.last_quarter >= 0 && s.quarter > track.last_quarter ? s.quarter - 1 : s.quarter;
        marker(EvGameEnd, s, last);
        track.over = 1;
    }
}
