// Scripted controller input for development: BLITZ_INPUT presses buttons on controller 1 at
// set times, on top of real input. Lets runs be reproduced without anyone at the keyboard.
//
//   BLITZ_INPUT="12 START 0.15; 15 A 0.15; 18 DOWN 0.3; 20 STICK 0,-1 0.5"
//
// Each event: <seconds since the game started> <what> [hold seconds, default 0.15].
// <what> is one or more of A B Z START L R UP DOWN LEFT RIGHT CUP CDOWN CLEFT CRIGHT joined with
// '+', or STICK x,y (each -1..1). Events may overlap. A "P2:" .. "P4:" prefix (P2:A, P3:STICK 1,0)
// presses on that player's controller instead: a virtual one (BLITZ_VIRTUAL_PADS, controllers.cpp).
//
// Live control: with BLITZ_INPUT_LIVE=<file>, lines appended to that file while the game runs are
// pressed as soon as they are read: "<what> [hold seconds]" (no time). tools/live.sh drives it.
// More live commands: "GFX key=value ..." changes a graphics option for this session only
// (ar=Original|Expand, hr=Original|Clamp16x9|Full, rr=Original|Display|Manual, rr_manual=N, res=Original|2x|Auto, msaa=None|2|4, dsmax=N),
// "DUMP" writes an RDRAM dump (see BLITZ_DUMP_RDRAM_AT), "PAD -2" / "PAD +2" unplugs / plugs in
// virtual controller 2 (BLITZ_VIRTUAL_PADS), "RESTART" does what Settings → Restart does, and "HANG [seconds]" stops the
// game's thread at its next controller read, for good or for that long (the freeze rescue's tests, savestate.cpp).
// "SHOT" takes a screenshot as F12 does (capture.cpp). "PASSDUMP <count> <dir>" writes the next count passes RT64 shows, its
// in-between frames included, as PPMs (rt64_blitz_record.cpp; for checking interpolation frame by frame, docs/ENHANCEMENTS.md item 9).
// "RECORD start|stop|status|pause|resume|mute|unmute|camoff|camon|discard|hold|settings|back" runs the hidden in-game recorder (recorder.cpp, docs/RECORDER.md).
// On a PS5 the live file is /data/blitzrecomp/live.txt, if it's there when the title starts (lines appended over FTP).
#include "blitz_platform.h"
#include <atomic>
extern "C" void blitz_hitch_log_set(int on);  // dev_monitor.cpp: HITCH
extern "C" volatile int blitz_bottom_trim;  // lib/rt64 rt64_vi_renderer.cpp: RT64 bottom
extern "C" volatile int blitz_one_res_max;  // lib/rt64 rt64_workload_queue.cpp: GFX onemax
extern "C" volatile int blitz_ds_res_max;  // lib/rt64 rt64_workload_queue.cpp: GFX dsmax
extern "C" void blitz_savestate_mark(int op, const char* name);  // savestate.cpp: MARK
extern "C" void blitz_checkpoint_test_clock(uint32_t clock);     // checkpoint.cpp: CLOCK
extern "C" void blitz_ot_test_period(int n);                    // house_rules.cpp: OTPERIOD
extern "C" void blitz_ot_test_try(void);                        // house_rules.cpp: OTTRY
extern "C" void blitz_board_flip(int end);  // board_digits.cpp: BOARD
extern "C" int blitz_savestate_busy(void);    // savestate.cpp: HOLD
extern "C" void blitz_savestate_quiet(int on);
#include <chrono>
#include <filesystem>
#ifdef __ANDROID__
#include <sched.h>
extern "C" void blitz_thread_care(int mode);  // thread_care.cpp: CARE
#endif
#include "SDL2/SDL.h"

#include "blockingconcurrentqueue.h"
#include "ultramodern/ultramodern.hpp"
#include <fstream>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "recomp.h"
#include "recorder.h"
#include "blitz_media.h"  // RECORD settings / back: the recorder pill's Settings trip
#include "recompinput/profiles.h"
#include "recompui/recompui.h"
#include "ultramodern/config.hpp"

extern "C" void blitz_savestate_request(int op);  // savestate.cpp
extern "C" void blitz_menu_step_input(int port, uint16_t* buttons);
extern "C" void blitz_replay_input(int port, uint16_t* buttons, float* x, float* y);  // replay.cpp
extern "C" void blitz_rt64_idle_work(int on);         // rt64_workload_queue.cpp
extern "C" void blitz_rt64_fit_width(int on);         // rt64_workload_queue.cpp
extern "C" void plume_lean_passes(int on);               // plume_metal.cpp, plume_vulkan.cpp
#ifdef __APPLE__
extern "C" void blitz_plume_print_memory();              // plume_metal.cpp
#endif
extern std::atomic<int> blitz_gfx_wait_ms;            // ultramodern's events.cpp
extern "C" volatile int blitz_main_loop_ms;           // librecomp's recomp.cpp
extern "C" void blitz_rt64_render_to_ram(int mode);  // rt64_raster_shader_cache.cpp
extern "C" void blitz_rt64_uploads_early(int on);    // rt64_texture_cache.cpp
extern "C" void blitz_test_background(int on, int no_vis);  // savestate.cpp
extern "C" void blitz_rt64_fast_filter(int mode);     // rt64_framebuffer_renderer.cpp (BLITZ_FAST_FILTER)
extern "C" void blitz_rt64_present_skip(int rule);    // rt64_present_queue.cpp (BLITZ_PRESENT_SKIP)
extern "C" void blitz_rt64_picture_first(int on);     // rt64_present_queue.cpp (BLITZ_DS_PICTURE_FIRST)
extern "C" void blitz_rt64_ui_every(int every);       // rt64_present_queue.cpp (BLITZ_DS_UI_EVERY)
extern "C" void blitz_rt64_pass_dump(int count, const char* dir, uint32_t max_edge);  // rt64_blitz_record.cpp: PASSDUMP

