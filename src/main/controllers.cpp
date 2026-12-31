// Controllers: which physical controller is which N64 port, and its input and rumble.
//
// RecompFrontend stays in single-player mode (its menus, bindings and Controls tab work as they are),
// and Blitz routes ports itself:
//   - every game controller gets the lowest free port (1-4) when it's connected; one that was
//     connected before gets its old port back if that port is free, so a reconnect or a re-pair
//     doesn't reshuffle players;
//   - port 1 is also the keyboard; it's always connected, so the keyboard plays when no controller is;
//   - all controllers use the Controls tab's controller bindings, the keyboard its keyboard bindings;
//   - the player LEDs (DualSense, Switch, Xbox) and the DualSense / DualShock light bar show the port;
//   - rumble goes to the port's controller (ports 2-4 have Rumble Paks; port 1 has the Controller Pak).
// Blitz's own Controller Select screen then puts each port on a team.
//
// Dev: BLITZ_VIRTUAL_PADS=N attaches N virtual SDL controllers, driven by dev_input.cpp's "P2:A"-style
// presses, so multiplayer routing can be tested without hands on real controllers.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <SDL.h>

#include "recompinput/recompinput.h"
#include "recompinput/input_state.h"
#include "recompinput/profiles.h"
#include "recompinput/input_types.h"
#include "recompui/config.h"
#include "recompui/recompui.h"
#include "ultramodern/ultramodern.hpp"
#include "librecomp/game.hpp"
#include <filesystem>
#include <fstream>
#include "blitz_platform.h"
#include "recorder.h"

extern "C" void blitz_savestate_request(int op);  // savestate.cpp
extern "C" void blitz_savestate_slot_step(int delta);
extern "C" void blitz_redo_request();

extern "C" int blitz_ds_active(void);  // ds_view.cpp
extern "C" volatile int blitz_ds_screen_mode;  // tall_view.cpp: 1 is Companion
extern "C" int blitz_play_mode(void);  // savestate.cpp: 0 menus, 1 play select, 2 a play
extern "C" int blitz_touch_port(void);  // savestate.cpp: the player BLITZ DS's taps and tiles play for

#include <atomic>
namespace blitz { std::atomic<bool> digital_trigger[2]{}; }
namespace blitz::ui { void touch_only_refresh(); }  // ui_kit.cpp
namespace blitz { extern std::atomic<bool> hotkey_held; }
// ui_state.cpp, replay_screen.cpp: while the hotkey is down its presses are the combos', not the menu's. Defined below, where the pads are.
extern "C" int blitz_own_screen_up(void);  // firstrun_screen.cpp

namespace blitz {
    void phone_pads_update();  // phone_pads.cpp
    void ds_input_read(uint16_t* buttons);  // ds_view.cpp
    void stylus_read(uint16_t* buttons);    // ds_stylus.cpp
    void ds_screens_next();                 // config.cpp: the hotkey + R2, on two screens
    void screen_shape_next();               // config.cpp: the hotkey + L2 (or D-pad down), Screen Shape's next choice
    void ds_style_next();                   // config.cpp: the hotkey + D-pad down on two screens, the next Companion Style
    void replay_open();                     // replay_screen.cpp
    bool replay_is_open();
    void capture_screenshot();              // capture.cpp
    void toggle_development();              // config.cpp: the Development settings rows
    std::atomic<bool> hotkey_held{false};   // the hotkey (hotkey_down) held on any controller (the main thread's last look)
    void touch_controls_read(uint16_t* buttons, float* x, float* y);  // touch_controls.cpp
    bool player1_rumble();  // config.cpp: Settings → General → Player 1 Rumble
    int fullscreen_button();  // config.cpp: Settings → General → Fullscreen Button
    bool savestate_buttons();  // config.cpp: Settings → General → Save State Buttons
    bool recorder_bar_live();  // recorder_bar.cpp: Creator Mode is on, or a clip is being recorded
    int hotkey_button();       // config.cpp: Settings → General → Hotkey: 0 Select, 1 R3, 2 L3
    void post_status(const std::string& msg);  // notices.cpp: a toast
    void game_port_plugged(int port);  // controller_pak.cpp: tells the game a port it found empty has a controller now
    int button_icons();        // config.cpp: Settings → General → Button Icons
    // dev_input.cpp: scripted presses for a port (port > 0, for virtual controllers).
    void dev_scripted_state(int port, uint16_t* buttons, float* x, float* y, bool* any);
}

namespace {
    constexpr int ports = 4;

    struct Pad {
        SDL_GameController* controller = nullptr;
        SDL_JoystickID id = -1;
        std::string key;   // serial, or vendor:product:name when the controller has none
        std::string name;
        int port = -1;
        bool rumble_failed = false;
        uint32_t pulse_until = 0;  // SDL ticks: the connect pulse plays until then
        uint32_t flash_until = 0;  // SDL ticks: Identify's white light bar until then
    };

    // Button icons (button_glyphs.cpp, read by the game thread): each port's controller family (-1 none or
    // unknown, 0 PlayStation, 1 Xbox, 2 Switch), Settings → General → Button Icons, and the menu owner.
    std::atomic<int> port_family[4] = {-1, -1, -1, -1};
    std::atomic<int> icon_mode{0};
    std::atomic<int> menu_owner{0};
    std::array<uint16_t, 4> last_buttons{};  // game thread (port_input)
    // A menu that takes the controller (Settings, ...) closing: the buttons still held then are kept from the game until
    // they're let go, so the □ that closed Settings isn't a press in the game too. At team select that □ was a pick (the team's
    // iPad, 2026-12-12: the game held under Settings 1.6 s, so menu steps no longer took □ as team select's Back).
    // Counted on the main thread (controllers_update), since the game reads nothing while it's held under Settings.
    std::atomic<uint32_t> menu_closes{0};
    std::array<uint32_t, 4> menu_closes_seen{};  // game thread (port_input)
    std::array<uint16_t, 4> menu_close_held{};   // game thread: held as the menu closed, away from the game until let go
    std::mutex pads_mutex;          // pads is read by the game thread (input, rumble)
    std::vector<Pad> pads;
    std::array<SDL_JoystickID, ports> port_pad{-1, -1, -1, -1};
    std::map<std::string, int> last_port;   // key -> port it had, for reconnects
    std::array<bool, ports> rumble_on{};
    std::array<float, ports> rumble_level{};
    std::vector<SDL_Joystick*> virtual_pads;
    // Player 1's controller went and nothing took port 1 (SDL ticks then; 0: player 1 has a controller, or never had one, or
    // it was a phone's). player1_notice.cpp stops a game for it. Main thread writes, any thread reads.
    std::atomic<uint32_t> p1_lost_at{0};
    std::mutex requests_mutex;
    std::vector<std::pair<bool, int>> requests;  // dev: (attach, virtual pad number) from any thread
    std::string menu_request;                    // dev: open Settings on this tab
    std::vector<std::array<std::string, 3>> config_requests;  // dev: tab, option, value

    // libultra button bits in GameInput order (recompinput's own table is internal).
#define DEFINE_INPUT(name, value, readable) value,
    constexpr std::array<uint16_t, 14> n64_button_values = {DEFINE_N64_BUTTON_INPUTS()};
#undef DEFINE_INPUT

    // Light bar colour per port: blue, red, green, yellow (the game's on-screen badges follow the slot
    // each controller picks on Controller Select, so they can differ).
    constexpr uint8_t port_colour[ports][3] = {{0, 64, 255}, {255, 24, 24}, {0, 200, 40}, {255, 190, 0}};

    std::string key_of(SDL_GameController* c) {
        const char* serial = SDL_GameControllerGetSerial(c);
        if (serial != nullptr && *serial != '\0') {
            return serial;
        }
        const char* name = SDL_GameControllerName(c);
        return std::to_string(SDL_GameControllerGetVendor(c)) + ":" + std::to_string(SDL_GameControllerGetProduct(c)) + ":" +
               (name ? name : "");
    }

    const char* type_name(SDL_GameController* c) {
        switch (SDL_GameControllerGetType(c)) {
            case SDL_CONTROLLER_TYPE_PS5: return "DualSense";
            case SDL_CONTROLLER_TYPE_PS4: return "DualShock 4";
            case SDL_CONTROLLER_TYPE_PS3: return "DualShock 3";
            case SDL_CONTROLLER_TYPE_XBOXONE: return "Xbox";
            case SDL_CONTROLLER_TYPE_XBOX360: return "Xbox 360";
            case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return "Switch Pro";
            case SDL_CONTROLLER_TYPE_VIRTUAL: return "Virtual pad";
            default: return "Controller";
        }
    }

    // Connect and disconnect lines (main thread): a controller that comes and goes over and over must not fill the log. The team's
    // PS5 (2026-11-15) logged its DualSense connecting and disconnecting every 100 ms for hours, and blitz.log hit its 8 MB
    // cap. Up to 8 lines at once, then one every 10 s; the next line that gets out says how many were held back.
    void pad_log(const char* fmt, ...) {
        static double tokens = 8.0;
        static Uint64 last_ms = 0;
        static unsigned held = 0;
        const Uint64 now = SDL_GetTicks64();
        if (last_ms != 0) tokens = std::min(8.0, tokens + (double)(now - last_ms) / 10000.0);
        last_ms = now;
        if (tokens < 1.0) {
            held++;
            return;
        }
        tokens -= 1.0;
        if (held != 0) {
            fprintf(stderr, "[pads] (%u connect/disconnect lines held back: a controller keeps coming and going)\n", held);
            held = 0;
        }
        va_list args;
        va_start(args, fmt);
        vfprintf(stderr, fmt, args);
        va_end(args);
    }

