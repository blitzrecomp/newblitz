#include <cctype>
// Save states, slots, Save & Quit and Redo Play (experimental; build/analysis/savestates/PLAN.md).
// Built for real with BLITZ_SAVESTATES (`make app` / `make app2026`; SAVESTATES=0 builds without),
// where the game code comes from tools/savestate/resumable.py and every function that can reach
// process_sleep or osRecvMesg keeps a shadow stack of the call sites it is inside.
//
// Snapshots are taken and restored by the process dispatcher at its loop head (hook at 0x80273D7C),
// and only when the game is quiescent:
//   - every game process is asleep in process_sleep (an unbroken chain of call sites from its entry
//     function down to the stop), or has never run;
//   - every other game thread (scheduler, audio, controller, worker, idle) is in osRecvMesg (or, for
//     idle, outside game code) and no process is waiting to run;
//   - no RSP task is in flight and no RSP/RDP/PI/SI completion is waiting to be delivered (runtime
//     patch 0005).
// A snapshot is RDRAM plus registers and call-site stacks. A restore (in the same session) writes
// RDRAM back; the fixed threads stay where they are (they must be at the same call sites as in the
// snapshot) and get their registers back; process threads are destroyed and recreated, each walking
// its chain back down to process_sleep as if the dispatcher had just woken it.
//
// BLITZ_SS_VALIDATE=1 logs how often a snapshot would be possible, and why not.
#include <map>
#include "../main/platform_compat.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include "SDL2/SDL.h"  // the app going to the background: the Auto slot
#include <cstring>
#include <deque>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <functional>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "recomp.h"
#include "ultramodern/ultra64.h"
#include "ultramodern/ultramodern.hpp"
#include "util/file.h"
#include "recompui/recompui.h"

#include "blitz_savestate.h"

// The PS5's breadcrumbs (platform_ps5.cpp): straight to /data/blitzrecomp/boot.log, past the log pipe, so a hang during a
// Save & Quit or a resume still says how far it got.
#ifdef __PROSPERO__
extern "C" void blitz_ps5_crumb(const char* step);
#define ps5_crumb(step) blitz_ps5_crumb(step)
#else
#define ps5_crumb(step) ((void)0)
#endif

extern "C" void blitz_e32_rename_text(uint8_t* rdram);  // engine32.cpp
namespace blitz {
    void checkpoint_discard_on_quit();  // checkpoint.cpp
    void post_status(const std::string& msg);  // notices.cpp: shown as a toast (toast.cpp)
    void post_status_held(const std::string& msg);  // notices.cpp: a toast that stays up until release_status
    void release_status();
    float fps_last_second();                   // fps_counter.cpp
    uint64_t game_frames();                    // fps_counter.cpp: the game's swaps this launch
    void ui_step(const char* step);            // fps_counter.cpp: where the UI thread is (the PS5's stall line)
    void replay_close();  // replay_screen.cpp

    struct StateModule {
        std::string name;
        std::function<StateBlob()> save;
        std::function<void(const StateBlob&)> load;
        std::function<std::string(const StateBlob&)> check;
    };

    std::vector<StateModule>& state_modules() {
        static std::vector<StateModule> modules;  // filled by static initializers
        return modules;
    }

    void savestate_register(const std::string& name, std::function<StateBlob()> save, std::function<void(const StateBlob&)> load,
                            std::function<std::string(const StateBlob&)> check) {
        state_modules().push_back({name, std::move(save), std::move(load), std::move(check)});
    }

    std::string active_pack_id();  // content_pack*.cpp: "" for none
    int fs_sync_ram_toc(uint8_t* rdram);  // art_dropin.cpp
    void pak_state_restored(uint8_t* rdram);  // controller_pak.cpp: the pak's view as the pak is now, not as it was
}

// The dev kit's HOLD (dev_input.cpp) loads one moment over and over: its toasts would be in every screenshot.
static std::atomic<bool> savestate_quiet{std::getenv("BLITZ_QUIET_MARKS") != nullptr};  // BLITZ_QUIET_MARKS=1: filming (no notices on saves and loads)
[[maybe_unused]] static void say(const std::string& msg) { if (!savestate_quiet.load()) blitz::post_status(msg); }
[[maybe_unused]] static void say_held(const std::string& msg) { if (!savestate_quiet.load()) blitz::post_status_held(msg); }
extern "C" void blitz_savestate_quiet(int on) { savestate_quiet = on != 0; }
// A load that asks first (a module's "?" check): the question for the UI thread, and the request a Load It answers.
static std::mutex question_mutex;
static std::string question_text;
static int question_request = 0;
static std::atomic<int> load_confirmed{0};
extern "C" int blitz_dev_holding(void);  // dev_input.cpp
extern "C" int blitz_settings_holding(void);   // settings_hold.cpp: the game held under Settings
extern "C" int blitz_settings_hold_settling(void);  // ... or let go in the last few seconds
extern "C" void blitz_heap_check(uint8_t* rdram, const char* when);  // replay.cpp
extern "C" void blitz_companion_after_restore();  // companion_log.cpp

namespace {
    // Each roster pack keeps its own Controller Pak and season files, so a state saved under one pack must not
    // be loaded under another (its season would then be saved into the wrong pack's files).
    [[maybe_unused]] const bool pack_registered = (blitz::savestate_register(
        "content_pack",
        [] {
            std::string id = blitz::active_pack_id();
            return blitz::StateBlob(id.begin(), id.end());
        },
        [](const blitz::StateBlob&) {},
        [](const blitz::StateBlob& b) -> std::string {
            std::string saved(b.begin(), b.end()), now = blitz::active_pack_id();
            if (saved == now) return "";
            return "This state was saved with " + (saved.empty() ? std::string("no roster pack") : "the roster pack \"" + saved + "\"") +
                   ". Switch back to it to load the state.";
        }), true);
}

#ifdef BLITZ_SAVESTATES
#include "ss_runtime.h"
#include "ss_sites.h"
#include "zstd/lib/zstd.h"  // the menu steps' RDRAM, packed
extern "C" ss_stack* ss_current_stack(void);  // ss_runtime.c
extern "C" void blitz_overlay_current(int* segment, int* stadium);  // overlays.cpp
extern "C" void blitz_overlay_load(int segment, int stadium);
extern "C" uint32_t blitz_play_select_draws(void);    // gfx_ext.cpp: play select's header drawn so far
extern "C" int blitz_play_select_on_screen(void);     //   ... and in the last few frames
namespace blitz {
    bool redo_play_enabled();  // config.cpp: Settings → General → Redo Play
}

namespace {
    constexpr int32_t process_list = (int32_t)0x802A9B80;  // first process; next at +0x0
    constexpr int process_entry = 0x24, process_arg = 0x10, process_thread = 0x30;
    constexpr uint32_t process_sleep_vram = 0x80273CCC;
    constexpr size_t rdram_size = 8 * 1024 * 1024;

    struct StackImage {
        uint32_t depth = 0, overflow = 0;
        ss_entry e[SS_MAX_DEPTH];

        static StackImage of(const ss_stack* s) {
            StackImage im;
            im.depth = s->depth;
            im.overflow = s->overflow;
            std::memcpy(im.e, s->e, sizeof(ss_entry) * std::min<uint32_t>(s->depth, SS_MAX_DEPTH));
            return im;
        }
        bool same_sites(const StackImage& o) const {
            if (depth != o.depth) return false;
            for (uint32_t i = 0; i < std::min<uint32_t>(depth, SS_MAX_DEPTH); i++) {
                if (e[i].site != o.e[i].site || e[i].target != o.e[i].target) return false;
            }
            return true;
        }
        // Top entry is a call into the runtime (osRecvMesg, or process_sleep's osStopThread).
        bool at_sink() const {
            if (depth == 0 || depth > SS_MAX_DEPTH) return false;
            const ss_entry& top = e[depth - 1];
            return top.site <= SS_SITE_COUNT && ss_site_vrams[top.site][2] == 0 && top.target == 0;
        }
    };

    // Every game thread, registered as it starts (thread_create_callback in main.cpp).
    struct LiveThread {
        recomp_context* ctx;
        ss_stack* stack;
        UltraThreadContext* host;  // the OSThread's context while this thread lives
        uint64_t serial = 0;       // which registration this is (Registration, drop_exited)
    };
    // A process thread that stopped itself: where, and its registers (valid until started again).
    struct Sleeper {
        bool valid = false;
        StackImage stack;
        recomp_context* ctx = nullptr;
    };
    struct ThreadImage {
        int32_t thread = 0;
        recomp_context ctx{};
        uintptr_t ctx_addr = 0;  // where ctx lived, to re-point f_odd
        StackImage stack;
    };
    struct ProcessImage {
        int32_t process = 0;
        bool fresh = false;  // never ran: recreated from its entry function
        ThreadImage thread;
    };
    struct Snapshot {
        bool valid = false;
        std::vector<uint8_t> rdram;
        ThreadImage dispatcher;
        std::vector<ProcessImage> processes;
        std::vector<ThreadImage> fixed;
        std::vector<int32_t> run_queue;
        int overlay_segment = -1, overlay_stadium = -1;
        std::vector<std::pair<std::string, blitz::StateBlob>> modules;  // blitz_savestate.h
        int slot = 0;  // which slot it came from or went to (not stored in the file)
        std::time_t taken = 0;  // when it was made (not stored in the file): the freeze rescue against a Save & Quit
    };

    std::timed_mutex threads_mutex;  // live, sleepers, pending_resume (timed: the freeze rescue mustn't wait on a stuck game)
    std::unordered_map<int32_t, LiveThread> live;
    std::unordered_map<int32_t, Sleeper> sleepers;
    std::unordered_map<int32_t, ThreadImage> pending_resume;  // recreated threads, applied as they start
    uint64_t next_serial = 0;  // threads_mutex

    // Game threads whose host thread has exited (thread, registration serial), kept apart from `live` under their own lock.
    // A host thread's exit can't take threads_mutex: on Windows thread_local destructors run under the loader lock, and the
    // dispatcher holds threads_mutex while restore_snapshot creates threads (osCreateThread waits for the new thread, which
    // needs the loader lock to start). Taking it there froze Back in the menus on Windows (build/winpc_dumps/nb_freeze2.dmp).
    std::mutex exited_mutex;  // held only for the push or the swap, never while waiting on anything
    std::vector<std::pair<int32_t, uint64_t>> exited;

    // The exited threads leave `live` (call with threads_mutex held).
    void drop_exited() {
        std::vector<std::pair<int32_t, uint64_t>> gone;
        {
            std::lock_guard lock{exited_mutex};
            gone.swap(exited);
        }
        for (auto [t, serial] : gone) {
            auto it = live.find(t);
            if (it != live.end() && it->second.serial == serial) live.erase(it);
        }
    }
    Snapshot snap;

    // Redo Play: a snapshot at the top of every play of a real game (the checkpoint hook at the top of
    // the game's per-play loop), the last few kept in memory. Redo goes back to the start of the play
    // just run (or being run); at play select it goes back to the play before, and pressing again
    // keeps stepping back.
    // Plays Redo can go back, each an 8 MB snapshot: 8, or in Potato Mode 2 (16 MB: the play just run, and at play select the
    // one before needs the snapshot before that), and no menu step-back (its snapshot at every confirm swapped an RG DS game
    // out: the team, 2026-11-02).
    bool redo_lean() { static const bool lean = getenv("BLITZ_LEAN") != nullptr; return lean; }  // asked late: the env comes after load
    size_t redo_keep_n() { return redo_lean() ? 2 : 8; }
    bool menu_steps_on() { return !redo_lean() && blitz::redo_play_enabled(); }
    std::deque<Snapshot> redo_ring;  // oldest first
    std::atomic_bool redo_capture{false}, redo_request{false};
    bool play_ended_since = false;      // a play ended after the newest snapshot
    uint32_t select_draws_at_newest = 0;
    int capture_wait = 0, redo_wait = 0;

    // Menu steps (team, 2026-10-23: picking the wrong team or Arcade for Season meant a reset): in the menus before a
    // game, each A press is held back a frame or two while the screen it was pressed on is snapshotted, then let
    // through. Redo there goes back one press at a time, to the mode select if need be. The game's own □ BACK still
    // works where it does; this covers what it doesn't (a confirmed team, the mode).
    // A step's RDRAM is kept zstd-packed: twelve 8 MB copies took about 100 MB on a phone (the team's Duo, 2026-11-28). A press
    // on a screen that hasn't changed since the newest step (one the game ignored) keeps no second copy of it: those piled
    // up, and each Back then brought back the same screen.
    constexpr size_t step_keep = 12;
    struct MenuStep {
        Snapshot snap;                // its rdram is empty while packed
        std::vector<uint8_t> packed;  // the RDRAM, a zstd frame (empty: snap.rdram has it)
        uint64_t screen = 0;          // screen_signature() when it was taken
    };
    std::deque<MenuStep> step_ring;  // oldest first
    std::atomic_bool step_capture{false};
    std::atomic_bool in_menus{false};  // the menus (phase 1), where steps are kept
    std::atomic<uint32_t> step_restores{0};    // menu steps restored so far: blitz_menu_step_input starts clean after one
    std::atomic<int64_t> step_restored_ms{0};  // when the last was (steady_ms), for the press log after it
    std::atomic<uint32_t> dispatcher_ticks{0};  // blitz_savestate_tick calls: a held-back press lasts at least two
    int64_t steady_ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    int step_wait = 0;
    std::atomic_int request{0};            // op (1 save, 2 load) | slot << 4; slot 0 is quit.state
    std::atomic_bool in_game{false};       // a game is being played (phase 2), for the quit prompt
    std::atomic_int game_phase{0};         // 0x802EA420 at the last dispatcher tick (2 a play, 3 between quarters), for the freeze rescue
    std::atomic_bool quit_now{false};      // the quit's save finished: quit on the UI thread (savestate_startup_prompt)
    std::atomic_int offense_side{0};       // side with the ball (0 left team, 1 right), for phone controllers
    std::atomic_int port_side[4] = {-1, -1, -1, -1};  // each controller's team (0 left, 1 right, -1 none)
    std::mutex done_mutex;
    std::function<void(bool)> on_done;     // called once the requested save or load finished (or failed)
    int on_done_slot = -1;                 // ... for that slot only (Save & Quit: slot 0), not any other request
    void set_mark_status(int slot, int status);  // below
    void finish(bool ok, int slot) {
        if (!ok) set_mark_status(slot, -1);  // a mark refused or failed (a no-op for the player's slots)
        std::function<void(bool)> f;
        {
            std::lock_guard lock{done_mutex};
            if (slot != on_done_slot) return;
            f = std::move(on_done);
            on_done = nullptr;
            on_done_slot = -1;
        }
        if (f) f(ok);
    }
    int waited = 0;  // dispatcher ticks, one per retrace (about 60 a second, whatever the frame rate)
    std::map<std::string, int> wait_tally;  // what each refused tick was waiting on
    std::atomic<bool> ask_resume_again{false};  // a Resume gave up: offer the pick-up toast again
    // When the pick-up toast may come: the game's frames this many in (savestate_startup_prompt; UINT64_MAX: not counted yet).
    std::atomic<uint64_t> resume_frames_at_start{UINT64_MAX}, resume_started_ms{0};
    std::atomic<bool> offer_open{false};     // the pick-up toast is up (UI thread sets; the game's input reads)
    std::atomic<bool> offer_pressed{false};  // C-left pressed while it was (game's input; the UI thread takes it)
    std::atomic<bool> offer_dismiss{false};  // A in the menus, □ or Start while it was: the player's doing something else
    std::atomic<bool> offer_taken{false};    // Resume chosen from it: the toast going isn't a "no"