#include <cstring>
extern "C" int blitz_play_mode(void);  // savestate.cpp: the input trace says which screen
extern "C" void blitz_ps_sleep_set(int skip);  // dev_monitor.cpp: the hitch hunt
extern "C" void blitz_rt64_flush_textures();    // RT64 (platform/rt64-patches/0047)

namespace blitz {
    void onside_touch_toggle(int touch_port);   // onside_assist.cpp (the live command ONSIDE: the touch pill's tap)
    void ds_tap(int screen, float x, float y);  // ds_view.cpp
    void replay_open();                         // replay_screen.cpp (the live command REPLAY)
    void replay_close();
    void replay_save();
    void send_to_ps5(const std::string& ip, bool beta);  // device_send.cpp (the live command SEND)
    void send_to_iphone();
    void send_to_android();
    void save_iphone_ipa();
}  // savestate.cpp: menu steps (Redo goes back)

namespace blitz {
    uint8_t* monitor_rdram();  // dev_monitor.cpp
    void dev_dump_rdram();  // dev_monitor.cpp
    void request_restart();  // main.cpp
    void leave_to_main_menu();  // main.cpp
    void request_blitz_party();
    void hints_preview(const std::string& id);  // hints.cpp
    void export_rom_now_dev();                   // export_rom.cpp
    void export_screen_dev();                    // export_rom.cpp
    void request_window_size(int w, int h, bool centre = false);  // main.cpp (the window is the main thread's)
    void port_layout_set(int port, int v);  // controllers.cpp: PADLAYOUT
    void ds_stack_request(int width);  // ds_view.cpp: DSSTACK, done on the main thread
    void release_status();  // notices.cpp: the held toast goes
    void dev_set_option(const std::string& tab, const std::string& option, const std::string& value);  // controllers.cpp
    void dev_virtual_pad(bool attach, int number);  // controllers.cpp
    void dev_open_menu(const std::string& tab);
    void roster_room_open();  // roster_room.cpp (Modern; Classic has a stub)
    void tall_set(const std::string& name, float value);  // tall_view.cpp
    void play_art_live(const std::string& args);          // play_art.cpp
    void autopilot_live(const std::string& args);         // autopilot.cpp
    void playoff_live(const std::string& args);           // playoff.cpp
    void playoff_champion_live(const std::string& args);  // playoff_champion.cpp
    void pregame_live_play();                              // season_pregame.cpp
    void autopilot_input_first(int port, uint16_t* buttons, float* x, float* y);
    void autopilot_input_last(int port, uint16_t* buttons, float* x, float* y);
}

namespace {
    struct InputEvent {
        double start, end;
        int port = 0;
        uint16_t buttons = 0;
        std::optional<std::pair<float, float>> stick;
    };

    std::vector<InputEvent> events;
    std::mutex events_mutex;
    std::once_flag parsed;
    std::chrono::steady_clock::time_point game_start = std::chrono::steady_clock::now();
    bool started = false;
    // The live file: BLITZ_INPUT_LIVE, or on a PS5 (a title has no environment) /data/blitzrecomp/live.txt when it's
    // there at start: copied there over FTP for a remote test, read from its end, and absent (nothing read) otherwise.
#if defined(__PROSPERO__)
    constexpr const char* ps5_live_file = BLITZ_PS5_DATA "/live.txt";
#endif
    const char* live_path() {
        static const char* path = []() -> const char* {
            if (const char* e = getenv("BLITZ_INPUT_LIVE")) return e;
#if defined(__PROSPERO__)
            std::error_code ec;
            if (std::filesystem::is_regular_file(ps5_live_file, ec)) return ps5_live_file;
#endif
            return nullptr;
        }();
        return path;
    }

    // live.sh (BLITZ_INPUT_LIVE): presses as they're typed, from launch, so the virtual pads can drive the launcher
    // and its prompts (Blitz Builder) too; a script's times stay relative to the game's start.
    const bool live_mode = live_path() != nullptr;

    uint16_t button_mask(const std::string& name) {
        static const std::pair<const char*, uint16_t> table[] = {
            {"A", 0x8000}, {"B", 0x4000}, {"Z", 0x2000}, {"START", 0x1000},
            {"UP", 0x0800}, {"DOWN", 0x0400}, {"LEFT", 0x0200}, {"RIGHT", 0x0100},
            {"L", 0x0020}, {"R", 0x0010},
            {"R3", 0x0080}, {"R1", 0x0040},  // unused N64 bits: virtual pads only (right stick click, right shoulder)
            // Impossible pairs of C buttons (right stick left+right, up+down): a virtual pad's Select and Guide (controllers.cpp).
            {"SELECT", 0x0003}, {"GUIDE", 0x000C},
            {"CUP", 0x0008}, {"CDOWN", 0x0004}, {"CLEFT", 0x0002}, {"CRIGHT", 0x0001},
        };
        for (auto& [n, m] : table) {
            if (name == n) {
                return m;
            }
        }
        fprintf(stderr, "[input] unknown button '%s'\n", name.c_str());
        return 0;
    }

