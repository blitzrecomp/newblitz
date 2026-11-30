// Settings tabs. M2 uses the runtime's stock General/Graphics/Controls/Sound tabs;
// Blitz-specific options (M4) get added here.
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

#include "blitz_config.h"
#include "recompui/config.h"
#include "SDL2/SDL.h"
#include "recompui/recompui.h"
#include "ultramodern/config.hpp"
#include "recompinput/recompinput.h"
#include "util/file.h"
#include "librecomp/game.hpp"  // recomp::get_config_path: graphics.json there before the first launch
#include "blitz_host.h"
#include "blitz_platform.h"
#include "../main/os_shell.h"
#include "miniz.h"
#include <ctime>

extern "C" volatile int blitz_ds_screen_mode;  // tall_view.cpp

extern "C" void blitz_rt64_render_to_ram(int mode);  // rt64_raster_shader_cache.cpp
extern "C" int blitz_ds_active(void);  // ds_view.cpp: a second screen in use (Screen Shape: no 16:9 there)

#if defined(__ANDROID__)
#include <dlfcn.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
extern double blitz_2x_scale;  // rt64_render_context.cpp
extern "C" void plume_narrow_barriers(int on);  // Plume
#endif

namespace {
#if defined(__ANDROID__)
    // The GPU's Vulkan vendor ID (0x13B5 Arm Mali, 0x5143 Qualcomm Adreno), 0 when it can't be read: a short-lived instance of
    // our own through libvulkan.so, before RT64 makes its own. Only asked on a first launch (refresh_default_for_device).
    uint32_t vulkan_vendor_id() {
        void* lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (lib == nullptr) return 0;
        uint32_t vendor = 0;
        auto get_proc = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
        auto create = get_proc != nullptr ? (PFN_vkCreateInstance)get_proc(nullptr, "vkCreateInstance") : nullptr;
        VkInstance instance = VK_NULL_HANDLE;
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "New Blitz (GPU check)";
        app.apiVersion = VK_API_VERSION_1_0;
        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo = &app;
        if (create != nullptr && create(&info, nullptr, &instance) == VK_SUCCESS) {
            auto enumerate = (PFN_vkEnumeratePhysicalDevices)get_proc(instance, "vkEnumeratePhysicalDevices");
            auto properties = (PFN_vkGetPhysicalDeviceProperties)get_proc(instance, "vkGetPhysicalDeviceProperties");
            auto destroy = (PFN_vkDestroyInstance)get_proc(instance, "vkDestroyInstance");
            VkPhysicalDevice device = VK_NULL_HANDLE;
            uint32_t count = 1;  // the first, as RT64 picks on a phone (one GPU)
            if (enumerate != nullptr && properties != nullptr) {
                const VkResult r = enumerate(instance, &count, &device);
                if ((r == VK_SUCCESS || r == VK_INCOMPLETE) && count > 0 && device != VK_NULL_HANDLE) {
                    VkPhysicalDeviceProperties p{};
                    properties(device, &p);
                    vendor = p.vendorID;
                }
            }
            if (destroy != nullptr) destroy(instance, nullptr);
        }
        dlclose(lib);
        return vendor;
    }
#endif

    // Settings → Graphics → Framerate's default for this device, for a player who never chose: decided on a first launch only
    // (no graphics.json, nor its backup, before the settings loaded), so a saved choice always stands. On Android with a Mali
    // GPU it's Original: the team's Mali-G57 phone (Coosea SN512C, 2026-11-29) took 3 VIs for ~10% of frames with Display's
    // in-between frames and ran smoothly on Original, Potato Mode off. Adreno and the rest, iOS and computers keep Display.
    void refresh_default_for_device(bool first_launch) {
#if defined(__ANDROID__)
        using ultramodern::renderer::RefreshRate;
        recomp::config::Config& g = recompui::config::get_config(recompui::config::graphics::id);
        namespace opt = recompui::config::graphics::options;
        const char* names[] = {"Original", "Display", "Manual"};
        const uint32_t saved = std::get<uint32_t>(g.get_option_value(opt::rr_option));
        if (!first_launch) {
            fprintf(stderr, "[device] refresh default: not decided again (Framerate saved as %s)\n", saved < 3 ? names[saved] : "?");
            return;
        }
        const uint32_t vendor = vulkan_vendor_id();
        if (vendor == 0x13B5 && saved == (uint32_t)RefreshRate::Display) {
            g.update_option_value(opt::rr_option, (uint32_t)RefreshRate::Original);
            g.save_config();  // its save callback hands the renderer the change
            fprintf(stderr, "[device] refresh default: Original (a Mali GPU, vendor 0x13B5; first launch)\n");
        }
        else {
            fprintf(stderr, "[device] refresh default: %s (GPU vendor 0x%04X; first launch)\n", saved < 3 ? names[saved] : "?", vendor);
        }
#else
        (void)first_launch;
#endif
    }
}
namespace blitz {
    // Configs live in a growing list: look them up when read, never keep a reference.
    bool player1_rumble() {
        return std::get<bool>(recompui::config::get_general_config().get_option_value("p1_rumble"));
    }

    // Settings → General → Redo Play and Save State Buttons (savestate.cpp, controllers.cpp).
    // Settings → General → Button Icons: 0 each player's own controller, 1 PlayStation, 2 Xbox, 3 Switch,
    // 4 N64 (the game's own). Stored as "button_icon_mode": the earlier "button_icons" (PlayStation / Xbox /
    // Match Player 1) saved its default, which would otherwise hide the new one.
    int button_icons() {
        return (int)std::get<uint32_t>(recompui::config::get_general_config().get_option_value("button_icon_mode"));
    }

    bool redo_play_enabled() {
        // Potato Mode keeps the last play only and no menu step-back (savestate.cpp): on an RG DS the step-back's snapshots
        // (8 MB at every confirm, 11 of them) pushed the game out to swap (team, 2026-11-02). Below 800 MB, none at all.
        if (getenv("BLITZ_LEAN") != nullptr && SDL_GetSystemRAM() < 800) return false;
        return std::get<bool>(recompui::config::get_general_config().get_option_value("redo_play"));
    }

    bool savestate_buttons() {
        return std::get<bool>(recompui::config::get_general_config().get_option_value("savestate_buttons"));
    }

    // Settings → General → Fullscreen Button: 0 off, 1 L3 + R3, 2 Home (PS) button.
    int fullscreen_button() {
        return (int)std::get<uint32_t>(recompui::config::get_general_config().get_option_value("fullscreen_button"));
    }

    bool firstrun_unfinished();  // firstrun.cpp

    bool skip_launcher() {
        // About 1 GB of RAM: straight into the game (BlitzActivity), once setup is done. Its first run waits on the launcher
        // for setup (firstrun.cpp) like everywhere else; only the ROM came first, from BlitzRomFirst.java.
        if (getenv("BLITZ_LEAN") != nullptr) return !firstrun_unfinished();
        // Settings → Main Menu from a game leaves this mark on its way out (main.cpp leave_to_main_menu): this start
        // opens on the launcher, once.
        std::error_code ec;
        const std::filesystem::path mark = recompui::file::get_app_folder_path() / "open_launcher";
        if (std::filesystem::exists(mark, ec)) {
            std::filesystem::remove(mark, ec);
            fprintf(stderr, "[launcher] opened from Settings → Main Menu: the launcher this time\n");
            return false;
        }
        // No launcher at every start (team, 2026-11-15): once setup is done the app starts straight into the game. The
        // launcher's items are in Settings (General: Main Menu, Blitz Builder, Change ROM; the Add-Ons tab; Teams → Game);
        // the setup screens only come up by themselves on the first run, and while setup isn't done (Finish Setup).
        // Launcher at Start is gone with it (its saved value is ignored).
        return !firstrun_unfinished();
    }
}

extern "C" int blitz_skip_rumble_screen(void) {
    if (getenv("BLITZ_LEAN") != nullptr) return 1;
    return std::get<bool>(recompui::config::get_general_config().get_option_value("skip_rumble_screen")) ? 1 : 0;
}

extern "C" int blitz_skip_intros(void) {
    if (getenv("BLITZ_LEAN") != nullptr) return 1;
    return std::get<bool>(recompui::config::get_general_config().get_option_value("skip_intros")) ? 1 : 0;
}