    // A load waits up to about 60 s for a moment it can restore at (BLITZ_SS_LOAD_WAIT ticks): on an RG DS that moment can come
    // only once the attract demo has loaded, past the 10 s a save gets.
    int load_wait_ticks() {
        static const int n = [] { const char* s = getenv("BLITZ_SS_LOAD_WAIT"); const int v = s ? atoi(s) : 0; return v > 0 ? v : 3600; }();
        return n;
    }

    std::string tally_text() {
        std::string t;
        for (const auto& [why, n] : wait_tally) t += (t.empty() ? "" : ", ") + why + " " + std::to_string(n);
        return t;
    }

    enum Refusal { ok, not_stopped, stopped_by_other, not_asleep, broken_chain, overflowed, run_queue,
                   dispatcher_deep, fixed_not_waiting, rsp_busy, messages_pending, season_screen, refusal_count };
    const char* refusal_names[refusal_count] = {"ok", "process not stopped", "process stopped by another thread",
        "process not asleep", "broken chain", "stack overflow", "process waiting to run", "dispatcher inside a call",
        "thread outside osRecvMesg", "RSP task in flight", "completion not delivered", "Season screen"};
    constexpr uint32_t adv_week_driver_vram = 0x802FBBE4;  // ovl_b's week driver; Advanced Season runs it in host code

    uint32_t sleep_site() {
        static const uint32_t site = [] {
            for (uint32_t i = 1; i <= SS_SITE_COUNT; i++) {
                if (ss_site_vrams[i][0] == process_sleep_vram && ss_site_vrams[i][2] == 0) return i;
            }
            return 0u;
        }();
        return site;
    }

    // From the entry function down: each entry runs in the function the one before it called (its
    // recorded target, for an indirect call), and the last is process_sleep stopping the thread.
    Refusal check_sleeper(const StackImage& s, uint32_t entry) {
        if (s.overflow != 0 || s.depth > SS_MAX_DEPTH) return overflowed;
        if (s.depth == 0 || s.e[s.depth - 1].site != sleep_site()) return not_asleep;
        for (uint32_t i = 0; i < s.depth; i++) {
            if (s.e[i].site == 0 || s.e[i].site > SS_SITE_COUNT) return broken_chain;
        }
        if (ss_site_vrams[s.e[0].site][0] != entry) return broken_chain;
        for (uint32_t i = 1; i < s.depth; i++) {
            uint32_t prev = s.e[i - 1].site;
            uint32_t callee = ss_site_vrams[prev][2] != 0 ? ss_site_vrams[prev][2] : s.e[i - 1].target;
            // Inside Advanced Season's host driver (adv_engine.cpp) between the week's games: its message screens
            // (bye week, playoff news, the rating) are host frames no save can come back into. The user's game is
            // fine: play() leaves the vanilla call site's entry for it.
            if (callee != ss_site_vrams[s.e[i].site][0]) return callee == adv_week_driver_vram ? season_screen : broken_chain;
        }
        return ok;
    }

    std::vector<int32_t> processes(uint8_t* rdram) {
        std::vector<int32_t> out;
        for (int32_t p = MEM_W(0, process_list); p != 0 && out.size() < 4096; p = MEM_W(0, p)) out.push_back(p);
        return out;
    }

    std::vector<int32_t> run_queue_now(uint8_t* rdram) {
        std::vector<int32_t> out;
        for (int32_t t = ultramodern::thread_queue_peek(rdram, ultramodern::running_queue); t != 0 && out.size() < 64;
             t = TO_PTR(OSThread, t)->next) {
            out.push_back(t);
        }
        return out;
    }