    // The live command HANG (tests only): the game's thread held at its next controller read (0: not asked, -1: for good).
    std::atomic<int64_t> hang_until_ms{0};
    int64_t steady_ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    // The live command HOLD (the dev kit): one moment kept on screen to tune against. "HOLD on [frames]" saves it (the mark
    // "hold") and the game freezes that many frames later; "HOLD refresh" loads it again, runs the same frames with whatever
    // changed (dials, graphics, a setting) and freezes again; "HOLD off" lets the game go. Its save-state toasts stay quiet.
    std::atomic<bool> hold_on{false};
    std::atomic<int> hold_frames{6}, hold_left{0};
    // (savestate.cpp's freeze rescue doesn't count a held game as stuck.)
    void dev_hold(int port) {  // at each controller read; port 0's are the frames counted
        if (!hold_on.load()) return;
        if (blitz_savestate_busy()) return;  // the save or load happens at the game's next safe moment: let it run to it
        if (hold_left.load() > 0) {
            if (port == 0) hold_left--;
            return;
        }
        static bool said = false;
        if (!said) fprintf(stderr, "[dev] HOLD: frozen\n");
        said = true;
        while (hold_on.load() && hold_left.load() == 0) std::this_thread::sleep_for(std::chrono::milliseconds(15));
        said = false;
    }
    void dev_hang(int port) {
        dev_hold(port);
        const int64_t until = hang_until_ms.exchange(0);
        if (until == 0) return;
        fprintf(stderr, "[dev] HANG: the game's thread stops at this controller read%s\n", until < 0 ? ", for good" : "");
        while (until < 0 || steady_ms() < until) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        fprintf(stderr, "[dev] HANG over: the game's thread runs again\n");
    }