namespace {
    // Settings → General → TV Mode: full screen, widescreen and the 16:9 HUD in one switch, for playing
    // on a TV (an HDMI cable, or AirPlay to an Apple TV). Written into the Graphics settings, so it
    // lasts; switching it off goes back to a window and leaves the rest.
    void apply_tv_mode(bool on) {
        using namespace ultramodern::renderer;
        recomp::config::Config& g = recompui::config::get_config(recompui::config::graphics::id);
        namespace opt = recompui::config::graphics::options;
        // update_option_value: TV Mode is on the Graphics tab (1.0.5), whose rows show the change at once.
        g.update_option_value(opt::wm_option, (uint32_t)(on ? WindowMode::Fullscreen : WindowMode::Windowed));
        if (on) {
            g.update_option_value(opt::ar_option, (uint32_t)AspectRatio::Expand);
            g.update_option_value(opt::hr_option, (uint32_t)HUDRatioMode::Clamp16x9);
        }
        g.save_config();
        GraphicsConfig c = get_graphics_config();
        c.wm_option = on ? WindowMode::Fullscreen : WindowMode::Windowed;
        if (on) {
            c.ar_option = AspectRatio::Expand;
            c.hr_option = HUDRatioMode::Clamp16x9;
        }
        set_graphics_config(c);
    }
}

extern "C" void blitz_hitch_log_set(int on);  // dev_monitor.cpp

namespace blitz {
    void post_status(const std::string& msg);  // notices.cpp: a toast
    void show_development(bool on);            // below
    void autopilot_rows_visible(bool on);      // autopilot.cpp
    // Two-Screen Sharpness's option, renamed when its default went up (2026-11-15) so installs that saved 1x get the new one.
    constexpr const char* potato_sharpness_id = "potato_two_screen_sharpness";
    std::string install_signed_until();        // install_expiry.cpp: "Signed until 21 Nov 2026.", or empty
    // A second screen has been seen this run (ds_view.cpp, from the host's surface, whatever Two Screens says).
    std::atomic<bool> second_screen_seen{false};
    void ds_set_swapped(bool on);  // ds_view.cpp
    void host_send_logs(const std::filesystem::path& zip);  // platform_android.cpp
    void set_clipboard_later(const std::string& text);      // controllers.cpp: on the main thread
    void host_set_swap_screens(bool swap);
    void app_restart_needed(const char* setting);  // main.cpp: Restart starts the whole app again (a setting read at launch)
    void host_set_potato(bool on);
    void host_set_potato_two_screens(bool on);
    void tall_set(const std::string& name, float value);  // tall_view.cpp
    void two_screens_apply(bool all);           // settings_tabs.cpp: the camera and Custom Layout's dials
    void two_screens_found();
    void two_screens_tab_visible(bool visible);
    void settings_hold_redraw();                // settings_hold.cpp: shown on the moment held under Settings
    extern std::atomic<bool> settings_freeze_on;
    std::atomic<bool> ds_screens_step{false};
    void ds_screens_next() { ds_screens_step = true; }  // controllers.cpp, the game thread: done in ds_screens_update
    // The hotkey + D-pad down (controllers.cpp) or F10 (capture.cpp), from any thread: Screen Shape's next choice, on the UI
    // tick (ds_screens_update).
    std::atomic<bool> screen_shape_step{false};
    void screen_shape_next() { screen_shape_step = true; }
    void screen_shape_update() {
        using ultramodern::renderer::AspectRatio;
        namespace opt = recompui::config::graphics::options;
        // Two screens (team, 2026-11-29): only 4:3 or Full Screen. RT64's 16:9 shape skips the two-screen layout, so a saved
        // 16:9 (picked on a phone, say) becomes Full Screen once the second screen is found.
        const bool two_screens = blitz_ds_active() != 0;
        if (two_screens) {
            recomp::config::Config& g = recompui::config::get_config(recompui::config::graphics::id);
            if ((AspectRatio)std::get<uint32_t>(g.get_temp_option_value(opt::ar_option)) == AspectRatio::Manual) {
                g.update_option_value(opt::ar_option, (uint32_t)AspectRatio::Expand);  // applied and saved by its callback
                fprintf(stderr, "[gfx] screen shape: 16:9 isn't offered on two screens: Full Screen\n");
            }
        }
        if (!screen_shape_step.exchange(false)) return;
        recomp::config::Config& g = recompui::config::get_config(recompui::config::graphics::id);
        const AspectRatio now = (AspectRatio)std::get<uint32_t>(g.get_temp_option_value(opt::ar_option));
        // 4:3 → 16:9 → Full Screen → 4:3, the row's order; on two screens 4:3 ↔ Full Screen.
        const AspectRatio next = two_screens ? (now == AspectRatio::Original ? AspectRatio::Expand : AspectRatio::Original)
            : now == AspectRatio::Original ? AspectRatio::Manual : now == AspectRatio::Manual ? AspectRatio::Expand : AspectRatio::Original;
        g.update_option_value(opt::ar_option, (uint32_t)next);  // its change callback applies and saves it (init_config)
        blitz::post_status(next == AspectRatio::Original ? "Screen: 4:3" : next == AspectRatio::Manual ? "Screen: 16:9" : "Screen: Full Screen");
    }
    // Every UI tick (ds_view.cpp).
    void ds_screens_update() {
        screen_shape_update();
        if (!ds_screens_step.exchange(false)) return;
        static const char* names[4] = {"Both Screens", "Game + Companion", "Stylus", "Controller"};
        recomp::config::Config& g = recompui::config::get_general_config();
        uint32_t next = (std::get<uint32_t>(g.get_option_value("ds_screens")) + 1) % 4;
        // With a controller in hand the touch controller isn't needed: skip it (team, 2026-11-27). Still in Settings.
        if (next == 3 && SDL_NumJoysticks() > 0) next = 0;
        g.update_option_value("ds_screens", next);
        g.save_config();
        blitz_ds_screen_mode = (int)next;
        blitz::post_status(names[next]);
    }
    // Camera Zoom Out's choices, in the order of its options (ds_zoom): the factor on the game's own distance.
    float ds_zoom_for(uint32_t choice) {
        static const float zoom[] = {1.0f, 1.05f, 1.10f, 1.125f, 1.15f, 1.20f, 1.25f, 1.30f};
        return zoom[std::min<uint32_t>(choice, uint32_t(sizeof(zoom) / sizeof(zoom[0])) - 1)];
    }
    // The host has a second screen (ds_view.cpp; called again for each frame it's there): Two Screens and Swap Screens
    // show, even while Two Screens is off, so it can be turned back on.
    void ds_second_seen() {
        if (second_screen_seen.exchange(true)) return;
        two_screens_tab_visible(true);  // Settings → Two Screens
        show_development(std::get<bool>(recompui::config::get_general_config().get_option_value(recompui::config::general::options::debug_mode)));
    }
    // Two screens found (ds_view.cpp): their settings show, and take hold.
    void ds_settings_found() {
        recomp::config::Config& g = recompui::config::get_general_config();
        g.update_option_hidden("ds_tilt", false);
        g.update_option_hidden("ds_zoom", false);
        g.update_option_hidden("ds_screens", false);
        blitz_ds_screen_mode = (int)std::get<uint32_t>(g.get_option_value("ds_screens"));
        two_screens_found();  // Field Ahead and Camera Zoom Out, or Custom Layout (settings_tabs.cpp)
    }
    bool potato_two_screens() {
#if defined(__ANDROID__)
        // A run recipe (BlitzRecipe.java) says first in all of these: for this run, and nothing of it is saved.
        if (const char* recipe = getenv("BLITZ_RECIPE_TWO")) return recipe[0] == '1';
        return std::get<bool>(recompui::config::get_general_config().get_option_value("potato_two_screens_on"));
#else
        return true;
#endif
    }

#if defined(__ANDROID__)
    static int frame_copy_for(uint32_t choice) {
        const char* recipe = getenv("BLITZ_RECIPE_FRAME_COPY");
        return recipe != nullptr ? atoi(recipe) : (int)choice;
    }
    // Two-Screen Sharpness: 1 is the original resolution (hold_caps, ds_view.cpp), and the rest 2x at that scale (blitz_2x_scale).
    static double sharpness_scale_for(uint32_t choice) {
        const char* recipe = getenv("BLITZ_RECIPE_SCALE");
        return recipe != nullptr ? atof(recipe) : 1.0 + 0.25 * (double)choice;
    }
    // What 2x draws at. Sharpness 1x is the original resolution, which hold_caps chooses by itself: taken as a scale, it would have
    // a one-screen run in Potato Mode logging 2x and drawing 1x.
    static double two_x_scale(double sharpness) { return sharpness > 1.0 ? sharpness : 2.0; }
    static bool narrow_waits_for(uint32_t choice) {
        if (getenv("BLITZ_SAFE_START") != nullptr) return false;  // whatever's saved or posted (BlitzActivity.safeStartCheck)
        const char* recipe = getenv("BLITZ_RECIPE_BARRIERS");
        return recipe != nullptr ? strcmp(recipe, "narrow") == 0 : choice == 0;
    }
    double potato_scale() {
        return sharpness_scale_for(std::get<uint32_t>(recompui::config::get_general_config().get_option_value(potato_sharpness_id)));
    }
    bool potato_narrow_waits() {
        return narrow_waits_for(std::get<uint32_t>(recompui::config::get_general_config().get_option_value("potato_waits")));
    }
#endif