    // Live threads that aren't processes or the dispatcher (call with threads_mutex held).
    std::vector<int32_t> fixed_threads(uint8_t* rdram, const std::vector<int32_t>& procs, int32_t self) {
        drop_exited();
        std::vector<int32_t> out;
        for (auto& [t, info] : live) {
            if (t == self || TO_PTR(OSThread, t)->context != info.host) continue;  // ended (or not yet registered)
            bool process = false;
            for (int32_t p : procs) process = process || p + process_thread == t;
            if (!process) out.push_back(t);
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    // Whether this moment can be snapshotted or restored into (call with threads_mutex held).
    Refusal quiescent(uint8_t* rdram, int32_t self, uint64_t* fresh = nullptr) {
        if (ss_current_stack()->depth != 0) return dispatcher_deep;
        if (ultramodern::rsp_tasks_in_flight_count() != 0) return rsp_busy;
        if (ultramodern::pending_must_deliver_messages() != 0) return messages_pending;
        auto procs = processes(rdram);
        for (int32_t t : run_queue_now(rdram)) {
            for (int32_t p : procs) if (p + process_thread == t) return run_queue;
        }
        for (int32_t p : procs) {
            int32_t t = p + process_thread;
            if (TO_PTR(OSThread, t)->state != OSThreadState::STOPPED) return not_stopped;
            auto it = sleepers.find(t);
            if (it == sleepers.end()) {  // never ran
                if (fresh) (*fresh)++;
                continue;
            }
            if (!it->second.valid) return stopped_by_other;
            Refusal r = check_sleeper(it->second.stack, (uint32_t)MEM_W(process_entry, p));
            if (r != ok) return r;
        }
        for (int32_t t : fixed_threads(rdram, procs, self)) {
            StackImage s = StackImage::of(live[t].stack);
            if (s.depth != 0 && !s.at_sink()) return fixed_not_waiting;
        }
        return ok;
    }

    ThreadImage image_thread(int32_t t, const recomp_context* ctx, const StackImage& stack) {
        ThreadImage im;
        im.thread = t;
        im.ctx = *ctx;
        im.ctx_addr = (uintptr_t)ctx;
        im.stack = stack;
        return im;
    }

    void put_context(recomp_context* dst, const ThreadImage& im) {
        *dst = im.ctx;
        dst->f_odd = (uint32_t*)((uint8_t*)dst + ((uintptr_t)im.ctx.f_odd - im.ctx_addr));
    }

    Snapshot make_snapshot(uint8_t* rdram, recomp_context* ctx, int32_t self) {
        Snapshot s;
        s.taken = std::time(nullptr);
        s.rdram.assign(rdram, rdram + rdram_size);
        s.dispatcher = image_thread(self, ctx, StackImage{});
        auto procs = processes(rdram);
        for (int32_t p : procs) {
            ProcessImage pi;
            pi.process = p;
            int32_t t = p + process_thread;
            auto it = sleepers.find(t);
            if (it == sleepers.end()) {
                pi.fresh = true;
                pi.thread.thread = t;
            }
            else {
                pi.thread = image_thread(t, it->second.ctx, it->second.stack);
            }
            s.processes.push_back(pi);
        }
        for (int32_t t : fixed_threads(rdram, procs, self)) {
            s.fixed.push_back(image_thread(t, live[t].ctx, StackImage::of(live[t].stack)));
        }
        s.run_queue = run_queue_now(rdram);
        blitz_overlay_current(&s.overlay_segment, &s.overlay_stadium);
        for (const auto& m : blitz::state_modules()) s.modules.emplace_back(m.name, m.save());
        // No host thread pointers in the image: a process thread destroyed by the restore must never
        // read its own context back from it (it would take that as not destroyed and run on).
        auto clear_context = [&](int32_t t) {
            size_t at = (size_t)((uint8_t*)&TO_PTR(OSThread, t)->context - rdram);
            if (at + sizeof(void*) <= s.rdram.size()) std::memset(&s.rdram[at], 0, sizeof(void*));
        };
        clear_context(self);
        for (const ProcessImage& pi : s.processes) clear_context(pi.thread.thread);
        for (const ThreadImage& f : s.fixed) clear_context(f.thread);
        s.valid = true;
        return s;
    }

    void take_snapshot(uint8_t* rdram, recomp_context* ctx, int32_t self) {
        snap = make_snapshot(rdram, ctx, self);
        fprintf(stderr, "[savestate] saved: %zu processes, %zu other threads\n", snap.processes.size(), snap.fixed.size());
    }

    // Which menu screen the game is on, as far as a step goes: its processes (entry and, for one asleep, where), the overlay,
    // and what a confirm there changes (mode, Controller Select's sides, the teams chosen). Equal: nothing was picked between.
    uint64_t screen_signature(uint8_t* rdram) {
        uint64_t h = 1469598103934665603ULL;
        auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ULL; };
        int seg = -1, stadium = -1;
        blitz_overlay_current(&seg, &stadium);
        mix((uint32_t)seg);
        mix((uint32_t)MEM_W(0, (gpr)(int32_t)0x8028B998));  // the mode
        for (uint32_t i = 0; i < 4; i++) mix((uint32_t)MEM_W(0, (gpr)(int32_t)(0x802942A0 + 4 * i)));  // the sides
        for (uint32_t i = 0; i < 2; i++) mix((uint32_t)MEM_W(0, (gpr)(int32_t)(0x802EA434 + 4 * i)));  // the teams chosen
        for (int32_t p : processes(rdram)) {
            mix((uint32_t)MEM_W(process_entry, p));
            auto it = sleepers.find(p + process_thread);
            if (it == sleepers.end()) continue;
            const StackImage& s = it->second.stack;
            for (uint32_t i = 0; i < std::min<uint32_t>(s.depth, SS_MAX_DEPTH); i++) mix(((uint64_t)s.e[i].site << 32) | s.e[i].target);
        }
        return h;
    }

    MenuStep pack_step(Snapshot&& s, uint64_t screen) {
        MenuStep m;
        m.screen = screen;
        std::vector<uint8_t> out(ZSTD_compressBound(s.rdram.size()));
        size_t n = ZSTD_compress(out.data(), out.size(), s.rdram.data(), s.rdram.size(), 1);
        if (!ZSTD_isError(n)) {
            m.packed.assign(out.begin(), out.begin() + (std::ptrdiff_t)n);
            std::vector<uint8_t>().swap(s.rdram);
        }
        m.snap = std::move(s);
        return m;
    }

    bool unpack_step(MenuStep& m) {
        if (m.packed.empty()) return m.snap.rdram.size() == rdram_size;
        m.snap.rdram.resize(rdram_size);
        size_t n = ZSTD_decompress(m.snap.rdram.data(), rdram_size, m.packed.data(), m.packed.size());
        return !ZSTD_isError(n) && n == rdram_size;
    }

    // The fixed threads must be the same ones, at the same call sites, as in the snapshot.
    bool fixed_match(uint8_t* rdram, int32_t self, const Snapshot& sn, std::string& why) {
        auto now = fixed_threads(rdram, processes(rdram), self);
        if (now.size() != sn.fixed.size()) {
            why = "different threads";
            return false;
        }
        for (size_t i = 0; i < now.size(); i++) {
            if (now[i] != sn.fixed[i].thread) {
                why = "different threads";
                return false;
            }
            if (!StackImage::of(live[now[i]].stack).same_sites(sn.fixed[i].stack)) {
                char buf[64];
                snprintf(buf, sizeof buf, "thread %d elsewhere", TO_PTR(OSThread, now[i])->id);
                why = buf;
                return false;
            }
        }
        return true;
    }

    std::atomic<uint32_t> restores{0};  // loads of any kind so far (blitz_savestate_restores)
    void restore_snapshot(uint8_t* rdram, recomp_context* ctx, int32_t self, const Snapshot& sn) {
        restores++;
        // Every process thread is destroyed below (bypassing blitz_osDestroyThread), so no earlier restore's
        // waiting image may survive: it would take over whatever process the game creates next in that slot.
        pending_resume.clear();
        // The current processes' threads end (each wakes, sees it was destroyed and unwinds).
        for (int32_t p : processes(rdram)) {
            int32_t t = p + process_thread;
            sleepers.erase(t);
            live.erase(t);
            if (TO_PTR(OSThread, t)->context != nullptr) osDestroyThread(rdram, t);
        }
        while (!ultramodern::thread_queue_empty(rdram, ultramodern::running_queue)) {
            ultramodern::thread_queue_pop(rdram, ultramodern::running_queue);
        }
        ultramodern::discard_external_messages();

        // RDRAM back, keeping the live threads' host contexts.
        std::vector<std::pair<int32_t, UltraThreadContext*>> keep;
        keep.emplace_back(self, TO_PTR(OSThread, self)->context);
        for (const ThreadImage& f : sn.fixed) keep.emplace_back(f.thread, TO_PTR(OSThread, f.thread)->context);
        std::memcpy(rdram, sn.rdram.data(), rdram_size);
        for (auto& [t, c] : keep) TO_PTR(OSThread, t)->context = c;

        for (auto it = sn.run_queue.rbegin(); it != sn.run_queue.rend(); ++it) {
            ultramodern::thread_queue_insert(rdram, ultramodern::running_queue, *it);
        }
        for (const ThreadImage& f : sn.fixed) put_context(live[f.thread].ctx, f);

        int seg = -1, stadium = -1;
        blitz_overlay_current(&seg, &stadium);
        if (seg != sn.overlay_segment || stadium != sn.overlay_stadium) {
            blitz_overlay_load(sn.overlay_segment, sn.overlay_stadium);
        }

        // Each snapshot process gets a new thread; the asleep ones resume in process_sleep.
        for (const ProcessImage& pi : sn.processes) {
            int32_t t = pi.thread.thread;
            OSThread* th = TO_PTR(OSThread, t);
            OSId id = th->id;
            OSPri pri = th->priority;
            int32_t sp = th->sp + 0x10;  // osCreateThread takes 0x10 off again
            if (!pi.fresh) {
                pending_resume[t] = pi.thread;
                Sleeper& s = sleepers[t];
                s.valid = true;
                s.stack = pi.thread.stack;
                s.ctx = &pending_resume[t].ctx;
            }
            osCreateThread(rdram, t, id, (uint32_t)MEM_W(process_entry, pi.process), MEM_W(process_arg, pi.process), sp, pri);
        }
        // Re-point the pending images' saved ctx address to where they are kept now, so a snapshot
        // taken before they run again copies the right f_odd.
        for (auto& [t, im] : pending_resume) {
            im.ctx.f_odd = (uint32_t*)((uint8_t*)&im.ctx + ((uintptr_t)im.ctx.f_odd - im.ctx_addr));
            im.ctx_addr = (uintptr_t)&im.ctx;
        }

        for (const auto& m : blitz::state_modules()) {
            for (const auto& [name, blob] : sn.modules) {
                if (name == m.name) m.load(blob);
            }
        }
        blitz_companion_after_restore();  // companion_log.cpp: a state with no companion log in it starts the history here
        blitz::fs_sync_ram_toc(rdram);  // art_dropin.cpp: the file table's positions are this run's ROM image's
        // The Controller Pak isn't in a state, but the game's and libultra's memory of it is: brought up to date, so the
        // game never acts on the pak as it was when the state was taken (a stale page table deleted a note, 2026-11-26).
        blitz::pak_state_restored(rdram);
        blitz_e32_rename_text(rdram);  // a state saved before the game's rename carries the cartridge's words
        put_context(ctx, sn.dispatcher);  // f_odd points into ctx: re-pointed (another session's address)
        fprintf(stderr, "[savestate] restored: %zu processes\n", sn.processes.size());
    }

    // Files (state_file below), readable only by the same build (site ids).
    constexpr char file_magic[8] = {'B', 'L', 'Z', 'S', 'T', 'A', 'T', 'E'};
    constexpr uint32_t file_version = 3;  // 2: the dispatcher's context address (f_odd); 3: module state

    uint64_t build_id() {
        static const uint64_t id = [] {
            uint64_t h = 1469598103934665603ull;  // FNV-1a over the site table (and the flavour)
            auto mix = [&](uint32_t v) {
                for (int i = 0; i < 4; i++) {
                    h ^= (v >> (8 * i)) & 0xFF;
                    h *= 1099511628211ull;
                }
            };
            mix(SS_SITE_COUNT);
            for (uint32_t i = 1; i <= SS_SITE_COUNT; i++) {
                for (int k = 0; k < 3; k++) mix(ss_site_vrams[i][k]);
            }
#if BLITZ_TEAMPLUS
            mix(2026);
#elif BLITZ_MODERN
            mix(2027);
#endif
            return h;
        }();
        return id;
    }

    // Slots 1-3: <app folder>/savestates/slot<N>.state (the single quick.state from before slots
    // becomes slot 1). Slot 4 is Auto: written when the app goes to the background mid-game (a clamshell closed, an app
    // left on a phone: the team, 2026-11-02), and stepped to, loaded or saved like the others.
    constexpr int slot_count = 4, auto_slot = 4;
    std::string mark_name(int slot);
    std::string slot_name(int slot) { return slot >= 100 ? "Mark " + mark_name(slot) : slot == auto_slot ? std::string("Auto slot") : "Slot " + std::to_string(slot); }
    std::atomic_int current_slot{1};

    // Test marks (the live command MARK, docs/SURFACE_DUO.md): named states for dialling in one moment again and again,
    // apart from a player's slots. Slot 100 and up in a request; savestates/mark-<name>.state.
    std::mutex mark_mutex;
    std::vector<std::string> mark_names;
    int mark_slot(const std::string& name) {
        std::lock_guard lock{mark_mutex};
        for (size_t i = 0; i < mark_names.size(); i++) if (mark_names[i] == name) return 100 + (int)i;
        mark_names.push_back(name);
        return 100 + (int)mark_names.size() - 1;
    }

    std::string mark_name(int slot) {
        std::lock_guard lock{mark_mutex};
        const size_t i = (size_t)(slot - 100);
        return i < mark_names.size() ? mark_names[i] : std::string("?");
    }

    // How each mark's last request went (blitz_savestate_mark_status): 0 waiting, 1 saved, 2 loaded, -1 refused or cancelled.
    std::map<int, int> mark_status;  // under mark_mutex
    void set_mark_status(int slot, int status) {
        if (slot < 100) return;
        std::lock_guard lock{mark_mutex};
        mark_status[slot] = status;
    }
    // Settings' hold (settings_hold.cpp): its moment stays in memory, not written to a file (8 MB each time Settings opens).
    // Loading it again is the same game a moment ago: Redo Play's plays before it stay.
    bool memory_mark(int slot) { return slot >= 100 && mark_name(slot) == "settings"; }
    std::atomic_int cancel_slot{-1};  // a mark's request to drop at the next tick (blitz_savestate_mark_cancel)

    // Slot 0 is the game saved on quitting (quit.state, with a one-line quit.txt for the startup prompt).
    std::filesystem::path state_file(int slot) {
        std::filesystem::path dir = recompui::file::get_app_folder_path() / "savestates";
        if (slot >= 100) {
            std::lock_guard lock{mark_mutex};
            const size_t i = (size_t)(slot - 100);
            return dir / ("mark-" + (i < mark_names.size() ? mark_names[i] : std::string("unknown")) + ".state");
        }
        std::filesystem::path path = dir / (slot == 0 ? std::string("quit.state") : "slot" + std::to_string(slot) + ".state");
        std::error_code ec;
        if (slot == 1 && !std::filesystem::exists(path, ec) && std::filesystem::exists(dir / "quick.state", ec)) {
            std::filesystem::rename(dir / "quick.state", path, ec);
        }
        return path;
    }

    // ---- The resume guard: a saved game that hangs or crashes the app is offered once, not at every start ----
    // (the team's PS5, 2026-11-15: after a Save & Quit that froze, every start hung right after the game came up, with
    // quit.state there, until it was moved aside by hand over FTP.) savestates/quit.resuming is written before the
    // "Pick up your last game?" toast opens and again before a Resume, and removed once this start has shown the game's
    // frames afterwards with the UI thread still answering (resume_guard_tick). Found at a start, the last start never
    // got that far: quit.state goes aside as quit.state.failed (with quit.txt.failed) and isn't offered again.
    // A resumed quit.state waits as quit.state.resuming until the frames come, so a resume that hangs leaves it for a look.
    enum class Guard { off, offer, resume, restored };
    std::atomic<Guard> guard{Guard::off};       // UI thread; the dispatcher only sets restored/failed below
    std::atomic<bool> guard_restored{false};     // the dispatcher restored quit.state (slot 0)
    std::atomic<bool> guard_failed{false};       // ... or gave up on it: nothing was restored
    // Set where the stage is armed (the prompt's button may run on the UI's draw), read on the UI thread.
    std::atomic<uint64_t> guard_frames{0};       // game_frames() when the current stage began
    std::atomic<uint64_t> guard_ms{0};           // ... and the time
    std::atomic<bool> guard_said_late{false};

    uint64_t guard_now_ms() {
        return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::filesystem::path guard_marker() { return state_file(0).parent_path() / "quit.resuming"; }
    std::filesystem::path with_suffix(std::filesystem::path p, const char* suffix) { return p += suffix; }

    void guard_arm(Guard stage) {
        std::error_code ec;
        std::filesystem::create_directories(guard_marker().parent_path(), ec);
        {
            std::ofstream f(guard_marker(), std::ios::trunc);
            f << (stage == Guard::offer ? "offer" : "resume") << " " << (long long)std::time(nullptr) << "\n";
        }
        blitz::sync_file(guard_marker());  // on the disk before anything that might hang
        guard_frames = blitz::game_frames();
        guard_ms = guard_now_ms();
        guard_said_late = false;
        guard_restored = false;
        guard_failed = false;
        guard = stage;
    }

    void guard_disarm(const char* why) {
        std::error_code ec;
        std::filesystem::remove(guard_marker(), ec);
        if (guard.exchange(Guard::off) != Guard::off) fprintf(stderr, "[savestate] resume guard off: %s\n", why);
    }

    // Once, at the first UI tick of a start: the last start's guard still there means it hung or crashed while the saved
    // game was being offered or resumed. "" or the notice for the player.
    std::string guard_startup() {
        std::error_code ec;
        const std::filesystem::path resuming = with_suffix(state_file(0), ".resuming");
        if (!std::filesystem::exists(guard_marker(), ec)) {
            std::filesystem::remove(resuming, ec);  // a resume that went fine, whose removal didn't get done
            return "";
        }
        std::string stage;
        std::getline(std::ifstream(guard_marker()), stage);
        const std::filesystem::path txt = std::filesystem::path(state_file(0)).replace_extension(".txt");
        const std::filesystem::path failed = with_suffix(state_file(0), ".failed");
        bool moved = false;
        for (const std::filesystem::path& from : {resuming, state_file(0)}) {
            if (moved || !std::filesystem::exists(from, ec)) continue;
            std::filesystem::remove(failed, ec);
            std::filesystem::rename(from, failed, ec);
            if (ec) std::filesystem::remove(from, ec);  // can't be kept aside: it mustn't be offered again either
            moved = true;
        }
        if (std::filesystem::exists(txt, ec)) {
            std::filesystem::path txt_failed = with_suffix(txt, ".failed");
            std::filesystem::remove(txt_failed, ec);
            std::filesystem::rename(txt, txt_failed, ec);
            if (ec) std::filesystem::remove(txt, ec);
        }
        std::filesystem::remove(resuming, ec);
        std::filesystem::remove(guard_marker(), ec);
        fprintf(stderr, "[savestate] the last start stopped while its saved game was being %s (%s): %s\n",
                stage.rfind("resume", 0) == 0 ? "resumed" : "offered", stage.c_str(),
                moved ? "quit.state set aside as quit.state.failed, not offered again" : "no quit.state left");
        return moved ? "Your saved game couldn't be picked up last time, so it was set aside" : "";
    }

    // UI thread, every tick: the guard comes off once the game's frames show after the stage began (the UI thread is
    // answering, as it runs this). A Resume that failed or gave up restored nothing: off too.
    void guard_tick() {
        Guard g = guard.load();
        if (g == Guard::off) return;
        const uint64_t now = guard_now_ms();
        if (g == Guard::resume && guard_failed.exchange(false)) {
            guard_disarm("the resume didn't happen");
            return;
        }
        if (g == Guard::resume && guard_restored.exchange(false)) {
            guard = g = Guard::restored;
            guard_frames = blitz::game_frames();
            guard_ms = now;
            guard_said_late = false;
        }
        const uint64_t frames = blitz::game_frames() - guard_frames;
        if (g == Guard::offer && now - guard_ms >= 2000 && (frames >= 10 || now - guard_ms >= 15000)) {
            guard_disarm("the game runs with the prompt up");
        }
        else if (g == Guard::restored && now - guard_ms >= 1000 && frames >= 30) {
            std::error_code ec;
            std::filesystem::remove(with_suffix(state_file(0), ".resuming"), ec);  // used up
            guard_disarm("the resumed game runs");
        }
        else if ((g == Guard::restored || g == Guard::resume) && !guard_said_late && now - guard_ms >= 30000) {
            guard_said_late = true;  // the guard stays: the next start sets quit.state aside
            fprintf(stderr, "[savestate] resume guard: %s and no frames for 30 s (%llu since)\n",
                    g == Guard::restored ? "restored" : "not restored yet", (unsigned long long)frames);
        }
    }

    template <typename T> void put(std::ofstream& f, const T& v) { f.write((const char*)&v, sizeof v); }
    template <typename T> void put_vec(std::ofstream& f, const std::vector<T>& v) {
        put(f, (uint32_t)v.size());
        f.write((const char*)v.data(), sizeof(T) * v.size());
    }
    template <typename T> bool get(std::ifstream& f, T& v) { return (bool)f.read((char*)&v, sizeof v); }
    template <typename T> bool get_vec(std::ifstream& f, std::vector<T>& v, uint32_t max) {
        uint32_t n = 0;
        if (!get(f, n) || n > max) return false;
        v.resize(n);
        return (bool)f.read((char*)v.data(), sizeof(T) * n);
    }

    bool write_file_to(const Snapshot& s, const std::filesystem::path& path) {
        // One writer at a time: two quick saves to a slot must not interleave in its temp file.
        static std::mutex write_mutex;
        std::lock_guard write_lock{write_mutex};
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        std::filesystem::path tmp = path;
        tmp += ".tmp";
        auto failed = [&] {
            std::filesystem::remove(tmp, ec);  // e.g. disk full: don't leave 8 MB behind
            return false;
        };
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            if (!f) return failed();
            f.write(file_magic, sizeof file_magic);
            put(f, file_version);
            put(f, build_id());
            put_vec(f, s.rdram);
            put(f, s.dispatcher);
            put_vec(f, s.processes);
            put_vec(f, s.fixed);
            put_vec(f, s.run_queue);
            put(f, s.overlay_segment);
            put(f, s.overlay_stadium);
            put(f, (uint32_t)s.modules.size());
            for (const auto& [name, blob] : s.modules) {
                put_vec(f, std::vector<char>(name.begin(), name.end()));
                put_vec(f, blob);
            }
            f.flush();
            if (!f) return failed();
        }
        blitz::sync_file(tmp);  // on disk before it replaces the old state
        blitz::replace_file(tmp, path, ec);
        if (ec) return failed();
        return true;
    }
    bool write_file(const Snapshot& s, int slot) { return write_file_to(s, state_file(slot)); }

    // A loaded file's call chains index the site table and its threads go into game memory: anything out of
    // range means the file is damaged.
    bool image_sane(const ThreadImage& t) {
        if (t.stack.depth > SS_MAX_DEPTH) return false;
        for (uint32_t i = 0; i < t.stack.depth; i++) {
            if (t.stack.e[i].site > SS_SITE_COUNT) return false;
        }
        return t.thread == 0 || ((uint32_t)t.thread >= 0x80000000u && (uint32_t)t.thread < 0x80000000u + rdram_size);
    }

    // The file's header says this build can load it (magic, version and build id).
    bool file_compatible(int slot) {
        std::ifstream f(state_file(slot), std::ios::binary);
        char magic[8];
        uint32_t version = 0;
        uint64_t id = 0;
        return f.read(magic, sizeof magic) && std::memcmp(magic, file_magic, sizeof magic) == 0 && get(f, version) &&
               version == file_version && get(f, id) && id == build_id();
    }

    // "" when read; otherwise why not.
    std::string read_file(Snapshot& s, int slot) {
        std::ifstream f(state_file(slot), std::ios::binary);
        if (!f) return slot == 0 ? std::string("The saved game is gone") : slot_name(slot) + " is empty";
        char magic[8];
        uint32_t version = 0;
        uint64_t id = 0;
        if (!f.read(magic, sizeof magic) || std::memcmp(magic, file_magic, sizeof magic) != 0 || !get(f, version) || version != file_version) {
            return "Save state file not readable";
        }
        if (!get(f, id) || id != build_id()) return "Save state is from another version of the app";
        Snapshot in;
        bool ok = get_vec(f, in.rdram, rdram_size) && in.rdram.size() == rdram_size && get(f, in.dispatcher) &&
                  get_vec(f, in.processes, 4096) && get_vec(f, in.fixed, 64) && get_vec(f, in.run_queue, 64) &&
                  get(f, in.overlay_segment) && get(f, in.overlay_stadium);
        uint32_t module_count = 0;
        ok = ok && get(f, module_count) && module_count <= 64;
        for (uint32_t i = 0; ok && i < module_count; i++) {
            std::vector<char> name;
            blitz::StateBlob blob;
            ok = get_vec(f, name, 256) && get_vec(f, blob, 1 << 20);
            if (ok) in.modules.emplace_back(std::string(name.begin(), name.end()), std::move(blob));
        }
        ok = ok && image_sane(in.dispatcher);
        for (const ProcessImage& pi : in.processes) {
            ok = ok && image_sane(pi.thread) && (uint32_t)pi.process >= 0x80000000u && (uint32_t)pi.process < 0x80000000u + rdram_size;
        }
        for (const ThreadImage& t : in.fixed) ok = ok && image_sane(t);
        for (int32_t t : in.run_queue) ok = ok && (uint32_t)t >= 0x80000000u && (uint32_t)t < 0x80000000u + rdram_size;
        if (!ok) return "Save state file not readable";
        in.valid = true;
        s = std::move(in);
        return "";
    }

    int32_t word_in(const Snapshot& sn, uint32_t addr) {
        int32_t v = 0;
        size_t at = addr - 0x80000000u;
        if (at + 4 <= sn.rdram.size()) std::memcpy(&v, &sn.rdram[at], 4);
        return v;
    }

    // "2nd & 7 at the 35, Q2 1:23" from the game state block (play_log.cpp has the field list).
    std::string describe_play(const Snapshot& sn) {
        static const char* quarters[] = {"Q1", "Q2", "Q3", "Q4", "OT1", "OT2", "OT3"};
        static const char* downs[] = {"", "1st", "2nd", "3rd", "4th"};
        int q = word_in(sn, 0x802EA424), c = word_in(sn, 0x802EA428), d = word_in(sn, 0x802EA498);
        int los = word_in(sn, 0x802EA48C), mk = word_in(sn, 0x802EA49C), kind = word_in(sn, 0x802EA508);
        char clock[16];
        snprintf(clock, sizeof clock, "%d:%02d", (c >> 16) & 0xFF, (c >> 8) & 0xFF);
        std::string where = kind == 1 ? "kickoff" : kind == 4 ? "extra point" : "";
        if (where.empty() && d >= 1 && d <= 4) {
            std::string togo = mk >= 100 ? "goal" : std::to_string(std::max(1, mk - los));
            int yard = los <= 50 ? los : 100 - los;
            where = std::string(downs[d]) + " & " + togo + " at the " + std::to_string(yard);
        }
        std::string when = (q >= 0 && q < 7 ? std::string(quarters[q]) : "") + " " + clock;
        return where.empty() ? when : where + ", " + when;
    }

    // "ARI 7 - 0 CHI, 2nd & 7 at the 35, Q2 1:23"
    std::string describe_game(const Snapshot& sn) {
#if BLITZ_TEAMPLUS
        constexpr uint32_t abbr[2] = {0x802E9448, 0x802E94AC};
#else
        constexpr uint32_t abbr[2] = {0x802E9458, 0x802E94BC};
#endif
        std::string team[2];
        int score[2] = {0, 0};
        for (int side = 0; side < 2; side++) {
            for (int i = 0; i < 4; i++) {
                size_t at = ((abbr[side] + i) - 0x80000000u) ^ 3;
                char c = at < sn.rdram.size() ? (char)sn.rdram[at] : 0;
                if (c == 0) break;
                team[side] += c;
            }
            for (int q = 0; q < 7; q++) score[side] += word_in(sn, 0x802EA43C + 4 * (side * 7 + q));
        }
        return team[0] + " " + std::to_string(score[0]) + " - " + std::to_string(score[1]) + " " + team[1] + ", " + describe_play(sn);
    }

    struct Stats {
        uint64_t frames = 0, quiescent = 0, fresh = 0;
        uint64_t refused[refusal_count] = {};
    } stats;
}

// The call site of fn's call at call_vram (0 if this build has none): host code that stands in for a game function
// (adv_engine.cpp) pushes the vanilla site's entry so a sleeping thread's chain still reads as unbroken.
extern "C" uint32_t blitz_ss_site(uint32_t fn, uint32_t call_vram) {
    for (uint32_t i = 1; i <= SS_SITE_COUNT; i++) {
        if (ss_site_vrams[i][0] == fn && ss_site_vrams[i][1] == call_vram) return i;
    }
    return 0;
}

extern "C" void blitz_ss_note_stop(uint8_t* rdram, int32_t self) {
    (void)rdram;
    ss_stack* st = ss_current_stack();
    std::lock_guard lock{threads_mutex};
    Sleeper& s = sleepers[self];
    s.valid = true;
    s.stack = StackImage::of(st);
    auto it = live.find(self);
    s.ctx = it != live.end() && it->second.stack == st ? it->second.ctx : nullptr;
    if (s.ctx == nullptr) s.valid = false;
}

// Started: from now on only a self-stop makes it snapshottable again. (A thread that has never run
// has no entry at all.)
extern "C" void blitz_ss_note_start(int32_t t) {
    std::lock_guard lock{threads_mutex};
    sleepers[t].valid = false;
}

extern "C" void blitz_ss_note_destroy(int32_t t) {
    std::lock_guard lock{threads_mutex};
    sleepers.erase(t);
    live.erase(t);
    pending_resume.erase(t);
}

namespace {
    // Unregisters a game thread as its host thread exits: queued for drop_exited, never threads_mutex here (see exited).
    struct Registration {
        int32_t thread = 0;
        uint64_t serial = 0;
        ~Registration() {
            if (thread == 0) return;
            std::lock_guard lock{exited_mutex};
            exited.emplace_back(thread, serial);
        }
    };
    thread_local Registration registration;
}

// Every game thread, as it starts (run_thread_function): register it, and if it is a recreated
// process thread, load its registers and call-site stack so its entry function resumes.
extern "C" void blitz_thread_created(uint8_t* rdram, recomp_context* ctx) {
    (void)rdram;
    int32_t self = ultramodern::this_thread();
    ss_stack* st = ss_current_stack();
    std::unique_lock lock{threads_mutex};
    drop_exited();
    uint64_t serial = ++next_serial;
    live[self] = {ctx, st, TO_PTR(OSThread, self)->context, serial};
    registration.thread = self;
    registration.serial = serial;
    sleepers[self] = Sleeper{};  // running
    auto it = pending_resume.find(self);
    if (it == pending_resume.end()) return;
    put_context(ctx, it->second);
    const StackImage& im = it->second.stack;
    st->depth = im.depth;
    st->overflow = 0;
    std::memcpy(st->e, im.e, sizeof(ss_entry) * std::min<uint32_t>(im.depth, SS_MAX_DEPTH));
    st->resume_pos = 0;
    st->resuming = 1;
    // Run the entry function the snapshot recorded (the address may now hold another overlay's), and
    // end the thread when it returns, as run_thread_function would.
    auto entry = (recomp_func_t*)ss_site_func[im.e[0].site];
    pending_resume.erase(it);
    lock.unlock();
    entry(rdram, ctx);
    throw ultramodern::thread_terminated{};
}

// ---- The freeze rescue ----
// (the team's iPhone, 2026-11-16: the game froze on the last play of a Season game; his save state loads and the Auto slot on
// going to the background all waited on the stuck game thread, and the game was lost.) The VI thread runs on when the game's
// thread is stuck, and fps_counter.cpp calls rescue_watch on every VI. Mid-game, with no new game frame for 5 s, the newest
// Redo Play snapshot (the top of the play being run: whole before it went into the ring, and copied under the ring's lock)
// is written as savestates/rescue.state with rescue.txt, from a thread of its own, and the player is told once to close the
// app and open it again. The next start makes it quit.state, which the pick-up toast offers (with its resume guard).
// The game's frames coming again for 10 s, the next play or the game's end clear it, so it can't bring an old game back.
// A Save & Quit save made after the snapshot is kept instead; an older one (put off at its prompt) goes aside as
// quit.state.older when the rescue takes its place at the next start.
static std::atomic_bool in_background{false};  // the app is in the background (blitz_app_background)
static std::atomic<bool> test_no_vis{false};  // the live command BACKGROUND novi: as an iPhone, no VI reaches the rescue while away
static std::atomic<uint32_t> back_from_background{0};  // each return (blitz_app_foreground): the freeze rescue's held time ends there
namespace blitz {
    extern std::atomic_bool background_hold;  // replay.cpp: the game holds at its dispatcher
    bool replay_is_open();                    // replay_screen.cpp: the game's stopped under a replay
}
// RT64 presents only for the game's frames: with none coming, the toast and the quit prompt would never show. Instant Replay
// has the same need (rt64_blitz_replay.cpp: a present every VI while it's set).
extern "C" { extern volatile int blitz_replay_keep_presenting; }
namespace {
    // kept: rescue.state written (or a newer Save & Quit save stands in); told: nothing could be kept (no snapshot, or the
    // snapshots locked), but the player is told the game stopped, so the toast, the presents and the quit prompt work alike.
    enum class Rescue { none, writing, kept, told };
    std::atomic<Rescue> rescue{Rescue::none};
    std::atomic<uint64_t> rescue_gen{0};    // each clear: a write that began before it keeps nothing
    std::mutex rescue_files_mutex;          // rescue.state's writing and removal (never held while waiting on threads_mutex)
    std::atomic<double> frames_away{0.0};   // the latest rescue_watch: going to the background reads it
    std::atomic<bool> rescue_toast{false};  // the held toast up is the rescue's