    double seconds_since_start() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - game_start).count();
    }

    // "<what> [hold]" read from ss, starting at time t.
    bool parse_event(std::stringstream& ss, double t, InputEvent& ev) {
        std::string what;
        if (!(ss >> what)) {
            return false;
        }
        ev = InputEvent{t, t + 0.15};
        if (what.size() > 3 && what[0] == 'P' && what[1] >= '1' && what[1] <= '4' && what[2] == ':') {
            ev.port = what[1] - '1';
            what = what.substr(3);
        }
        if (what == "STICK") {
            std::string xy;
            ss >> xy;
            float x = 0, y = 0;
            sscanf(xy.c_str(), "%f,%f", &x, &y);
            ev.stick = std::make_pair(x, y);
        }
        else {
            std::stringstream names{what};
            std::string b;
            while (std::getline(names, b, '+')) {
                ev.buttons |= button_mask(b);
            }
        }
        double hold;
        if (ss >> hold) {
            ev.end = t + hold;
        }
        return true;
    }

    // Live "GFX" command: change a graphics option in this session (graphics.json is not touched).
    void set_graphics_option(const std::string& key, const std::string& value) {
        using namespace ultramodern::renderer;
        GraphicsConfig cfg = get_graphics_config();
        if (key == "ar") {
            cfg.ar_option = value == "Original" ? AspectRatio::Original : value == "Manual" || value == "16:9" ? AspectRatio::Manual : AspectRatio::Expand;
        }
        else if (key == "hr") {
            cfg.hr_option = value == "Original" ? HUDRatioMode::Original : value == "Full" ? HUDRatioMode::Full : HUDRatioMode::Clamp16x9;
        }
        else if (key == "rr") {
            cfg.rr_option = value == "Original" ? RefreshRate::Original : value == "Manual" ? RefreshRate::Manual : RefreshRate::Display;
        }
        else if (key == "rr_manual") {
            cfg.rr_manual_value = atoi(value.c_str());
        }
        // res=Original|2x|Auto, msaa=None|2|4: for finding a device's best on the spot (the Surface Duo's two screens).
        else if (key == "res") {
            cfg.res_option = value == "Original" ? Resolution::Original : value == "2x" ? Resolution::Original2x : Resolution::Auto;
        }
        else if (key == "onemax") {  // the most over one screen, Auto only: 3 is 720 lines; 0: no limit
            blitz_one_res_max = atoi(value.c_str());
            fprintf(stderr, "[dev] gfx onemax=%d\n", blitz_one_res_max);
            return;
        }
        else if (key == "dsmax") {  // the tall picture's most over two screens, Auto only (rt64_workload_queue.cpp); 0: no limit
            blitz_ds_res_max = atoi(value.c_str());
            fprintf(stderr, "[dev] gfx dsmax=%d\n", blitz_ds_res_max);
            return;
        }
        else if (key == "msaa") {
            cfg.msaa_option = value == "4" ? Antialiasing::MSAA4X : value == "2" ? Antialiasing::MSAA2X : Antialiasing::None;
        }
        else {
            fprintf(stderr, "[dev] unknown gfx key '%s'\n", key.c_str());
            return;
        }
        set_graphics_config(cfg);
        fprintf(stderr, "[dev] gfx %s=%s\n", key.c_str(), value.c_str());
    }

    // Commands other than button presses; true if the line was one.
    bool live_command(const std::string& line) {
        std::stringstream ss{line};
        std::string word;
        ss >> word;
        if (word == "ROSTERROOM") {  // as Settings → Season → Roster Room
            blitz::roster_room_open();
            return true;
        }
        if (word == "SHOT") {  // as F12 or hotkey + ×: a screenshot of the game's picture (capture.cpp; BLITZ_SHOTS_DIR=<dir> for tests)
            blitz::capture_screenshot();
            return true;
        }
        if (word == "PASSDUMP") {  // "PASSDUMP 240 <dir> [edge]": the next 240 passes RT64 shows, its in-between frames included, as PPMs in <dir>
            int count = 0;
            unsigned edge = 0;  // the pictures' longer side (default 960)
            std::string dir;
            ss >> count >> dir >> edge;
            std::error_code ec;
            if (!dir.empty()) std::filesystem::create_directories(dir, ec);
            blitz_rt64_pass_dump(count, dir.empty() ? "." : dir.c_str(), edge);
            return true;
        }
        if (word == "DUMP") {
            blitz::dev_dump_rdram();
            return true;
        }
        if (word == "HANG") {  // "HANG": the game's thread stops at its next controller read, for good; "HANG 8": for 8 s (the freeze rescue)
            double secs = 0;
            ss >> secs;
            hang_until_ms = secs > 0 ? steady_ms() + (int64_t)(secs * 1000) : -1;
            return true;
        }
        if (word == "BACKGROUND") {  // "BACKGROUND on [novi]", "BACKGROUND off": the app away and back as a phone's is (the freeze rescue)
            std::string how, vis;
            ss >> how >> vis;
            blitz_test_background(how == "on" ? 1 : 0, vis == "novi" ? 1 : 0);
            return true;
        }
        if (word == "KEY") {  // "KEY Return", "KEY Down", "KEY Backspace": an app menu's key (SDL's names), as a remote can't touch
            std::string name;
            ss >> name;
            SDL_Scancode sc = SDL_GetScancodeFromName(name.c_str());
            if (sc == SDL_SCANCODE_UNKNOWN) {
                fprintf(stderr, "[input] unknown key '%s'\n", name.c_str());
                return true;
            }
            for (Uint32 type : {SDL_KEYDOWN, SDL_KEYUP}) {
                SDL_Event e{};
                e.type = type;
                e.key.state = type == SDL_KEYDOWN ? SDL_PRESSED : SDL_RELEASED;
                e.key.keysym.scancode = sc;
                e.key.keysym.sym = SDL_GetKeyFromScancode(sc);
                SDL_PushEvent(&e);
            }
            return true;
        }
#ifdef __ANDROID__
        if (word == "CARE") {  // "CARE 3": how the threads that make a frame are treated (thread_care.h's bits; 0: as any other)
            int mode = 3;
            ss >> mode;
            blitz_thread_care(mode);
            return true;
        }
        if (word == "CPUS") {  // "CPUS 0x0F": the game on those cores only, standing in for a weaker chip; "CPUS 0xFF": all again
            std::string m;
            ss >> m;
            unsigned long mask = std::stoul(m, nullptr, 0);
            cpu_set_t set;
            CPU_ZERO(&set);
            for (int c = 0; c < 32; c++) if (mask & (1ul << c)) CPU_SET(c, &set);
            int done = 0, failed = 0;
            std::error_code ec;
            for (const auto& t : std::filesystem::directory_iterator("/proc/self/task", ec)) {
                if (sched_setaffinity((pid_t)atoi(t.path().filename().c_str()), sizeof(set), &set) == 0) done++;
                else failed++;
            }
            fprintf(stderr, "[dev] cpus %lx: %d threads, %d failed; max MHz:", mask, done, failed);
            for (int c = 0; c < 8; c++) {
                std::ifstream f{"/sys/devices/system/cpu/cpu" + std::to_string(c) + "/cpufreq/cpuinfo_max_freq"};
                long khz = 0;
                f >> khz;
                fprintf(stderr, " %ld", khz / 1000);
            }
            fprintf(stderr, "\n");
            return true;
        }
#endif
        if (word == "GFXWAIT") {  // "GFXWAIT 1": how long the graphics thread waits for work before it looks whether to quit (ms)
            int ms = 20;
            ss >> ms;
            blitz_gfx_wait_ms = std::max(1, ms);
            return true;
        }
        if (word == "HITCH") {  // "HITCH 1": the hitch hunt's [gap] [mark] [draw] lines, this session (dev_monitor.cpp)
            int on = 1;
            ss >> on;
            blitz_hitch_log_set(on);
            return true;
        }
        if (word == "RT64") {  // "RT64 ram 0": the second drawing of each frame, into the N64's RAM (0 when read, 1 always, 2 never)
            std::string what;  // "RT64 filter 1": BLITZ_FAST_FILTER for this run (0 exact, 1 one bilinear fetch, 2 not on rectangles)
            int on = 1;
            ss >> what >> on;
            if (what == "passes") plume_lean_passes(on);         // "RT64 passes 0": render passes as they were (BLITZ_LEAN_PASSES)
#ifdef __APPLE__
            if (what == "mem") blitz_plume_print_memory();       // "RT64 mem 0": what the GPU's memory goes to (with BLITZ_MEM_LEDGER=1)
#endif
            if (what == "ram") blitz_rt64_render_to_ram(on);
            if (what == "uploads") blitz_rt64_uploads_early(on);  // "RT64 uploads 0": the gfx thread waits for the GPU to have new textures (BLITZ_UPLOAD_EARLY)
            if (what == "filter") blitz_rt64_fast_filter(on);
            if (what == "skip") blitz_rt64_present_skip(on);
            if (what == "idle") blitz_rt64_idle_work(on);        // "RT64 idle 1": work of no use that keeps the GPU's clock up (BLITZ_IDLE_WORK)
            if (what == "fit") blitz_rt64_fit_width(on);         // "RT64 fit 0": the width drawn at the height's scale (BLITZ_FIT_WIDTH)
            if (what == "bottom") blitz_bottom_trim = on;        // "RT64 bottom 0": the game's empty last row back in the picture
            if (what == "pfirst") blitz_rt64_picture_first(on);  // "RT64 pfirst 1": Stylus draws the picture's screen first
            if (what == "uievery") blitz_rt64_ui_every(on);      // "RT64 uievery 3": and the UI's screen every 3rd frame, or when it changes
            fprintf(stderr, "[input] RT64 %s %d\n", what.c_str(), on);
            return true;
        }
        if (word == "LOOP") {  // "LOOP 1": milliseconds between the main thread's passes (BLITZ_LOOP_MS)
            int ms = 4;
            ss >> ms;
            blitz_main_loop_ms = ms;
            fprintf(stderr, "[input] main loop every %d ms\n", ms);
            return true;
        }
        if (word == "SPINS") {  // "SPINS 0": how long a wait spins before it sleeps (BLITZ_SEMA_SPINS)
            int n = 10000;
            ss >> n;
            moodycamel::blitz_sema_spins = n;
            fprintf(stderr, "[input] waits spin %d times\n", n);
            return true;
        }
        if (word == "TALL") {  // "TALL tilt 0.5": BLITZ DS's camera, for this run (tall_view.cpp)
            std::string name;
            float value = 0;
            ss >> name >> value;
            blitz::tall_set(name, value);
            return true;
        }
        if (word == "HOLD") {  // "HOLD on [frames]", "HOLD refresh", "HOLD off": one moment held to tune against (dev kit)
            std::string what;
            int frames = 0;
            ss >> what >> frames;
            if (what == "on") {
                if (frames > 0) hold_frames = frames;
                blitz::release_status();  // a load's "warming up" toast (MARK load just before) would freeze on screen
                blitz_savestate_quiet(1);
                blitz_savestate_mark(1, "hold");
                hold_left = hold_frames.load();
                hold_on = true;
            }
            else if (what == "refresh" && hold_on.load()) {
                blitz_savestate_mark(2, "hold");
                hold_left = hold_frames.load();
            }
            else if (what == "off") {
                hold_on = false;
                hold_left = 0;
                blitz_savestate_quiet(0);
            }
            fprintf(stderr, "[dev] HOLD %s (%d frames)\n", what.c_str(), hold_frames.load());
            return true;
        }
        if (word == "PADLAYOUT") {  // "PADLAYOUT 1 1": player 1's controller's buttons: 0 Auto, 1 PlayStation, 2 Xbox, 3 Switch
            int player = 1, v = 0;
            ss >> player >> v;
            blitz::port_layout_set(player - 1, v);
            fprintf(stderr, "[input] PADLAYOUT %d %d\n", player, v);
            return true;
        }
        if (word == "DSSTACK") {  // "DSSTACK [width]": BLITZ DS's two Mac windows one above the other, as the Duo is held
            int width = 0;
            ss >> width;
            blitz::ds_stack_request(width);
            return true;
        }
        if (word == "BOARD") {  // "BOARD 1": which end's stadium board gets its image turned (-1, 1, 0 neither; board_digits.cpp)
            int end = 1;
            ss >> end;
            blitz_board_flip(end);
            fprintf(stderr, "[input] BOARD %d\n", end);
            return true;
        }
        if (word == "FLUSHTEX") {  // what iOS does back from the background: every game texture uploads again once (RT64 0047)
            blitz_rt64_flush_textures();
            return true;
        }
        if (word == "ONSIDE") {  // "ONSIDE": what a tap on the touch controls' ONSIDE pill does (onside_assist.cpp)
            blitz::onside_touch_toggle(0);
            return true;
        }
        if (word == "UITAP") {  // "UITAP 0.5 0.7": a finger's tap on the menus, as a phone's comes (a mouse press marked as touch)
            float x = 0, y = 0;
            ss >> x >> y;
            SDL_Window* w = SDL_GetWindowFromID(1);
            int ww = 0, wh = 0;
            if (w != nullptr) SDL_GetWindowSize(w, &ww, &wh);
            SDL_Event e{};
            e.type = SDL_MOUSEMOTION;
            e.motion.windowID = 1;
            e.motion.which = SDL_TOUCH_MOUSEID;
            e.motion.x = (int)(x * (float)ww);
            e.motion.y = (int)(y * (float)wh);
            SDL_PushEvent(&e);
            for (Uint32 type : {SDL_MOUSEBUTTONDOWN, SDL_MOUSEBUTTONUP}) {
                SDL_Event b{};
                b.type = type;
                b.button.windowID = 1;
                b.button.which = SDL_TOUCH_MOUSEID;
                b.button.button = SDL_BUTTON_LEFT;
                b.button.state = type == SDL_MOUSEBUTTONDOWN ? SDL_PRESSED : SDL_RELEASED;
                b.button.clicks = 1;
                b.button.x = e.motion.x;
                b.button.y = e.motion.y;
                SDL_PushEvent(&b);
            }
            return true;
        }
        if (word == "PSSLEEP") {  // "PSSLEEP skip|keep": play select's setup sleep (dev_monitor.cpp, the hitch hunt)
            std::string v;
            ss >> v;
            blitz_ps_sleep_set(v == "skip" ? 1 : 0);
            return true;
        }
        if (word == "PLAYART") {  // "PLAYART off|first|full|auto", "PLAYART width 2.2": Play Art for this run (play_art.cpp)
            std::string rest;
            std::getline(ss, rest);
            blitz::play_art_live(rest);
            return true;
        }
        if (word == "AUTOPILOT") {  // "AUTOPILOT on|loop|off|status": the CPU plays both sides (autopilot.cpp)
            std::string rest;
            std::getline(ss, rest);
            blitz::autopilot_live(rest);
            return true;
        }
        if (word == "CHAMPION") {  // "CHAMPION user|cpu|nfl [TEAM]|t <ms>|lean on|off|close": the champion screen, made-up results (playoff_champion.cpp)
            std::string rest;
            std::getline(ss, rest);
            blitz::playoff_champion_live(rest);
            return true;
        }
        if (word == "PREGAME") {  // "PREGAME play": the pre-game screen's Play (season_pregame.cpp)
            blitz::pregame_live_play();
            return true;
        }
        if (word == "PLAYOFF") {  // "PLAYOFF new cfp12 A,B,... [USER]|next|sim|simall|show|cancel|status" (playoff.cpp)
            std::string rest;
            std::getline(ss, rest);
            blitz::playoff_live(rest);
            return true;
        }
        if (word == "CLOCK") {  // "CLOCK 0x0200": the game clock 0:02 (min<<16 | sec<<8), set at the clock's next tick: tests only
            std::string v;
            ss >> v;
            blitz_checkpoint_test_clock((uint32_t)std::stoul(v, nullptr, 0));
            return true;
        }
        if (word == "OTTRY") {  // "OTTRY": the next college overtime possession starts as a try from the 3: tests only
            blitz_ot_test_try();
            return true;
        }
        if (word == "OTPERIOD") {  // "OTPERIOD 2": overtime periods already played (house_rules.cpp): tests only
            int n = 0;
            ss >> n;
            blitz_ot_test_period(n);
            return true;
        }
        if (word == "PEEK") {  // "PEEK 0x80720E80 10": that many words, to the log
            std::string a;
            int n = 1;
            ss >> a >> n;
            uint8_t* rdram = blitz::monitor_rdram();
            uint32_t addr = (uint32_t)std::stoul(a, nullptr, 0);
            if (rdram != nullptr && addr >= 0x80000000u && addr + (uint32_t)n * 4 < 0x80800000u) {
                for (int i = 0; i < n; i += 8) {
                    fprintf(stderr, "[peek] %08X:", addr + (uint32_t)i * 4);
                    for (int k = i; k < n && k < i + 8; k++) fprintf(stderr, " %08X", (uint32_t)MEM_W(0, (gpr)(int32_t)(addr + (uint32_t)k * 4)));
                    fprintf(stderr, "\n");
                }
                fflush(stderr);
            }
            return true;
        }
        if (word == "POKE8" || word == "POKE16" || word == "POKE32") {  // "POKE32 0x80123456 0x10": tests only
            std::string a, v;
            ss >> a >> v;
            uint8_t* rdram = blitz::monitor_rdram();
            uint32_t addr = (uint32_t)std::stoul(a, nullptr, 0), val = (uint32_t)std::stoul(v, nullptr, 0);
            if (rdram != nullptr && addr >= 0x80000000u && addr < 0x80800000u) {
                if (word == "POKE8") MEM_B(0, (gpr)(int32_t)addr) = (int8_t)val;
                else if (word == "POKE16") MEM_H(0, (gpr)(int32_t)addr) = (int16_t)val;
                else MEM_W(0, (gpr)(int32_t)addr) = (int32_t)val;
                fprintf(stderr, "[dev] %s %08X = %X\n", word.c_str(), addr, val);
            }
            return true;
        }
        if (word == "CONFIG") {  // "CONFIG general tv_mode true"
            std::string tab, option, value;
            ss >> tab >> option >> value;
            blitz::dev_set_option(tab, option, value);
            return true;
        }
        if (word == "CLIPS") {  // Settings → Media → Clips (its page's address is logged)
            blitz::media_live_clips();
            return true;
        }
        if (word == "QUITPROMPT") {  // as Cmd+Q does: the quit prompt (Quit Blitz?, which saves a game in progress)
            recompui::open_quit_game_prompt();
            return true;
        }
        if (word == "PROMPT") {  // "PROMPT Title|Text|Confirm|Cancel": a two-button prompt, to check how its buttons lay out
            std::string rest;
            std::getline(ss, rest);
            std::vector<std::string> parts;
            std::stringstream ps{rest.empty() ? rest : rest.substr(1)};
            for (std::string p; std::getline(ps, p, '|');) parts.push_back(p);
            parts.resize(4);
            recompui::open_choice_prompt(parts[0], parts[1], parts[2], parts[3], [] {}, [] {},
                                         recompui::ButtonStyle::Primary, recompui::ButtonStyle::Secondary, false);
            return true;
        }
        if (word == "QUIT") {  // as confirming the quit prompt does
            ultramodern::quit();
            return true;
        }
        if (word == "PARTY") {
            blitz::request_blitz_party();
            return true;
        }
        if (word == "MARK") {  // "MARK save kickoff", "MARK load kickoff": named test states, apart from the slots
            std::string op, name;
            ss >> op >> name;
            blitz_savestate_mark(op == "load" ? 2 : 1, name.c_str());
            return true;
        }
        if (word == "SAVESTATE" || word == "LOADSTATE") {  // as F5 / F7, in the current slot
            blitz_savestate_request(word == "SAVESTATE" ? 1 : 2);
            return true;
        }
        if (word == "RESTART") {
            blitz::request_restart();
            return true;
        }
        if (word == "MAINMENU") {  // as Settings -> Main Menu's Leave (a phone: the game stops in place, the launcher shows)
            blitz::leave_to_main_menu();
            return true;
        }
        if (word == "RESIZE") {  // "RESIZE 1280 720 [centre]": as dragging the window's corner (the Windows resize crash)
            int w = 0, h = 0;
            std::string centre;
            ss >> w >> h >> centre;
            if (w > 0 && h > 0) blitz::request_window_size(w, h, centre == "centre");
            return true;
        }
        if (word == "RECORD") {  // "RECORD start [1280x720] [hevc] [mic] [stacked|side]", "RECORD stop", "RECORD status", "RECORD": toggle (recorder.cpp)
            std::string what, arg;
            ss >> what;
            if (what == "start") {
                blitz::recorder::Options o = blitz::recorder::options_from_env();
                while (ss >> arg) {
                    int w = 0, h = 0;
                    if (std::sscanf(arg.c_str(), "%dx%d", &w, &h) == 2) { o.width = w; o.height = h; }
                    else if (arg == "hevc" || arg == "h264") o.codec = arg;
                    else if (arg == "mic") o.mic = true;
                    else if (arg == "cam" || arg == "camera") o.camera = "clip";
                    else if (arg == "pip") o.camera = "pip";
                    else if (arg == "preview") o.camera_preview = true;
                    else if (arg == "game" || arg == "stacked" || arg == "side") o.screens = arg;  // BLITZ DS: both screens
                }
                blitz::recorder::start(o);
            }
            else if (what == "stop") blitz::recorder::stop("RECORD stop");
            // The phone's recorder pill, without a phone: pause / resume, the mic and the camera live, its Settings trip.
            else if (what == "pause") { if (!blitz::recorder::pause()) fprintf(stderr, "[record] nothing to pause\n"); }
            else if (what == "resume") { if (!blitz::recorder::resume()) fprintf(stderr, "[record] nothing to resume\n"); }
            else if (what == "mute" || what == "unmute") blitz::recorder::set_mic_muted(what == "mute");
            else if (what == "camoff" || what == "camon") blitz::recorder::set_camera_hidden(what == "camoff");
            else if (what == "discard" || what == "trash") blitz::recorder::discard("RECORD discard");  // the pill's trash
            else if (what == "hold") blitz::recorder::hold("RECORD hold");  // as ☰ or hotkey + × held 3 s
            else if (what == "settings") blitz::media_recorder_settings();
            else if (what == "back") blitz::media_recorder_back();
            else if (what == "status") fprintf(stderr, "[record] %s\n", blitz::recorder::status().c_str());
            else blitz::recorder::toggle();
            return true;
        }
        if (word == "REPLAY") {  // "REPLAY open", "REPLAY save", "REPLAY close": Instant Replay (replay_screen.cpp)
            std::string what;
            ss >> what;
            if (what == "save") blitz::replay_save();
            else if (what == "close") blitz::replay_close();
            else blitz::replay_open();
            return true;
        }
        if (word == "DSTAP") {  // "DSTAP 0 0.1 0.5": BLITZ DS's tap: screen 0 or 1, x, y 0-1
            int screen = 0;
            float x = 0, y = 0;
            ss >> screen >> x >> y;
            blitz::ds_tap(screen, x, y);
            return true;
        }
        if (word == "EXPORTROM") {  // Export ROM without the prompt (export_rom.cpp)
            blitz::export_rom_now_dev();
            return true;
        }
        if (word == "EXPORTSCREEN") {  // the Export ROM screen, as the launcher's item (export_screen.cpp)
            blitz::export_screen_dev();
            return true;
        }
        if (word == "HINT") {  // "HINT team" shows that first-time hint now (hints.cpp)
            std::string id;
            ss >> id;
            blitz::hints_preview(id);
            return true;
        }
        if (word == "SEND") {  // "SEND ps5 192.168.0.90", "SEND iphone", "SEND android", "SEND ipa": Blitz Builder's device send
            std::string what, arg;
            ss >> what >> arg;
            if (what == "ps5") blitz::send_to_ps5(arg, false);
            else if (what == "ps5-beta") blitz::send_to_ps5(arg, true);
            else if (what == "iphone") blitz::send_to_iphone();
            else if (what == "android") blitz::send_to_android();
            else if (what == "ipa") blitz::save_iphone_ipa();  // Save the iPhone app (.ipa)
            return true;
        }
        if (word == "MENU") {  // "MENU controllers" opens Settings on that tab
            std::string tab;
            ss >> tab;
            blitz::dev_open_menu(tab);
            return true;
        }
        if (word == "PAD") {  // "PAD -2" unplugs virtual pad 2, "PAD +2" plugs it back in
            std::string arg;
            ss >> arg;
            if (arg.size() >= 2 && (arg[0] == '+' || arg[0] == '-')) blitz::dev_virtual_pad(arg[0] == '+', atoi(arg.c_str() + 1));
            return true;
        }
        if (word == "GFX") {
            while (ss >> word) {
                size_t eq = word.find('=');
                if (eq != std::string::npos) {
                    set_graphics_option(word.substr(0, eq), word.substr(eq + 1));
                }
            }
            return true;
        }
        return false;
    }

    // Poll the live input file for appended lines and press each one now.
    void watch_live_file(std::string path) {
        std::streamoff offset = 0;
        bool from_end = getenv("BLITZ_INPUT_LIVE_FROM_END") != nullptr;  // a restarted copy: skip what the old one read
#if defined(__PROSPERO__)
        from_end = true;  // the console's file outlives each run
#endif
        if (from_end) {
            std::ifstream f{path, std::ios::binary | std::ios::ate};
            if (f) offset = f.tellg();
        }
        std::string pending;
        while (true) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            std::ifstream f{path, std::ios::binary};
            if (!f) {
                continue;
            }
            f.seekg(0, std::ios::end);
            std::streamoff size = f.tellg();
            if (size < offset) {
                offset = 0;  // file was recreated
            }
            if (size == offset) {
                continue;
            }
            f.seekg(offset);
            std::string chunk(size - offset, '\0');
            f.read(chunk.data(), chunk.size());
            offset = size;
            pending += chunk;
            size_t nl;
            while ((nl = pending.find('\n')) != std::string::npos) {
                std::string line = pending.substr(0, nl);
                pending.erase(0, nl + 1);
                if (live_command(line)) {
                    continue;
                }
                std::stringstream ss{line};
                InputEvent ev;
                if ((started || live_mode) && parse_event(ss, seconds_since_start(), ev)) {
                    std::lock_guard lock{events_mutex};
                    events.push_back(ev);
                }
            }
        }
    }

    void parse() {
        if (const char* live = live_path()) {
            std::thread(watch_live_file, std::string{live}).detach();
            fprintf(stderr, "[input] live input from %s\n", live);
        }
        const char* spec = getenv("BLITZ_INPUT");
        if (spec == nullptr) {
            return;
        }
        std::stringstream all{spec};
        std::string item;
        while (std::getline(all, item, ';')) {
            std::stringstream ss{item};
            double t;
            InputEvent ev;
            if (ss >> t && parse_event(ss, t, ev)) {
                events.push_back(ev);
            }
        }
        fprintf(stderr, "[input] %zu scripted input event(s)\n", events.size());
    }
}