    int potato_frame_copy() {
#if defined(__ANDROID__)
        return frame_copy_for(std::get<uint32_t>(recompui::config::get_general_config().get_option_value("potato_frame_copy")));
#else
        return 1;
#endif
    }

    bool two_screens_setting() {
        if (getenv("BLITZ_LEAN") != nullptr) return potato_two_screens();
        return std::get<bool>(recompui::config::get_general_config().get_option_value("two_screens"));
    }
    void hints_reset();                       // hints.cpp
    std::string stored_rom_display_name();     // known_roms.cpp
#if BLITZ_MODERN
    std::string active_pack_id();              // content_pack_tp.cpp
    std::string rosters_status();              // rosters_live.cpp: which roster day this device has
#endif

    // Runs a menu button's work on its own thread. Menu callbacks run holding the UI lock, and debug_info asks SDL
    // for the controllers (its joystick lock), while SDL's event thread holds that lock and waits on the UI one
    // (tap_watch): on the RG DS, Save Logs froze the game that way. One at a time; a second press while one runs
    // is dropped.
    void off_ui_thread(std::function<void()> work) {
        static std::atomic<bool> busy{false};
        if (busy.exchange(true)) return;
        std::thread([work = std::move(work)] {
            work();
            busy = false;
        }).detach();
    }

    // The Development rows (the team's settings pass): for chasing problems, not for playing. Shown by seven presses of About or
    // L2 + R2 held 3 s in Settings, and they stay shown (debug_mode, general.json) until hidden the same way.
    void show_development(bool on) {
        autopilot_rows_visible(on);  // Rules → Autopilot: internal (1.0.8)
        blitz_hitch_log_set(on ? 1 : 0);  // dev_monitor.cpp: the hitch hunt's [mark] [draw] [gap] lines
        recomp::config::Config& g = recompui::config::get_general_config();
        const bool second = second_screen_seen.load();
        const bool lean = getenv("BLITZ_LEAN") != nullptr;
#if defined(__ANDROID__)
        const bool android = true;
#else
        const bool android = false;
#endif
        for (const char* id : {"fps_counter", "copy_debug_info", "experimental_resume"}) g.update_option_hidden(id, !on);
        for (const char* id : {"potato_waits", "potato_frame_copy"}) g.update_option_hidden(id, !(on && lean));
        // Two-Screen Sharpness: in sight whenever Potato Mode has two screens (the team looked for it on the RG DS, 2026-11-15).
        g.update_option_hidden(potato_sharpness_id, !(lean && (on || potato_two_screens())));
        // Two Screens and Swap Screens: an Android device's with a second screen (a phone with one has no use for them;
        // Potato Mode has its own Two Screens row); the Mac's test windows.
        g.update_option_hidden("two_screens", !((android && !lean && second) || on));
        g.update_option_hidden("swap_screens", !((android && second) || on));
        two_screens_tab_visible(second || on);  // Settings → Two Screens: a second screen's, or the Development rows'
        recomp::config::Config& gfx = recompui::config::get_graphics_config();
        gfx.update_option_hidden(recompui::config::graphics::options::api_option, !on);
        gfx.update_option_hidden(recompui::config::graphics::options::hpfb_option, !on);
    }

    void toggle_development() {
        recomp::config::Config& g = recompui::config::get_general_config();
        const bool on = !std::get<bool>(g.get_option_value(recompui::config::general::options::debug_mode));
        g.update_option_value(recompui::config::general::options::debug_mode, on);
        g.save_config();
        show_development(on);
        post_status(on ? "Development settings shown" : "Development settings hidden");
        fprintf(stderr, "[settings] development %s\n", on ? "shown" : "hidden");
    }

    // Settings → General → Copy Debug Info: what a bug report needs, on the clipboard.
    std::string debug_info() {
        auto sys = [](const char* name) {
#if !defined(__APPLE__)
            (void)name;
            return std::string("?");  // sysctl is the Mac's (and iPhone's); elsewhere the OS and CPU lines come later
#else
            char buf[256] = {};
            size_t len = sizeof(buf) - 1;
            return sysctlbyname(name, buf, &len, nullptr, 0) == 0 ? std::string(buf) : std::string("?");
#endif
        };
        std::string out;
#if BLITZ_MODERN
        // BRANDING: Copy Debug Info's first line
        out += "New Blitz";
#else
        out += "Classic Blitz";
#endif
        out += " " BLITZ_VERSION " (build " BLITZ_BUILD ", " BLITZ_COMMIT ")\n";
        out += "macOS " + sys("kern.osproductversion") + " (" + sys("kern.osversion") + "), " + sys("hw.model") + ", " + sys("machdep.cpu.brand_string") + "\n";
        std::string rom = stored_rom_display_name();
        out += "ROM: " + (rom.empty() ? std::string("not a known release (or none loaded)") : rom) + "\n";
#if BLITZ_MODERN
        std::string pack = active_pack_id();
        out += "Rosters: " + (pack.empty() ? std::string("the ROM's own") : pack) + "\n";
        out += "Roster updates: " + blitz::rosters_status() + "\n";
#endif
        out += "Controllers:";
        int pads = 0;
        for (int i = 0; i < SDL_NumJoysticks(); i++) {
            if (!SDL_IsGameController(i)) continue;
            const char* name = SDL_GameControllerNameForIndex(i);
            out += std::string(pads++ ? ", " : " ") + (name ? name : "unknown");
        }
        out += pads ? "\n" : " none\n";
        // The home folder as ~: a bug report is pasted in public, and the path would carry the player's account name.
        std::string folder = recompui::file::get_app_folder_path().string();
        for (const char* var : {"HOME", "USERPROFILE"}) {
            const char* home = getenv(var);
            size_t n = home ? strlen(home) : 0;
            if (n > 1 && folder.compare(0, n, home) == 0) {
                folder = "~" + folder.substr(n);
                break;
            }
        }
        out += "App folder: " + folder + "\nLog: " + folder + "/blitz.log (attach it to the report)\n";
        return out;
    }

    // Settings → General → Save Logs: this run's log and the last, any crash dumps, the debug info and the settings,
    // in one zip where the player can reach it: Downloads on a computer; on a phone or console the folder the Files
    // app, a file manager or FTP opens (blitz_host.h rom_drop_folder). The zip's path, or empty if it failed.
    std::filesystem::path save_logs() {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path app = recompui::file::get_app_folder_path();
        fs::path dir = blitz::rom_drop_folder();
        if (dir.empty()) dir = downloads_folder();
        fs::create_directories(dir, ec);
        char stamp[32] = {};
        std::time_t now = std::time(nullptr);
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H.%M.%S", std::localtime(&now));
        fs::path zip_path = dir / (std::string("Blitz logs ") + stamp + ".zip");
        mz_zip_archive zip{};
        if (!mz_zip_writer_init_file(&zip, zip_path.string().c_str(), 0)) return {};
        bool ok = true;
        auto add = [&](const fs::path& file, const std::string& name) {
            if (fs::is_regular_file(file, ec) && !mz_zip_writer_add_file(&zip, name.c_str(), file.string().c_str(), nullptr, 0, MZ_DEFAULT_COMPRESSION))
                ok = false;
        };
        std::string info = debug_info();
        ok = mz_zip_writer_add_mem(&zip, "debug info.txt", info.data(), info.size(), MZ_DEFAULT_COMPRESSION) && ok;
        for (const char* f : {"blitz.log", "blitz.prev.log", "blitz.early.log", "plays.log"}) add(app / f, f);
        for (fs::directory_iterator it{app, ec}, end; !ec && it != end; it.increment(ec)) {
            if (it->path().extension() == ".json") add(it->path(), "settings/" + it->path().filename().string());
        }
        for (fs::directory_iterator it{app / "dumps", ec}, end; !ec && it != end; it.increment(ec)) {
            std::string name = it->path().filename().string();
            if (name.rfind("crash-", 0) == 0) add(it->path(), "dumps/" + name);  // not dev runs' memory dumps
        }
        ok = mz_zip_writer_finalize_archive(&zip) && ok;
        mz_zip_writer_end(&zip);
        if (!ok) {
            fs::remove(zip_path, ec);
            return {};
        }
        return zip_path;
    }