    std::filesystem::path rescue_file() { return state_file(0).parent_path() / "rescue.state"; }
    std::filesystem::path rescue_txt() { return state_file(0).parent_path() / "rescue.txt"; }
    std::filesystem::path quit_txt() { return std::filesystem::path(state_file(0)).replace_extension(".txt"); }

    double rescue_after_s() {
        static const double s = [] { const char* e = getenv("BLITZ_RESCUE_AFTER"); const double v = e ? atof(e) : 0; return v > 0 ? v : 5.0; }();
        return s;
    }

    std::time_t file_time(const std::filesystem::path& p) {
        std::error_code ec;
        auto ft = std::filesystem::last_write_time(p, ec);
        if (ec) return 0;
        auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            ft - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
        return std::chrono::system_clock::to_time_t(sys);
    }

    std::string rescue_message(const std::string& where) {
#if defined(__ANDROID__) || defined(BLITZ_IOS) || defined(__PROSPERO__)
        const char* how = "Close New Blitz and open it again";  // a phone or handheld: swipe it away
#else
        const char* how = "Quit New Blitz and open it again";
#endif
        return std::string("The game stopped responding. ") + how + (where.empty() ? " to pick up your game." : " to pick up from " + where + ".");
    }

    // Nothing to keep (1.0.6: this was only a log line, and the player was left with a frozen screen and no word): still
    // told the game stopped, without the promise of picking it up.
    void rescue_nothing_kept(uint64_t gen) {
#if defined(__ANDROID__) || defined(BLITZ_IOS) || defined(__PROSPERO__)
        const char* how = "Close New Blitz and open it again.";
#else
        const char* how = "Quit New Blitz and open it again.";
#endif
        std::lock_guard files{rescue_files_mutex};
        if (gen != rescue_gen.load()) return;  // the game runs again
        rescue = Rescue::told;
        rescue_toast = true;
        say_held(std::string("The game stopped responding, at a moment with nothing to pick up from. ") + how);
    }

    // On its own thread (or the one going to the background): the newest Redo Play snapshot to rescue.state.
    void rescue_write() {
        const uint64_t gen = rescue_gen.load();
        Snapshot copy;
        {
            std::unique_lock lock{threads_mutex, std::defer_lock};
            if (!lock.try_lock_for(std::chrono::seconds(2))) {  // stuck holding it: a snapshot might be half made
                fprintf(stderr, "[rescue] the game stopped with its snapshots locked: nothing kept, the player told\n");
                rescue_nothing_kept(gen);
                return;
            }
            if (redo_ring.empty()) {
                // Redo Play off (Settings, or Potato Mode under 800 MB), or a stop before the game's first play top.
                fprintf(stderr, "[rescue] the game stopped, with no Redo Play snapshot to keep%s: nothing kept, the player told\n",
                        blitz::redo_play_enabled() ? "" : " (Redo Play is off)");
                lock.unlock();
                rescue_nothing_kept(gen);
                return;
            }
            copy = redo_ring.back();
        }
        const std::string where = describe_play(copy);
        std::lock_guard files{rescue_files_mutex};
        if (gen != rescue_gen.load()) {
            fprintf(stderr, "[rescue] not kept: the game runs again\n");
            return;
        }
        std::error_code ec;
        if (std::filesystem::exists(state_file(0), ec) && file_time(state_file(0)) >= copy.taken) {
            std::string saved;
            std::getline(std::ifstream(quit_txt()), saved);
            fprintf(stderr, "[rescue] game stopped at %s: the Save & Quit save made after it is kept for the next start instead\n", where.c_str());
            rescue = Rescue::kept;  // nothing of the rescue's own on the disk
            rescue_toast = true;
            say_held(rescue_message(saved));
            return;
        }
        if (!write_file_to(copy, rescue_file())) {
            fprintf(stderr, "[rescue] game stopped at %s: rescue.state couldn't be written\n", where.c_str());
            rescue = Rescue::none;
            return;
        }
        {
            std::ofstream t(rescue_txt(), std::ios::trunc);
            t << describe_game(copy) << "\nrescue " << (long long)copy.taken << "\n";  // line 2: the prompt's wording, and which is newer
        }
        blitz::sync_file(rescue_txt());
        rescue = Rescue::kept;
        fprintf(stderr, "[rescue] game stopped at %s: kept for the next start\n", where.c_str());
        rescue_toast = true;
        say_held(rescue_message(where));
    }

    // ---- The away save: the game left for another app comes back by itself ----
    // (team, 2026-12-28.) A phone may end an app in the background without a word, and the next start was a fresh one, the game
    // only in the Auto slot for whoever thought to load it. So going to the background mid-game also keeps that save as
    // savestates/away.state (with away.txt), a slot of the app's own that no menu shows. Back in the app, it goes: the game's
    // still there. Found at a start, the app ended while it was away: it becomes quit.state with Save & Restart's mark, so the
    // game is picked up with nothing to answer, under the same resume guard. Never made once a quit is chosen.
    std::mutex away_mutex;                  // the two files, and in_background as they're made or removed
    std::atomic<bool> away_writing{false};  // the Auto slot's save for the background is on its way to the disk
    std::atomic<bool> quit_chosen{false};
    std::filesystem::path away_file() { return state_file(0).parent_path() / "away.state"; }
    std::filesystem::path away_txt() { return state_file(0).parent_path() / "away.txt"; }

    void away_clear() {
        std::lock_guard lock{away_mutex};
        std::error_code ec;
        std::filesystem::remove(away_file(), ec);
        std::filesystem::remove(away_txt(), ec);
    }

