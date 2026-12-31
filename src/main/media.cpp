// Settings → Media (docs/RECORDER.md "Media tab"): Creator Mode's clips and settings. Public (a beta) in 1.0.8, so the tab
// always shows where Creator Mode is offered (recorder::available); elsewhere only while the recordings folder holds a
// clip, and then without the recording rows.
//
// The Clips row opens a list, newest first, each with its picture, game, date, length and size (clip_info.h). Where nothing
// else gets a clip off the machine (a PS5) the QR code of the clips' page is beside it from the start, choosing a clip asks
// to delete it, and one button deletes those already sent. Elsewhere a clip has a page: Play, Save to Photos / Gallery, Share
// and Delete, each only where the platform has it. △ deletes the clip in focus on all of them, after asking. Every step prints
// a [media] line.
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
#include <fstream>
#include <iterator>
#include <set>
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
#include "clip_info.h"
#include "clip_share.h"
#include "recorder.h"
#include "stb/stb_image.h"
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
    const char* recorder_stick_name();                       // controllers.cpp: "R3" or "L3"
    void post_status(const std::string& msg);                // notices.cpp
    void firstrun_settings_row(int which);                   // firstrun.cpp
    bool android_add_to_gallery(const std::string& path, const std::string& mime);  // platform_android.cpp
}

namespace {
    namespace fs = std::filesystem;
    using blitz::firstrun_ui::Screen;

    constexpr size_t most_tiles = 60;  // the newest; the rest once some are gone
    constexpr const char* tab_id = "media";

    struct Clip {
        fs::path file;
        std::time_t when = 0;
        double mb = 0;
        blitz::clip_info::Info info;
    };

    enum Page { None, List, Actions, ConfirmDelete, ConfirmSent };
    struct State {
        int page = None;
        std::vector<Clip> list;
        int chosen = -1;
        int focus = 0;           // the clip the list opens on
        bool from_list = false;  // Delete was asked for from the list, not the clip's page
    } st;

    std::atomic<bool> request{false};
    std::atomic<bool> rescan{true};  // the tab's visibility and count are looked at on the next tick
    std::atomic<int> pressed{0};
    std::atomic<bool> dirty{false};
    enum Press { NoPress, Pick, PickDelete, Cancel, ToList, ToActions, Play, Save, Share, AskDelete, DoDelete, AskSent, DoSent };
    int picked = 0;
    bool sending_clips = false;  // the clips' page is up (clip_share.h)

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
        const std::string recording = blitz::recorder::current_clip();
        for (fs::directory_iterator it(blitz::recorder::recordings_folder(), ec), end; !ec && it != end; it.increment(ec)) {
            const fs::path& p = it->path();
            const std::string ext = p.extension().string();
            if ((ext != ".mov" && ext != ".mp4") || p.filename().string().rfind("NewBlitz-", 0) != 0 || is_cam(p)) continue;
            std::error_code fec;
            const auto bytes = fs::file_size(p, fec);
            if (fec) continue;
            if (p.filename() == fs::path(recording).filename()) continue;  // still being written
            out.push_back({p, clip_time(p), double(bytes) / 1e6, blitz::clip_info::read(p)});  // as phones and the saved toast count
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
        if (mb >= 1000) snprintf(out, sizeof(out), "%.1f GB", mb / 1000.0);
        else snprintf(out, sizeof(out), mb < 10 ? "%.1f MB" : "%.0f MB", mb);
        return out;
    }

    // "Dec 30, 9:24 PM · 14:39 · 2.2 GB", the date left out where it's the name (a clip without its game).
    std::string name_of(const Clip& c) { return c.info.title.empty() ? when(c.when) : c.info.title; }
    std::string line_of(const Clip& c) {
        std::string out = c.info.title.empty() ? "" : when(c.when) + " \xC2\xB7 ";
        if (c.info.seconds > 0) out += blitz::clip_info::length(c.info.seconds) + " \xC2\xB7 ";
        return out + size_text(c.mb);
    }