    void phone_pads_enable(bool on);  // phone_pads.cpp
    void save_sync_now();  // save_sync.cpp: Settings → Saves → Sync Now
    void firstrun_settings_row(int which);  // firstrun.cpp: 1 Blitz Builder, 2 Main Menu, 3 What Crash Reports Send,
                                            // 4 Change ROM, 5 Switch Game, 8 Reset Data, 9 Restore a Backup,
                                            // 10 Controller Pak Backups, 11 Save Sync
    void firstrun_builder_done_seen();      // firstrun.cpp
    bool reset_backups_exist();             // reset_data.cpp
    bool pak_backups_exist();               // controller_pak.cpp
    bool other_engine_available();          // experience.cpp
    const char* other_engine_title();
    void create_party_tab();          // tournament.cpp
    void create_addons_tab();  // addons.cpp
    void create_export_tab();  // export_rom.cpp

    void create_season_tab();       // season_settings.cpp
    void create_two_screens_tab();  // settings_tabs.cpp
    void create_saves_tab();
    void create_media_tab();  // settings_tabs.cpp: hidden until a clip exists
    void apply_settings_layout();
    void two_screens_loaded();
    void create_controllers_tab();  // controllers_tab.cpp
    void create_rules_tab();        // house_rules.cpp
    void original_settings_visibility();  // adv_mode.cpp
    void apply_ui_theme();          // ui_theme.cpp
#if BLITZ_MODERN
    void league_select_init();      // league_select.cpp: League's prompts and the restart dot
#endif
}

