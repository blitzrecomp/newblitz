// Settings → Media (docs/RECORDER.md "Media tab"): Creator Mode's clips and settings. Public (a beta) in 1.0.8, so the tab
// always shows where Creator Mode is offered (recorder::available); elsewhere only while the recordings folder holds a
// clip, and then without the recording rows.
//
// The Clips row opens a list, newest first, five to a page (as Controller Pak Backups does, pak_backups.cpp); a clip has
// an actions page: Play, Save to Photos / Gallery, Share and Delete, each only where the platform has it. Every step
// prints a [media] line.
//
// The Screenshots row (capture.cpp takes them) says how many there are and where, and opens their folder: a computer's file
// browser, a phone's Files app at New Blitz's folder, a toast saying where on the PS5. Only a count: no thumbnails.
//
// The screens are first run's (firstrun_screen.cpp): a controller's D-pad and A, a tap or a click, and Back or B to go
// back out.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

#include "blitz_config.h"
#include "blitz_media.h"
#include "blitz_host.h"
#include "blitz_platform.h"
#include "firstrun_screen.h"
#include "os_shell.h"
#include "recompui/config.h"
#include "recompui/recompui.h"
#include "recorder.h"
#include "ultramodern/ultramodern.hpp"

#if defined(_WIN32)
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#    include <shellapi.h>
#elif defined(BLITZ_MACOS)
#    include <spawn.h>
extern char** environ;
#endif

extern "C" const char* blitz_hotkey_name(void);  // controllers.cpp: "Select", "R3" or "L3"

namespace blitz {
    void show_launcher();                                    // main.cpp
    void post_status(const std::string& msg);                // notices.cpp
    void firstrun_settings_row(int which);                   // firstrun.cpp
    bool android_add_to_gallery(const std::string& path, const std::string& mime);  // platform_android.cpp
}

namespace {
    namespace fs = std::filesystem;
    using blitz::firstrun_ui::Screen;

    constexpr size_t per_page = 5;
    constexpr const char* tab_id = "media";

    struct Clip {
        fs::path file;
        std::time_t when = 0;
        double mb = 0;
    };

    enum Page { None, List, Actions, ConfirmDelete };
    struct State {
        int page = None;
        std::vector<Clip> list;
        size_t first = 0;  // the list's page
        int chosen = -1;
    } st;

    std::atomic<bool> request{false};
    std::atomic<bool> rescan{true};  // the tab's visibility and count are looked at on the next tick
    std::atomic<int> pressed{0};
    std::atomic<bool> dirty{false};
    enum Press { NoPress, Pick, More, Cancel, ToList, ToActions, Play, Save, Share, AskDelete, DoDelete };
    int picked = 0;

    bool tab_shown = false;
    bool settings_was_open = false;
    size_t clips_known = 0;

    // The recorder's pill took the player to Settings → Media with the clip paused (media_recorder_settings).
    std::atomic<bool> rec_open_request{false}, rec_back_request{false}, rec_trip{false};
    bool rec_trip_paused = false;  // the trip paused a clip (none being recorded: just Settings → Media)
    bool rec_seen_open = false;
    std::chrono::steady_clock::time_point rec_since;
    std::array<unsigned, 8> rec_rows{};

    void press(int what) {
        pressed = what;
        dirty = true;
    }

    bool is_cam(const fs::path& p) {
        const std::string n = p.stem().string();
        return n.size() > 4 && n.compare(n.size() - 4, 4, "-cam") == 0;
    }