namespace blitz {
    // Called when the game starts, so script times are relative to boot rather than app launch.
    void dev_input_game_started() {
        if (!live_mode) game_start = std::chrono::steady_clock::now();  // live presses keep their own clock
        started = true;
    }

    // The launcher's and first run's screens (main.cpp, at start): the live file's commands (KEY Return, KEY Down ...)
    // are read from the start, not only once the game polls its controllers. Presses still wait for the game.
    void dev_input_early() {
        if (live_path() != nullptr) std::call_once(parsed, parse);
    }

    bool port_input(int port, uint16_t* buttons, float* x, float* y);  // controllers.cpp

    // Scripted presses for a port's virtual controller (controllers.cpp, main thread).
    void dev_scripted_state(int port, uint16_t* buttons, float* x, float* y, bool* any) {
        if (!started && !live_mode) return;
        if (live_mode) std::call_once(parsed, parse);  // before the game's first read, too: the launcher
        double now = seconds_since_start();
        std::lock_guard lock{events_mutex};
        for (const auto& ev : events) {
            if (ev.port == port && now >= ev.start && now < ev.end) {
                *any = true;
                *buttons |= ev.buttons;
                if (ev.stick) {
                    *x = ev.stick->first;
                    *y = ev.stick->second;
                }
            }
        }
    }