void blitz::init_config() {
    std::filesystem::path app_dir = recompui::file::get_app_folder_path();
    if (!app_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(app_dir, ec);
        if (ec) {  // say why instead of ending with an uncaught exception
            std::string msg = "The app folder " + app_dir.string() + " can't be created (" + ec.message() +
                              "). Settings and saves won't be kept.";
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Blitz", msg.c_str(), nullptr);
        }
    }

    blitz::apply_ui_theme();

    recompui::config::GeneralTabOptions general_options{};
    // The launcher's items, first on General (team, 2026-11-15): the app starts straight into the game now, so this is
    // where they're found. Main Menu leads (the way back to the launcher), then Blitz Builder and Change ROM.
    general_options.first_options = [](recomp::config::Config& general) {
        general.add_bool_option(
            "main_menu",
            "Main Menu",
            std::string(blitz::platform::desktop ? "The app's main menu: Play, Load ROM, Blitz Builder, Add-Ons and the rest. "
                                                 : "The app's main menu: Play, Load ROM, Add-Ons and the rest. ") +
                "From a game it asks first: going there ends the game (Save and Leave keeps it, to pick up next time).",
            false);
        // BRANDING: the setup tool's name, "Blitz Builder"
        // The computer's only (the hub model, the team 2026-11-15): the computer sets up a phone, handheld or PS5, so they
        // have no Blitz Builder of their own.
        general.add_bool_option(
            "blitz_builder",
            "Blitz Builder",
            "Setup again: play on this computer or a phone, a PS5, an N64 or an emulator; the 2026 Season; the recommended "
            "rules or your own.",
            false, !blitz::platform::desktop);
        general.add_bool_option(
            "change_rom",
            "Change ROM",
            "Pick another NFL Blitz 2000 ROM (.z64, .n64, .v64 or a .zip). New Blitz keeps its own copy; a new one plays "
            "from the next start.",
            false);
        // One app with both games: the other one, once it has a ROM (experience.cpp; the launcher's Switch to …).
        const bool other = blitz::other_engine_available();
        general.add_bool_option("switch_engine", other ? std::string("Switch to ") + blitz::other_engine_title() : std::string("Switch Game"),
                                "Closes this game and opens the other one in this app.", false, !other);
    };
    general_options.has_rumble_strength = true;
    general_options.has_gyro_sensitivity = false;
    general_options.has_mouse_sensitivity = false;
    recomp::config::Config& general = recompui::config::create_general_tab(general_options);
    // The rows first on the tab (general_options.first_options above): what each button does.
    {
        const std::pair<const char*, const char*> rows[] = {
            {"main_menu", "Open"}, {"blitz_builder", "Open"}, {"change_rom", "Change"}, {"switch_engine", "Switch"}};
        for (const auto& [id, label] : rows) recompui::config::set_option_action("general", id, label);
        const std::pair<const char*, int> requests[] = {{"blitz_builder", 1}, {"main_menu", 2}, {"change_rom", 4}, {"switch_engine", 5}};
        for (const auto& [id, which] : requests) {
            std::string option = id;
            int w = which;
            general.add_option_change_callback(id, [option, w](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                               recomp::config::OptionChangeContext ctx) {
                if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
                recompui::config::get_config("general").update_option_value(option, false);
                blitz::firstrun_settings_row(w);  // done on the UI tick (firstrun.cpp)
            });
        }
    }
    general.add_bool_option(
        "p1_rumble",
        "Player 1 Rumble",
        "Player 1's controller rumbles on hits, like players 2-4. Saving to the Controller Pak is unaffected.",
        true);
    general.add_bool_option("welcomed", "Welcomed", "The first-start welcome was shown.", false, true);
    // First run's answers so far (firstrun.cpp): a setup that's resumed never asks the same thing twice.
    general.add_bool_option("setup_season_asked", "Season Asked", "First run's 2026 question was answered.", false, true);
    general.add_bool_option("setup_updates_asked", "Updates Asked", "First run's updates and reports were answered.", false, true);
    // Set up from a computer (builder_done): this device still asks updates and reports once (§2.2).
    general.add_bool_option("setup_ask_updates", "Ask Updates", "First run asks updates and reports only.", false, true);
    // "Playing on multiple devices? Turn on Cloud Sync?" (firstrun.cpp, src/game/cloud_ask.h): how many times it was
    // asked (the first run's and after updates, 3 at most), Don't Ask Again, and the version it was last asked at.
    general.add_number_option("cloud_ask_count", "Cloud Sync Asked", "Times the multiple-devices question was asked.", 0, 3, 1, 0,
                              false, 0, true);
    general.add_bool_option("cloud_ask_never", "Cloud Sync Never Ask", "Don't Ask Again on the multiple-devices question.", false, true);
    general.add_string_option("cloud_ask_version", "Cloud Sync Asked At", "The app version the question was last asked at.", "", true);
    // "Keep rosters, uniforms and new paks up to date?" (1.0.6, firstrun.cpp, src/game/content_ask.h): answered or settled,
    // once per app.
    general.add_bool_option("content_ask_done", "Content Updates Asked", "The keep-up-to-date question after 1.0.6 is settled.", false, true);
    // When this install's setup began (seconds): a stored ROM older than that is "a ROM saved earlier".
    general.add_string_option("setup_started", "Setup Started", "When first run began.", "", true);
    // Sound folded in here (team): the Sound tab held this one slider. It stays the real setting (sound.json, what the
    // audio reads); this row writes it, and is set from it at start.
    general.add_percent_number_option("volume", "Volume", "The game's music, crowd and effects.", 100.0);
    general.add_option_change_callback("volume", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                    recomp::config::OptionChangeContext) {
        recomp::config::Config& sound = recompui::config::get_sound_config();
        if (std::get<double>(sound.get_option_value(recompui::config::sound::options::main_volume)) != std::get<double>(cur)) {
            sound.update_option_value(recompui::config::sound::options::main_volume, cur);
            sound.save_config();
        }
    });
    // About: the build, and seven presses of it show (or hide) the Development rows, as holding L2 + R2 for 3 s in Settings
    // does (controllers.cpp). For touch, with no triggers.
    // BRANDING: About text (app name + version)
    // A sideloaded iPhone or iPad also says when its signature runs out (install_expiry.cpp): "Signed until 21 Nov 2026."
    {
        std::string signed_until = blitz::install_signed_until();
        general.add_bool_option("about", "About", std::string("New Blitz ") + BLITZ_VERSION + ", build " + BLITZ_BUILD + " (" + BLITZ_COMMIT +
                                ")." + (signed_until.empty() ? "" : " " + signed_until), false);
    }
    recompui::config::set_option_action("general", "about", "Build " BLITZ_BUILD);
    general.add_option_change_callback("about", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                   recomp::config::OptionChangeContext ctx) {
        if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
        recompui::config::get_config("general").update_option_value("about", false);
        static int presses = 0;
        if (++presses >= 7) {
            presses = 0;
            blitz::toggle_development();
        }
    });
    // Hints (hints.cpp, docs/design/FIRST_RUN.md): a short tip the first time each part of the game comes up.
    general.add_bool_option(
        "hints",
        "Hints",
        "A short tip the first time you meet each part of the game: the menus, team select, play select, offense and "
        "defense, do-overs. Each shows once, at the bottom left, and takes no button presses.",
        true);
    general.add_bool_option(
        "hints_reset",
        "Show Hints Again",
        "Brings back the hints you've already seen.",
        false);
    general.add_string_option("hints_seen", "Hints Seen", "The hints already shown.", "", true);
    // The game held under Settings (settings_hold.cpp). Off on a potato with little memory unless turned on: its live
    // redraw needs an 8 MB copy of the moment (never made there; the hold alone costs nothing).
    general.add_bool_option(
        "settings_freeze",
        "Freeze Game in Settings",
        "Opening Settings during a game stops it where it is, so no play runs on and no clock runs down while you're "
        "here. A change to the picture or the two screens is drawn on that moment behind the menu. Closing Settings "
        "carries on from there.",
        !(getenv("BLITZ_LEAN") != nullptr && SDL_GetSystemRAM() < 1500));
    general.add_option_change_callback("settings_freeze", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                             recomp::config::OptionChangeContext) {
        blitz::settings_freeze_on = std::get<bool>(cur);
    });
    // The last day the "This install expires" toast showed (install_expiry.cpp): once a day.
    general.add_string_option("install_notice_day", "Install Notice Day", "The last day the install expiry toast showed.", "", true);
    // The frame counter (src/main/fps_counter.cpp): for chasing stutter, on any device.
    general.add_bool_option(
        "fps_counter",
        "Frame Counter",
        "The game's frames per second and the longest gap between two frames in the last second, at the top right. "
        "A gap well over the usual one is a visible hitch.",
        false);
    if (blitz::platform::touch_controls) {
        // Phones (src/main/touch_controls.cpp): on-screen controls for player 1 while you play by touch.
        general.add_bool_option(
            "touch_controls",
            "Touch Controls",
            "On-screen controls for player 1. They hide while a controller is in use and come back at your next touch.",
            true);
    }
    recompui::config::set_option_action("general", "hints_reset", "Show");
    general.add_option_change_callback("hints_reset", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                         recomp::config::OptionChangeContext ctx) {
        if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
        recompui::config::get_general_config().update_option_value("hints_reset", false);
        blitz::hints_reset();
        blitz::post_status("Hints: they'll show again");
    });
    general.add_bool_option("phone_controllers", "Phone Controllers", "Settings → Players.", false, true);
    general.add_option_change_callback("phone_controllers", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                               recomp::config::OptionChangeContext) {
        blitz::phone_pads_enable(std::get<bool>(cur));
    });
    general.add_bool_option(
        "tv_mode",
        "TV Mode",
        blitz::platform::desktop
            ? "For playing on a TV (HDMI, or AirPlay to an Apple TV): full screen, Screen Shape Full Screen and "
              "Widescreen HUD 16:9 at once. Off goes back to a window; the picture stays widescreen. Pair the "
              "controllers first (Players tab)."
            : "For playing on a TV: Screen Shape Full Screen and Widescreen HUD 16:9 at once. Off leaves them as they "
              "are. Pair the controllers first (Players tab).",
        false);
    general.add_option_change_callback("tv_mode", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                     recomp::config::OptionChangeContext ctx) {
        if (ctx == recomp::config::OptionChangeContext::Permanent) apply_tv_mode(std::get<bool>(cur));
    });
    general.add_enum_option(
        "button_icon_mode",
        "Button Icons",
        "Which buttons the game's screens and these menus show. <b>Each Player's</b>: in the game, every "
        "player sees their own controller's buttons (PlayStation, Xbox or Switch; any other controller shows "
        "PlayStation), and these menus follow player 1. Or one style for everyone: <b>PS</b> (PlayStation), <b>Xbox</b>, "
        "<b>Switch</b> (by position: B passes, Y tackles) or <b>N64</b> (the game's own icons). These menus have no "
        "Switch or N64 style: they show Xbox letters for Switch and PlayStation for N64.",
        std::vector<recomp::config::ConfigOptionEnumOption>{
            {0, "Each", "Each Player's"}, {1, "PlayStation", "PS"}, {2, "Xbox", "Xbox"}, {3, "Switch", "Switch"}, {4, "N64", "N64"}},
        0u);
    general.add_enum_option(
        "fullscreen_button",
        "Fullscreen Button",
        "Switch between window and full screen from the controller. <b>L3 + R3</b>: press both sticks in together. "
        "<b>Home</b>: the PS / Xbox / Home button (macOS may also open its game overlay on that button). "
        "On the keyboard, F11 or Alt+Return.",
        std::vector<recomp::config::ConfigOptionEnumOption>{{0, "Off", "Off"}, {1, "L3R3", "L3 + R3"}, {2, "Home", "Home"}},
        1u, !blitz::platform::desktop);  // a console or phone is always full screen
    general.add_bool_option(
        "savestate_buttons",
        "Save State Buttons",
        std::string("Save and load a state from any controller: hold <b>R3</b> (press the right stick in; L3 too on a one-stick handheld), then press ") +
            (getenv("BLITZ_SHOULDERS_ARE_TRIGGERS") ? "<b>R2</b> to save, or <b>L2</b> to load" : "<b>R1</b> to save, or <b>L1</b> to load") +
            " (only a press after the stick is in counts, so holding turbo can't load a state by accident); <b>□ / ○</b> (or <b>D-pad left / right</b>) pick one of three slots, or Auto, which saves itself when the app goes to the background mid-game." +
            (blitz::platform::desktop ? " On the keyboard, F5 saves, F7 loads and F6 picks the slot."
             : blitz::platform::touch_controls ? " Playing by touch: the SAVE and LOAD buttons at the top." : "") +
            " (Experimental)",
        true);
    general.add_bool_option(
        "redo_play",
        "Redo Play",
        std::string("Run the last play again: hold <b>R3</b> and press <b>△</b> (or <b>D-pad up</b>)") +
            (blitz::platform::desktop ? " (or <b>F8</b>)" : blitz::platform::touch_controls ? " (or REDO when playing by touch)" : "") +
            ". In the middle of a play, "
        "or while its result shows, it goes back to that play's play select; at play select it goes back one play "
        "more, and pressing again keeps going back (up to 8 plays; in Potato Mode the last one only).",
        true);
    general.add_bool_option(
        "instant_replay",
        "Instant Replay",
        std::string("Keeps the last few seconds of play, to watch again from the pause menu's <b>REPLAY</b>") +
            (blitz::platform::desktop ? " (or <b>F9</b>)" : "") +
            ": full screen, with the game stopped, a scrubber and <b>Save</b>. Takes some memory (under 100 MB on a small "
            "handheld, up to about 600 MB on a computer) and a little time each frame, and turns itself off if play can't "
            "hold its frame rate.",
        true);
    // Was Skip Launcher, then Launcher at Start: kept so a saved value still loads, hidden and not read (no launcher
    // at every start, skip_launcher above). Holding Shift as a computer's app opens still shows the launcher.
    general.add_bool_option(
        "launcher_at_start",
        "Launcher at Start",
        "Open on the launcher instead of starting the game.",
        false, true);
    general.add_bool_option(
        "skip_intros",
        "Skip Intro Screens",
        "Cut the legal screen and the title short, so the game is ready for Start in a few seconds.",
        false);
    general.add_bool_option(
        "skip_rumble_screen",
        "Skip Rumble Pak Screen",
        "Go straight from Controller Select to team select, without the \"please insert Rumble Paks\" screen. "
        "Rumble works the same either way.",
        true);  // on for a new install (a saved setting stays): the screen means nothing without a Rumble Pak
    general.add_bool_option(
        "experimental_resume",
        "Resume Interrupted Games",
        "If the app closes in the middle of a game (a crash, or quitting), the next game between the same two "
        "teams picks up where it left off: score, quarter, clock, possession and field position. "
        "<b>Experimental:</b> the game's tutorial tips cover the first play back, and nothing says a game is "
        "being resumed until it starts.",
        false);
    general.add_bool_option(
        "copy_debug_info",
        "Copy Debug Info",
        "For a bug report: copies the app version, your device and its system, which ROM is loaded, your controllers and "
        "where the log file is. Paste it into the report and attach blitz.log from the app folder.",
        false);
    recompui::config::set_option_action("general", "copy_debug_info", "Copy");
    general.add_option_change_callback("copy_debug_info", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                             recomp::config::OptionChangeContext ctx) {
        if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
        recompui::config::get_config("general").update_option_value("copy_debug_info", false);
        blitz::off_ui_thread([] {
            std::string info = blitz::debug_info();
            blitz::set_clipboard_later(info);  // controllers.cpp: SDL's clipboard is the main thread's
            fprintf(stderr, "[debug] copied:\n%s", info.c_str());
            blitz::post_status("Debug info copied");
        });
    });
    // BLITZ DS (ds_view.cpp): a second screen, where the device has one.
    general.add_bool_option("two_screens", "Two Screens",
        "On a device with two screens: the field across both, menus and play select on the lower one. Turning it off puts "
        "the game on one screen.", true);
    general.add_bool_option("swap_screens", "Swap Screens",
        "Which screen is the lower one, where play select goes. If play select comes up on the top screen, turn this on and "
        "Restart (top of Settings).", false);