    // NewBlitz-20261129-143005.mov: the time it started. Failing that, the file's own.
    std::time_t clip_time(const fs::path& p) {
        int y, mo, d, h, mi, s;
        if (std::sscanf(p.filename().string().c_str(), "NewBlitz-%4d%2d%2d-%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) == 6) {
            std::tm tm{};
            tm.tm_year = y - 1900;
            tm.tm_mon = mo - 1;
            tm.tm_mday = d;
            tm.tm_hour = h;
            tm.tm_min = mi;
            tm.tm_sec = s;
            tm.tm_isdst = -1;
            const std::time_t t = std::mktime(&tm);
            if (t != (std::time_t)-1) return t;
        }
        std::error_code ec;
        const auto ft = fs::last_write_time(p, ec);
        if (ec) return 0;
        return std::chrono::system_clock::to_time_t(std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            ft - fs::file_time_type::clock::now() + std::chrono::system_clock::now()));
    }

    // Newest first. The facecam's own clips (-cam) go with their main clip and aren't listed.
    std::vector<Clip> find_clips() {
        std::vector<Clip> out;
        std::error_code ec;
        for (fs::directory_iterator it(blitz::recorder::recordings_folder(), ec), end; !ec && it != end; it.increment(ec)) {
            const fs::path& p = it->path();
            const std::string ext = p.extension().string();
            if ((ext != ".mov" && ext != ".mp4") || p.filename().string().rfind("NewBlitz-", 0) != 0 || is_cam(p)) continue;
            std::error_code fec;
            const auto bytes = fs::file_size(p, fec);
            if (fec) continue;
            out.push_back({p, clip_time(p), double(bytes) / (1024.0 * 1024.0)});
        }
        std::sort(out.begin(), out.end(), [](const Clip& a, const Clip& b) { return a.when != b.when ? a.when > b.when : a.file > b.file; });
        return out;
    }

    // The PNGs in the screenshots folder (a Mac's also has Shift+F12's .mov clips: not counted).
    size_t count_screenshots() {
        size_t n = 0;
        std::error_code ec;
        for (fs::directory_iterator it(blitz::screenshots_folder(), ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().extension() == ".png") n++;
        }
        return n;
    }

    // How to take one, for the row.
    const char* shot_how() {
#if defined(BLITZ_IOS) || defined(__ANDROID__) || defined(BLITZ_PLATFORM_PS5)
        return "Take one with hotkey + \xC3\x97 on a controller.";
#else
        return "Take one with F12, or hotkey + \xC3\x97 on a controller.";
#endif
    }

    // "Nov 29, 2:30 PM"
    std::string when(std::time_t t) {
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        char out[48];
        snprintf(out, sizeof(out), "%s %d, %d:%02d %s", months[tm.tm_mon], tm.tm_mday, tm.tm_hour % 12 == 0 ? 12 : tm.tm_hour % 12, tm.tm_min,
                 tm.tm_hour < 12 ? "AM" : "PM");
        return out;
    }

    std::string size_text(double mb) {
        char out[32];
        snprintf(out, sizeof(out), mb < 10 ? "%.1f MB" : "%.0f MB", mb);
        return out;
    }

    std::string label(const Clip& c) { return when(c.when) + " \xC2\xB7 " + size_text(c.mb); }

    const char* save_name() {
#if defined(BLITZ_IOS)
        return "Photos";
#else
        return "Gallery";
#endif
    }

    bool can_play() {
#if defined(BLITZ_IOS) || defined(_WIN32) || defined(BLITZ_MACOS)
        return true;
#else
        return false;  // Android has no way here yet to hand a file to a player
#endif
    }

    bool can_share() {
#if defined(BLITZ_IOS)
        return true;
#else
        return false;
#endif
    }