    // A press the app makes for a player (Pro Bowl's R confirms the pick with A): N64 buttons held for `ms`.
    std::mutex inject_mutex;
    struct Injected { uint16_t buttons = 0; std::chrono::steady_clock::time_point until{}; } injected[4];
    void inject_press(int port, uint16_t buttons, int ms) {
        if (port < 0 || port > 3) return;
        std::lock_guard lock{inject_mutex};
        injected[port] = {buttons, std::chrono::steady_clock::now() + std::chrono::milliseconds(ms)};
    }

    void pregame_input_filter(int port, uint16_t* buttons);  // season_pregame.cpp
    void tsbar_input_filter(int port, uint16_t* buttons);    // team_select_bar.cpp
    void playoff_input_filter(int port, uint16_t* buttons);  // playoff_pregame.cpp

    // Returning false makes the runtime report "no response" for the port, as for an empty one.
    void receiver_targets_filter(int port, uint16_t* buttons, float* x, float* y);  // receiver_targets.cpp
    void onside_input(int port, uint16_t* buttons, float* x, float* y);  // onside_assist.cpp: watches for a called onside kick

    // Scripted presses for player 1 (BLITZ_INPUT, live.sh), added to the controller's own.
    void add_scripted(uint16_t* buttons, float* x, float* y) {
        static const bool active = getenv("BLITZ_INPUT") != nullptr || live_path() != nullptr;
        if (!active || !started) return;
        double now = seconds_since_start();
        std::lock_guard lock{events_mutex};
        for (const auto& ev : events) {
            if (ev.port == 0 && now >= ev.start && now < ev.end) {
                // R3 with others is a save state combo (controllers.cpp): like a controller's, it reaches the game
                // as nothing.
                if (!(ev.buttons & 0x0080) && (ev.buttons & 0x0003) != 0x0003 && (ev.buttons & 0x000C) != 0x000C) *buttons |= ev.buttons;
                if (ev.stick) {
                    *x = ev.stick->first;
                    *y = ev.stick->second;
                }
            }
        }
    }