    // The picture, queued once for the UI; a new name for each clip.
    std::string image_of(const Clip& c) {
        static std::set<std::string> queued;
        if (c.info.picture.empty()) return "";
        const std::string src = "?/blitz/clip/" + c.file.stem().string();
        if (queued.count(src) != 0) return src;
        std::ifstream in(c.info.picture, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        if (bytes.empty()) return "";
        // The UI's own loader reads PNG and DDS only. Half the size: it's drawn small.
        int w = 0, h = 0;
        stbi_uc* px = stbi_load_from_memory((const stbi_uc*)bytes.data(), (int)bytes.size(), &w, &h, nullptr, 4);
        if (px == nullptr) return "";
        const int hw = w / 2, hh = h / 2;
        std::vector<char> small(size_t(std::max(hw, 0)) * std::max(hh, 0) * 4);
        for (int y = 0; y < hh; y++) {
            for (int x = 0; x < hw; x++) {
                for (int c4 = 0; c4 < 4; c4++) {
                    const stbi_uc* at = px + (size_t(y) * 2 * w + size_t(x) * 2) * 4 + c4;
                    small[(size_t(y) * hw + x) * 4 + c4] = (char)((at[0] + at[4] + at[w * 4] + at[w * 4 + 4] + 2) / 4);
                }
            }
        }
        stbi_image_free(px);
        if (small.empty()) return "";
        recompui::queue_image_from_bytes_rgba32(src, small, (uint32_t)hw, (uint32_t)hh);
        queued.insert(src);
        return src;
    }

    size_t sent_count() { return (size_t)std::count_if(st.list.begin(), st.list.end(), [](const Clip& c) { return c.info.sent; }); }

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

    // The clips' page for a phone or computer (clip_share.h), where nothing else gets them off. BLITZ_CLIPS_WEB=1 shows it elsewhere.
    bool can_send() {
#if defined(BLITZ_PLATFORM_PS5)
        return true;
#else
        static const bool asked = getenv("BLITZ_CLIPS_WEB") != nullptr;
        return asked;
#endif
    }
    constexpr double send_linger = 300;  // seconds the page stays up with nothing asked of it, once its screen's closed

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
        return "To open it, hold the menu button (touch controls) or " + hk + " + \xC3\x97 (a controller) for 2 s.";
#else
        const std::string bar = "In a game, hold " + hk + " + \xC3\x97 for 2 s to turn it on. Then hold " + blitz::recorder_stick_name() + " for the record controls.";
#    if defined(BLITZ_PLATFORM_PS5)
        return bar;
#    elif defined(_WIN32)
        return bar + " On a keyboard, Ctrl+Alt+F12 starts or stops a clip.";
#    else
        return bar + " On a keyboard, Ctrl+Option+F12 starts or stops a clip.";
#    endif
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
                                                     " from Creator Mode, newest first. " +
#if defined(BLITZ_PLATFORM_PS5)
                                                     "Send them to a phone or computer from here. They're in " + blitz::recorder::recordings_folder() + "." +
                                                     (creator ? "<br /><br />Creator Mode (Beta) records your game. " + creator_how() : std::string()));
#else
                                                     "Play, save, share or delete them." +
                                                     (creator ? std::string("<br /><br />Creator Mode (Beta) records clips of your game; so far it's been tested on "
                                                                         "Apple devices (iPhone, Mac). ") + creator_how() : std::string()));