    void play(const fs::path& file) {
#if defined(BLITZ_IOS)
        blitz::ios_play_clip(file.string());
#elif defined(_WIN32)
        ShellExecuteW(nullptr, L"open", file.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(BLITZ_MACOS)
        // QuickTime, or whatever the Mac opens .mov with.
        const std::string path = file.string();
        const char* argv[] = {"open", path.c_str(), nullptr};
        pid_t pid = 0;
        if (posix_spawn(&pid, "/usr/bin/open", nullptr, nullptr, const_cast<char* const*>(argv), environ) != 0) {
            fprintf(stderr, "[media] couldn't run open\n");
        }
#else
        (void)file;
#endif
    }

    void save(const fs::path& file) {
#if defined(BLITZ_IOS)
        blitz::ios_save_clip_to_photos(file.string(), [](bool ok, const std::string& why) {
            fprintf(stderr, "[media] save to Photos: %s%s\n", ok ? "ok" : "failed: ", why.c_str());
            blitz::post_status(ok ? "Media: saved to Photos" : "Media: not saved" + (why.empty() ? std::string() : " (" + why + ")"));
        });
#elif defined(__ANDROID__)
        const bool ok = blitz::android_add_to_gallery(file.string(), "video/mp4");
        fprintf(stderr, "[media] save to Gallery: %s\n", ok ? "ok" : "failed");
        blitz::post_status(ok ? "Media: saved to Gallery" : "Media: not saved");
#else
        (void)file;
#endif
    }

    void share(const fs::path& file) {
#if defined(BLITZ_IOS)
        blitz::ios_share_clip(file.string());
#else
        (void)file;
#endif
    }

    bool settings_shown() {
        try {
            return recompui::is_context_shown(recompui::config::get_config_context_id());
        }
        catch (const std::exception&) {
            return false;  // not built yet
        }
    }

    // How to start Creator Mode (Beta: the team, 2026-11-29) here, for the Clips row.
    std::string creator_how() {
        const std::string hk = blitz_hotkey_name();  // Select unless Settings → Hotkey says R3 or L3 (controllers.cpp)
#if defined(BLITZ_IOS) || defined(__ANDROID__)
        return "To open it, hold the menu button (touch controls) or " + hk + " + \xC3\x97 (a controller) for 3 s.";
#elif defined(_WIN32)
        return "Hold " + hk + " + \xC3\x97 for 3 s, or press Ctrl+Alt+F12, to start or stop a clip.";
#else
        return "Hold " + hk + " + \xC3\x97 for 3 s, or press Ctrl+Option+F12, to start or stop a clip.";
#endif
    }

    // The tab shows where Creator Mode is offered, or while there's a clip or a screenshot; its rows say how many.
    int creator_rows = -1;  // the recording rows as last set: -1 not yet, 0 hidden, 1 shown
    int clips_row = -1;     // the Clips row as last set: -1 not yet, 0 hidden, 1 shown
    void refresh_tab() {
        const std::vector<Clip> clips = find_clips();
        clips_known = clips.size();
        const size_t shots = count_screenshots();
        const bool creator = blitz::recorder::available();
        // Potato Mode: the tab only for screenshots (Creator Mode is off there: recorder::available).
        const bool lean = getenv("BLITZ_LEAN") != nullptr;
        const bool show = shots > 0 || (!lean && (creator || !clips.empty() || rec_trip));  // rec_trip: the pill's trip, the first clip still being written
        try {
            recomp::config::Config& c = recompui::config::get_config(tab_id);
            c.update_option_description("screenshots", std::to_string(shots) + (shots == 1 ? " screenshot" : " screenshots") + ", in " +
                                                            blitz::screenshots_where() + ". " + shot_how());
            const bool clips_shown = !lean && (creator || !clips.empty());
            if ((clips_shown ? 1 : 0) != clips_row) {
                clips_row = clips_shown ? 1 : 0;
                c.update_option_hidden("clips", !clips_shown);
            }
            c.update_option_description("clips", std::to_string(clips.size()) + (clips.size() == 1 ? " clip" : " clips") +
                                                     " from Creator Mode, newest first. Play, save, share or delete them." +
                                                     (creator ? std::string("<br /><br />Creator Mode (Beta) records clips of your game; so far it's been tested on "
                                                                         "Apple devices (iPhone, Mac). ") + creator_how() : std::string()));
            // Not offered (no encoder): the clips alone. The rows shown off Apple are Picture, Size and Format (the rest
            // are added hidden there, and stay so); the heading once it's offered. On Windows the heading, drawn while the
            // tab is on screen, gives the one-time "not tested on Windows yet" note (recorder::windows_first_use; or the
            // first clip's, whichever comes first).
            if ((creator ? 1 : 0) != creator_rows) {
                creator_rows = creator ? 1 : 0;
                for (const char* id : {"clip_picture", "size", "format"}) c.update_option_hidden(id, !creator);
                if (blitz::media_can_save()) c.update_option_hidden("auto_save", !creator);  // Clips to Photos / Gallery
                if (creator) {
#if defined(_WIN32)
                    recompui::config::set_option_section(tab_id, "auto_save", "CREATOR MODE (BETA)", [] {
                        if (blitz::recorder::windows_first_use())
                            blitz::post_status("Creator Mode (beta): Not tested on Windows yet. If something goes wrong, tell us on Discord");
                        return std::string();
                    });
#else
                    recompui::config::set_option_section(tab_id, "auto_save", "CREATOR MODE (BETA)");
#endif
                }
            }
        }
        catch (const std::exception&) {
            return;  // the tab isn't built yet
        }
        if (show != tab_shown) {
            tab_shown = show;
            recompui::config::set_tab_visible(tab_id, show);
            fprintf(stderr, "[media] tab %s (%zu clips, %zu screenshots)\n", show ? "shown" : "hidden", clips.size(), shots);
        }
    }

    // The launcher steps aside while these screens are up (it would take the D-pad from them), as for Controller Pak Backups.
    void launcher_visible(bool on) {
        if (ultramodern::is_game_started()) return;
        recompui::ContextId launcher = recompui::get_launcher_context_id();
        if (launcher == recompui::ContextId::null()) return;
        if (on) blitz::show_launcher();
        else if (recompui::is_context_shown(launcher)) recompui::hide_context(launcher);
    }

    void show() {
        Screen s;
        switch (st.page) {
            case List: {
                s.title = "Clips";
                s.body = "Your recordings, newest first. Pick one to play, save, share or delete it.";
                for (size_t i = st.first; i < st.list.size() && i < st.first + per_page; i++) {
                    int n = (int)i;
                    s.actions.push_back({label(st.list[i]), [n] { picked = n; press(Pick); }});
                }
                if (st.list.size() > st.first + per_page) s.actions.push_back({"Older", [] { press(More); }});
                s.actions.push_back({"Back", [] { press(Cancel); }});
                s.back = [] { press(Cancel); };
                s.back_button = false;
                break;
            }
            case Actions: {
                const Clip& c = st.list[(size_t)st.chosen];
                s.title = when(c.when);
                s.body = c.file.filename().string() + "\n" + size_text(c.mb);
                if (can_play()) s.actions.push_back({"Play", [] { press(Play); }});
                if (blitz::media_can_save()) s.actions.push_back({std::string("Save to ") + save_name(), [] { press(Save); }});
                if (can_share()) s.actions.push_back({"Share", [] { press(Share); }});
                s.actions.push_back({"Delete", [] { press(AskDelete); }});
                s.actions.push_back({"Back", [] { press(ToList); }});
                s.back = [] { press(ToList); };
                s.back_button = false;
                break;
            }
            case ConfirmDelete: {
                const Clip& c = st.list[(size_t)st.chosen];
                s.title = "Delete this clip?";
                s.body = "The clip from " + when(c.when) + " is deleted for good, with its camera clip if it has one.";
                s.actions = {
                    {"Delete", [] { press(DoDelete); }},
                    {"Cancel", [] { press(ToActions); }},
                };
                s.back = [] { press(ToActions); };
                s.back_button = false;
                break;
            }
            default:
                blitz::firstrun_ui::hide();
                launcher_visible(true);
                return;
        }
        launcher_visible(false);
        blitz::firstrun_ui::show(s);
    }

    void close_screens() {
        st = State{};
        dirty = true;  // show() hides the screen
    }
}

namespace blitz {
    // config.cpp's row, through firstrun.cpp's Settings request (Settings closes first).
    void media_open() { request = true; }