    // Player LEDs and light bar show the port; a short pulse says "this one is connected".
    void show_port(Pad& p) {
        SDL_GameControllerSetPlayerIndex(p.controller, p.port);
        if (p.port >= 0) {
            const uint8_t* c = port_colour[p.port];
            SDL_GameControllerSetLED(p.controller, c[0], c[1], c[2]);
            if (SDL_GameControllerRumble(p.controller, 0x5000, 0x5000, 250) == 0) p.pulse_until = SDL_GetTicks() + 250;
        }
    }

    void assign(Pad& p) {
        int want = -1;
        if (auto it = last_port.find(p.key); it != last_port.end() && port_pad[it->second] < 0) {
            want = it->second;
        }
        for (int i = 0; i < ports && want < 0; i++) {
            if (port_pad[i] < 0) want = i;
        }
        p.port = want;
        if (want >= 0) {
            port_pad[want] = p.id;
            last_port[p.key] = want;
        }
        show_port(p);
        pad_log("[pads] %s \"%s\" connected: %s\n", type_name(p.controller), p.name.c_str(),
                want >= 0 ? ("player " + std::to_string(want + 1)).c_str() : "no free port");
    }

    // Open new controllers, drop removed ones. Main thread.
    // Face buttons per controller model (team, 2026-11-27, a PlayStation-style pad that reports itself as a Switch Pro on
    // the Surface Duo). Settings → Players → each card's "Buttons": Auto, PlayStation, Xbox or Switch, kept by the
    // controller's SDL GUID in <app folder>/pad_layouts.txt. PlayStation and Xbox go by position: the bottom button is
    // ×/A (hike, OK). Switch goes by the Nintendo letters: A, on the right, is hike and OK. Auto keeps what the pad
    // reports, except that Settings → General → Button Icons set to PlayStation or Xbox makes any Nintendo-letter pad
    // with no choice of its own go by position too. Done where the game reads its buttons (A with B, X with Y).
    // Android reports a Switch-type pad by its letters (A on the right is SDL's south button: the team's Duo, 2026-11-27);
    // the desktop's SDL, with button labels off (main.cpp), already by position.
    std::map<std::string, int> layout_choice;   // GUID -> 0 Auto, 1 PlayStation, 2 Xbox, 3 Switch
    bool layouts_loaded = false;