    // The Auto slot's file is written: kept as away.state too, unless the app's already back.
    void away_keep(const std::string& what) {
        std::lock_guard lock{away_mutex};
        if (!in_background.load() || quit_chosen.load()) return;
        std::error_code ec;
        std::ofstream(away_txt(), std::ios::trunc) << what << "\n";
        std::filesystem::remove(away_file(), ec);
        // A second name for the same 8 MB: a slot is saved over by replacing its file, never by writing into it. A copy where
        // the disk has no hard links.
        std::filesystem::create_hard_link(state_file(auto_slot), away_file(), ec);
        if (ec) {
            const std::filesystem::path tmp = with_suffix(away_file(), ".tmp");
            std::filesystem::copy_file(state_file(auto_slot), tmp, std::filesystem::copy_options::overwrite_existing, ec);
            if (!ec) {
                blitz::sync_file(tmp);
                blitz::replace_file(tmp, away_file(), ec);
            }
        }
        fprintf(stderr, "[background] away.state %s: %s\n", ec ? "couldn't be kept" : "kept", what.c_str());
    }

    // The game runs again (or ended): rescue.state goes, and the toast with it.
    void rescue_clear(const char* why) {
        if (rescue.load() == Rescue::none) return;
        std::lock_guard files{rescue_files_mutex};
        rescue_gen++;
        std::error_code ec;
        std::filesystem::remove(rescue_file(), ec);
        std::filesystem::remove(rescue_txt(), ec);
        if (rescue.exchange(Rescue::none) == Rescue::none) return;
        fprintf(stderr, "[rescue] cleared (%s)\n", why);
        if (rescue_toast.exchange(false)) blitz::release_status();
    }