    void media_changed() { rescan = true; }

    // The Screenshots row's button (Settings' own callback, the UI thread).
    void media_open_screenshots() {
        const fs::path dir = screenshots_folder();
        std::error_code ec;
        fs::create_directories(dir, ec);
        fprintf(stderr, "[media] screenshots folder: %s\n", dir.string().c_str());
#if defined(BLITZ_IOS) || defined(__ANDROID__)
        open_app_folder_in_files([](bool opened) {
            if (!opened) post_status("Screenshots are in " + screenshots_where());
        });
#else
        if (platform::file_browser) open_in_file_browser(dir);
        else post_status("Screenshots are in " + dir.string());
#endif
    }

    bool media_can_save() {
#if defined(BLITZ_IOS) || defined(__ANDROID__)
        return true;
#else
        return false;
#endif
    }

    // Its own default is on; the switch only exists where there's a camera roll.
    bool media_auto_save() { return media_can_save() && media_setting_bool("auto_save", true); }

    bool media_setting_bool(const char* id, bool fallback) {
        try {
            return std::get<bool>(recompui::config::get_config(tab_id).get_option_value(id));
        }
        catch (const std::exception&) {
            return fallback;
        }
    }

    unsigned media_setting_choice(const char* id, unsigned fallback) {
        try {
            return std::get<uint32_t>(recompui::config::get_config(tab_id).get_option_value(id));
        }
        catch (const std::exception&) {
            return fallback;
        }
    }