    std::filesystem::path layouts_file() { return recomp::get_config_path() / "pad_layouts.txt"; }
    void layouts_load() {
        if (layouts_loaded) return;
        layouts_loaded = true;
        std::ifstream f(layouts_file());
        std::string guid;
        int v = 0;
        while (f >> guid >> v) if (v >= 0 && v <= 3) layout_choice[guid] = v;
    }
    void layouts_save() {
        std::ofstream f(layouts_file());
        for (const auto& [guid, v] : layout_choice) if (v != 0) f << guid << " " << v << "\n";
    }
    std::string guid_of(SDL_GameController* c) {
        char b[64] = {};
        SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(SDL_GameControllerGetJoystick(c)), b, sizeof b);
        return b;
    }
    bool nintendo_letters(SDL_GameController* c) {
        switch (SDL_GameControllerGetType(c)) {
            case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
#if SDL_VERSION_ATLEAST(2, 24, 0)
            case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
#endif
                return true;
            default: return false;
        }
    }
    bool reports_by_letter(SDL_GameController* c) {
#if defined(__ANDROID__)
        return nintendo_letters(c);
#else
        return false;
#endif
    }
    // The pads whose face buttons are read traded (A with B, X with Y). Rewriting the SDL mapping instead reported
    // success on Android and changed nothing (the team's Duo, 2026-11-27), so it's done where the game reads its buttons.
    // The app's menus, the replay screen and the rest read SDL's button events, not the game's reads: an event filter
    // trades those too, before anything sees them, so the menus follow the same setting (team, 2026-11-27).
    std::mutex swap_mutex;
    std::set<SDL_GameController*> face_swapped;
    std::set<SDL_JoystickID> face_swapped_ids;
    bool face_swap(SDL_GameController* c) {
        std::lock_guard lock{swap_mutex};
        return face_swapped.count(c) != 0;
    }
    // In front of the filter already set (RT64's, which hands the app its events: replacing it lost Start and the menu,
    // The team's Duo 2026-11-27), which then gets every event, traded or not.
    SDL_EventFilter filter_before = nullptr;
    void* filter_before_data = nullptr;
    int face_filter(void*, SDL_Event* e) {
        if ((e->type == SDL_CONTROLLERBUTTONDOWN || e->type == SDL_CONTROLLERBUTTONUP) && e->cbutton.button <= SDL_CONTROLLER_BUTTON_Y) {
            std::lock_guard lock{swap_mutex};
            if (face_swapped_ids.count(e->cbutton.which)) {
                static const uint8_t other[4] = {SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_X};
                e->cbutton.button = other[e->cbutton.button];
            }
        }
        return filter_before != nullptr ? filter_before(filter_before_data, e) : 1;
    }
    SDL_GameControllerButton traded(SDL_GameControllerButton b) {
        switch (b) {
            case SDL_CONTROLLER_BUTTON_A: return SDL_CONTROLLER_BUTTON_B;
            case SDL_CONTROLLER_BUTTON_B: return SDL_CONTROLLER_BUTTON_A;
            case SDL_CONTROLLER_BUTTON_X: return SDL_CONTROLLER_BUTTON_Y;
            case SDL_CONTROLLER_BUTTON_Y: return SDL_CONTROLLER_BUTTON_X;
            default: return b;
        }
    }
    // A pad's choice, applied if it changed. Main thread (reconcile).
    bool apply_layout(SDL_GameController* c, const std::string& name) {  // true: its buttons go by the Nintendo letters
        layouts_load();
        const std::string guid = guid_of(c);
        const int choice = layout_choice.count(guid) ? layout_choice[guid] : 0;
        const int icons = blitz::button_icons();
        const bool letters = reports_by_letter(c);
        bool want_letters = choice == 3 ? true : (choice == 1 || choice == 2) ? false : (nintendo_letters(c) && (icons == 1 || icons == 2)) ? false : letters;
        const bool swap = want_letters != letters;
        static const bool filtering = [] {
            if (!SDL_GetEventFilter(&filter_before, &filter_before_data)) filter_before = nullptr;
            SDL_SetEventFilter(face_filter, nullptr);
            return true;
        }();
        (void)filtering;
        const SDL_JoystickID id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(c));
        {
            std::lock_guard lock{swap_mutex};
            if ((face_swapped.count(c) != 0) == swap) return want_letters;
            if (swap) {
                face_swapped.insert(c);
                face_swapped_ids.insert(id);
            }
            else {
                face_swapped.erase(c);
                face_swapped_ids.erase(id);
            }
        }
        static const char* names[4] = {"Auto", "PlayStation", "Xbox", "Switch"};
        fprintf(stderr, "[pads] %s: face buttons %s (choice %s, icons %d, it reports by %s)\n", name.c_str(),
                want_letters ? "by the Nintendo letters (A on the right is OK)" : "by position (the bottom one is OK)", names[choice], icons,
                letters ? "letter" : "position");
        return want_letters;
    }

    void reconcile() {
        std::lock_guard lock{pads_mutex};
        for (auto it = pads.begin(); it != pads.end();) {
            if (!SDL_GameControllerGetAttached(it->controller)) {
                pad_log("[pads] \"%s\" disconnected (player %d)\n", it->name.c_str(), it->port + 1);
                // A phone controller (phone_pads.cpp) comes and goes with its page: not a lost player 1.
                if (it->port == 0 && it->name.rfind("Phone ", 0) != 0) p1_lost_at = std::max<uint32_t>(SDL_GetTicks(), 1);
                if (it->port >= 0) {
                    port_pad[it->port] = -1;
                    rumble_level[it->port] = 0;
                }
                SDL_GameControllerClose(it->controller);
                it = pads.erase(it);
            }
            else {
                ++it;
            }
        }
        // Dev: BLITZ_VIRTUAL_ONLY=1 leaves real controllers alone, so a test copy doesn't take the ones
        // someone is playing with (only the virtual pads and the keyboard play).
        static const bool virtual_only = getenv("BLITZ_VIRTUAL_ONLY") != nullptr;
        for (int i = 0; i < SDL_NumJoysticks(); i++) {
            if (!SDL_IsGameController(i)) continue;
            if (virtual_only && !SDL_JoystickIsVirtual(i)) continue;
            SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(i);
            if (std::any_of(pads.begin(), pads.end(), [&](const Pad& p) { return p.id == id; })) continue;
            SDL_GameController* c = SDL_GameControllerOpen(i);
            if (c == nullptr) continue;
            // SDL hands back the controller already open under this instance id; one that was marked removed stays so.
            // Taking it would be "connected" now and "disconnected" 100 ms later, forever: the team's PS5 (2026-11-15), where a
            // phone controller's virtual pad had been given the DualSense's id (platform/sdl-ps5-patches/0001). Said once.
            if (!SDL_GameControllerGetAttached(c)) {
                static std::set<SDL_JoystickID> said;
                if (said.insert(id).second) {
                    const char* name = SDL_GameControllerName(c);
                    fprintf(stderr, "[pads] \"%s\" (instance %d) is listed but SDL has it removed: left alone\n", name ? name : "controller", (int)id);
                }
                SDL_GameControllerClose(c);
                continue;
            }
            Pad p;
            p.controller = c;
            p.id = id;
            p.key = key_of(c);
            const char* name = SDL_GameControllerName(c);
            p.name = name ? name : "controller";
            static std::set<std::string> mapping_said;  // once per controller a run: the line is long
            if (mapping_said.insert(p.key).second) {
                if (char* mapping = SDL_GameControllerMapping(c)) {
                    fprintf(stderr, "[pad] %s: %s\n", p.name.c_str(), mapping);
                    SDL_free(mapping);
                }
            }
            assign(p);
            pads.push_back(std::move(p));
        }
        // A port freed by a disconnect goes to a waiting controller (a fifth one).
        for (Pad& p : pads) {
            if (p.port < 0 && std::find(port_pad.begin(), port_pad.end(), -1) != port_pad.end()) assign(p);
        }
        if (port_pad[0] >= 0) p1_lost_at = 0;  // back, or another controller took port 1
        // Each port's controller family for the game's button icons. BLITZ_PAD_FAMILY=1:ps,2:xb,3:sw,4:n64
        // (dev) overrides ports, e.g. for virtual pads, which have no family of their own.
        static const std::array<int, ports> forced = [] {
            std::array<int, ports> f{-2, -2, -2, -2};
            if (const char* env = getenv("BLITZ_PAD_FAMILY")) {
                std::string v = env;
                size_t i = 0;
                while (i <= v.size()) {
                    size_t comma = std::min(v.find(',', i), v.size());
                    std::string item = v.substr(i, comma - i);
                    if (item.size() >= 3 && item[1] == ':' && item[0] >= '1' && item[0] <= '4') {
                        std::string fam = item.substr(2);
                        f[item[0] - '1'] = fam == "ps" ? 0 : fam == "xb" ? 1 : fam == "sw" ? 2 : fam == "n64" ? 3 : -1;
                    }
                    i = comma + 1;
                }
            }
            return f;
        }();
        for (int port = 0; port < ports; port++) {
            const Pad* first = nullptr;
            for (const Pad& p : pads) if (p.port == port) first = &p;
            int fam = -1;
            if (first != nullptr) {
                switch (SDL_GameControllerGetType(first->controller)) {
                    case SDL_CONTROLLER_TYPE_PS3: case SDL_CONTROLLER_TYPE_PS4: case SDL_CONTROLLER_TYPE_PS5: fam = 0; break;
                    case SDL_CONTROLLER_TYPE_XBOX360: case SDL_CONTROLLER_TYPE_XBOXONE: fam = 1; break;
                    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
#if SDL_VERSION_ATLEAST(2, 24, 0)
                    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
#endif
                        fam = 2; break;
                    default: break;
                }
            }
            if (first != nullptr) {
                const bool by_letters = apply_layout(first->controller, first->name);
                const std::string guid = guid_of(first->controller);
                if (layout_choice.count(guid) && layout_choice[guid] != 0) fam = layout_choice[guid] - 1;  // its own choice's icons
                // By the Nintendo letters, OK is A on the right: the Switch icons put A on the right too, which is the
                // position the game asks for as B. The letter icons (A bottom, B right...) name what's printed (2026-11-27).
                if (fam == 2 && by_letters) fam = 1;
            }
            if (forced[port] != -2) fam = forced[port];
            port_family[port] = fam;
        }
        // Settings → General → Button Icons. The app's own prompts (the Controls tab, hint row, launcher) have
        // two styles, PlayStation (1) and Xbox (0): "Each Player's Controller" follows player 1.
        int mode = blitz::button_icons();
        icon_mode = mode;
        int fam = mode == 0 ? port_family[0].load() : mode - 1;
        int style = (fam == 1 || fam == 2) ? 0 : 1;
        recompinput::set_controller_glyph_style(style);
    }

    SDL_GameController* controller_on(int port) {
        for (const Pad& p : pads) {
            if (p.port == port) return p.controller;
        }
        return nullptr;
    }

    // TEST ONLY, comes out with the stacked BLITZ DS test (BlitzActivity.showStacked). Held upright, the right stick and the
    // face buttons are below the screen, turned a quarter: they act as they now look. R1 and R2 stand in for L1 and L2.
    // For a Retroid in its default Retro style, whose east button is SDL's A (Nintendo's layout): bottom is the east button.
    const bool held_upright = getenv("BLITZ_DS_STACK") != nullptr;

    SDL_GameControllerButton upright_button(SDL_GameControllerButton b) {
        switch (b) {
            case SDL_CONTROLLER_BUTTON_B: return SDL_CONTROLLER_BUTTON_X;  // right on screen: its north button
            case SDL_CONTROLLER_BUTTON_X: return SDL_CONTROLLER_BUTTON_B;  // left on screen: its south button
            case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
            default: return b;  // A is bottom on screen, Y top
        }
    }

    float axis(SDL_GameController* c, int32_t id) {
        if (id == 0 || std::abs(id) - 1 >= SDL_CONTROLLER_AXIS_MAX) return 0.0f;
        // A handheld whose triggers are plain buttons in line with its shoulders (an RG DS): L1 holds turbo, the game's Z,
        // and R1 is the game's R. Its L2 and R2 are only the hotkey's load and save (team: not turbo too).
        static const bool shoulders = getenv("BLITZ_SHOULDERS_ARE_TRIGGERS") != nullptr;
        // Triggers that are plain buttons, which SDL's controller layer ignores on Android (BlitzActivity.dispatchKeyEvent).
        if (!shoulders && id > 0 && std::abs(id) - 1 == SDL_CONTROLLER_AXIS_TRIGGERLEFT && blitz::digital_trigger[0].load()) return 1.0f;
        if (!shoulders && id > 0 && std::abs(id) - 1 == SDL_CONTROLLER_AXIS_TRIGGERRIGHT && blitz::digital_trigger[1].load()) return 1.0f;
        // Only the handheld's own pad: a phone controller (phone_pads.cpp) sends its turbo on the trigger itself.
        if (shoulders && id > 0 && (std::abs(id) - 1 == SDL_CONTROLLER_AXIS_TRIGGERLEFT || std::abs(id) - 1 == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) {
            const char* name = SDL_JoystickName(SDL_GameControllerGetJoystick(c));  // the virtual pad's own name
            if (name != nullptr && !strncmp(name, "Phone ", 6)) {
                const float v = SDL_GameControllerGetAxis(c, (SDL_GameControllerAxis)(std::abs(id) - 1)) / 32768.0f;
                return std::clamp(v, 0.0f, 1.0f);
            }
        }
        if (shoulders && id > 0 && std::abs(id) - 1 == SDL_CONTROLLER_AXIS_TRIGGERLEFT) return SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_LEFTSHOULDER) ? 1.0f : 0.0f;
        if (shoulders && id > 0 && std::abs(id) - 1 == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) return SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) ? 1.0f : 0.0f;
        if (held_upright) {
            int a = std::abs(id) - 1;
            if (a == SDL_CONTROLLER_AXIS_RIGHTX || a == SDL_CONTROLLER_AXIS_RIGHTY) return 0.0f;  // it moves the player
            if (a == SDL_CONTROLLER_AXIS_TRIGGERLEFT) id = id < 0 ? -(SDL_CONTROLLER_AXIS_TRIGGERRIGHT + 1) : SDL_CONTROLLER_AXIS_TRIGGERRIGHT + 1;
        }
        float v = SDL_GameControllerGetAxis(c, (SDL_GameControllerAxis)(std::abs(id) - 1)) / 32768.0f;
        return std::clamp(id < 0 ? -v : v, 0.0f, 1.0f);
    }

    // A press too quick for the game to see: buttons are looked at once per game read, under 20-30 reads a second on a
    // slow handheld, so a tap that went down and up between two reads was lost and needed pressing again (team, RG DS).
    // Each press is kept for the next read of its controller (if within 150 ms: a press made while the menu had the
    // pad isn't handed to the game later). Presses with the hotkey held (hotkey_down) are the hotkey's, not kept. Only SDL's own events
    // are used here, no SDL calls (its joystick lock is held while events are sent).
    struct Latch { uint32_t held = 0; uint32_t kept = 0; uint64_t at[SDL_CONTROLLER_BUTTON_MAX] = {}; };
    std::mutex latch_mutex;
    std::map<SDL_JoystickID, Latch> latches;
    uint32_t reading_kept = 0;  // the presses kept for the controller being read now (the game's input thread only)

    int latch_watch(void*, SDL_Event* e) {
        if (e->type != SDL_CONTROLLERBUTTONDOWN && e->type != SDL_CONTROLLERBUTTONUP) return 0;
        if (e->cbutton.button >= SDL_CONTROLLER_BUTTON_MAX || e->cbutton.button >= 32) return 0;
        const uint32_t bit = 1u << e->cbutton.button;
        const uint32_t sticks = (1u << SDL_CONTROLLER_BUTTON_LEFTSTICK) | (1u << SDL_CONTROLLER_BUTTON_RIGHTSTICK) | (1u << SDL_CONTROLLER_BUTTON_BACK) |
                                (blitz::platform::name == std::string_view("PS5") ? 1u << SDL_CONTROLLER_BUTTON_TOUCHPAD : 0u);  // the hotkeys: R3, L3, Select (the PS5's touchpad)
        std::lock_guard lock{latch_mutex};
        Latch& l = latches[e->cbutton.which];
        if (e->type == SDL_CONTROLLERBUTTONUP) { l.held &= ~bit; return 0; }
        l.held |= bit;
        if (e->cbutton.button <= SDL_CONTROLLER_BUTTON_Y) {  // the first face presses of a run, to check a pad's layout
            static int said = 0;
            static const char* sides[4] = {"bottom/A", "right/B", "left/X", "top/Y"};  // as read: after face_filter
            if (said++ < 40) fprintf(stderr, "[pads] press: SDL %s (pad %d)\n", sides[e->cbutton.button], (int)e->cbutton.which);
        }
        if (!(l.held & sticks & ~bit)) { l.kept |= bit; l.at[e->cbutton.button] = SDL_GetTicks64(); }
        return 0;
    }

    uint32_t take_kept(SDL_GameController* c) {
        static std::once_flag once;
        std::call_once(once, [] { SDL_AddEventWatch(latch_watch, nullptr); });
        const SDL_JoystickID id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(c));
        const uint64_t now = SDL_GetTicks64();
        std::lock_guard lock{latch_mutex};
        auto it = latches.find(id);
        if (it == latches.end()) return 0;
        uint32_t kept = 0;
        for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX && b < 32; b++) {
            if ((it->second.kept & (1u << b)) && now - it->second.at[b] <= 150) kept |= 1u << b;
        }
        it->second.kept = 0;
        return kept;
    }

    // The hotkey (Settings → General → Hotkey, 1.0.9: Select by default, or R3, or L3): 0 Select, 1 R3, 2 L3. Read from the config on
    // the main thread (controllers_update); the game's input thread only looks at this.
    std::atomic<int> hotkey_mode{0};

    // The recorder's bar on a controller (recorder_bar.cpp): its stick, R3, or L3 when R3 is the hotkey. Not on a pad without
    // a right stick, nor with both sticks in (the Fullscreen Button).
    std::atomic<bool> recorder_offered{false};  // main thread, controllers_update
    SDL_GameControllerButton recorder_button() { return hotkey_mode.load() == 1 ? SDL_CONTROLLER_BUTTON_LEFTSTICK : SDL_CONTROLLER_BUTTON_RIGHTSTICK; }
    bool recorder_stick_down(SDL_GameController* c) {
        if (!recorder_offered.load() || !SDL_GameControllerHasAxis(c, SDL_CONTROLLER_AXIS_RIGHTX)) return false;
        const bool l = SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_LEFTSTICK) != 0, r = SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_RIGHTSTICK) != 0;
        return l != r && SDL_GameControllerGetButton(c, recorder_button()) != 0;
    }
    bool reading_recorder = false;  // the controller being read now has it held: no D-pad, no right stick for the game (its input thread only)

    float field_value(SDL_GameController* c, const recompinput::InputField& f) {
        using recompinput::InputType;
        if (f.input_type == InputType::ControllerDigital) {
            if (f.input_id < 0 || f.input_id >= SDL_CONTROLLER_BUTTON_MAX) return 0.0f;
            if (reading_recorder && f.input_id >= SDL_CONTROLLER_BUTTON_DPAD_UP && f.input_id <= SDL_CONTROLLER_BUTTON_DPAD_RIGHT) return 0.0f;
            SDL_GameControllerButton b = (SDL_GameControllerButton)f.input_id;
            if (held_upright) b = upright_button(b);
            const SDL_GameControllerButton asked = b;  // the kept presses come from events, already traded (face_filter)
            if (face_swap(c)) b = traded(b);
            return (SDL_GameControllerGetButton(c, b) || (asked < 32 && (reading_kept & (1u << asked)))) ? 1.0f : 0.0f;
        }
        if (reading_recorder && f.input_type == InputType::ControllerAnalog) {
            const int a = std::abs(f.input_id) - 1;  // 1-based, negative for the other way
            if (a == SDL_CONTROLLER_AXIS_RIGHTX || a == SDL_CONTROLLER_AXIS_RIGHTY) return 0.0f;
        }
        if (f.input_type == InputType::ControllerAnalog) return axis(c, f.input_id);
        return 0.0f;
    }

    float binding_value(SDL_GameController* c, int profile, recompinput::GameInput input) {
        float v = 0;
        for (size_t k = 0; k < recompinput::num_bindings_per_input; k++) {
            v += field_value(c, recompinput::profiles::get_input_binding(profile, input, k));
        }
        return std::clamp(v, 0.0f, 1.0f);
    }

    // The button Select stands for: the PS5 keeps a DualSense's Create button to itself, so there it's the touchpad pressed
    // in (team, 2026-12-30): held, the hotkey; tapped, the menu.