#if defined(__ANDROID__)
    general.add_bool_option("potato_mode", "Potato Mode",
        "For weak handhelds: lower resolution, no antialiasing, no Redo Play, and straight into the game with no launcher. "
        "Always on with about 1 GB of RAM. On a stronger device it also keeps the game on four cores, to stand in for a weak "
        "one. Then Restart (top of Settings): New Blitz starts again with it.", false);
    general.add_option_change_callback("potato_mode", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                         recomp::config::OptionChangeContext ctx) {
        blitz::host_set_potato(std::get<bool>(cur));
        if (ctx != recomp::config::OptionChangeContext::Load) blitz::app_restart_needed("Potato Mode");
    });
#endif
#if defined(__ANDROID__)
    // On by default since 2026-11-15 (team: "the RG DS still has one screen"; his Nov 2 setup there was both screens at 1x), under
    // a new name, as a saved value outlives a changed default: potato_two_screens was off. Nothing changes with one screen.
    general.add_bool_option("potato_two_screens_on", "Two Screens (Potato)",
        "Potato Mode on a device with two screens: the field across both (on by default). Off: one screen, which runs a little "
        "faster. Then Restart (top of Settings): New Blitz starts again with it.",
        true, getenv("BLITZ_LEAN") == nullptr);
    general.add_option_change_callback("potato_two_screens_on", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                                recomp::config::OptionChangeContext ctx) {
        blitz::host_set_potato_two_screens(std::get<bool>(cur));
        if (ctx != recomp::config::OptionChangeContext::Load) blitz::app_restart_needed("Two Screens (Potato)");
        // Two-Screen Sharpness shows with two screens (show_development); the Development rows show it either way.
        recomp::config::Config& g = recompui::config::get_general_config();
        const bool dev = std::get<bool>(g.get_option_value(recompui::config::general::options::debug_mode));
        if (getenv("BLITZ_LEAN") != nullptr) g.update_option_hidden(blitz::potato_sharpness_id, !(std::get<bool>(cur) || dev));
    });
    // Under new names, as a saved value outlives a changed default. Two-Screen Sharpness: 1.75x since 2026-11-15 (the team found 1x
    // too pixelated; his own pick on Nov 2). On the RG DS, both screens, fresh restarts, field play: 1.75x 29.6 fps (min 28.5),
    // GPU 45%, 173 MB free, Settings and pad presses in it fine; 1x 29.8 (min 28.8), GPU 35%, 181 MB free. The old option
    // (potato_two_sharpness) saved 1x on every install that ran it, so this one starts afresh. GPU Waits: Full (a crash at
    // launch can't be switched off from Settings).
    general.add_enum_option(blitz::potato_sharpness_id, "Two-Screen Sharpness",
        "Potato Mode with two screens: how much detail each screen gets. 1x is the game's original resolution. More is sharper and slower. "
        "Then Restart (top of Settings): New Blitz starts again with it.",
        std::vector<recomp::config::ConfigOptionEnumOption>{{0, "S100", "1x"}, {1, "S125", "1.25x"}, {2, "S150", "1.5x"}, {3, "S175", "1.75x"}, {4, "S200", "2x"}},
        3u, getenv("BLITZ_LEAN") == nullptr);
    general.add_option_change_callback(blitz::potato_sharpness_id, [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                                  recomp::config::OptionChangeContext ctx) {
        if (ctx != recomp::config::OptionChangeContext::Load) blitz::app_restart_needed("Two-Screen Sharpness");
        if (getenv("BLITZ_LEAN") != nullptr) blitz_2x_scale = blitz::two_x_scale(blitz::sharpness_scale_for(std::get<uint32_t>(cur)));
    });
    general.add_enum_option("potato_waits", "GPU Waits",
        "Potato Mode: <b>Narrow</b> lets the GPU overlap its work, which should be faster. <b>Full</b> is the safest if the picture glitches.",
        std::vector<recomp::config::ConfigOptionEnumOption>{{0, "Narrow", "Narrow"}, {1, "Full", "Full"}},
        1u, getenv("BLITZ_LEAN") == nullptr);
    general.add_option_change_callback("potato_waits", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                          recomp::config::OptionChangeContext) {
        // A safe start (BlitzActivity.safeStartCheck) is Full, whatever's saved, without changing what's saved.
        if (getenv("BLITZ_LEAN") != nullptr) plume_narrow_barriers(blitz::narrow_waits_for(std::get<uint32_t>(cur)) ? 1 : 0);
    });
    general.add_enum_option("potato_frame_copy", "Frame Copy",
        "Potato Mode: how often each frame is drawn a second time, into the game's own memory. <b>When Needed</b> is fast. "
        "<b>Always</b> is slowest and the most correct. <b>Never</b> is fastest and can garble panels and the field.",
        std::vector<recomp::config::ConfigOptionEnumOption>{{0, "WhenNeeded", "When Needed"}, {1, "Always", "Always"}, {2, "Never", "Never"}},
        0u, getenv("BLITZ_LEAN") == nullptr);
    general.add_option_change_callback("potato_frame_copy", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                               recomp::config::OptionChangeContext) {
        if (getenv("BLITZ_LEAN") != nullptr) blitz_rt64_render_to_ram(blitz::frame_copy_for(std::get<uint32_t>(cur)));
    });
#endif
    // Only for those with two screens: ds_update shows them when it finds the second.
    general.add_enum_option("ds_tilt", "Field Ahead",
        "How far the camera looks up the field across both screens. Higher keeps the play low on the bottom screen and shows "
        "more of what's ahead on the top one.",
        std::vector<recomp::config::ConfigOptionEnumOption>{{0, "T40", "0.40"}, {1, "T45", "0.45"}, {2, "T50", "0.50"}, {3, "T55", "0.55"}, {4, "T60", "0.60"}, {5, "T65", "0.65"}},
        2u);  // 0.50: the team's pick on an RG DS, 2026-11-02 (0.65 looked too far up the field)
    general.update_option_hidden("ds_tilt", true);  // until two screens are found (ds_settings_found): added hidden, it could never show
    general.add_enum_option("ds_zoom", "Camera Zoom Out",
        "How much further back than the game's own camera, to keep the receivers on the ends in view.",
        std::vector<recomp::config::ConfigOptionEnumOption>{{0, "Z0", "0%"}, {1, "Z5", "5%"}, {2, "Z10", "10%"}, {3, "Z125", "12.5%"}, {4, "Z15", "15%"}, {5, "Z20", "20%"}, {6, "Z25", "25%"}, {7, "Z30", "30%"}},
        3u);  // 12.5%: the team's pick on an RG DS. Saved by name, so adding it moved no one's setting
    general.update_option_hidden("ds_zoom", true);  // until two screens are found (ds_settings_found): added hidden, it could never show
    general.add_enum_option("ds_screens", "DS Screens",
        "<b>Both</b>: the field across the two. <b>Companion</b>: the game on one screen and the drive "
        "board on the other. <b>Stylus</b>: the game above and a wheel below, to throw to a receiver by touch, with receiver icons on. "
        "<b>Controller</b>: the game above and the lower screen a touch controller. L3 steps through them.",
        std::vector<recomp::config::ConfigOptionEnumOption>{{0, "Both", "Both"}, {1, "Companion", "Companion"}, {2, "Stylus", "Stylus"}, {3, "Controller", "Controller"}},
        0u);
    general.update_option_hidden("ds_screens", true);  // until two screens are found (ds_settings_found): added hidden, it could never show
    general.add_option_change_callback("ds_screens", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                        recomp::config::OptionChangeContext) {
        blitz_ds_screen_mode = (int)std::get<uint32_t>(cur);
        blitz::settings_hold_redraw();
    });
    // Field Ahead and Camera Zoom Out: the camera's presets (two_screens.h), unless Custom Layout sets it.
    general.add_option_change_callback("ds_tilt", [](recomp::config::ConfigValueVariant, recomp::config::ConfigValueVariant,
                                                     recomp::config::OptionChangeContext) {
        blitz::two_screens_apply(false);
    });
    general.add_option_change_callback("ds_zoom", [](recomp::config::ConfigValueVariant, recomp::config::ConfigValueVariant,
                                                     recomp::config::OptionChangeContext) {
        blitz::two_screens_apply(false);
    });
    general.add_option_change_callback("swap_screens", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                          recomp::config::OptionChangeContext ctx) {
#if defined(__ANDROID__)
        blitz::host_set_swap_screens(std::get<bool>(cur));
        if (ctx != recomp::config::OptionChangeContext::Load) blitz::app_restart_needed("Swap Screens");
#else
        (void)ctx;
        blitz::ds_set_swapped(std::get<bool>(cur));  // the Mac's test windows
#endif
        blitz::settings_hold_redraw();
    });