    // The recorder's rows (they take effect on the next clip): Microphone, Camera, Camera Bubble, Camera Corner, Size, Format,
    // Picture, Mic Cleanup.
    std::array<unsigned, 8> recorder_rows() {
        return {media_setting_bool("mic", false) ? 1u : 0u, media_setting_choice("camera", 0), media_setting_bool("camera_preview", false) ? 1u : 0u,
                media_setting_choice("camera_corner", 0), media_setting_choice("size", 1), media_setting_choice("format", 9),
                media_setting_choice("clip_picture", 0), media_setting_bool("mic_cleanup", true) ? 1u : 0u};
    }

    void media_recorder_settings() { rec_open_request = true; }

    void media_recorder_back() {
        if (rec_trip) rec_back_request = true;
        else blitz::recorder::resume();
    }

    bool media_recorder_in_settings() { return rec_trip || rec_open_request; }

    bool media_settings_open() { return settings_was_open; }

    // UI tick: the pill's Settings trip. Paused, Settings opened on Media; once it's closed (the pill's Back, or any way of
    // its own) the clip goes on. With no clip being recorded (the pill before ●), Settings → Media alone.
    void recorder_trip_update(bool open_now) {
        const auto now = std::chrono::steady_clock::now();
        if (rec_open_request.exchange(false) && !rec_trip && (!blitz::recorder::active() || blitz::recorder::pause())) {
            rec_trip_paused = blitz::recorder::active();
            rec_trip = true;
            rec_seen_open = false;
            rec_since = now;
            rec_rows = recorder_rows();
            refresh_tab();
            if (!tab_shown) {  // the clip being recorded is the first: show the tab for it anyway
                tab_shown = true;
                recompui::config::set_tab_visible(tab_id, true);
            }
            recompui::config::set_tab(tab_id);  // first: opening keeps the selected tab
            recompui::config::open();
            fprintf(stderr, "[media] the recorder's pill: %sSettings → Media open\n", rec_trip_paused ? "clip paused, " : "");
        }
        if (!rec_trip) {
            rec_back_request = false;
            return;
        }
        if (rec_trip_paused && !blitz::recorder::active()) {  // the clip ended meanwhile (the app left the screen): nothing to resume
            rec_trip = false;
            return;
        }
        const char* why = nullptr;
        if (rec_back_request.exchange(false)) {
            if (open_now) recompui::config::close();
            why = "Back";
        }
        else if (open_now) rec_seen_open = true;
        else if (rec_seen_open) why = "Settings closed";
        else if (now - rec_since > std::chrono::seconds(3)) why = "Settings didn't open";
        if (why == nullptr) return;
        rec_trip = false;
        if (!rec_trip_paused) {
            fprintf(stderr, "[media] the recorder's pill: %s\n", why);
            return;
        }
        fprintf(stderr, "[media] the recorder's pill: %s, the clip goes on\n", why);
        blitz::recorder::resume();
        if (recorder_rows() != rec_rows) post_status("Creator Mode: changes apply to the next clip");
    }