#if defined(__PROSPERO__)
    constexpr SDL_GameControllerButton select_button = SDL_CONTROLLER_BUTTON_TOUCHPAD;
#else
    constexpr SDL_GameControllerButton select_button = SDL_CONTROLLER_BUTTON_BACK;
#endif

    // The hotkey button on this pad. Select (BACK): nothing else. R3: also L3 on a one-stick handheld (an RG DS,
    // BLITZ_ONE_STICK from BlitzActivity) or a pad without a right stick: on a two-stick pad, the left stick clicks in by accident
    // while running and pressing another button (team, 2026-11-15). L3: just L3.
    bool hotkey_down(SDL_GameController* c) {
        const int mode = hotkey_mode.load();
        if (mode == 0) return SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_BACK) != 0 || SDL_GameControllerGetButton(c, select_button) != 0;
        if (mode == 2) return SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_LEFTSTICK) != 0;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_RIGHTSTICK)) return true;
        static const bool one_stick_device = getenv("BLITZ_ONE_STICK") != nullptr;
        const bool one_stick = one_stick_device || !SDL_GameControllerHasAxis(c, SDL_CONTROLLER_AXIS_RIGHTX);
        return one_stick && SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_LEFTSTICK);
    }

    // A trigger as a button: pulled on an analogue pad, or a handheld's plain L2 / R2 keys (BlitzActivity).
    bool trigger_down(SDL_GameController* c, SDL_GameControllerAxis a) {
        return SDL_GameControllerGetAxis(c, a) > 24000 || blitz::digital_trigger[a == SDL_CONTROLLER_AXIS_TRIGGERRIGHT ? 1 : 0].load();
    }

    // The N64 state of one controller under the Controls tab's controller bindings. `combo_buttons`: what the game would have got
    // but for the hotkey being held (0 when it isn't).
    void read_controller(SDL_GameController* c, uint16_t* buttons, float* x, float* y, uint16_t* combo_buttons) {
        using recompinput::GameInput;
        int profile = recompinput::profiles::get_sp_controller_profile_index();
        // The hotkey held (hotkey_down): with one of its buttons down too, the press is the combo's, not the game's,
        // so Redo in a menu doesn't also move the cursor. With Select as the hotkey the game gets nothing at all meanwhile (it
        // has no use for Select); a stick clicked in alone (pushed hard on a handheld) keeps the game's buttons.
        bool combo = false;
        static const bool shoulders_turbo = getenv("BLITZ_SHOULDERS_ARE_TRIGGERS") != nullptr;
        reading_kept = take_kept(c);
        reading_recorder = recorder_stick_down(c) || (recorder_offered.load() && hotkey_down(c));  // R3, or the hotkey and the stick that moves the bar
        if (hotkey_down(c)) {
            if (hotkey_mode.load() == 0) combo = true;
            // Turbo held (an RG DS's L1/R1) while a stick is pushed hard isn't a combo: a combo needs a press made after it (below).
            if (!shoulders_turbo && (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) || SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_LEFTSHOULDER))) combo = true;
            if (!shoulders_turbo && (trigger_down(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT) || trigger_down(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT))) combo = true;
            for (SDL_GameControllerButton b : {SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_X,
                                               SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN,
                                               SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_BACK}) {
                if (SDL_GameControllerGetButton(c, b)) combo = true;
            }
        }
        for (size_t i = 0; i < n64_button_values.size(); i++) {
            if (binding_value(c, profile, (GameInput)((size_t)GameInput::N64_BUTTON_START + i)) > 0.5f) {
                *(combo ? combo_buttons : buttons) |= n64_button_values[i];
            }
        }
        // L1 is a second turbo (1.0.9, the team): the game's turbo is its Z, on the left trigger by default. A shoulder that comes as
        // a button (SDL's, or a handheld's plain key kept for 150 ms: take_kept) adds Z whatever the bindings say; an RG DS's
        // L1 already is Z (axis()). Not while the hotkey is held: there it's Load, and the game gets nothing (combo above).
        if (!combo && (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_LEFTSHOULDER) || (reading_kept & (1u << SDL_CONTROLLER_BUTTON_LEFTSHOULDER)))) *buttons |= 0x2000;
        // At play select R1 opens Instant Replay (below), so it isn't also C-down there.
        if (blitz_play_mode() == 1 && (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) || (reading_kept & (1u << SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)))) *buttons &= (uint16_t)~0x0004;
        float sx = binding_value(c, profile, GameInput::X_AXIS_POS) - binding_value(c, profile, GameInput::X_AXIS_NEG);
        float sy = binding_value(c, profile, GameInput::Y_AXIS_POS) - binding_value(c, profile, GameInput::Y_AXIS_NEG);
        if (held_upright) {  // the top of the stick now points right, its right points down
            sx += -SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_RIGHTY) / 32768.0f;
            sy += -SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_RIGHTX) / 32768.0f;
        }
        recompinput::apply_joystick_deadzone(sx, sy, &sx, &sy);
        *x += sx;
        *y += sy;
        reading_kept = 0;
    }

    // The keyboard's N64 state (port 1).
    void read_keyboard(uint16_t* buttons, float* x, float* y) {
        using recompinput::GameInput;
        using recompinput::InputType;
        int profile = recompinput::profiles::get_sp_keyboard_profile_index();
        auto value = [&](GameInput input) {
            float v = 0;
            for (size_t k = 0; k < recompinput::num_bindings_per_input; k++) {
                const recompinput::InputField& f = recompinput::profiles::get_input_binding(profile, input, k);
                if (f.input_type == InputType::Keyboard) v += recompinput::get_input_analog(0, f);
            }
            return std::clamp(v, 0.0f, 1.0f);
        };
        for (size_t i = 0; i < n64_button_values.size(); i++) {
            if (value((GameInput)((size_t)GameInput::N64_BUTTON_START + i)) > 0.5f) *buttons |= n64_button_values[i];
        }
        *x += value(GameInput::X_AXIS_POS) - value(GameInput::X_AXIS_NEG);
        *y += value(GameInput::Y_AXIS_POS) - value(GameInput::Y_AXIS_NEG);
    }

    // Virtual controllers follow the scripted presses for their port (dev only). Main thread.
    void drive_virtual_pads() {
        if (virtual_pads.empty()) return;
        std::lock_guard lock{pads_mutex};
        for (int port = 0; port < ports; port++) {
            SDL_JoystickID id = port_pad[port];
            SDL_Joystick* j = nullptr;
            for (SDL_Joystick* v : virtual_pads) {
                if (v != nullptr && SDL_JoystickInstanceID(v) == id) j = v;
            }
            if (j == nullptr) continue;
            uint16_t b = 0;
            float x = 0, y = 0;
            bool any = false;
            blitz::dev_scripted_state(port, &b, &x, &y, &any);
            // The default controller bindings: A = south, B = west, Z = left trigger, L/R = shoulders
            // and right trigger, Start, D-pad, C buttons = right stick.
            auto btn = [&](SDL_GameControllerButton sb, uint16_t mask) { SDL_JoystickSetVirtualButton(j, sb, (b & mask) ? 1 : 0); };
            btn(SDL_CONTROLLER_BUTTON_A, 0x8000);
            btn(SDL_CONTROLLER_BUTTON_X, 0x4000);
            btn(SDL_CONTROLLER_BUTTON_START, 0x1000);
            btn(SDL_CONTROLLER_BUTTON_DPAD_UP, 0x0800);
            btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN, 0x0400);
            btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT, 0x0200);
            btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT, 0x0100);
            btn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER, 0x0020);
            btn(SDL_CONTROLLER_BUTTON_RIGHTSTICK, 0x0080);     // dev names R3 / R1 (dev_input.cpp)
            btn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 0x0040);
            SDL_JoystickSetVirtualAxis(j, SDL_CONTROLLER_AXIS_TRIGGERLEFT, (b & 0x2000) ? 32767 : 0);
            SDL_JoystickSetVirtualAxis(j, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, (b & 0x0010) ? 32767 : 0);
            SDL_JoystickSetVirtualAxis(j, SDL_CONTROLLER_AXIS_LEFTX, (Sint16)std::clamp(x * 32767.0f, -32768.0f, 32767.0f));
            SDL_JoystickSetVirtualAxis(j, SDL_CONTROLLER_AXIS_LEFTY, (Sint16)std::clamp(-y * 32767.0f, -32768.0f, 32767.0f));
            // Select and Guide are impossible pairs of C buttons (dev_input.cpp SELECT, GUIDE).
            const bool sel = (b & 0x0003) == 0x0003, gd = (b & 0x000C) == 0x000C;
            SDL_JoystickSetVirtualButton(j, SDL_CONTROLLER_BUTTON_BACK, sel ? 1 : 0);
            SDL_JoystickSetVirtualButton(j, SDL_CONTROLLER_BUTTON_GUIDE, gd ? 1 : 0);
            int cx = sel ? 0 : (b & 0x0001) ? 1 : (b & 0x0002) ? -1 : 0, cy = gd ? 0 : (b & 0x0004) ? 1 : (b & 0x0008) ? -1 : 0;
            SDL_JoystickSetVirtualAxis(j, SDL_CONTROLLER_AXIS_RIGHTX, (Sint16)(cx * 32767));
            SDL_JoystickSetVirtualAxis(j, SDL_CONTROLLER_AXIS_RIGHTY, (Sint16)(cy * 32767));
        }
    }
}