    // Now, on this thread (going to the background, stuck): one already going gets 3 s to finish.
    void rescue_now() {
        Rescue expected = Rescue::none;
        if (rescue.compare_exchange_strong(expected, Rescue::writing)) {
            rescue_write();
            return;
        }
        for (int i = 0; i < 30 && rescue.load() == Rescue::writing; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    // Once, at a start's first UI tick (after the resume guard): the last start's rescue becomes the game to pick up.
    void rescue_startup() {
        std::error_code ec;
        if (!std::filesystem::exists(rescue_file(), ec)) {
            std::filesystem::remove(rescue_txt(), ec);
            return;
        }
        std::string what, tag;
        {
            std::ifstream t(rescue_txt());
            std::getline(t, what);
            std::getline(t, tag);
        }
        std::time_t taken = tag.rfind("rescue ", 0) == 0 ? (std::time_t)atoll(tag.c_str() + 7) : 0;
        if (taken == 0) taken = file_time(rescue_file());
        const std::filesystem::path quit = state_file(0);
        if (std::filesystem::exists(quit, ec) && file_time(quit) >= taken) {
            std::filesystem::remove(rescue_file(), ec);
            std::filesystem::remove(rescue_txt(), ec);
            fprintf(stderr, "[rescue] the last start's stopped game is older than its Save & Quit save: that one is offered\n");
            return;
        }
        if (std::filesystem::exists(quit, ec)) {
            for (const std::filesystem::path& from : {quit, quit_txt()}) {
                const std::filesystem::path older = with_suffix(from, ".older");
                std::filesystem::remove(older, ec);
                std::filesystem::rename(from, older, ec);
            }
            fprintf(stderr, "[rescue] an older Save & Quit save goes aside as quit.state.older\n");
        }
        std::filesystem::rename(rescue_file(), quit, ec);
        if (ec) {
            fprintf(stderr, "[rescue] rescue.state couldn't become quit.state: %s\n", ec.message().c_str());
            std::filesystem::remove(rescue_file(), ec);
            std::filesystem::remove(rescue_txt(), ec);
            return;
        }
        std::filesystem::remove(quit_txt(), ec);
        std::filesystem::rename(rescue_txt(), quit_txt(), ec);
        fprintf(stderr, "[rescue] the last start's stopped game is the game to pick up: %s\n", what.c_str());
    }

    // Once, after rescue_startup: the game that was on when the app ended in the background is picked up by itself.
    void away_startup() {
        std::lock_guard lock{away_mutex};
        std::error_code ec;
        const std::filesystem::path quit = state_file(0);
        if (!std::filesystem::exists(away_file(), ec)) return;
        if (std::filesystem::exists(quit, ec) && file_time(quit) > file_time(away_file())) {
            std::filesystem::remove(away_file(), ec);
            std::filesystem::remove(away_txt(), ec);
            fprintf(stderr, "[background] away.state is older than the game to pick up: dropped\n");
            return;
        }
        if (std::filesystem::exists(quit, ec)) {
            for (const std::filesystem::path& from : {quit, quit_txt()}) {
                const std::filesystem::path older = with_suffix(from, ".older");
                std::filesystem::remove(older, ec);
                std::filesystem::rename(from, older, ec);
            }
        }
        std::filesystem::rename(away_file(), quit, ec);
        if (ec) {
            fprintf(stderr, "[background] away.state couldn't become quit.state: %s\n", ec.message().c_str());
            std::filesystem::remove(away_file(), ec);
            std::filesystem::remove(away_txt(), ec);
            return;
        }
        std::filesystem::remove(quit_txt(), ec);
        std::filesystem::rename(away_txt(), quit_txt(), ec);
        std::ofstream(std::filesystem::path(quit).replace_extension(".restart")) << "away\n";  // blitz::resume_mark
        fprintf(stderr, "[background] the app ended while it was away mid-game: that game is picked up\n");
    }
}

namespace blitz {
    // VI thread, every VI: how long the game's frames have been away (0 before the game starts).
    void rescue_watch(double away) {
        if (test_no_vis.load()) return;
        using C = std::chrono::steady_clock;
        static bool this_stall = false;   // this stall was looked at
        static C::time_point flowing{};   // the frames have come steadily since
        static bool presenting = false;   // blitz_replay_keep_presenting is set for the rescue's toast
        static double held_for = 0.0;     // how much of this stall the app spent in the background or holding
        // The background and its hold stop the game on purpose: that part of the stall isn't a freeze. Only the time since
        // the app came back counts, so a game stuck after it's back is still rescued (5 s on), and one that simply hasn't
        // drawn yet isn't. (the team's iPhone, 2026-11-26: blitz_app_foreground clears both at once, and the next VI saw 11 s
        // with no frame and posted "The game stopped responding" over a game that was fine.)
        // The dev kit's HOLD and Settings' hold (settings_hold.cpp) too.
        // The time held is taken at the first VI after the hold, not the last one during it: an iPhone in the background runs no
        // VIs at all, so the last one held was seconds in, and the first back saw the rest (341 s) as a stall (the team's iPhone,
        // 2026-11-29: "The game stopped responding" over a game that carried on). And after a hold the game gets a grace
        // period on top of the usual wait: textures upload again and the first frames come slowly.
        static bool was_held = false;
        static double grace = 0.0;        // extra seconds this stall may run, after a hold
        static uint32_t returns_seen = 0;  // back_from_background: a return with no VI in the background at all is a hold too
        if (const uint32_t r = back_from_background.load(); r != returns_seen) {
            returns_seen = r;
            was_held = true;
        }
        if (in_background.load() || blitz::background_hold.load() || blitz_dev_holding() || blitz_settings_holding()) {
            was_held = true;
            held_for = away;
            frames_away = 0.0;
            flowing = {};
            return;
        }
        if (was_held) {
            was_held = false;
            held_for = away;  // all of it, up to now
            grace = 5.0;
        }
        if (away < held_for) {  // a frame came: a new stall from here
            held_for = 0.0;
            grace = 0.0;
        }
        away -= held_for;
        frames_away = away;
        // Instant Replay stops the game while it's open: that stall is the replay's, not a freeze, up to the game's
        // next frame (the VI after the replay closes still sees it; PS5 2026-11-17: a 7 s replay posted the rescue).
        if (blitz::replay_is_open()) this_stall = true;
        if (away >= rescue_after_s() + grace) {
            flowing = {};
            if (rescue.load() != Rescue::none && !blitz::replay_is_open()) {  // again each VI: a replay that couldn't open clears it
                blitz_replay_keep_presenting = 1;
                presenting = true;
            }
            if (this_stall || in_background.load() || blitz::background_hold.load() || blitz::replay_is_open()) return;
            this_stall = true;
            // A game on: a play (phase 2), or between quarters and at half time (3), where the Redo ring still holds the
            // plays before. (1.0.6: only phase 2 counted, so a game stopped at a quarter break went without a word; seen in
            // Original 1999, HANG at Q1's end.) Elsewhere (the menus, the attract demo) there's no game to pick up, and
            // a long stall there may be a load: logged, nothing kept, nothing said.
            const int phase = game_phase.load();
            if (phase != 2 && phase != 3) {
                fprintf(stderr, "[rescue] no game frame for %.0f s outside a game (phase %d): no snapshot can exist there, "
                                "nothing kept\n", away, phase);
                return;
            }
            Rescue expected = Rescue::none;
            if (!rescue.compare_exchange_strong(expected, Rescue::writing)) return;
            fprintf(stderr, "[rescue] no game frame for %.0f s mid-game (%s): keeping the newest Redo Play snapshot\n", away,
                    phase == 2 ? "a play" : "between quarters");
            try {
                std::thread(rescue_write).detach();
            } catch (...) {
                rescue = Rescue::none;
            }
            return;
        }
        if (away >= 0.5) {  // a late frame: the steady count starts again
            flowing = {};
            return;
        }
        this_stall = blitz::replay_is_open();
        if (presenting) {  // the game's own frames present again
            presenting = false;
            if (!blitz::replay_is_open()) blitz_replay_keep_presenting = 0;
        }
        if (rescue.load() != Rescue::kept && rescue.load() != Rescue::told) {
            flowing = {};
            return;
        }
        const C::time_point now = C::now();
        if (flowing == C::time_point{}) flowing = now;
        else if (now - flowing >= std::chrono::seconds(10)) {
            flowing = {};
            rescue_clear("frames again");
        }
    }
}

// Redo Play hooks: the top of every play (checkpoint.cpp), the end of a play (play_log.cpp), game over.
extern "C" void blitz_redo_play_top(uint8_t* rdram) {
    rescue_clear("next play");  // the game got past a stall
    if (MEM_W(0, (gpr)(int32_t)0x802EA420) != 2 || !blitz::redo_play_enabled()) return;  // real games only
    redo_capture = true;
}

extern "C" void blitz_redo_play_ended(uint8_t* rdram) {
    if (MEM_W(0, (gpr)(int32_t)0x802EA420) != 2) return;
    play_ended_since = true;
}

extern "C" void blitz_redo_clear() {
    rescue_clear("the game ended");
    redo_capture = false;
    std::lock_guard lock{threads_mutex};
    redo_ring.clear();
}

namespace {
    // Restart in place (soft_restart.cpp), with the game's threads gone: Redo Play and the menu steps can't go back into
    // the game before, a save or load still waiting is over (its caller hears it failed), and what was known about the
    // game's threads goes with them. A state saved before (a slot, the one in memory) still loads, as after a fresh start.
    [[maybe_unused]] const bool ss_soft_reset = blitz::on_soft_reset("save states", [] {
        blitz_redo_clear();
        {
            std::lock_guard lock{threads_mutex};
            step_ring.clear();
            sleepers.clear();
            pending_resume.clear();
        }
        redo_request = false;
        step_capture = false;
        in_menus = false;
        in_game = false;
        if (int r = request.exchange(0); r != 0) finish(false, r >> 4);
        // A game saved on leaving (Main Menu's Save and Leave) is offered once the next boot's frames show, as at a start.
        ask_resume_again = true;
        resume_frames_at_start = UINT64_MAX;
    });
}

extern "C" void blitz_redo_request() {
    if (!blitz::redo_play_enabled()) return;
    redo_request = true;
}

// Team select's loop, each frame (uniform_picker.cpp): there the game takes □ (B) as a pick, and has no back.
extern "C" int32_t blitz_uniform_back(int32_t pad);  // uniform_picker.cpp
static std::atomic<int64_t> team_select_ms{0};
static int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
extern "C" void blitz_team_select_frame() {
    team_select_ms = now_ms();
}

// The game thread, each controller read (dev_input.cpp get_input, last): in the menus, an A press waits for its
// screen's snapshot (at most ~20 reads), then goes through as a press of a few reads. At team select □ goes back a
// step as everywhere else (team, 2026-10-28: "I'm at team select and I can't go back"), not a second ✕.
// While the pick-up toast is up, C-left (△ by position) is its button: it loads the game saved on quitting and stays away
// from the game until let go; an A press in the menus, □ or Start (team, 2026-11-24) means the player's started something
// else, and the toast goes (they go on to the game as usual).
// The held-back press goes through as A alone, for at least two of the game's frames. Controller Select takes a confirm
// only when its controller's buttons change to exactly A (main 0x802662E0, per player), so with any other button down too
// (a C button from a stick resting off centre, a shoulder or trigger the pad never reported let go) it took no confirm at
// all, while each press still kept a step: stuck there after Back on the team's Duo (2026-11-28), until R1 was pressed.
extern "C" void blitz_menu_step_input(int port, uint16_t* buttons) {
    constexpr uint16_t A = 0x8000, B = 0x4000, START = 0x1000, C_LEFT = 0x0002;
    static uint16_t prev[4];
    static int waiting[4], releasing[4], released[4];
    static uint32_t release_tick[4];
    static bool eat_b[4];  // □ went back: it stays away from the game until let go (else it backs out again)
    static bool eat_cl[4];  // C-left took the pick-up toast: away from the game until let go
    static uint32_t restores_seen = 0;
    static int64_t logging_for = 0;  // the restore whose presses are being logged
    static int logged = 0, alone_said = 0;
    if (port < 0 || port > 3) return;
    uint16_t raw = *buttons;
    // Back (a menu step restored): a press held back or being let through was the screen before's. Start clean.
    if (uint32_t n = step_restores.load(); n != restores_seen) {
        restores_seen = n;
        for (int p = 0; p < 4; p++) waiting[p] = releasing[p] = 0;
    }
    // For 30 s after Back, each change of a controller's buttons in the log (40 at most): what a stuck screen was sent.
    if (int64_t at = step_restored_ms.load(); at != 0 && steady_ms() - at < 30000 && raw != prev[port]) {
        if (logging_for != at) {
            logging_for = at;
            logged = 0;
        }
        if (logged++ < 40) fprintf(stderr, "[menu step] after Back: player %d buttons 0x%04X (were 0x%04X)\n", port + 1, raw, prev[port]);
    }
    bool edge = (raw & A) && !(prev[port] & A);
    bool b_edge = (raw & B) && !(prev[port] & B);
    bool cl_edge = (raw & C_LEFT) && !(prev[port] & C_LEFT);
    bool start_edge = (raw & START) && !(prev[port] & START);
    prev[port] = raw;
    if (!(raw & C_LEFT)) eat_cl[port] = false;
    if (offer_open.load()) {
        if (cl_edge) {
            eat_cl[port] = true;
            offer_pressed = true;
        }
        else if ((edge && in_menus.load()) || b_edge || start_edge) offer_dismiss = true;
    }
    if (eat_cl[port]) *buttons &= (uint16_t)~C_LEFT;
    if (!(raw & B)) eat_b[port] = false;
    if (b_edge && in_menus.load() && menu_steps_on() && now_ms() - team_select_ms.load() < 250) {
        eat_b[port] = true;
        // With a uniform picked, □ is the picker's way back to Auto (uniform_picker.cpp); the next □ goes back a step.
        if (!blitz_uniform_back(port)) blitz_redo_request();
    }
    if (eat_b[port]) *buttons &= (uint16_t)~B;
    if (releasing[port] > 0) {  // the held-back press, now: A alone, 4 reads and 2 ticks at least (60 reads at most)
        if (released[port] == 0 && (raw & ~A) != 0 && alone_said++ < 20) {
            fprintf(stderr, "[menu step] player %d: A let through alone (0x%04X held too)\n", port + 1, raw & ~A);
        }
        released[port]++;
        const bool long_enough = released[port] >= 4 && dispatcher_ticks.load() - release_tick[port] >= 2;
        if (long_enough || released[port] >= 60) releasing[port] = 0;
        *buttons = A;
        return;
    }
    if (waiting[port] > 0) {
        *buttons &= (uint16_t)~A;
        if (!step_capture.load() || ++waiting[port] > 20) {
            waiting[port] = 0;
            releasing[port] = 1;
            released[port] = 0;
            release_tick[port] = dispatcher_ticks.load();
        }
        return;
    }
    if (edge && in_menus.load() && menu_steps_on()) {
        step_capture = true;
        waiting[port] = 1;
        *buttons &= (uint16_t)~A;
    }
}

namespace blitz {
    // Settings → DS → Save & Restart (config.cpp, 1.0.9): the game just saved to quit.state is picked up at the next start
    // straight away, with no "Pick up your last game?" to answer: the player only restarted. A mark beside it says so.
    std::filesystem::path resume_mark() { return std::filesystem::path(state_file(0)).replace_extension(".restart"); }
    void savestate_resume_next_start() {
        std::ofstream mark(resume_mark());
        mark << "Save & Restart\n";
        fprintf(stderr, "[savestate] the next start picks this game up by itself (Save & Restart)\n");
    }

    // Settings → Main Menu's Save and Leave (firstrun.cpp): a save to the quit slot, as Save & Quit makes, then done(ok)
    // (on the game's thread). False when there's no game being played to save (the menus): nothing to keep.
    bool savestate_save_then(std::function<void(bool)> done) {
        if (!in_game.load() || !ultramodern::is_game_started()) return false;
        replay_close();
        {
            std::lock_guard lock{done_mutex};
            on_done_slot = 0;
            on_done = std::move(done);
        }
        request = 1;  // slot 0: the next start offers to pick it up
        return true;
    }
}

namespace {
    // Quitting during a game saves it (1.0.3, the team: no more "Save this game?" / "Quit without saving?"): Quit Blitz?'s Quit
    // makes the Save & Quit save to quit.state (slot 0), then the app quits once it's on the disk. A save that can't happen
    // (no moment the game can be saved at within its wait, or the game stuck with no rescue to keep) asks Quit Anyway or
    // Keep Playing, so nobody is held in the game.
    std::atomic<bool> quit_saving{false};        // Quit chosen: the save to quit.state is on its way
    std::atomic<uint64_t> quit_saving_ms{0};     // ... since (guard_now_ms)
    std::atomic<bool> quit_save_failed{false};  // ... and it didn't happen: ask (UI thread, savestate_startup_prompt)
    constexpr uint64_t quit_save_timeout_ms = 15000;  // past the save's own wait (600 ticks, ~10 s): the game isn't ticking

    void quit_save_start() {
        quit_chosen = true;
        ps5_crumb("save & quit: chosen");
        {
            std::lock_guard lock{done_mutex};
            on_done_slot = 0;
            on_done = [](bool ok) {
                if (ok) quit_now = true;  // quit from the UI thread (savestate_startup_prompt)
                else {
                    quit_chosen = false;  // still playing, unless Quit Anyway
                    quit_save_failed = true;
                }
            };
        }
        quit_saving_ms = guard_now_ms();
        quit_saving = true;
        request = 1;  // slot 0
        say_held("Saving your game: a moment...");
    }

    // Quit Anyway: as "Quit without saving?" did. A stuck game holds up the quit (it waits for the game's thread): the app
    // closes after 3 s anyway, as the freeze rescue's Quit does.
    void quit_unsaved() {
        quit_chosen = true;
        fprintf(stderr, "[savestate] quitting without saving the game\n");
        blitz::checkpoint_discard_on_quit();
        const bool stuck = frames_away.load() >= 2.0;
        ultramodern::quit();
        if (stuck) {
            std::thread([] {
                std::this_thread::sleep_for(std::chrono::seconds(3));
                fprintf(stderr, "[savestate] the stuck game holds up the quit: closing the app\n");
                fflush(stderr);
                std::_Exit(0);
            }).detach();
        }
    }

    // The next start's "Pick up your last game?" toast (toast.cpp's offer): △ (C-left, by position on every pad) loads
    // the game, read from the game's input so the game doesn't get it (blitz_menu_step_input); a click or tap on the
    // toast too. It goes after offer_seconds, or once the player picks something in the menus or a game starts; the save
    // stays for the next start until it's picked up or a new Save & Quit replaces it.
    constexpr int offer_seconds = 12;  // offer_open and the rest: with ask_resume_again, at the top
}

namespace blitz {
    void toast_offer(const std::string& top, const std::string& main, const std::string& detail, const std::string& note,
                     const std::string& action, const std::string& token, int seconds, std::function<void()> on_accept);  // toast.cpp
    bool toast_offer_up();
    bool toast_offer_accept();
    void toast_offer_close();

    bool savestate_quit_prompt() {
        if (!ultramodern::is_game_started()) return false;
        // Stuck (the rescue kept the game, or told the player there was nothing to keep; between quarters too): a Save &
        // Quit can't happen, and a plain quit would wait on the game's thread for ever.
        const Rescue r = rescue.load();
        if ((r == Rescue::kept || r == Rescue::told) && frames_away.load() >= rescue_after_s()) {
            recompui::open_choice_prompt(
                "Quit New Blitz?",
                r == Rescue::kept ? "The game stopped responding. Next time, New Blitz offers to pick up from the start of that play."
                                  : "The game stopped responding. There's no moment of this game to pick up from.",
                "Quit", "Keep Waiting",
                [] {
                    ultramodern::quit();
                    // The quit waits for the game's thread, which never comes back: the app closes after 3 s anyway
                    // (rescue.state is on the disk already).
                    std::thread([] {
                        std::this_thread::sleep_for(std::chrono::seconds(3));
                        fprintf(stderr, "[rescue] the stuck game holds up the quit: closing the app\n");
                        fflush(stderr);
                        std::_Exit(0);
                    }).detach();
                },
                [] {}, recompui::ButtonStyle::Success, recompui::ButtonStyle::Tertiary, false);  // Quit first: nothing else helps
            return true;
        }
        if (!in_game.load()) return false;
        if (quit_saving.load()) {  // Quit again while the save's on its way: it quits once it's done
            say_held("Saving your game: a moment...");
            return true;
        }
        replay_close();  // the save needs the game running: it saves at the dispatcher's next turn
        std::string summary;  // as of the last play select (Redo Play's latest snapshot)
        {
            std::lock_guard lock{threads_mutex};
            if (!redo_ring.empty()) summary = describe_game(redo_ring.back());
        }
        // One question, so a window closed by accident doesn't end a game; Quit saves it.
        recompui::open_choice_prompt(
            "Quit Blitz?",
            "Your game is saved. Next time, pick up right where you left off.",
            "Quit", "Keep Playing",
            [] { quit_save_start(); },
            [] {},
            recompui::ButtonStyle::Success, recompui::ButtonStyle::Tertiary, false);
        recompui::set_prompt_scoreline(summary);
        return true;
    }

    // UI thread, every tick: quitting once the game's saved (or asking when it couldn't be), and once the game runs, a
    // game saved on quitting offered to be picked up again.
    void savestate_startup_prompt() {
        {
            std::string text;
            int asked = 0;
            {
                std::lock_guard qlock{question_mutex};
                std::swap(text, question_text);
                asked = question_request;
            }
            if (!text.empty()) {
                recompui::open_choice_prompt(
                    "Load this save state?", text, "Load It", "Cancel",
                    [asked] {
                        load_confirmed = asked;
                        request = asked;
                        say_held("Loading: a few seconds...");
                    },
                    [] { say("Not loaded"); }, recompui::ButtonStyle::Primary, recompui::ButtonStyle::Tertiary, false);
            }
        }
        if (quit_now.exchange(false)) {
            ps5_crumb("save & quit: saved, quitting");
            blitz::checkpoint_discard_on_quit();
            ultramodern::quit();
            return;
        }
        if (quit_saving.load() && !quit_save_failed.load() && guard_now_ms() - quit_saving_ms.load() > quit_save_timeout_ms) {
            bool gave_up = false;
            {
                std::lock_guard lock{done_mutex};
                if (on_done_slot == 0) {  // still waiting: a save done later quits nothing (it's still kept for next start)
                    on_done = nullptr;
                    on_done_slot = -1;
                    gave_up = true;
                }
            }
            if (gave_up) {
                int expected = 1;  // slot 0's save, if the dispatcher never took it
                request.compare_exchange_strong(expected, 0);
                fprintf(stderr, "[savestate] quit: no save after %llu s (the game isn't ticking?)\n",
                        (unsigned long long)(quit_save_timeout_ms / 1000));
                quit_save_failed = true;
            }
        }
        if (quit_save_failed.exchange(false)) {
            quit_saving = false;
            blitz::release_status();
            ps5_crumb("save & quit: couldn't save");
            recompui::open_choice_prompt(
                "Couldn't save this game",
                "New Blitz couldn't save at this moment. Keep playing and quit again in a moment, or quit now without saving.",
                "Quit Anyway", "Keep Playing",
                [] { quit_unsaved(); }, [] {}, recompui::ButtonStyle::Danger, recompui::ButtonStyle::Tertiary, true);
        }
        // The last start's resume guard, before anything else touches quit.state (its notice once the game shows).
        static bool guard_checked = false;
        static std::string guard_notice;
        if (!guard_checked) {
            guard_checked = true;
            guard_notice = guard_startup();
            rescue_startup();  // the last start's stopped game, if any, becomes quit.state
            away_startup();    // ... and the game left for another app, if the app ended there
        }
        guard_tick();
        // The pick-up toast: its button (from the game's input), the player moving on, or its time gone.
        if (offer_open.load()) {
            if (!blitz::toast_offer_up()) {
                offer_open = false;
                if (!offer_taken.load()) {
                    // Offered once, on the first start after the quit (team, 2026-11-24): left or put away, the save goes
                    // aside (kept, not offered again). The next quit mid-game makes a new one.
                    std::error_code ec;
                    std::filesystem::path aside = state_file(0);
                    aside.replace_extension(".declined.state");
                    std::filesystem::rename(state_file(0), aside, ec);
                    std::filesystem::path txt_aside = quit_txt();
                    txt_aside.replace_extension(".declined.txt");
                    std::filesystem::rename(quit_txt(), txt_aside, ec);
                    guard_disarm("the pick-up toast went unused");
                    fprintf(stderr, "[savestate] the pick-up toast went unused: quit.state set aside, not offered again\n");
                }
            }
            else if (offer_pressed.exchange(false)) blitz::toast_offer_accept();  // offer_open goes on the next tick
            else if (offer_dismiss.exchange(false) || in_game.load()) blitz::toast_offer_close();
        }
        static bool asked = false;
        if (ask_resume_again.exchange(false)) asked = false;
        if (asked || !ultramodern::is_game_started()) return;
        // Not at the very moment the game starts but once its frames show (about a second in; 10 s at most): a PS5
        // start straight into the game hung right there with quit.state to offer (2026-11-15), its renderer starting up.
        std::atomic<uint64_t>& frames_at_start = resume_frames_at_start;
        std::atomic<uint64_t>& started_ms = resume_started_ms;
        if (frames_at_start == UINT64_MAX) {
            frames_at_start = blitz::game_frames();
            started_ms = guard_now_ms();
        }
        if (blitz::game_frames() - frames_at_start < 30 && guard_now_ms() - started_ms < 10000) return;
        asked = true;
        if (!guard_notice.empty()) {
            say(guard_notice);
            guard_notice.clear();
        }
        std::error_code ec;
        if (!std::filesystem::exists(state_file(0), ec)) {
            std::filesystem::remove(blitz::resume_mark(), ec);  // a Save & Restart's mark with nothing to pick up
            return;
        }
        blitz::ui_step("savestate prompt: quit.state's header");
        if (!file_compatible(0)) {
            // Saved by another version of the app: Resume could only fail, so don't offer it; keep the file aside.
            std::filesystem::path old = state_file(0);
            old.replace_extension(".old-version.state");
            std::filesystem::rename(state_file(0), old, ec);
            std::filesystem::remove(state_file(0).replace_extension(".txt"), ec);
            say("The game saved on quitting is from another version of the app and can't be picked up");
            return;
        }
        std::string what, tag;
        {
            std::ifstream t(quit_txt());
            std::getline(t, what);
            std::getline(t, tag);  // "rescue <time>": kept by the freeze rescue, not by Save & Quit
        }
        const bool rescued = tag.rfind("rescue", 0) == 0;
        // Save & Restart (savestate_resume_next_start): straight back into the game, as Resume would.
        if (std::filesystem::exists(blitz::resume_mark(), ec)) {
            // Only for the save it was made beside: a quit.state written after it (a later Save & Quit, when that restart
            // never happened) asks as usual.
            std::error_code tec;
            const auto mark_time = std::filesystem::last_write_time(blitz::resume_mark(), tec);
            const auto state_time = std::filesystem::last_write_time(state_file(0), tec);
            const bool fresh = !tec && state_time <= mark_time + std::chrono::seconds(5);
            std::filesystem::remove(blitz::resume_mark(), ec);
            if (!fresh) fprintf(stderr, "[savestate] Save & Restart's mark is older than this save: asking as usual\n");
            if (!rescued && fresh) {
                fprintf(stderr, "[savestate] Save & Restart: picking up %s\n", what.c_str());
                offer_taken = true;
                guard_arm(Guard::resume);
                ps5_crumb("resume: Save & Restart");
                request = 2;  // slot 0
                say_held("Picking up where you were: a few seconds...");
                return;
            }
        }
        guard_arm(Guard::offer);
        ps5_crumb("resume: offering quit.state");
        fprintf(stderr, "[savestate] offering the game saved on quitting: %s\n", what.c_str());
        if (rescued) fprintf(stderr, "[rescue] offered: %s\n", what.c_str());
        blitz::ui_step("savestate prompt: toast");
        // "ARI 7 - 0 CHI, 2nd & 7 at the 35, Q2 1:23" (describe_game): the score as the title, the moment under it.
        const size_t comma = what.find(", ");
        const std::string score = what.empty() ? std::string("Your last game") : what.substr(0, comma);
        const std::string moment = comma == std::string::npos ? std::string() : what.substr(comma + 2);
        offer_pressed = false;
        offer_dismiss = false;
        offer_taken = false;
        blitz::toast_offer(
            "Pick up your last game?", score, moment,
            rescued ? "The game stopped responding last time: it picks up from the start of that play." : "",
            "Resume", "CLEFT", offer_seconds,
            [] {
                offer_taken = true;
                guard_arm(Guard::resume);
                ps5_crumb("resume: Resume chosen");
                request = 2;  // slot 0
                say_held("Resuming your game: a few seconds...");
            });
        offer_open = true;
        blitz::ui_step("savestate prompt");
        ps5_crumb("resume: toast up");
    }
}

// For phone controllers (phone_pads.cpp): 0 menus, 1 play select, 2 a play; the side with the ball.
// Restores so far (a slot, a mark, Redo): season_coop.cpp's join watch doesn't take a load's other players for a join.
extern "C" uint32_t blitz_savestate_restores(void) { return restores.load(); }
extern "C" int blitz_play_mode(void) {
    if (!in_game.load()) return 0;
    return blitz_play_select_on_screen() ? 1 : 2;
}
extern "C" int blitz_offense_side(void) { return offense_side.load(); }
extern "C" int blitz_port_side(int port) { return port >= 0 && port < 4 ? port_side[port].load() : -1; }
// The controller a touch plays for (BLITZ DS's taps and Stylus tiles): player 1 if he's in the game, else the first who is.
// The team played a game as player 2, and every tap was refused as the other side's (2026-11-02).
extern "C" int blitz_touch_port(void) {
    for (int p = 0; p < 4; p++) {
        if (port_side[p].load() >= 0) return p;
    }
    return 0;
}

// After a load, until the game runs at speed again (the slow handhelds compile and upload for a few seconds, and quick taps
// fall between its reads meanwhile: the team, RG DS): the notice says so and stays up. 0: not warming.
static std::atomic<uint64_t> warm_from_ms{0};
static std::atomic<uint64_t> loaded_at_ms{0};
// BLITZ DS's frame-rate guard (ds_view.cpp hold_frame_rate) doesn't count these seconds: a load's stall isn't the game being
// too slow (marks and loads stepped a Surface Duo down to 2x without antialiasing, 2026-11-27).
// A save or load asked for and not done yet (the dev kit's HOLD lets the game run until it is).
extern "C" int blitz_savestate_busy(void) { return request.load() != 0 ? 1 : 0; }

extern "C" int blitz_savestate_settling(void) {
    const uint64_t t = loaded_at_ms.load();
    // Settings' hold stops the game too: not the game being slow either.
    return warm_from_ms.load() != 0 || (t != 0 && now_ms() - t < 10000) || blitz_settings_hold_settling() ? 1 : 0;
}

// op 1 saves, 2 loads, in the current slot.
extern "C" void blitz_savestate_request(int op) {
    int pending = request.load();
    if ((pending & 0xF) != 0 && (pending >> 4) == 0) return;  // Save & Quit or Resume is waiting: it goes first
    request = op | (current_slot.load() << 4);
    if (op == 2) say_held("Loading: a few seconds...");
}

// A test mark: op 1 saves, 2 loads savestates/mark-<name>.state (the live command MARK save|load <name>).
extern "C" void blitz_savestate_mark(int op, const char* name) {
    if (name == nullptr || name[0] == 0) return;
    std::string clean;
    for (const char* c = name; *c && clean.size() < 40; c++) clean += (std::isalnum((unsigned char)*c) || *c == '-' || *c == '_') ? *c : '_';
    int pending = request.load();
    if ((pending & 0xF) != 0 && (pending >> 4) == 0) return;
    const int slot = mark_slot(clean);
    set_mark_status(slot, 0);
    cancel_slot = -1;
    request = op | (slot << 4);
    fprintf(stderr, "[savestate] mark %s: %s\n", op == 1 ? "save" : "load", clean.c_str());
}

// How the mark's last save or load went: 0 not done yet (or never asked), 1 saved, 2 loaded, -1 refused or cancelled.
extern "C" int blitz_savestate_mark_status(const char* name) {
    if (name == nullptr) return -1;
    const int slot = mark_slot(name);
    std::lock_guard lock{mark_mutex};
    auto it = mark_status.find(slot);
    return it == mark_status.end() ? 0 : it->second;
}

// Drops the mark's save or load if it hasn't happened yet: the tick clears it (before any wait of its own), or it's done
// already. Settings' hold uses it so a moment it couldn't save or load in time never lands later, in the middle of play.
extern "C" void blitz_savestate_mark_cancel(const char* name) {
    if (name == nullptr) return;
    const int slot = mark_slot(name);
    int pending = request.load();
    if ((pending >> 4) != slot) return;
    cancel_slot = slot;  // the tick forgets its waiting on it too
    if (request.compare_exchange_strong(pending, 0)) {
        set_mark_status(slot, -1);
        fprintf(stderr, "[savestate] mark %s: cancelled\n", name);
    }
}

// The next or previous slot (F6, or hotkey + D-pad); a toast says what it holds.
extern "C" void blitz_savestate_slot_step(int delta) {
    int slot = ((current_slot.load() - 1 + delta) % slot_count + slot_count) % slot_count + 1;
    current_slot = slot;
    std::error_code ec;
    std::filesystem::path path = state_file(slot);
    std::string what = "empty";
    if (std::filesystem::exists(path, ec)) {
        auto ft = std::filesystem::last_write_time(path, ec);
        auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            ft - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
        std::time_t tt = std::chrono::system_clock::to_time_t(sys);
        std::tm tm = *std::localtime(&tt);
        char month[8], minute_ampm[16];
        std::strftime(month, sizeof month, "%b", &tm);
        std::strftime(minute_ampm, sizeof minute_ampm, "%M %p", &tm);
        what = "saved " + std::string(month) + " " + std::to_string(tm.tm_mday) + ", " +
               std::to_string(tm.tm_hour % 12 == 0 ? 12 : tm.tm_hour % 12) + ":" + minute_ampm;
    }
    say((slot == auto_slot ? std::string("Auto slot") : "Save slot " + std::to_string(slot)) + " (" + what + ")");
}

namespace blitz {
    extern std::atomic_bool background_hold;     // replay.cpp: the game holds at its dispatcher
    extern std::atomic_bool replay_pause_menu;   // replay.cpp: the game's pause menu is up
    void ds_press(uint16_t buttons, int reads);  // ds_view.cpp: buttons for the next few reads
}
static std::atomic_bool hold_after_save{false};  // the Auto slot first, then the hold (blitz_savestate_tick)
static std::atomic_int pause_then_save{0};       // ticks waited for the pause menu before the Auto slot (0: not waiting)

// The app going to the background (a clamshell closed, an app left on a phone). Mid-play: Start, so the game's paused when
// it's back (team), then the Auto slot once the pause menu's up (or 1.5 s on), then the game holds until it's back, so no
// plays run with nobody looking. In the menus: it holds at once. From Android's onPause (BlitzActivity, 1.4 s after an RG
// DS's lid shuts) and SDL's event (3 s later than that); the second does nothing new.
namespace blitz::recorder { void app_background(); }  // src/main/recorder.cpp
extern "C" void blitz_app_background(void) {
    if (in_background.exchange(true)) return;
    blitz::recorder::app_background();  // a clip being recorded ends here, cleanly, before the game holds
    // Between quarters a stuck game is rescued as one mid-play is (below); anything else outside a play just holds.
    const bool stuck_between_quarters = game_phase.load() == 3 && frames_away.load() >= 2.0;
    if (!in_game.load() && !stuck_between_quarters) {
        blitz::background_hold = true;
        fprintf(stderr, "[background] in the menus: the game holds\n");
        return;
    }
    // The game stuck (no frame for 2 s): the Auto slot would wait on its thread for ever, so the freeze rescue instead, here
    // and now, before the app is suspended (the team's iPhone, 2026-11-16). Not a load's stall (reading, restoring, warming up):
    // the load holds threads_mutex and has just emptied the Redo ring, so a rescue would only wait and keep nothing.
    const bool loading = (request.load() & 0xF) == 2 || blitz_savestate_settling() != 0;
    if (frames_away.load() >= 2.0 && !blitz::replay_is_open() && !loading) {
        fprintf(stderr, "[background] mid-game, the game stuck (no frame for %.0f s): the freeze rescue instead of the Auto slot\n", frames_away.load());
#if defined(__ANDROID__)
        // Android: this is the activity's onPause on its UI thread (nativeAppBackground), or SDL's event inside SDL's event-watch
        // lock, which every touch and key from that thread waits on. The rescue waits up to 2 s for threads_mutex and writes
        // 8 MB: on a thread of its own, as rescue_watch's, so Android never sees the app stop responding. Android doesn't
        // suspend the process as it pauses, as iOS does.
        try {
            std::thread(rescue_now).detach();
        } catch (...) {
            rescue_now();
        }
#else
        rescue_now();
#endif
        return;
    }
    if (loading && frames_away.load() >= 2.0) fprintf(stderr, "[background] mid-game, a state loading (no frame for %.0f s): paused, then the Auto slot, once it's in\n", frames_away.load());
    if (blitz_play_mode() == 2 && !blitz::replay_pause_menu.load()) blitz::ds_press(0x1000, 6);  // Start: the pause menu
    pause_then_save = 1;
    fprintf(stderr, "[background] mid-game: paused, then the Auto slot\n");
}

// The app is in the background (Settings' hold lets the game go, so the Auto slot can be saved).
extern "C" int blitz_app_in_background(void) { return in_background.load() ? 1 : 0; }

// The game going to the background is still on its way to the disk (main.cpp waits for it on an iPhone, which stops the app soon).
extern "C" int blitz_away_saving(void) { return away_writing.load() ? 1 : 0; }

extern "C" void blitz_app_foreground(void) {
    if (!in_background.exchange(false)) return;
    away_clear();
    away_writing = false;  // a save given up never got to say so
    back_from_background++;
    pause_then_save = 0;
    hold_after_save = false;
    blitz::background_hold = false;
}

// The live command BACKGROUND (dev_input.cpp): the app to the background and back as a phone does, on any computer. "novi":
// and no VI reaches the freeze rescue meanwhile, as an iPhone in the background runs none.
extern "C" void blitz_test_background(int on, int no_vis) {
    if (on) {
        test_no_vis = no_vis != 0;
        blitz_app_background();
    }
    else {
        blitz_app_foreground();
        test_no_vis = false;
    }
}

static int auto_save_watch(void*, SDL_Event* e) {
    if (e->type == SDL_APP_WILLENTERFOREGROUND || e->type == SDL_APP_DIDENTERFOREGROUND) blitz_app_foreground();
    else if (e->type == SDL_APP_WILLENTERBACKGROUND) blitz_app_background();
    return 0;
}

#if BLITZ_MODERN
namespace blitz {
    void coop_drop_tick(uint8_t* rdram, recomp_context* ctx);  // season_coop.cpp
    void join_watch_tick(uint8_t* rdram);
}
#endif

extern "C" void blitz_savestate_tick(uint8_t* rdram, recomp_context* ctx) {
    static const bool validate = getenv("BLITZ_SS_VALIDATE") != nullptr;
#if BLITZ_MODERN
    blitz::coop_drop_tick(rdram, ctx);  // a Co-op Season player whose controller went drops out
    blitz::join_watch_tick(rdram);      // a player who joined mid-game: logged, and told when he gets his man
#endif
    static const bool watching = [] { SDL_AddEventWatch(auto_save_watch, nullptr); return true; }();
    (void)watching;
    dispatcher_ticks++;
    int32_t phase = MEM_W(0, (gpr)(int32_t)0x802EA420);
    in_game = phase == 2;
    game_phase = phase;
    in_menus = phase == 1;
    if (phase == 2 && !step_ring.empty()) {  // kickoff: the menu steps are spent
        std::lock_guard lock{threads_mutex};
        step_ring.clear();
    }
    offense_side = MEM_W(0, (gpr)(int32_t)0x802EA47C) & 1;
    // Which controller sits in each player slot (Controller Select; -1 none): slots 1-2 are the left
    // team (side 0), 3-4 the right. Found by comparing RDRAM after different picks (NOTES.md).
    // Worked out first, so a phone's server thread never sees a half-updated table.
    int sides[4] = {-1, -1, -1, -1};
    for (int slot = 0; slot < 4; slot++) {
        int32_t port = MEM_W(0, (gpr)(int32_t)(0x802942A0 + 4 * slot));
        if (port >= 0 && port < 4) sides[port] = slot / 2;
    }
    // In a game, the side each controller really plays for, as the game's own player slots have it (the table above is
    // Controller Select's, which a Season or playoffs game skips: it keeps the last exhibition's, so the touch buttons
    // and the phones read the human as on offense while on defense). Player slot per port 0x8002AD94, human bits
    // 0x802EA418, four players 0x80283BE8: as onside_assist.cpp's side_of.
    if (phase == 2) {
        const int32_t humans = MEM_W(0, (gpr)(int32_t)0x802EA418), four = MEM_W(0, (gpr)(int32_t)0x80283BE8);
        for (int port = 0; port < 4; port++) {
            int32_t slot = MEM_W(0, (gpr)(int32_t)(0x8002AD94 + 4 * port));
            sides[port] = slot < 0 || slot > 3 || !(humans & (1 << slot)) ? -1 : four ? slot / 2 : (slot <= 1 ? slot : -1);
        }
    }
    if (phase == 2) {  // each change, once: the touch buttons' and the phones' view of who is on offense
        static int last_log = -2;
        const int key = offense_side.load() | (sides[0] + 1) << 1 | (sides[1] + 1) << 4;
        if (key != last_log) {
            last_log = key;
            fprintf(stderr, "[side] offense %d, controller 1 plays side %d, controller 2 side %d\n", offense_side.load(), sides[0], sides[1]);
        }
    }
    for (int port = 0; port < 4; port++) port_side[port] = sides[port];
    int req = request.load();
    if (req == 0 && hold_after_save.exchange(false)) blitz::background_hold = true;  // the Auto slot's done: now hold
    // Warmed up after a load: at speed again (or 45 s on), the notice goes.
    if (uint64_t t0 = warm_from_ms.load(); t0 != 0 && now_ms() - t0 > 1500 && (blitz::fps_last_second() >= 20.0f || now_ms() - t0 > 45000)) {
        warm_from_ms = 0;
        blitz::release_status();
        say("Ready");
    }
    // Gone to the background mid-game: the pause menu first (it was pressed for), then the Auto slot.
    if (int w = pause_then_save.load(); w > 0) {
        if (blitz::replay_pause_menu.load() || w >= 45) {
            pause_then_save = 0;
            int expected = 0;
            if (request.compare_exchange_strong(expected, 1 | (auto_slot << 4))) {
                away_writing = true;
                fprintf(stderr, "[savestate] to the background mid-game: the Auto slot\n");
            }
            hold_after_save = true;  // once the save's done or given up (the request clears)
        }
        else pause_then_save = w + 1;
        req = request.load();
    }
    // A mark's request cancelled (blitz_savestate_mark_cancel): its waiting is forgotten, and it's dropped if it's still here.
    if (int cancelled = cancel_slot.exchange(-1); cancelled >= 0) {
        waited = 0;
        wait_tally.clear();
        if ((req >> 4) == cancelled && (req & 0xF) != 0) {
            int expected = req;
            if (request.compare_exchange_strong(expected, 0)) set_mark_status(cancelled, -1);
            req = request.load();
        }
    }
    int op = req & 0xF, slot = req >> 4;
    // Clears the request handled here only: one made meanwhile (e.g. Save & Quit) stays for the next tick.
    auto clear_request = [&] {
        int expected = req;
        request.compare_exchange_strong(expected, 0);
    };
    if (!validate && op == 0 && !redo_capture.load() && !redo_request.load() && !step_capture.load()) return;
    int32_t self = ultramodern::this_thread();
    std::lock_guard lock{threads_mutex};
    Refusal r = quiescent(rdram, self, validate ? &stats.fresh : nullptr);

    if (op != 0) {
        std::string why = r == ok ? "" : refusal_names[r];
        if (op == 2 && !(snap.valid && snap.slot == slot)) {  // not the one in memory: its file
            Snapshot loaded;
            std::string err = read_file(loaded, slot);
            if (!err.empty()) {
                blitz::release_status();
                say(err);
                clear_request();
                if (slot == 0) guard_failed = true;  // nothing restored: the resume guard comes off (guard_tick)
                finish(false, slot);
                return;
            }
            loaded.slot = slot;
            snap = std::move(loaded);
        }
        if (op == 2) {  // a module may refuse (e.g. another Season Mode); that is final, not a wait
            for (const auto& m : blitz::state_modules()) {
                for (const auto& [name, blob] : snap.modules) {
                    std::string err = name == m.name && m.check ? m.check(blob) : "";
                    if (!err.empty() && err[0] == '?') {  // a question: asked first (savestate_startup_prompt), unless answered
                        const int asked = 2 | (slot << 4);
                        if (slot == 0 || slot >= 100 || load_confirmed.exchange(0) == asked) continue;  // the quit save, test marks
                        blitz::release_status();
                        clear_request();
                        waited = 0;
                        wait_tally.clear();
                        {
                            std::lock_guard qlock{question_mutex};
                            question_text = err.substr(1);
                            question_request = asked;
                        }
                        finish(false, slot);
                        return;
                    }
                    if (!err.empty()) {
                        blitz::release_status();
                        say(err);
                        clear_request();
                        waited = 0;
                        wait_tally.clear();
                        if (slot == 0) guard_failed = true;
                        finish(false, slot);
                        return;
                    }
                }
            }
        }
        if (r == ok && op == 2 && !fixed_match(rdram, self, snap, why)) r = fixed_not_waiting;
        if (r == ok) {
            if (op == 1) {
                take_snapshot(rdram, ctx, self);
                snap.slot = slot;
                set_mark_status(slot, 1);
                if (memory_mark(slot)) finish(true, slot);  // kept in memory only (Settings' hold)
                else std::thread([copy = snap, slot] {
                    std::string n = slot_name(slot);
                    bool written = write_file(copy, slot);
                    if (slot == 0 && written) {
                        std::ofstream(state_file(0).replace_extension(".txt")) << describe_game(copy) << "\n";
                        ps5_crumb("save & quit: quit.state written");
                    }
                    else say(written ? n + ": state saved" : n + ": state saved, but not to a file");
                    if (slot == auto_slot && away_writing.load()) {
                        if (written) away_keep(describe_game(copy));
                        away_writing = false;
                    }
                    finish(written, slot);
                }).detach();
            }
            else {
                if (slot == 0) ps5_crumb("resume: restoring");
                restore_snapshot(rdram, ctx, self, snap);
                blitz_heap_check(rdram, "a state load");  // replay.cpp: the default heap as loaded
                set_mark_status(slot, 2);
                const bool same_game = memory_mark(slot);  // Settings' hold: this game, a moment ago
                if (!same_game) redo_ring.clear();  // another moment, maybe another game
                if (slot == 0) {  // the game saved on quitting: used up, once its frames show (guard_tick)
                    ps5_crumb("resume: restored");
                    std::error_code ec;
                    const std::filesystem::path resuming = with_suffix(state_file(0), ".resuming");
                    std::filesystem::remove(resuming, ec);
                    std::filesystem::rename(state_file(0), resuming, ec);
                    if (ec) std::filesystem::remove(state_file(0), ec);
                    std::filesystem::remove(state_file(0).replace_extension(".txt"), ec);
                    guard_restored = true;
                    snap.valid = false;
                    snap = Snapshot{};  // its 8 MB RDRAM copy too: nothing loads it again
                    say_held("Game resumed: warming up, controls may lag for a moment");
                }
                else if (!same_game) say_held(slot_name(slot) + ": state loaded, warming up for a moment");
                if (!same_game) warm_from_ms = now_ms();  // Settings' hold redraws behind the menu: no notice
                loaded_at_ms = now_ms();
                finish(true, slot);
            }
            if (waited > 0) fprintf(stderr, "[savestate]   (after waiting %d ticks%s%s)\n", waited, waited > 60 ? ": " : "", waited > 60 ? tally_text().c_str() : "");
            clear_request();
            waited = 0;
            wait_tally.clear();
        }
        else if (++wait_tally[why], ++waited >= (op == 2 ? load_wait_ticks() : r == season_screen ? 20 : 600)) {
            fprintf(stderr, "[savestate] gave up %s after %d ticks: %s (%s)\n", op == 1 ? "saving" : "loading", waited, why.c_str(), tally_text().c_str());
            wait_tally.clear();
            if (op == 2 && slot == 0) ask_resume_again = true;  // quit.state is still there
            bool waiting;
            {
                std::lock_guard lock{done_mutex};
                waiting = (bool)on_done;
            }
            blitz::release_status();
            if (!waiting && r == season_screen && op == 1) say("Season screens can't be saved: save once the game starts");
            else if (!waiting) say(std::string(op == 1 ? "Can't save a state here" : "Can't load the state here") + " (" + why + ")");
            clear_request();
            waited = 0;
            if (op == 2 && slot == 0) guard_failed = true;
            finish(false, slot);
        }
    }

    // Menu steps: a snapshot for the A press waiting on it; Redo in the menus goes back one.
    if (op == 0 && step_capture.load()) {
        if (r == ok) {
            const uint64_t screen = screen_signature(rdram);
            if (!step_ring.empty() && step_ring.back().screen == screen) {
                static int said = 0;  // a press the game didn't take: no second copy of the same screen
                if (said++ < 10) fprintf(stderr, "[savestate] menu step: the screen of step %zu still, none kept\n", step_ring.size());
            }
            else {
                const int64_t t0 = steady_ms();
                step_ring.push_back(pack_step(make_snapshot(rdram, ctx, self), screen));
                while (step_ring.size() > step_keep) step_ring.pop_front();
                fprintf(stderr, "[savestate] menu step %zu kept (%zu KB, %lld ms)\n", step_ring.size(),
                        (step_ring.back().packed.empty() ? rdram_size : step_ring.back().packed.size()) / 1024, (long long)(steady_ms() - t0));
            }
            step_capture = false;
            step_wait = 0;
        }
        else if (++step_wait >= 15) {  // the press goes through anyway (blitz_menu_step_input)
            fprintf(stderr, "[savestate] menu step: no snapshot (%s)\n", refusal_names[r]);
            step_capture = false;
            step_wait = 0;
        }
    }
    // Redo Play (after any save/load request above).
    if (op == 0 && redo_request.load() && MEM_W(0, (gpr)(int32_t)0x802EA420) == 1) {
        if (step_ring.empty()) {
            say("Nothing to go back to");
            redo_request = false;
        }
        else {
            std::string why = r == ok ? "" : refusal_names[r];
            if (r == ok && !fixed_match(rdram, self, step_ring.back().snap, why)) r = fixed_not_waiting;
            if (r == ok && !unpack_step(step_ring.back())) {  // can't happen; if it did, the step is no use to anyone
                fprintf(stderr, "[savestate] menu step %zu wouldn't unpack: dropped\n", step_ring.size());
                step_ring.pop_back();
                say("Can't go back here");
                redo_request = false;
                redo_wait = 0;
            }
            else if (r == ok) {
                restore_snapshot(rdram, ctx, self, step_ring.back().snap);
                blitz_heap_check(rdram, "a menu step back");
                step_ring.pop_back();
                step_capture = false;
                step_restores++;
                step_restored_ms = steady_ms();
                say("Back a step");
                redo_request = false;
                redo_wait = 0;
            }
            else if (++redo_wait >= 600) {
                say("Can't go back here (" + why + ")");
                redo_request = false;
                redo_wait = 0;
            }
        }
    }
    else if (op == 0 && redo_request.load() && MEM_W(0, (gpr)(int32_t)0x802EA420) != 2) {
        say("Redo Play works during a game");
        redo_request = false;
    }
    else if (op == 0 && redo_request.load()) {
        bool on_select = blitz_play_select_on_screen() != 0;
        bool select_seen = blitz_play_select_draws() != select_draws_at_newest;
        size_t n = redo_ring.size();
        // At (or before) play select with no play run since the newest snapshot: the play before.
        size_t back = (!play_ended_since && (on_select || !select_seen)) ? 2 : 1;
        if (n < back) {
            say(n == 0 ? "Nothing to redo yet" : "No earlier play to redo");
            redo_request = false;
        }
        else {
            const Snapshot& target = redo_ring[n - back];
            std::string why = r == ok ? "" : refusal_names[r];
            if (r == ok && !fixed_match(rdram, self, target, why)) r = fixed_not_waiting;
            if (r == ok) {
                restore_snapshot(rdram, ctx, self, target);
                blitz_heap_check(rdram, "a Redo");
                std::string what = describe_play(target);
                redo_ring.resize(n - back + 1);  // the plays after it are undone
                play_ended_since = false;
                select_draws_at_newest = blitz_play_select_draws();
                redo_capture = false;
                say("Redo: " + what);
                redo_request = false;
                redo_wait = 0;
            }
            else if (++redo_wait >= 600) {
                say("Can't redo here (" + why + ")");
                redo_request = false;
                redo_wait = 0;
            }
        }
    }
    else if (op == 0 && redo_capture.load()) {
        if (r == ok) {
            // Timed (2026-11-28: the team's iPhone hitched at play starts with Redo and 2x MSAA both on, smooth with either off).
            const auto snap_t0 = std::chrono::steady_clock::now();
            redo_ring.push_back(make_snapshot(rdram, ctx, self));
            const auto snap_t1 = std::chrono::steady_clock::now();
            while (redo_ring.size() > redo_keep_n()) redo_ring.pop_front();
            const auto snap_t2 = std::chrono::steady_clock::now();
            size_t snap_bytes = redo_ring.back().rdram.size();
            for (const auto& m : redo_ring.back().modules) snap_bytes += m.second.size();
            snap_bytes += (redo_ring.back().processes.size() + redo_ring.back().fixed.size() + 1) * sizeof(ThreadImage);
            fprintf(stderr, "[savestate] redo snapshot %zu: %s (%.1f ms, %zu KB; dropping old %.1f ms)\n", redo_ring.size(), describe_play(redo_ring.back()).c_str(),
                    std::chrono::duration<double, std::milli>(snap_t1 - snap_t0).count(), snap_bytes / 1024,
                    std::chrono::duration<double, std::milli>(snap_t2 - snap_t1).count());
            play_ended_since = false;
            select_draws_at_newest = blitz_play_select_draws();
            redo_capture = false;
            capture_wait = 0;
        }
        else if (++capture_wait >= 300) {
            fprintf(stderr, "[savestate] redo: no snapshot at this play (%s)\n", refusal_names[r]);
            redo_capture = false;
            capture_wait = 0;
        }
    }

    if (!validate) return;
    stats.frames++;
    stats.refused[r]++;
    if (r == ok) stats.quiescent++;
    if (stats.frames % 600 == 0) {
        fprintf(stderr, "[savestate] %llu frames: snapshot possible on %llu (%.0f%%); never-started processes seen %llu\n",
                (unsigned long long)stats.frames, (unsigned long long)stats.quiescent,
                100.0 * stats.quiescent / stats.frames, (unsigned long long)stats.fresh);
        for (int i = 1; i < refusal_count; i++) {
            if (stats.refused[i]) fprintf(stderr, "[savestate]   %s: %llu\n", refusal_names[i], (unsigned long long)stats.refused[i]);
        }
    }
}

#else

extern "C" void blitz_ss_note_stop(uint8_t*, int32_t) {}
extern "C" void blitz_ss_note_start(int32_t) {}
extern "C" void blitz_ss_note_destroy(int32_t) {}
extern "C" void blitz_thread_created(uint8_t*, recomp_context*) {}
extern "C" void blitz_savestate_request(int) {}  // F5/F7, R3 combos and the phone menu do nothing in a SAVESTATES=0 build
extern "C" void blitz_savestate_slot_step(int) {}
extern "C" void blitz_savestate_mark(int, const char*) {}
extern "C" int blitz_savestate_settling(void) { return 0; }
extern "C" int blitz_savestate_mark_status(const char*) { return -1; }  // no marks: Settings' hold doesn't redraw
extern "C" int blitz_app_in_background(void) { return 0; }
extern "C" int blitz_away_saving(void) { return 0; }
extern "C" void blitz_test_background(int, int) {}
extern "C" void blitz_savestate_mark_cancel(const char*) {}
extern "C" int blitz_savestate_busy(void) { return 0; }
extern "C" void blitz_redo_play_top(uint8_t*) {}
extern "C" void blitz_redo_play_ended(uint8_t*) {}
extern "C" void blitz_redo_clear() {}
extern "C" void blitz_redo_request() {}
extern "C" void blitz_menu_step_input(int, uint16_t*) {}
extern "C" void blitz_team_select_frame() {}
extern "C" int blitz_play_mode(void) { return 0; }
extern "C" uint32_t blitz_savestate_restores(void) { return 0; }
extern "C" int blitz_offense_side(void) { return 0; }
extern "C" int blitz_port_side(int) { return -1; }
extern "C" int blitz_touch_port(void) { return 0; }
namespace blitz {
    bool savestate_quit_prompt() { return false; }
    void savestate_startup_prompt() {}
    void rescue_watch(double) {}  // no snapshots, no freeze rescue
    bool savestate_save_then(std::function<void(bool)>) { return false; }
    void savestate_resume_next_start() {}  // Save & Restart: never reached (save_then fails), but config.cpp links it
}
extern "C" void blitz_savestate_tick(uint8_t*, recomp_context*) {}

#endif