#endif
            // Not offered (no encoder): the clips alone. The rows shown off Apple are Picture, Size and Format (the rest
            // are added hidden there, and stay so); the heading once it's offered. On Windows the heading, drawn while the
            // tab is on screen, gives the one-time "not tested on Windows yet" note (recorder::windows_first_use; or the
            // first clip's, whichever comes first).
            if ((creator ? 1 : 0) != creator_rows) {
                creator_rows = creator ? 1 : 0;
                for (const char* id : {"record_reminder", "clip_picture", "size", "format"}) c.update_option_hidden(id, !creator);
                if (blitz::media_can_save()) c.update_option_hidden("auto_save", !creator);  // Clips to Photos / Gallery
                if (creator) {
#if defined(_WIN32)
                    recompui::config::set_option_section(tab_id, "record_reminder", "CREATOR MODE (BETA)", [] {
                        if (blitz::recorder::windows_first_use())
                            blitz::post_status("Creator Mode (beta): Not tested on Windows yet. If something goes wrong, tell us on Discord");
                        return std::string();
                    });
#else
                    recompui::config::set_option_section(tab_id, "record_reminder", "CREATOR MODE (BETA)");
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

    // The clips for the page (any thread): not the one being written.
    // The clip, its camera's and its notes.
    bool delete_clip(const fs::path& file) {
        fs::path cam = file;
        cam.replace_filename(file.stem().string() + "-cam.mov");
        std::error_code ec, cec;
        const bool ok = fs::remove(file, ec) && !ec;
        if (ok) {
            fs::remove(cam, cec);
            blitz::clip_info::remove(file);
        }
        fprintf(stderr, "[media] delete %s: %s\n", file.filename().string().c_str(), ok ? "ok" : ec.message().c_str());
        return ok;
    }

    // The phone's page: a clip's Delete there (any thread; only one that's on the list, never the one being recorded).
    bool delete_from_page(const fs::path& file) {
        const bool ok = delete_clip(file);
        if (ok) blitz::media_changed();
        return ok;
    }

    std::vector<blitz::clip_share::Item> send_list() {
        std::vector<blitz::clip_share::Item> out;
        for (const Clip& c : find_clips()) out.push_back({c.file, name_of(c), line_of(c), c.info.picture, c.info.sent});
        return out;
    }

    std::string send_url;  // as shown
    std::string send_note() {
        std::string name;
        int percent = 0;
        if (blitz::clip_share::sending(name, percent)) return "Sending the clip from " + name + ": " + std::to_string(percent) + "%";
        return "Leave New Blitz open until your downloads finish.";
    }

    void show() {
        Screen s;
        switch (st.page) {
            case List: {
                s.title = "Clips";
                double mb = 0;
                for (const Clip& c : st.list) mb += c.mb;
                const std::string saved = std::to_string(st.list.size()) + (st.list.size() == 1 ? " clip" : " clips") + " saved, " + size_text(mb) + ".";
                if (can_send()) {
                    send_url = blitz::clip_share::url();
                    if (send_url.empty()) s.body = saved + "\nThis PS5 isn't on a network. Connect it in the PS5's settings, then open this again.";
                    else {
                        s.body = saved + "\nScan this with your phone, or type the address into a computer's browser on the same network.";
                        s.qr_url = send_url;
                        s.qr_caption = send_url.substr(send_url.find("//") + 2);
                        s.note = send_note();
                    }
                    if (const size_t n = sent_count(); n > 0) s.actions.push_back({"Delete Sent Clips (" + std::to_string(n) + ")", [] { press(AskSent); }});
                }
                else s.body = saved + "\nNewest first. Choose one to " + (can_play() ? "play, " : "") + (blitz::media_can_save() ? "save, " : "") + (can_share() ? "share " : "") + "or delete it.";
                for (size_t i = 0; i < st.list.size() && i < most_tiles; i++) {
                    const int n = (int)i;
                    const Clip& c = st.list[i];
                    s.tiles.push_back({image_of(c), c.info.width, c.info.height, name_of(c), line_of(c), c.info.sent ? "SENT" : "",
                                       [n] { picked = n; press(can_send() ? PickDelete : Pick); }, [n] { picked = n; press(PickDelete); }});
                }
                s.tile_focus = std::clamp(st.focus, 0, (int)s.tiles.size() - 1);
                s.actions.push_back({"Back", [] { press(Cancel); }});
                s.back = [] { press(Cancel); };
                s.back_button = false;
                break;
            }
            case Actions: {
                const Clip& c = st.list[(size_t)st.chosen];
                s.title = name_of(c);
                s.body = line_of(c) + "\n" + c.file.filename().string();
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
                s.body = (c.info.title.empty() ? "The clip from " + when(c.when) : c.info.title + ", from " + when(c.when) + ",") + " is deleted for good" +
                         (can_send() ? "." : ", with its camera clip if it has one.") + (can_send() && !c.info.sent ? "\nIt hasn't been sent to a phone or computer." : "");
                s.actions = {
                    {"Delete", [] { press(DoDelete); }},
                    {"Cancel", [] { press(st.from_list ? ToList : ToActions); }},
                };
                s.focus = 1;
                s.back = [] { press(st.from_list ? ToList : ToActions); };
                s.back_button = false;
                break;
            }
            case ConfirmSent: {
                const size_t n = sent_count();
                s.title = "Delete sent clips?";
                s.body = (n == 1 ? std::string("1 clip has") : std::to_string(n) + " clips have") + " been downloaded from this PS5. Check they're where you want them first: "
                         "they're deleted from here for good.";
                s.actions = {
                    {"Delete", [] { press(DoSent); }},
                    {"Cancel", [] { press(ToList); }},
                };
                s.focus = 1;
                s.back = [] { press(ToList); };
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

    // The live command CLIPS (dev_input.cpp).
    void media_live_clips() { request = true; }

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
            if (can_send()) {
                if (!sending_clips) sending_clips = blitz::clip_share::start(send_list, delete_from_page);
                fprintf(stderr, "[clips] %s\n", blitz::clip_share::url().c_str());
            }
        }
        if (int p = pressed.exchange(0); p != NoPress) {
            switch (p) {
                case Pick:
                    if (picked >= 0 && picked < (int)st.list.size()) {
                        st.chosen = st.focus = picked;
                        fprintf(stderr, "[media] picked %s\n", st.list[(size_t)picked].file.filename().string().c_str());
                        st.page = Actions;
                    }
                    break;
                case PickDelete:
                    if (picked >= 0 && picked < (int)st.list.size()) {
                        st.chosen = st.focus = picked;
                        st.from_list = true;
                        st.page = ConfirmDelete;
                    }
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
                    st.from_list = false;
                    st.page = ConfirmDelete;
                    break;
                case DoDelete: {
                    const bool ok = delete_clip(st.list[(size_t)st.chosen].file);
                    post_status(ok ? "Media: clip deleted" : "Media: couldn't delete the clip");
                    st.list = find_clips();
                    refresh_tab();
                    st.chosen = -1;
                    if (st.list.empty()) close_screens();
                    else st.page = List;
                    break;
                }
                case AskSent:
                    st.page = ConfirmSent;
                    break;
                case DoSent: {
                    size_t gone = 0, left = 0;
                    for (const Clip& c : st.list) if (c.info.sent) (delete_clip(c.file) ? gone : left)++;
                    post_status("Media: " + std::to_string(gone) + (gone == 1 ? " clip deleted" : " clips deleted") + (left > 0 ? ", " + std::to_string(left) + " couldn't be" : ""));
                    st.list = find_clips();
                    refresh_tab();
                    st.chosen = -1;
                    st.focus = 0;
                    if (st.list.empty()) close_screens();
                    else st.page = List;
                    break;
                }
            }
        }
        // The clips' page: its screen kept up to date, and closed a while after its last visitor.
        if (st.page == List && can_send() && !dirty) {
            static std::string shown_note;
            if (blitz::clip_share::url() != send_url) dirty = true;
            else if (blitz::clip_share::changed()) {  // one's been sent, or deleted from the phone
                if (const int now = blitz::firstrun_ui::tile_focused(); now >= 0) st.focus = now;
                const std::string on = st.focus >= 0 && st.focus < (int)st.list.size() ? st.list[(size_t)st.focus].file.string() : "";
                st.list = find_clips();
                refresh_tab();
                st.focus = 0;
                for (size_t i = 0; i < st.list.size(); i++) if (st.list[i].file.string() == on) st.focus = (int)i;
                if (st.list.empty()) close_screens();
                else dirty = true;
            }
            else if (const std::string n = send_note(); n != shown_note) {
                shown_note = n;
                if (!send_url.empty()) blitz::firstrun_ui::update_note(n);
            }
        }
        else if (sending_clips && st.page == None && blitz::clip_share::idle_seconds() > send_linger) {
            sending_clips = false;
            blitz::clip_share::stop();
        }
        if (!dirty.exchange(false)) return;
        show();
    }
}