// RecompFrontend's ui_state.cpp and replay_screen.cpp: a controller press while this says yes is a hotkey combo's, not the menu's.
// Never from an SDL event watch: it waits on pads_mutex, held here while SDL's joystick lock is asked for (replay_screen.cpp).
// Live from the pads' own state (not the tick's last look), so Select itself, whose press the menu would otherwise take the
// moment it comes, is already the hotkey when its event arrives. Select's tap is let through on its release (controllers_update).
extern "C" int blitz_hotkey_held(void) {
    std::lock_guard lock{pads_mutex};
    for (const Pad& p : pads) {
        if (hotkey_down(p.controller)) return 1;
    }
    return 0;
}

// The hotkey itself, without a lock (safe in an event watch).
extern "C" int blitz_hotkey_pad_button(void) {
    switch (hotkey_mode.load()) {
        case 1: return SDL_CONTROLLER_BUTTON_RIGHTSTICK;
        case 2: return SDL_CONTROLLER_BUTTON_LEFTSTICK;
        default: return select_button;
    }
}

// The hotkey's name for the words that tell the player (Settings, hints, toasts).
extern "C" const char* blitz_hotkey_name(void) {
    switch (hotkey_mode.load()) { case 1: return "R3"; case 2: return "L3"; default: return select_button == SDL_CONTROLLER_BUTTON_TOUCHPAD ? "Touchpad" : "Select"; }
}

namespace blitz {
    bool recorder_stick(unsigned& dpad) {
        std::lock_guard lock{pads_mutex};
        for (const Pad& p : pads) {
            if (!recorder_stick_down(p.controller)) continue;
            auto on = [&](SDL_GameControllerButton b, unsigned bit) { return SDL_GameControllerGetButton(p.controller, b) ? bit : 0u; };
            dpad = on(SDL_CONTROLLER_BUTTON_DPAD_UP, 1) | on(SDL_CONTROLLER_BUTTON_DPAD_DOWN, 2) | on(SDL_CONTROLLER_BUTTON_DPAD_LEFT, 4) | on(SDL_CONTROLLER_BUTTON_DPAD_RIGHT, 8);
            return true;
        }
        // A live script's R3 on a PS5, which has no virtual pads (dev_input.cpp).
        if (virtual_pads.empty() && recorder_offered.load()) {
            uint16_t b = 0;
            float sx = 0, sy = 0;
            bool any = false;
            dev_scripted_state(0, &b, &sx, &sy, &any);
            if (b & 0x0080) {
                dpad = (b & 0x0800 ? 1u : 0u) | (b & 0x0400 ? 2u : 0u) | (b & 0x0200 ? 4u : 0u) | (b & 0x0100 ? 8u : 0u);
                return true;
            }
        }
        return false;
    }
    // The hotkey held on some pad: its right stick, which moves the bar.
    bool recorder_move_stick(float& x, float& y) {
        std::lock_guard lock{pads_mutex};
        for (const Pad& p : pads) {
            if (!SDL_GameControllerHasAxis(p.controller, SDL_CONTROLLER_AXIS_RIGHTX) || !hotkey_down(p.controller)) continue;
            x = SDL_GameControllerGetAxis(p.controller, SDL_CONTROLLER_AXIS_RIGHTX) / 32768.0f;
            y = SDL_GameControllerGetAxis(p.controller, SDL_CONTROLLER_AXIS_RIGHTY) / 32768.0f;
            return true;
        }
        return false;
    }
    const char* recorder_stick_name() { return recorder_button() == SDL_CONTROLLER_BUTTON_LEFTSTICK ? "L3" : "R3"; }

    SDL_GameController* pad_on_port(int port) { return controller_on(port); }  // crew.cpp
    // Dev (any thread): plug a virtual pad in or out (1-based), e.g. from the live command "PAD -2".
    void dev_virtual_pad(bool attach, int number) {
        std::lock_guard lock{requests_mutex};
        requests.emplace_back(attach, number);
    }

    // Dev (any thread): open Settings on a tab ("MENU controllers").
    void dev_open_menu(const std::string& tab) {
        std::lock_guard lock{requests_mutex};
        menu_request = tab.empty() ? "general" : tab;
    }

    // Any thread: text for the clipboard, set on the main thread (SDL's clipboard on a Mac, an iPhone, Windows or X11 isn't
    // for other threads; Copy Debug Info builds its text on one of its own, config.cpp).
    std::string clipboard_request;
    bool clipboard_pending = false;
    void set_clipboard_later(const std::string& text) {
        std::lock_guard lock{requests_mutex};
        clipboard_request = text;
        clipboard_pending = true;
    }

    // Any thread: open Settings, or close it if it's open (an Android device's Back button, BlitzActivity.deviceBack).
    void toggle_menu() {
        std::lock_guard lock{requests_mutex};
        menu_request = "\ttoggle";
    }

    // Dev (any thread): set a settings option as the Settings page would ("CONFIG general tv_mode true").
    void dev_set_option(const std::string& tab, const std::string& option, const std::string& value) {
        std::lock_guard lock{requests_mutex};
        config_requests.push_back({tab, option, value});
    }

    // After SDL_Init (main thread).
    void controllers_init() {
        int n = 0;
        if (const char* env = getenv("BLITZ_VIRTUAL_PADS")) n = std::clamp(atoi(env), 0, ports + 1);
        virtual_pads.assign(n, nullptr);
        for (int i = 0; i < n; i++) dev_virtual_pad(true, i + 1);
    }

    void ui_late_init();  // launcher.cpp
    bool player1_notice_to_settings();  // player1_notice.cpp: its notice up, Settings on the Players tab instead