    // Every UI tick (firstrun.cpp builder_update).
    void media_update() {
        // The tab: looked at when Settings opens, when a clip is finished or deleted, and once at the start.
        const bool open_now = settings_shown();
        if (rescan.exchange(false) || (open_now && !settings_was_open)) refresh_tab();
        settings_was_open = open_now;
        recorder_trip_update(open_now);

        if (request.exchange(false)) {
            st = State{};
            st.list = find_clips();
            fprintf(stderr, "[media] clips: %zu\n", st.list.size());
            refresh_tab();
            if (st.list.empty()) {
                post_status("Media: no clips yet");
                return;
            }
            st.page = List;
            dirty = true;
        }
        if (int p = pressed.exchange(0); p != NoPress) {
            switch (p) {
                case Pick:
                    if (picked >= 0 && picked < (int)st.list.size()) {
                        st.chosen = picked;
                        fprintf(stderr, "[media] picked %s\n", st.list[(size_t)picked].file.filename().string().c_str());
                        st.page = Actions;
                    }
                    break;
                case More:
                    st.first += per_page;
                    break;
                case Cancel:
                    fprintf(stderr, "[media] closed\n");
                    close_screens();
                    break;
                case ToList:
                    st.page = List;
                    break;
                case ToActions:
                    st.page = Actions;
                    break;
                case Play:
                    fprintf(stderr, "[media] play %s\n", st.list[(size_t)st.chosen].file.filename().string().c_str());
                    play(st.list[(size_t)st.chosen].file);
                    break;
                case Save:
                    fprintf(stderr, "[media] save %s\n", st.list[(size_t)st.chosen].file.filename().string().c_str());
                    save(st.list[(size_t)st.chosen].file);
                    break;
                case Share:
                    fprintf(stderr, "[media] share %s\n", st.list[(size_t)st.chosen].file.filename().string().c_str());
                    share(st.list[(size_t)st.chosen].file);
                    break;
                case AskDelete:
                    // A clip still being written must be left to finish.
                    if (blitz::recorder::active()) {
                        post_status("Media: stop recording first");
                        break;
                    }
                    st.page = ConfirmDelete;
                    break;
                case DoDelete: {
                    const fs::path file = st.list[(size_t)st.chosen].file;
                    fs::path cam = file;
                    cam.replace_filename(file.stem().string() + "-cam.mov");
                    std::error_code ec;
                    const bool ok = fs::remove(file, ec) && !ec;
                    std::error_code cec;
                    fs::remove(cam, cec);  // the facecam's clip, when there is one
                    fprintf(stderr, "[media] delete %s: %s\n", file.filename().string().c_str(), ok ? "ok" : ec.message().c_str());
                    post_status(ok ? "Media: clip deleted" : "Media: couldn't delete the clip");
                    st.list = find_clips();
                    refresh_tab();
                    st.chosen = -1;
                    if (st.list.empty()) {
                        close_screens();
                    }
                    else {
                        if (st.first >= st.list.size()) st.first = (st.list.size() - 1) / per_page * per_page;
                        st.page = List;
                    }
                    break;
                }
            }
        }
        if (!dirty.exchange(false)) return;
        show();
    }
}