#if defined(__ANDROID__) && !defined(BLITZ_PUBLIC_BUILD)  // the public app has no developer's address to send to
    general.add_bool_option("send_logs", "Send Logs",
        "Test builds: sends the app's logs, crash reports, debug info and settings straight to the developer.", false);
    recompui::config::set_option_action("general", "send_logs", "Send");
    general.add_option_change_callback("send_logs", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                       recomp::config::OptionChangeContext ctx) {
        if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
        recompui::config::get_config("general").update_option_value("send_logs", false);
        blitz::off_ui_thread([] {
            std::filesystem::path zip = blitz::save_logs();
            if (zip.empty()) {
                blitz::post_status("Couldn't collect the logs");
                return;
            }
            blitz::host_send_logs(zip);
            blitz::post_status("Sending logs...");
        });
    });
#endif
    general.add_bool_option(
        "save_logs",
        "Save Logs",
        std::string("For a bug report: saves the app's logs, any crash reports, the debug info and your settings in "
                    "one zip, ") +
            (blitz::platform::desktop ? "in your Downloads folder." :
             blitz::platform::phone   ? "in the app's folder (the Files app on an iPhone, a file manager on Android)." :
                                        // BRANDING: PS5 app folder name shown to the user
                                        "in /data/blitzrecomp (FTP).") +
            " Send that file along with the report.",
        false);
    recompui::config::set_option_action("general", "save_logs", "Save");
    // Crash reports (crash_report.cpp; first run's updates screen asks): off unless ticked, sent silently at the
    // start after a crash. Beside it, exactly what one holds.
    general.add_bool_option(
        "crash_reports",
        "Send Crash Reports",
        "If the app crashes, a small report goes to the team the next time you open it, in the background: the app's "
        "version, your device's system, the crash and the log's last lines, with your folders' names taken out. No ROM, "
        "no saves, no name. <b>What Crash Reports Send</b> shows one.",
        false);
    general.add_bool_option("crash_report_view", "What Crash Reports Send",
                            "The last report sent from here, word for word, or what one would hold.", false);
    recompui::config::set_option_action("general", "crash_report_view", "Show");
    general.add_option_change_callback("crash_report_view", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                               recomp::config::OptionChangeContext ctx) {
        if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
        recompui::config::get_config("general").update_option_value("crash_report_view", false);
        blitz::firstrun_settings_row(3);
    });
    // Reset Data and Restore a Backup (reset_data.cpp), near the bottom: both ask first, on their own screens.
    general.add_bool_option(
        "reset_data",
        "Reset Data",
        std::string("Clears New Blitz's settings, saves and setup and starts over from the first run. It asks first, can keep "
                    "your ROM, and can back everything up before it does: ") +
            (blitz::platform::desktop ? "a zip in Documents \xE2\x86\x92 New Blitz Backups." : "in New Blitz's folder, in backups.") ,
        false);
    recompui::config::set_option_action("general", "reset_data", "Reset");
    general.add_bool_option("restore_backup", "Restore a Backup",
                            "Puts back a backup Reset Data made: your settings, saves and setup as they were then. Your ROM stays.",
                            false, !blitz::reset_backups_exist());
    recompui::config::set_option_action("general", "restore_backup", "Restore");
    // Controller Pak Backups (pak_backups.cpp): the dated copies of the pak controller_pak.cpp keeps, one put back.
    general.add_bool_option("pak_backups", "Backups",
                            "Your Controller Pak is copied each time it changes. Pick a copy to put your seasons and records back "
                            "as they were then.",
                            // Always shown (team, 2026-11-26: "didn't see" it): Settings is built before the game first opens the pak,
                            // so the first run's copy didn't exist yet. With none to choose, Restore says so in a toast.
                            false, false);
    recompui::config::set_option_action("general", "pak_backups", "Restore");
    // Saves (save_sync.cpp, docs/SAVE_SYNC.md): Cloud Sync, Sync over Wi-Fi (BLITZ_SAVE_SYNC_NET builds) and Export /
    // Import Save File, on their own screens. The option's id stays "save_sync" (saved settings and the routing below).
    general.add_bool_option("save_sync", "Saves",
#if defined(BLITZ_SAVE_SYNC_NET)
                            "Your Controller Pak saves and Advanced seasons on your other devices: Cloud Sync, Sync over Wi-Fi, "
                            "or a save file you copy over. Save states stay on each device.",
#else
                            "Move your Controller Pak saves and Advanced seasons to another device: Export Save File makes one "
                            "file, Import Save File takes one in. Save states stay on each device.",
#endif
                            false);
    recompui::config::set_option_action("general", "save_sync", "Open");
#if defined(BLITZ_SAVE_SYNC_NET)
    // Sync Now (team, 2026-11-27): Cloud Sync at once from Settings, first in the Controller Pak section.
    general.add_bool_option("sync_now", "Sync Now",
                            "Cloud Sync right now: this device's newer saves go up, newer ones from your other devices come down "
                            "(those wait for the next start if the game has its pak open). Off: Saves \xE2\x86\x92 Open turns it on.",
                            false);
    recompui::config::set_option_action("general", "sync_now", "Sync");
    general.add_option_change_callback("sync_now", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                      recomp::config::OptionChangeContext ctx) {
        if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
        recompui::config::get_config("general").update_option_value("sync_now", false);
        blitz::save_sync_now();
    });