    // Main thread, from update_gfx (about every millisecond); the device scan runs every 100 ms.
    void controllers_update() {
        ui_late_init();
        {
            static bool capturing = false;
            const bool now = recompui::is_context_capturing_input();
            if (capturing && !now) menu_closes++;
            capturing = now;
        }
        hotkey_mode = std::clamp(hotkey_button(), 0, 2);
        recorder_offered = !blitz::platform::touch_controls && blitz::recorder::available() && recorder_bar_live();
        blitz::ui::touch_only_refresh();  // ui_kit.cpp: what touch_only reads in the draw, which mustn't ask SDL
        std::vector<std::pair<bool, int>> todo;
        std::string menu;
        std::vector<std::array<std::string, 3>> configs;
        std::string clipboard;
        bool set_clipboard = false;
        {
            std::lock_guard lock{requests_mutex};
            todo.swap(requests);
            menu.swap(menu_request);
            configs.swap(config_requests);
            clipboard.swap(clipboard_request);
            set_clipboard = std::exchange(clipboard_pending, false);
        }
        if (set_clipboard) SDL_SetClipboardText(clipboard.c_str());
        for (const auto& [tab, option, value] : configs) {
            if (tab == "fullscreen") {  // dev: what the Fullscreen Button does
                recompui::config::graphics::toggle_fullscreen();
                fprintf(stderr, "[dev] fullscreen toggled\n");
                continue;
            }
            // A tab or option that isn't there threw and ended the app (dev CONFIG controllers ..., 2026-11-27): say so.
            recomp::config::Config* cp = nullptr;
            try {
                cp = &recompui::config::get_config(tab);
                (void)cp->get_option_value(option);
            }
            catch (const std::exception& e) {
                fprintf(stderr, "[dev] CONFIG %s %s: %s\n", tab.c_str(), option.c_str(), e.what());
                continue;
            }
            recomp::config::Config& c = *cp;
            recomp::config::ConfigValueVariant v;
            // Stored as the option's own type (a double setting given "0" would throw in save_config).
            bool is_double = std::holds_alternative<double>(c.get_option_value(option));
            if (value == "true" || value == "false") v = value == "true";
            else if (is_double && !value.empty() && value.find_first_not_of("0123456789.-") == std::string::npos) v = std::stod(value);
            else if (!value.empty() && value.find_first_not_of("0123456789") == std::string::npos) v = (uint32_t)std::stoul(value);
            else v = value;
            // A value of the wrong kind (an enum's name for its number) threw out of its change callback and ended the app.
            if (v.index() != c.get_option_value(option).index()) {
                fprintf(stderr, "[dev] %s.%s: '%s' isn't that option's kind of value (an enum takes its number)\n", tab.c_str(), option.c_str(), value.c_str());
                continue;
            }
            c.update_option_value(option, v);  // runs the option's change callbacks, like the page does
            c.save_config();
            fprintf(stderr, "[dev] %s.%s = %s\n", tab.c_str(), option.c_str(), value.c_str());
        }
        if (menu == "\ttoggle") {
            // Settings up (it captures input), close it; else open it. Its context id throws before it's built. Over player
            // 1's notice: Settings on the Players tab (player1_notice.cpp), as its Open Settings does.
            if (player1_notice_to_settings()) {}
            else if (recompui::is_context_capturing_input()) recompui::config::close();
            else if (ultramodern::is_game_started()) recompui::config::open();
        }
        else if (!menu.empty()) {
            recompui::config::set_tab(menu);  // first: opening keeps the selected tab (the launcher's Controls does this)
            recompui::config::open();
        }
        for (auto [attach, number] : todo) {
            if (number < 1 || number > (int)virtual_pads.size()) continue;
            SDL_Joystick*& j = virtual_pads[number - 1];
            if (attach && j == nullptr) {
                SDL_VirtualJoystickDesc desc{};
                desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
                desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
                desc.naxes = SDL_CONTROLLER_AXIS_MAX;
                desc.nbuttons = SDL_CONTROLLER_BUTTON_MAX;
                std::string name = "Blitz virtual pad " + std::to_string(number);
                desc.name = name.c_str();
                int index = SDL_JoystickAttachVirtualEx(&desc);
                j = index >= 0 ? SDL_JoystickOpen(index) : nullptr;
                if (j == nullptr) fprintf(stderr, "[pads] virtual pad failed: %s\n", SDL_GetError());
            }
            else if (!attach && j != nullptr) {
                SDL_JoystickID id = SDL_JoystickInstanceID(j);
                SDL_JoystickClose(j);
                j = nullptr;
                for (int i = 0; i < SDL_NumJoysticks(); i++) {
                    if (SDL_JoystickGetDeviceInstanceID(i) == id) SDL_JoystickDetachVirtual(i);
                }
            }
        }
        // Settings → General → Fullscreen Button, on any controller (on the press, not while held). Not on a phone or console,
        // always full screen (the option's hidden there; it's L3 + R3 by default).
        {
            static bool was_down = false;
            int mode = blitz::platform::desktop ? fullscreen_button() : 0;
            bool down = false;
            if (mode != 0) {
                std::lock_guard lock{pads_mutex};
                for (const Pad& p : pads) {
                    auto pressed = [&](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(p.controller, b) != 0; };
                    if (mode == 1 ? pressed(SDL_CONTROLLER_BUTTON_LEFTSTICK) && pressed(SDL_CONTROLLER_BUTTON_RIGHTSTICK)
                                  : pressed(SDL_CONTROLLER_BUTTON_GUIDE)) down = true;
                }
            }
            if (down && !was_down) recompui::config::graphics::toggle_fullscreen();
            was_down = down;
        }
        // The hotkey (Settings → General → Hotkey; Select unless it was changed to R3 or L3, and R3 also stands in L3 on a one-stick
        // handheld: hotkey_down), on any controller, the way handhelds' RetroArch hotkeys go (team, 2026-11-02, 11-15, 12-02). With it:
        //   R1 saves a state, L1 loads it (Settings → General → Save State Buttons);
        //   □ / ○ (or D-pad left / right) step the slot back / on, △ (or D-pad up) is Redo Play;
        //   R2 steps through the DS screens, on two screens (a toast says so elsewhere); L2 (or D-pad down on one screen) steps Screen Shape;
        //   D-pad down on two screens steps Companion Style (R2 alone does at play select in Companion: below);
        //   (4:3, 16:9, Full Screen: config.cpp);
        //   × tapped takes a screenshot (on its release), and × held 2 s turns Creator Mode on or off (its bar; a phone's pill;
        //   recorder.cpp: the team, 2026-11-29 on Select, 12-02 on ×).
        // Select as the hotkey: Select + Start opens or closes Settings, and Select tapped alone does too: its press is held back
        // and given to the menu on its release, if nothing else was pressed meanwhile. The Guide button (PS, Xbox, Home) opens
        // nothing (team, 2026-12-12: held, it turns a pad off, and it got in the way); it is only ever the Fullscreen Button,
        // where that's picked. Select is always the menu button when it isn't the hotkey (and a DualSense's touchpad press,
        // TOGGLE_MENU's default binding).
        // The others on the press. L3 + R3 alone is still the fullscreen button. While the hotkey is held the game gets no buttons
        // (read_controller) and the menu no events (ui_state.cpp, blitz_hotkey_held).
        {
            // A combo goes off on its button's press while the hotkey was already held (the tick before): turbo held and then
            // a stick clicked in while running sets nothing off (team: L3 + L1, turbo on an RG DS, loaded a state by accident).
            // L1 and R1 are the SDL shoulder buttons (an RG DS's too: BLITZ_SHOULDERS_ARE_TRIGGERS only moves the game's turbo and R
            // onto them); L2 and R2 are the analogue triggers or, on a handheld, plain keys (digital_trigger).
            static bool hotkey_before = false;
            static uint32_t down_before = 0, raw_last = 0;
            static uint32_t others_before = 0, others_last = 0;  // the buttons that would be a combo's, as of the tick before (all pads, hotkey or not)
            static bool tap_ok = false;             // nothing pressed since the hotkey went down: its release is a tap
            static SDL_JoystickID hotkey_pad = -1;  // which pad's hotkey it is, for the tap's event
            enum : uint32_t { k_save = 1, k_load = 2, k_next = 4, k_prev = 8, k_redo = 16, k_screens = 32, k_shot = 64, k_shape = 128, k_menu = 256, k_style = 512 };
            // D-pad down: on two screens the next Companion Style (2026-12-23, the team's Duo test build), L2 still Screen Shape; on one
            // screen Screen Shape as before.
            const bool two_screens = blitz_ds_active() != 0;
            const int mode = hotkey_mode.load();
            uint32_t down = 0, raw = 0, others = 0;  // raw: the combo buttons on any pad, hotkey or not
            bool any_hotkey = false;
            {
                std::lock_guard lock{pads_mutex};
                for (const Pad& p : pads) {
                    auto pressed = [&](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(p.controller, b) != 0; };
                    // Everything a press of which spoils a Select tap (any button but Select itself).
                    for (int b : {SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y,
                                  SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT,
                                  SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_LEFTSHOULDER,
                                  SDL_CONTROLLER_BUTTON_RIGHTSHOULDER}) {
                        if (pressed((SDL_GameControllerButton)b)) others |= 1u << b;
                    }
                    if (recorder_offered.load() && std::max(std::abs((int)SDL_GameControllerGetAxis(p.controller, SDL_CONTROLLER_AXIS_RIGHTX)),
                                                            std::abs((int)SDL_GameControllerGetAxis(p.controller, SDL_CONTROLLER_AXIS_RIGHTY))) > 16000) others |= 1u << 29;  // it moved the bar
                    if (trigger_down(p.controller, SDL_CONTROLLER_AXIS_TRIGGERLEFT)) others |= 1u << 30;
                    if (trigger_down(p.controller, SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) others |= 1u << 31;
                    const bool l2 = trigger_down(p.controller, SDL_CONTROLLER_AXIS_TRIGGERLEFT), r2 = trigger_down(p.controller, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
                    const bool states = savestate_buttons();
                    uint32_t bits = 0;  // what this pad's buttons would do with the hotkey held
                    if (states && pressed(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) bits |= k_save;
                    if (states && pressed(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) bits |= k_load;
                    if (states && (pressed(SDL_CONTROLLER_BUTTON_B) || pressed(SDL_CONTROLLER_BUTTON_DPAD_RIGHT))) bits |= k_next;
                    if (states && (pressed(SDL_CONTROLLER_BUTTON_X) || pressed(SDL_CONTROLLER_BUTTON_DPAD_LEFT))) bits |= k_prev;
                    if (pressed(SDL_CONTROLLER_BUTTON_Y) || pressed(SDL_CONTROLLER_BUTTON_DPAD_UP)) bits |= k_redo;
                    if (r2) bits |= k_screens;
                    if (pressed(SDL_CONTROLLER_BUTTON_A)) bits |= k_shot;
                    if (l2 || (!two_screens && pressed(SDL_CONTROLLER_BUTTON_DPAD_DOWN))) bits |= k_shape;
                    if (two_screens && pressed(SDL_CONTROLLER_BUTTON_DPAD_DOWN)) bits |= k_style;
                    if (mode == 0 && pressed(SDL_CONTROLLER_BUTTON_START)) bits |= k_menu;
                    raw |= bits;
                    if (!hotkey_down(p.controller)) continue;
                    any_hotkey = true;
                    hotkey_pad = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(p.controller));
                    down |= bits;
                }
            }
            // A combo is a button pressed after the hotkey: not down the tick before it, or, as the hotkey went down, the tick before that.
            const uint32_t fresh = any_hotkey ? (down & ~(hotkey_before ? down_before : raw_last)) : 0;
            // The tap: Select let go with nothing pressed since it went down (what was already held then doesn't count).
            if (any_hotkey && !hotkey_before) { tap_ok = !(others & ~others_last); others_before = others; }  // what was held the tick before it went down doesn't count; a button pressed in this very tick does
            else if (any_hotkey && (others & ~others_before)) tap_ok = false;
            if (any_hotkey) others_before = others;
            others_last = others;
            if (!any_hotkey && hotkey_before && mode == 0 && tap_ok && hotkey_pad != -1) {
                // The menu takes Select's press now it's up (blitz_hotkey_held says no): as a press and release of its own.
                // Settings, Back in the app's own screens and the launcher all take it as they would a Select pressed then.
                SDL_Event e{};
                e.type = SDL_CONTROLLERBUTTONDOWN;
                e.cbutton.which = hotkey_pad;
                e.cbutton.button = select_button;
                e.cbutton.state = SDL_PRESSED;
                SDL_PushEvent(&e);
                e.type = SDL_CONTROLLERBUTTONUP;
                e.cbutton.state = SDL_RELEASED;
                SDL_PushEvent(&e);
                fprintf(stderr, "[pads] %s tapped: menu\n", blitz_hotkey_name());
            }
            hotkey_before = any_hotkey;
            down_before = any_hotkey ? down : 0;
            raw_last = raw;
            // × with the hotkey: a screenshot when it's let go (or the hotkey is) inside 2 s, Creator Mode at 2 s (once per
            // hold, and then no screenshot).
            uint32_t shot_now = 0;
            {
                static uint32_t shot_since = 0;  // 0: no × press with the hotkey going on
                static bool shot_fired = false;
                const uint32_t t = SDL_GetTicks();
                if (fresh & k_shot) {
                    shot_since = t ? t : 1;
                    shot_fired = false;
                }
                else if (shot_since != 0) {
                    if (!(down & k_shot)) {  // × or the hotkey let go
                        if (!shot_fired) shot_now = k_shot;
                        shot_since = 0;
                    }
                    else if (!shot_fired && t - shot_since >= 2000) {
                        shot_fired = true;
                        if (ultramodern::is_game_started()) {
                            blitz::recorder::hold("hotkey + X");  // a phone: the pill; elsewhere the bar (recorder_bar.cpp)
                        }
                    }
                }
            }
            int now_op = 0;  // 1 save, 2 load, 3 next slot, 4 previous slot, 5 redo play, 6 next DS screen, 7 screenshot, 8 screen shape, 9 menu, 10 companion style
            if (fresh & k_save) now_op = 1;
            else if (fresh & k_load) now_op = 2;
            else if (fresh & k_next) now_op = 3;
            else if (fresh & k_prev) now_op = 4;
            else if (fresh & k_redo) now_op = 5;
            else if (fresh & k_screens) now_op = 6;
            else if (shot_now & k_shot) now_op = 7;
            else if (fresh & k_shape) now_op = 8;
            else if (fresh & k_menu) now_op = 9;
            else if (fresh & k_style) now_op = 10;
            hotkey_held = any_hotkey;
            // Settings up, L2 + R2 held 3 s on any controller: the Development rows shown or hidden (config.cpp).
            {
                static uint32_t both_since = 0;
                static bool fired = false;
                bool both = false;
                if (recompui::is_context_capturing_input()) {  // Settings (or another menu) up; its id throws before it's built
                    if (digital_trigger[0].load() && digital_trigger[1].load()) both = true;
                    std::lock_guard lock{pads_mutex};
                    for (const Pad& p : pads) {
                        if (SDL_GameControllerGetAxis(p.controller, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 24000 &&
                            SDL_GameControllerGetAxis(p.controller, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 24000) both = true;  // not 16000: an SDL virtual pad's idle trigger reads ~16384
                    }
                }
                const uint32_t now = SDL_GetTicks();
                if (!both) {
                    both_since = 0;
                    fired = false;
                }
                else if (both_since == 0) both_since = now;
                else if (!fired && now - both_since >= 3000) {
                    fired = true;
                    toggle_development();
                }
            }
            // R1 at play select, without the hotkey: Instant Replay of the last play (team). On a fresh press only: R1 is
            // watched every tick, so letting go of L3 before R1, or holding R1 as play select comes up, opens nothing.
            {
                static bool r1_was = false;
                bool r1_now = false;
                {
                    std::lock_guard lock{pads_mutex};
                    for (const Pad& p : pads) {
                        if (SDL_GameControllerGetButton(p.controller, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) r1_now = true;
                    }
                }
                if (r1_now && !r1_was && !any_hotkey && blitz_play_mode() == 1 && !recompui::is_context_capturing_input()) replay_open();
                r1_was = r1_now;
            }
            // R2 at play select, in Companion on two screens: the next Companion Style (2026-12-24). The game has no use for its R
            // there (Turbo, L1 and L2, turns the page). A fresh press only, like R1: a trigger still held from running as play
            // select comes up isn't one, nor one the hotkey was held for. In Both and Stylus R2 alone does nothing new.
            {
                static bool r2_was = false;
                bool r2_now = false;
                {
                    std::lock_guard lock{pads_mutex};
                    for (const Pad& p : pads) {
                        if (trigger_down(p.controller, SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) r2_now = true;
                    }
                }
                if (r2_now && !r2_was && !any_hotkey && blitz_play_mode() == 1 && blitz_ds_active() && blitz_ds_screen_mode == 1 &&
                    !recompui::is_context_capturing_input() && !replay_is_open()) blitz::ds_style_next();
                r2_was = r2_now;
            }
            if (now_op != 0 && !(now_op <= 5 && replay_is_open())) {  // no states or Redo under a replay
                if (now_op <= 2) blitz_savestate_request(now_op);
                else if (now_op == 5) blitz_redo_request();
                else if (now_op == 6) { if (blitz_ds_active()) blitz::ds_screens_next(); else blitz::post_status("Two screens only"); }
                else if (now_op == 7) blitz::capture_screenshot();
                else if (now_op == 8) blitz::screen_shape_next();
                else if (now_op == 9) blitz::toggle_menu();
                else if (now_op == 10) blitz::ds_style_next();
                else blitz_savestate_slot_step(now_op == 3 ? 1 : -1);
            }
        }
        phone_pads_update();
        static uint32_t last = 0;
        uint32_t now = SDL_GetTicks();
        if (now - last >= 100) {
            last = now;
            reconcile();
            std::lock_guard lock{pads_mutex};
            for (Pad& p : pads) {
                if (p.flash_until != 0 && (int32_t)(p.flash_until - now) <= 0 && p.port >= 0) {
                    p.flash_until = 0;
                    const uint8_t* c = port_colour[p.port];
                    SDL_GameControllerSetLED(p.controller, c[0], c[1], c[2]);
                }
            }
        }
        drive_virtual_pads();
    }

    // For the Controllers settings tab: what plays as each player ("" = nobody).
    std::array<std::string, ports> port_descriptions() {
        std::array<std::string, ports> out;
        std::lock_guard lock{pads_mutex};
        for (const Pad& p : pads) {
            if (p.port < 0) continue;
            std::string d = std::string(type_name(p.controller)) == "Controller" ? p.name : type_name(p.controller);
            // "DualSense · battery OK"; the launcher's chips keep only the part before " · " (launcher.cpp).
            switch (SDL_JoystickCurrentPowerLevel(SDL_GameControllerGetJoystick(p.controller))) {
                case SDL_JOYSTICK_POWER_WIRED: d += " \xC2\xB7 USB"; break;
                case SDL_JOYSTICK_POWER_FULL: d += " \xC2\xB7 battery full"; break;
                case SDL_JOYSTICK_POWER_MEDIUM: d += " \xC2\xB7 battery OK"; break;
                case SDL_JOYSTICK_POWER_LOW: case SDL_JOYSTICK_POWER_EMPTY: d += " \xC2\xB7 battery low"; break;
                default: break;
            }
            out[p.port] = d;
        }
        if (out[0].empty()) out[0] = "Keyboard";
        else out[0] += " + Keyboard";
        return out;
    }

    // Settings → Players: a player's controller's "Buttons" choice, and the next one (UI thread; applied by reconcile).
    std::string port_layout(int port) {
        static const char* names[4] = {"Auto", "PlayStation", "Xbox", "Switch"};
        std::lock_guard lock{pads_mutex};
        for (const Pad& p : pads) {
            if (p.port != port) continue;
            layouts_load();
            const std::string guid = guid_of(p.controller);
            return names[layout_choice.count(guid) ? layout_choice[guid] : 0];
        }
        return "";
    }
    void port_layout_set(int port, int v) {  // the live command PADLAYOUT <player 1-4> <0-3>
        std::lock_guard lock{pads_mutex};
        for (const Pad& p : pads) {
            if (p.port != port || v < 0 || v > 3) continue;
            layouts_load();
            layout_choice[guid_of(p.controller)] = v;
            layouts_save();
        }
    }
    void port_layout_next(int port) {
        std::lock_guard lock{pads_mutex};
        for (const Pad& p : pads) {
            if (p.port != port) continue;
            layouts_load();
            int& v = layout_choice[guid_of(p.controller)];
            v = (v + 1) % 4;
            layouts_save();
        }
    }

    // Rumble and flash the light bar white on the player's controller. UI thread.
    void identify_port(int port) {
        std::lock_guard lock{pads_mutex};
        for (Pad& p : pads) {
            if (p.port != port) continue;
            SDL_GameControllerSetLED(p.controller, 255, 255, 255);
            if (SDL_GameControllerRumble(p.controller, 0x9000, 0x9000, 400) == 0) p.pulse_until = SDL_GetTicks() + 400;
            p.flash_until = SDL_GetTicks() + 600;
        }
    }

    // Swap the controllers of two players (either may be empty). UI thread.
    void swap_ports(int a, int b) {
        if (a < 0 || b < 0 || a >= ports || b >= ports || a == b) return;
        std::lock_guard lock{pads_mutex};
        std::swap(port_pad[a], port_pad[b]);
        for (Pad& p : pads) {
            if (p.port == a) p.port = b;
            else if (p.port == b) p.port = a;
            else continue;
            last_port[p.key] = p.port;
            show_port(p);
        }
        rumble_level[a] = rumble_level[b] = 0;
        if (port_pad[0] >= 0) p1_lost_at = 0;  // Make Player 1 (or a Swap) gave port 1 a controller
    }

    // Player 1's controller went and no other took its place: since when (SDL ticks), 0 if not.
    uint32_t player1_lost_since() { return p1_lost_at.load(); }

    // The button icons a port's player sees in the game (button_glyphs.cpp, game thread): 0 PlayStation,
    // 1 Xbox, 2 Switch, 3 N64 (the game's own). Each player's controller, unless Button Icons picks one
    // style; a port with no controller, or one we don't know, shows PlayStation.
    int port_glyph_family(int port) {
        int mode = icon_mode;
        if (mode != 0) return mode - 1;
        int fam = port >= 0 && port < ports ? port_family[port].load() : -1;
        return fam < 0 ? 0 : fam;
    }

    // The port that last pressed a button: it drives the game's menus (their footer icons follow it).
    int menu_owner_port() {
        return menu_owner;
    }

    // Which player (0-3) an SDL joystick plays as, or -1 (phone_pads.cpp shows it on the phone).
    int port_of_joystick(SDL_JoystickID id) {
        std::lock_guard lock{pads_mutex};
        for (int port = 0; port < ports; port++) if (port_pad[port] == id) return port;
        return -1;
    }

    bool port_rumbling(int port) {
        return port >= 0 && port < ports && rumble_on[port];
    }

    bool port_connected(int port) {
        if (port == 0) return true;  // the keyboard, or the first controller
        std::lock_guard lock{pads_mutex};
        return port > 0 && port < ports && port_pad[port] >= 0;
    }

    // Game thread (osContGetReadData).
    bool port_input(int port, uint16_t* buttons, float* x, float* y) {
        *buttons = 0;
        *x = 0;
        *y = 0;
        if (!port_connected(port)) return false;
        if (port > 0) game_port_plugged(port);  // joined after the game last looked at its ports (controller_pak.cpp)
        if (recompinput::game_input_disabled()) return true;
        uint16_t combo_buttons = 0;
        {
            std::lock_guard lock{pads_mutex};
            if (SDL_GameController* c = controller_on(port)) read_controller(c, buttons, x, y, &combo_buttons);
        }
        if (port == 0) {
            read_keyboard(buttons, x, y);
            touch_controls_read(buttons, x, y);  // a phone's on-screen controls (touch_controls.cpp)
        }
        if (port == blitz_touch_port()) {  // player 1, or whoever's in the game if he isn't
            ds_input_read(buttons);  // BLITZ DS's taps (ds_view.cpp)
            stylus_read(buttons);    // BLITZ DS's tiles (ds_stylus.cpp)
        }
        if (port >= 0 && port < ports) {
            if (const uint32_t n = menu_closes.load(); n != menu_closes_seen[port]) {
                menu_closes_seen[port] = n;
                menu_close_held[port] = *buttons;
                if (*buttons) fprintf(stderr, "[pads] player %d: 0x%04X held as the menu closed, kept from the game until let go\n", port + 1, *buttons);
            }
            if (const uint16_t m = menu_close_held[port]) {
                menu_close_held[port] = *buttons & m;
                *buttons &= (uint16_t)~m;
            }
            // A combo's button still down as the hotkey is let go (Select up before R2) isn't the game's either, until it's let
            // go. What was held before the hotkey went down (turbo) still is.
            static uint16_t before_combo[ports] = {};
            if (combo_buttons != 0) menu_close_held[port] |= combo_buttons & ~before_combo[port];
            else before_combo[port] = *buttons;
            if (*buttons & ~last_buttons[port]) menu_owner = port;  // a new press
            last_buttons[port] = *buttons;
        }
        *x = std::clamp(*x, -1.0f, 1.0f);
        *y = std::clamp(*y, -1.0f, 1.0f);
        return true;
    }

    // Game thread (osMotorStart/Stop). The game rumbles only during play (its flag 0x8002B068) and
    // never checks the pak type, so player 1 rumbles too while keeping the Controller Pak for saves;
    // Settings → General → Player 1 Rumble can turn that off. Note for runtime changes: this relies on
    // __osMotorAccess passing commands through without the ROM's "motor initialised" status check.
    void port_set_rumble(int port, bool on) {
        static const bool log = getenv("BLITZ_RUMBLE_LOG") != nullptr;
        if (log) fprintf(stderr, "[rumble] port %d %s\n", port + 1, on ? "on" : "off");
        if (port == 0 && on && !player1_rumble()) on = false;
        if (port >= 0 && port < ports) rumble_on[port] = on;
    }

    uint32_t rumble_calls = 0, rumble_slow = 0, rumble_report_at = 0;
    double rumble_total_ms = 0, rumble_max_ms = 0;

    // Every VI: ramp each port's motor the way an N64 Rumble Pak spins up and down.
    void ports_update_rumble() {
        double strength = recompui::config::general::get_rumble_strength();
        std::lock_guard lock{pads_mutex};
        for (int port = 0; port < ports; port++) {
            float& level = rumble_level[port];
            if (rumble_on[port]) level = std::min(1.0f, level + 0.17f);
            else level = std::max(0.0f, level * 0.92f - 0.01f);
            float smooth = level * level * (3.0f - 2.0f * level);
            uint32_t now = SDL_GetTicks();
            for (Pad& p : pads) {
                if (p.port != port || p.rumble_failed || (int32_t)(p.pulse_until - now) > 0) continue;
                uint16_t s = (uint16_t)(smooth * strength * 0xFFFF / 100);
                const uint64_t t0 = SDL_GetPerformanceCounter();
                if (SDL_GameControllerRumble(p.controller, 0, s, 1000000) != 0 && s != 0) p.rumble_failed = true;
                // Timed (2026-11-28): the team's iPhone hitched only with his Pro Controller in use; this runs on the VI thread.
                const double ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
                rumble_calls++;
                rumble_total_ms += ms;
                rumble_max_ms = std::max(rumble_max_ms, ms);
                if (ms > 8.0) rumble_slow++;
            }
        }
        uint32_t now = SDL_GetTicks();
        if (rumble_report_at == 0) rumble_report_at = now;
        if (now - rumble_report_at >= 5000) {
            if (rumble_calls > 0 && rumble_total_ms > 1.0)
                fprintf(stderr, "[rumble] 5 s: %u calls, %.1f ms in all, slowest %.1f ms, %u over 8 ms\n", rumble_calls, rumble_total_ms, rumble_max_ms, rumble_slow);
            rumble_calls = rumble_slow = 0;
            rumble_total_ms = rumble_max_ms = 0;
            rumble_report_at = now;
        }
    }
}