    bool get_input(int controller_num, uint16_t* buttons, float* x, float* y) {
        if (!port_input(controller_num, buttons, x, y)) {
            return false;
        }
        std::call_once(parsed, parse);
        // BLITZ_INPUT_TRACE=1: a player's buttons at each stage below, whenever any of them changes (the end-screen skip
        // hunt, 2026-11-29: the team's presses worked in play but couldn't skip a result screen). 3000 lines at most.
        static const bool trace = getenv("BLITZ_INPUT_TRACE") != nullptr;
        uint16_t st[7] = {*buttons, 0, 0, 0, 0, 0, 0};
        blitz::autopilot_input_first(controller_num, buttons, x, y);  // Autopilot: the game gets nothing (Start asks to stop)
        if (live_mode) dev_hang(controller_num);
        pregame_input_filter(controller_num, buttons);  // season_pregame.cpp: what closed that screen stays its own
        tsbar_input_filter(controller_num, buttons);    // team_select_bar.cpp: the same for the Difficulty popup
        st[1] = *buttons;
        if (controller_num >= 0 && controller_num < 4) {
            std::lock_guard lock{inject_mutex};
            if (injected[controller_num].buttons && std::chrono::steady_clock::now() < injected[controller_num].until) {
                *buttons |= injected[controller_num].buttons;
            }
        }
        if (controller_num == 0) add_scripted(buttons, x, y);
        // playoff_pregame.cpp: buttons held as Playoffs' screens close stay theirs; the main menu's entry takes C-right. After
        // the app's own presses (its way to the kickoff starts after the latch is let go) and scripted ones (tests).
        playoff_input_filter(controller_num, buttons);
        onside_input(controller_num, buttons, x, y);  // before Receiver Buttons and menu steps change anything
        // Last, so a scripted press goes through Receiver Buttons and menu steps the way a controller's does.
        receiver_targets_filter(controller_num, buttons, x, y);
        st[2] = *buttons;
        blitz_menu_step_input(controller_num, buttons);
        st[3] = *buttons;
        blitz_replay_input(controller_num, buttons, x, y);
        st[4] = *buttons;
        blitz::autopilot_input_last(controller_num, buttons, x, y);  // ... but its own presses through waiting screens
        st[5] = *buttons;
        // The stick as the game reads a direction (st[6]: 1 up, 2 down, 4 left, 8 right past 0.6): the onside kick wants Up.
        st[6] = (uint16_t)((*y > 0.6f ? 1 : 0) | (*y < -0.6f ? 2 : 0) | (*x < -0.6f ? 4 : 0) | (*x > 0.6f ? 8 : 0));
        if (trace && controller_num >= 0 && controller_num < 4) {
            static uint16_t last[4][7];
            static int lines = 0;
            if (std::memcmp(last[controller_num], st, sizeof st) != 0 && lines < 3000) {
                lines++;
                std::memcpy(last[controller_num], st, sizeof st);
                fprintf(stderr, "[input trace] %.3f s P%d mode %d: pad %04X pregame %04X receivers %04X menustep %04X replay %04X game %04X stick %X\n",
                        seconds_since_start(), controller_num + 1, blitz_play_mode(), st[0], st[1], st[2], st[3], st[4], st[5], st[6]);
            }
        }
        return true;
    }
}

// The dev kit has the game held (HOLD on): its stall isn't a freeze (savestate.cpp rescue_watch).
extern "C" int blitz_dev_holding(void) { return hold_on.load() ? 1 : 0; }