#endif
    for (const auto& [id, which] : {std::pair<const char*, int>{"reset_data", 8}, std::pair<const char*, int>{"restore_backup", 9},
                                    std::pair<const char*, int>{"pak_backups", 10}, std::pair<const char*, int>{"save_sync", 11}}) {
        std::string option = id;
        int w = which;
        general.add_option_change_callback(id, [option, w](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                           recomp::config::OptionChangeContext ctx) {
            if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
            recompui::config::get_config("general").update_option_value(option, false);
            blitz::firstrun_settings_row(w);  // done on the UI tick (firstrun.cpp → reset_data.cpp)
        });
    }
    general.add_option_change_callback("save_logs", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                       recomp::config::OptionChangeContext ctx) {
        if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
        recompui::config::get_config("general").update_option_value("save_logs", false);
        blitz::off_ui_thread([] {
            std::filesystem::path zip = blitz::save_logs();
            fprintf(stderr, "[logs] saved: %s\n", zip.empty() ? "(failed)" : zip.string().c_str());
            if (zip.empty()) blitz::post_status("Couldn't save the logs");
            else if (blitz::platform::desktop) {
                blitz::post_status("Logs saved in Downloads");
                blitz::reveal_in_file_browser(zip);
            }
            else blitz::post_status("Logs saved: " + zip.filename().string());
        });
    });

    recompui::config::create_graphics_tab();
    {
        // Screen Shape (team, 2026-11-29: switching between 4:3 and 16:9 was confusing): RecompFrontend 0059 names the row and
        // its choices (4:3 (Original) / 16:9 / Full Screen, saved as Original / Manual / Expand) and HUD Placement
        // Widescreen HUD; the words and the behaviour are here. A shape takes effect when it's picked, without Apply
        // (the tab's other rows still wait for it), and Widescreen HUD hides in 4:3, where it changes nothing.
        recomp::config::Config& gfx = recompui::config::get_config(recompui::config::graphics::id);
        namespace opt = recompui::config::graphics::options;
        gfx.update_option_description(opt::ar_option,
            "<recomp-color primary>4:3</recomp-color>: as on the N64, bars at the sides. <recomp-color primary>16:9</recomp-color>: "
            "like a TV; thin bars on a wider phone (one screen only). <recomp-color primary>Full Screen</recomp-color>: as wide as the screen. "
            "Hold R3 + D-pad down (F10) to switch.");
        gfx.update_option_description(opt::hr_option,
            "Where the score and the players' bars sit when the picture is 16:9 or Full Screen. "
            "<recomp-color primary>Original</recomp-color>: in the middle, as on the N64. <recomp-color primary>16:9</recomp-color>: "
            "out to a 16:9 TV's edges. <recomp-color primary>Expand</recomp-color>: out to the edges of the screen or window, "
            "however wide.");
        gfx.add_option_hidden_dependency(opt::hr_option, opt::ar_option, ultramodern::renderer::AspectRatio::Original);
        gfx.add_option_change_callback(opt::ar_option, [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                          recomp::config::OptionChangeContext ctx) {
            if (ctx != recomp::config::OptionChangeContext::Temporary) return;
            recomp::config::Config& g = recompui::config::get_config(recompui::config::graphics::id);
            g.apply_option_value(recompui::config::graphics::options::ar_option);  // this row alone: the others wait for Apply
            g.save_config_json(g.get_json_config());  // the saved values; its save callback hands them to the renderer
            const uint32_t v = std::get<uint32_t>(cur);
            fprintf(stderr, "[gfx] screen shape: %s\n", v == 0 ? "4:3" : v == 2 ? "16:9" : "Full Screen");
            if (v == (uint32_t)ultramodern::renderer::AspectRatio::Manual && blitz_ds_active() != 0) {
                blitz::post_status("Screen: 16:9 is for one screen. Full Screen");  // screen_shape_update switches it next tick
            }
        });
    }
    blitz::create_two_screens_tab();  // Two Screens: shown on a device with a second screen
    // What each N64 button does in Blitz, shown on the Controls tab (docs/PLAYING.md). L and the C buttons
    // have no known job, so they stay bare.
    {
        using GI = recompinput::GameInput;
        for (GI move : {GI::Y_AXIS_POS, GI::Y_AXIS_NEG, GI::X_AXIS_NEG, GI::X_AXIS_POS,
                        GI::DPAD_UP, GI::DPAD_DOWN, GI::DPAD_LEFT, GI::DPAD_RIGHT}) {
            recompui::set_game_input_meaning(move, "MOVE");
        }
        recompui::set_game_input_meaning(GI::A, "PASS / SWITCH");
        recompui::set_game_input_meaning(GI::B, "JUMP / TACKLE");
        recompui::set_game_input_meaning(GI::Z, "TURBO");
        recompui::set_game_input_meaning(GI::R, "TURBO");
        recompui::set_game_input_meaning(GI::START, "PAUSE");
    }
    recompui::config::create_controls_tab();
    blitz::create_controllers_tab();
    recompui::config::create_sound_tab();
    // No Mods tab: Blitz has no mod support (content packs and the art drop-in are folders instead).
    blitz::create_season_tab();
    blitz::create_rules_tab();
    blitz::create_saves_tab();  // Saves: save states, the Controller Pak, Save Sync's rows, Reset Data
    blitz::create_media_tab();  // Media: the recorder's clips and settings, once there's a clip
#if BLITZ_MODERN
    blitz::original_settings_visibility();  // adv_mode.cpp: Original 1999 hides the 2026-only settings
#endif
    blitz::create_party_tab();
    blitz::create_addons_tab();
    if (blitz::export_available) blitz::create_export_tab();
    // Folded away (the team's settings pass): Sound into General's Volume, and Export, whose options the Export screen has too.
    recompui::config::set_tab_visible(recompui::config::sound::id, false);
    if (blitz::export_available) recompui::config::set_tab_visible("export", false);
    // 1.0.5's layout (settings_layout.h, docs/SETTINGS_LAYOUT.md): General's rows drawn on Graphics, Controls, Two Screens,
    // Rules and Saves, Bracket's on Teams. Only where they're drawn: each keeps its config and file.
    blitz::apply_settings_layout();

    // Before the settings load: a first launch has no graphics.json (nor its .bak) yet; finalize saves one.
    bool first_launch = false;
    {
        std::error_code ec;
        const std::filesystem::path gfx = recomp::get_config_path() / (recompui::config::graphics::id + ".json");
        first_launch = !std::filesystem::exists(gfx, ec) && !std::filesystem::exists(std::filesystem::path(gfx) += ".bak", ec);
    }
    recompui::config::finalize();
    refresh_default_for_device(first_launch);
    {
        // Volume shows what the audio really uses (sound.json).
        recomp::config::Config& g = recompui::config::get_general_config();
        g.update_option_value("volume", recompui::config::get_sound_config().get_option_value(recompui::config::sound::options::main_volume));
        // Rows only a desktop has, and the Development rows unless they've been shown (debug_mode).
        g.update_option_hidden(recompui::config::general::options::background_input_mode, !blitz::platform::desktop);
        recompui::config::get_graphics_config().update_option_hidden(recompui::config::graphics::options::wm_option, !blitz::platform::desktop);
        blitz::show_development(std::get<bool>(g.get_option_value(recompui::config::general::options::debug_mode)));
        blitz::settings_freeze_on = std::get<bool>(g.get_option_value("settings_freeze"));  // a first launch has no Load to set it
        blitz::two_screens_loaded();
    }
#if BLITZ_MODERN
    blitz::original_settings_visibility();  // again with the saved League (Rosters and Lineups are the NFL's)
    blitz::league_select_init();
#endif
#if defined(__ANDROID__)
    // The callbacks don't run on a first launch, with no settings file to load, and a recipe has to hold there too.
    if (getenv("BLITZ_LEAN") != nullptr) {
        blitz_2x_scale = blitz::two_x_scale(blitz::potato_scale());
        plume_narrow_barriers(blitz::potato_narrow_waits() ? 1 : 0);
    }
    if (const char* recipe = getenv("BLITZ_RECIPE_LOG")) fprintf(stderr, "[recipe] %s\n", recipe);
#endif
    // The app always opens in a window (team): full screen from L3 + R3, the Graphics tab or TV Mode lasts for
    // the session; TV Mode's widescreen settings stay.
    {
        recomp::config::Config& g = recompui::config::get_config(recompui::config::graphics::id);
        namespace opt = recompui::config::graphics::options;
        if (std::get<uint32_t>(g.get_option_value(opt::wm_option)) == (uint32_t)ultramodern::renderer::WindowMode::Fullscreen) {
            g.set_option_value(opt::wm_option, (uint32_t)ultramodern::renderer::WindowMode::Windowed);
            g.save_config();
        }
    }
    if (std::get<bool>(recompui::config::get_general_config().get_option_value("phone_controllers"))) {
        blitz::phone_pads_enable(true);  // remembered from last time
    }
    // Set up from a computer's Blitz Builder (device_send.cpp: Send to iPhone, Android or PS5): its questions were
    // answered there, so they aren't asked again here.
    {
        std::error_code ec;
        const std::filesystem::path sent = recompui::file::get_app_folder_path() / "builder_done";
        if (std::filesystem::is_regular_file(sent, ec)) {
            recomp::config::Config& g = recompui::config::get_general_config();
            g.update_option_value("welcomed", true);
            g.update_option_value("setup_season_asked", true);
            blitz::firstrun_builder_done_seen();
            // Updates and reports are never answered on the computer for a device: a phone asks them once (firstrun.cpp).
            if (blitz::platform::phone) g.update_option_value("setup_ask_updates", true);
            if (g.save_config()) std::filesystem::remove(sent, ec);
        }
    }
    // Skip Launcher, from before Launcher at Start: a computer that skipped it keeps skipping it.
    {
        std::ifstream in(recompui::file::get_app_folder_path() / "general.json");
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (text.find("\"launcher_at_start\"") == std::string::npos && text.find("\"skip_launcher\": true") != std::string::npos) {
            recompui::config::get_general_config().update_option_value("launcher_at_start", false);
            recompui::config::get_general_config().save_config();
        }
    }
}
