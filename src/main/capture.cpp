// Creator tools: screenshots and clips.
//   F12 (or a controller's capture button: Xbox Share, Switch Capture, DualSense mic; hotkey + × in controllers.cpp)  screenshot
//   Shift+F12                                      start or stop a clip (Mac: a .mov of the window's area; Windows: the Xbox Game Bar's)
//   F5 / F7 / F6 / F8                              save / load a state, next slot, Redo Play (savestate.cpp)
//
// Screenshots, the same on every platform: the next frame's game picture alone (no menus, toasts or touch controls over it),
// at the size the window shows it, drawn again by RT64 on the present thread and read back (rt64 patch 0055,
// rt64_blitz_record.cpp's blitz_rt64_shot_request; a clip being recorded isn't touched), then made a PNG on a thread of its
// own and saved:
//   Mac, Linux   ~/Pictures/New Blitz                Windows   Pictures\New Blitz
//   iPhone       Documents/Screenshots (Files → New Blitz) and Photos (add-only, asked the first time)
//   Android      <app folder>/Screenshots and the gallery (Pictures/New Blitz)
//   PS5          /data/blitzrecomp/Screenshots (FTP)
// BLITZ_SHOTS_DIR=<dir> puts them somewhere else (tests). With no game picture in 2 s (the launcher, before the game draws)
// a computer takes the window instead (macOS's screencapture, Windows' screen copy), Android its own screen copy, the rest
// say so. Settings → Media counts them (media.cpp).
#include "librecomp/game.hpp"
#include "blitz_host.h"
#include "blitz_platform.h"
#include "blitz_media.h"
#include "recorder.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#ifdef BLITZ_MACOS
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define SDL_MAIN_HANDLED
#include "SDL2/SDL.h"
#include "SDL2/SDL_syswm.h"

#ifdef BLITZ_MACOS
extern char** environ;
#endif
extern SDL_Window* window;  // main.cpp
extern "C" void blitz_savestate_request(int op);  // savestate.cpp
extern "C" void blitz_savestate_slot_step(int delta);
extern "C" void blitz_redo_request();

// Trailer footage (tools/capture): with BLITZ_CAPTURE_EVENTS=<file>, one JSON line per moment worth a clip (every play's
// end from play_log.cpp, every screenshot as a bookmark), stamped with the Unix time in ms, so tools/capture/cut.py can cut
// them out of a recording made alongside (tools/capture/record.swift writes the recording's start time the same way).
#include <mutex>
extern "C" void blitz_capture_event(const char* fields) {
    static const char* path = getenv("BLITZ_CAPTURE_EVENTS");
    if (path == nullptr || *path == 0) return;
    static std::mutex m;
    std::lock_guard<std::mutex> lock(m);
    long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    if (FILE* f = fopen(path, "a")) {
        fprintf(f, "{\"t\": %lld, %s}\n", ms, fields);
        fclose(f);
    }
}

namespace blitz {
    void dev_dump_rdram();  // dev_monitor.cpp
    void post_status(const std::string& msg);  // notices.cpp
    bool replay_event(const SDL_Event& e);     // replay_screen.cpp: its keys and buttons, while it's up
    void screen_shape_next();                  // config.cpp: F10, Screen Shape's next choice
}

#if defined(_WIN32)
// Windows: the window's area copied from the screen (what's showing, D3D12 or Vulkan alike) into a PNG.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#endif
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"

namespace blitz {
    void host_screenshot();  // platform_android.cpp: the activity's own copy of the screens (the fallback)
    void host_add_to_gallery(const std::filesystem::path& file, const char* mime);  // platform_android.cpp
}

// The game's picture from RT64 (rt64 patch 0055).
extern "C" {
    typedef void (*BlitzShotDone)(void* user, const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t stride);
    void blitz_rt64_shot_request(uint32_t max_edge, BlitzShotDone done, void* user);
}

namespace {
    std::string stamp() {
        time_t now = time(nullptr);
        char buf[32];
        strftime(buf, sizeof(buf), "%Y-%m-%d at %H.%M.%S", localtime(&now));
        return buf;
    }

    // "Blitz 2026-12-02 at 14.30.05.png", or "... (2).png" when two land in the same second.
    std::filesystem::path unique_name(const std::filesystem::path& dir, const std::string& base, const char* ext) {
        std::filesystem::path p = dir / (base + ext);
        std::error_code ec;
        for (int n = 2; std::filesystem::exists(p, ec) && n < 100; n++) p = dir / (base + " (" + std::to_string(n) + ")" + ext);
        return p;
    }
}

namespace blitz {
    std::filesystem::path screenshots_folder() {
        if (const char* v = getenv("BLITZ_SHOTS_DIR"); v != nullptr && *v != 0) return v;
        std::filesystem::path p;
#if defined(_WIN32)
        PWSTR pictures = nullptr;
        // BRANDING: screenshot folder name (Pictures\New Blitz)
        if (SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &pictures) == S_OK) p = std::filesystem::path(pictures) / "New Blitz";
        CoTaskMemFree(pictures);
#elif defined(BLITZ_IOS) || defined(__ANDROID__) || defined(BLITZ_PLATFORM_PS5)
        // Where the player reaches the app's files: iOS's Documents (Files → On My iPhone → New Blitz), Android's app files
        // folder (the Files app through BlitzFolder), the PS5's /data/blitzrecomp (FTP).
        const std::filesystem::path drop = rom_drop_folder();
        if (!drop.empty()) p = drop / "Screenshots";
#else
        const char* home = getenv("HOME");
        // BRANDING: screenshot folder name (~/Pictures/New Blitz)
        if (home != nullptr && *home != 0) p = std::filesystem::path(home) / "Pictures" / "New Blitz";
#endif
        if (p.empty()) p = recomp::get_config_path() / "screenshots";
        return p;
    }

    // For a toast and Settings → Media: where they are, as the player finds them.
    std::string screenshots_where() {
        if (getenv("BLITZ_SHOTS_DIR") != nullptr) return screenshots_folder().string();
        // BRANDING: screenshot folder names as shown
#if defined(_WIN32)
        return "Pictures\\New Blitz";
#elif defined(BLITZ_IOS)
        return "Photos and Files (New Blitz, Screenshots)";
#elif defined(__ANDROID__)
        return "the Gallery (Pictures/New Blitz)";
#elif defined(BLITZ_PLATFORM_PS5)
        return screenshots_folder().string();
#else
        return "Pictures/New Blitz";
#endif
    }
}

#if defined(_WIN32)
namespace {
    int window_id() { return 0; }

    // The window's client area as RGB rows; false when there's no window to copy.
    bool grab(std::vector<unsigned char>& rgb, int& w, int& h) {
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        if (window == nullptr || !SDL_GetWindowWMInfo(window, &info)) return false;
        HWND hwnd = info.info.win.window;
        RECT r;
        if (!GetClientRect(hwnd, &r)) return false;
        w = r.right - r.left;
        h = r.bottom - r.top;
        if (w <= 0 || h <= 0) return false;
        POINT origin{0, 0};
        ClientToScreen(hwnd, &origin);
        HDC screen = GetDC(nullptr);
        HDC mem = CreateCompatibleDC(screen);
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;  // top-down rows
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        bool ok = bmp != nullptr;
        if (ok) {
            HGDIOBJ old = SelectObject(mem, bmp);
            ok = BitBlt(mem, 0, 0, w, h, screen, origin.x, origin.y, SRCCOPY | CAPTUREBLT) != 0;
            SelectObject(mem, old);
        }
        if (ok) {
            rgb.resize((size_t)w * h * 3);
            const unsigned char* px = (const unsigned char*)bits;
            for (size_t i = 0, n = (size_t)w * h; i < n; i++) {  // BGRA to RGB
                rgb[i * 3 + 0] = px[i * 4 + 2];
                rgb[i * 3 + 1] = px[i * 4 + 1];
                rgb[i * 3 + 2] = px[i * 4 + 0];
            }
        }
        if (bmp) DeleteObject(bmp);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return ok;
    }

    // Grabs now (on the calling thread, the main one) and writes the PNG in the background.
    bool save_png(const std::filesystem::path& path) {
        auto rgb = std::make_shared<std::vector<unsigned char>>();
        int w = 0, h = 0;
        if (!grab(*rgb, w, h)) return false;
        std::thread([rgb, w, h, path] {
            stbi_write_png(path.string().c_str(), w, h, 3, rgb->data(), w * 3);
        }).detach();
        return true;
    }
}

namespace {
    // No game picture: the window as it is on screen.
    bool window_shot(const std::filesystem::path& path) { return save_png(path); }
}

namespace blitz {
    void capture_clip_toggle() { post_status("Clips: use the Xbox Game Bar (Windows key + Alt + R)"); }
    bool clip_recording() { return false; }
}
#elif !defined(BLITZ_MACOS)
// Phones, Linux and the PS5: clips are the system's own (or Creator Mode's); save states and Redo Play below work.
namespace {
    int window_id() { return 0; }
    bool window_shot(const std::filesystem::path&) {
#if defined(__ANDROID__)
        blitz::host_screenshot();  // the activity copies the screens itself, to the gallery (its own toast)
        return true;
#else
        return false;
#endif
    }
}

namespace blitz {
#if defined(BLITZ_IOS)
    void capture_clip_toggle() { post_status("Clips: Screen Recording in Control Center"); }
#elif defined(__ANDROID__)
    void capture_clip_toggle() { post_status("Clips: Screen record in Quick Settings"); }
#elif defined(BLITZ_PLATFORM_LINUX)
    void capture_clip_toggle() { post_status("Clips: use your desktop's screen recorder"); }
#else
    void capture_clip_toggle() { post_status("Clips: use the controller's Create button"); }
#endif
    bool clip_recording() { return false; }
}
#else
namespace {
    pid_t clip_pid = 0;

    std::filesystem::path folder() {
        std::filesystem::path p = blitz::screenshots_folder();
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        return p;
    }

    pid_t run(const std::vector<std::string>& args) {
        std::vector<char*> argv;
        for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        pid_t pid = 0;
        if (posix_spawn(&pid, "/usr/sbin/screencapture", nullptr, nullptr, argv.data(), environ) != 0) return 0;
        return pid;
    }

    int window_id() {
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        if (window == nullptr || !SDL_GetWindowWMInfo(window, &info)) return 0;
        return blitz::window_number(info.info.cocoa.window);
    }
}

namespace {
    // No game picture: the window as it is on screen (macOS asks to allow screen recording the first time). Called off the
    // main thread; waits for it.
    bool window_shot(const std::filesystem::path& path) {
        int id = window_id();
        if (id == 0) return false;
        pid_t pid = run({"screencapture", "-o", "-x", "-l" + std::to_string(id), path.string()});
        if (pid == 0) return false;
        int st = 0;
        waitpid(pid, &st, 0);
        std::error_code ec;
        return WIFEXITED(st) && WEXITSTATUS(st) == 0 && std::filesystem::exists(path, ec);
    }
}

namespace blitz {
    void capture_clip_toggle() {
        if (clip_pid) {
            kill(clip_pid, SIGINT);  // screencapture saves the movie and exits
            pid_t pid = clip_pid;
            clip_pid = 0;
            std::thread([pid] { int st; waitpid(pid, &st, 0); }).detach();
            fprintf(stderr, "[capture] clip stopped\n");
            return;
        }
        if (window == nullptr) return;
        int x, y, w, h;
        SDL_GetWindowPosition(window, &x, &y);
        SDL_GetWindowSize(window, &w, &h);
        std::string path = (folder() / ("Blitz " + stamp() + ".mov")).string();
        std::string rect = std::to_string(x) + "," + std::to_string(y) + "," + std::to_string(w) + "," + std::to_string(h);
        clip_pid = run({"screencapture", "-v", "-R" + rect, path});
        fprintf(stderr, "[capture] clip recording to %s\n", path.c_str());
    }

    bool clip_recording() { return clip_pid != 0; }
}
#endif

// The screenshot itself (every platform).
namespace {
    // One at a time: the request to RT64 and what it handed back.
    struct ShotJob {
        std::mutex mutex;
        std::condition_variable got_it;
        bool got = false;
        std::vector<uint8_t> bgra;  // rows of width * 4
        uint32_t width = 0, height = 0;
    };
    ShotJob job;
    std::atomic<bool> shot_busy{false};
    std::atomic<int64_t> small_since{0};  // small_shot's, asked for then and not here yet
    std::atomic<void (*)(void*, const uint8_t*, uint32_t, uint32_t, uint32_t)> small_done{nullptr};

    // RT64's present thread, the frame's wait just over: copied out and handed to the worker (nothing else done here).
    void shot_done(void*, const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t stride) {
        std::lock_guard lock(job.mutex);
        job.bgra.resize(size_t(width) * height * 4);
        for (uint32_t y = 0; y < height; y++) memcpy(job.bgra.data() + size_t(y) * width * 4, bgra + size_t(y) * stride, size_t(width) * 4);
        job.width = width;
        job.height = height;
        job.got = true;
        job.got_it.notify_all();
    }

    void png_out(void* context, void* data, int size) { static_cast<std::ofstream*>(context)->write(static_cast<const char*>(data), size); }

    // On the worker: BGRA to RGB, a PNG, written (an ofstream: a Windows path with any letters in it).
    bool write_png(const std::filesystem::path& path, const std::vector<uint8_t>& bgra, uint32_t width, uint32_t height) {
        std::vector<uint8_t> rgb(size_t(width) * height * 3);
        for (size_t i = 0, n = size_t(width) * height; i < n; i++) {
            rgb[i * 3 + 0] = bgra[i * 4 + 2];
            rgb[i * 3 + 1] = bgra[i * 4 + 1];
            rgb[i * 3 + 2] = bgra[i * 4 + 0];
        }
        std::ofstream out(path, std::ios::binary);
        if (!out) return false;
        const int ok = stbi_write_png_to_func(png_out, &out, (int)width, (int)height, 3, rgb.data(), (int)width * 3);
        out.close();
        return ok != 0 && out.good();
    }

    // The worker: waits for the picture, saves it where this platform keeps them, says where.
    void shot_worker(std::filesystem::path path, std::chrono::steady_clock::time_point asked) {
        bool got = false;
        {
            std::unique_lock lock(job.mutex);
            got = job.got_it.wait_for(lock, std::chrono::seconds(2), [] { return job.got; });
        }
        if (!got) {
            blitz_rt64_shot_request(0, nullptr, nullptr);  // returns once a delivery in progress (holding RT64's lock) is done
            std::lock_guard lock(job.mutex);
            got = job.got;
        }
        std::vector<uint8_t> bgra;
        uint32_t width = 0, height = 0;
        {
            std::lock_guard lock(job.mutex);
            bgra.swap(job.bgra);
            width = job.width;
            height = job.height;
            job.got = false;
        }
        const double wait_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - asked).count();
        if (!got) {
            // Nothing drawn by the game (the launcher, a game still starting): the window as it is, where that can be had.
            const bool ok = window_shot(path);
            fprintf(stderr, "[capture] screenshot: no game picture in %.0f ms; the window instead: %s\n", wait_ms, ok ? path.string().c_str() : "not here");
#if !defined(__ANDROID__)  // Android's copy says how it went itself
            blitz::post_status(ok ? "Screenshot saved to " + blitz::screenshots_where() : std::string("Screenshot: nothing to take yet"));
#endif
            if (ok) blitz::media_changed();
            shot_busy = false;
            return;
        }
        const auto encode_start = std::chrono::steady_clock::now();
        const bool ok = write_png(path, bgra, width, height);
        const double encode_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - encode_start).count();
        std::error_code ec;
        const double kb = ok ? double(std::filesystem::file_size(path, ec)) / 1024.0 : 0.0;
        fprintf(stderr, "[capture] screenshot %s: %ux%u, the frame in %.0f ms, PNG in %.0f ms (%.0f KB)%s\n", path.string().c_str(), width, height, wait_ms,
                encode_ms, kb, ok ? "" : ", NOT written");
        if (!ok) {
            blitz::post_status("Screenshot: couldn't save it");
            shot_busy = false;
            return;
        }
        blitz::media_changed();
#if defined(BLITZ_IOS)
        blitz::ios_save_image_to_photos(path.string(), [](bool in_photos, const std::string& why) {
            fprintf(stderr, "[capture] screenshot to Photos: %s%s\n", in_photos ? "ok" : "failed: ", why.c_str());
            blitz::post_status(in_photos ? std::string("Screenshot saved to Photos") : "Screenshot saved to Files (New Blitz, Screenshots)" + (why.empty() ? std::string() : "; not Photos: " + why));
        });
#elif defined(__ANDROID__)
        blitz::host_add_to_gallery(path, "image/png");  // [capture] in the gallery: Pictures/New Blitz/...
        blitz::post_status("Screenshot saved to " + blitz::screenshots_where());
#else
        blitz::post_status("Screenshot saved to " + blitz::screenshots_where());
#endif
        shot_busy = false;
    }
}

namespace blitz {
    // A small picture of the game for a clip's notes (clip_info.cpp): any thread; done is called on RT64's present thread.
    // False, and nothing taken, while a screenshot's being taken or the last small one isn't here yet. A screenshot asked for meanwhile takes its place.
    bool small_shot(uint32_t max_edge, void (*done)(void*, const uint8_t*, uint32_t, uint32_t, uint32_t)) {
        const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (shot_busy.load() || now - small_since.load() < 2000) return false;
        small_since = now;
        small_done = done;
        blitz_rt64_shot_request(max_edge, [](void* user, const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t stride) {
            small_since = 0;
            if (auto f = small_done.load()) f(user, bgra, width, height, stride);
        }, nullptr);
        return true;
    }

    // F12, a controller's capture button, hotkey + × (controllers.cpp), the live SHOT: any thread; returns at once.
    void capture_screenshot() {
        if (shot_busy.exchange(true)) {
            fprintf(stderr, "[capture] screenshot: one's still being taken\n");
            return;
        }
        const std::filesystem::path dir = screenshots_folder();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const std::filesystem::path path = unique_name(dir, "Blitz " + stamp(), ".png");
        {
            std::lock_guard lock(job.mutex);
            job.got = false;
            job.bgra.clear();
        }
        // The picture at the size it's shown, its longer side at most 4096 (Potato Mode: 1280, a few MB less for the moment).
        blitz_rt64_shot_request(getenv("BLITZ_LEAN") != nullptr ? 1280u : 4096u, shot_done, nullptr);
        blitz_capture_event("\"kind\": \"mark\"");
        std::thread(shot_worker, path, std::chrono::steady_clock::now()).detach();
    }
}

namespace blitz {

    // Main thread, for every SDL event (main.cpp's event filter).
    void capture_event(const SDL_Event& e) {
        if (replay_event(e)) return;
        if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.scancode == SDL_SCANCODE_F12) {
#if defined(BLITZ_MACOS) || defined(_WIN32)
            if ((e.key.keysym.mod & KMOD_CTRL) && (e.key.keysym.mod & KMOD_ALT) && blitz::recorder::available()) {
                blitz::recorder::toggle();  // Ctrl+Option+F12 (Mac), Ctrl+Alt+F12 (Windows): Creator Mode, the in-game recorder (recorder.cpp)
                return;
            }
#endif
            if ((e.key.keysym.mod & KMOD_CTRL) && (e.key.keysym.mod & KMOD_SHIFT)) {
                // Bug report: a few frames of the window and an RDRAM dump, marked in the log (the magenta flicker).
                fprintf(stderr, "[report] Ctrl+Shift+F12: capturing for a bug report\n");
                blitz::dev_dump_rdram();
                // Three frames a third of a second apart (a flicker alternates), into the app folder's dumps.
                int id = window_id();
#ifdef BLITZ_MACOS
                if (id != 0) {
                    std::filesystem::path dir = recomp::get_config_path() / "dumps";
                    std::string base = (dir / ("report " + stamp())).string();
                    std::thread([id, base] {
                        for (int i = 1; i <= 3; i++) {
                            pid_t pid = run({"screencapture", "-o", "-x", "-l" + std::to_string(id), base + " " + std::to_string(i) + ".png"});
                            int st;
                            if (pid) waitpid(pid, &st, 0);
                            std::this_thread::sleep_for(std::chrono::milliseconds(330));
                        }
                    }).detach();
                }
#elif defined(_WIN32)
                (void)id;
                std::filesystem::path dir = recomp::get_config_path() / "dumps";
                std::string base = "report " + stamp();
                std::error_code ec;
                std::filesystem::create_directories(dir, ec);
                for (int i = 1; i <= 3; i++) {  // a flicker alternates: three frames a third of a second apart
                    save_png(dir / (base + " " + std::to_string(i) + ".png"));
                    if (i < 3) SDL_Delay(330);
                }
#else
                (void)id;
#endif
                blitz::post_status("Bug report: saved to the dumps folder");
            }
            else if (e.key.keysym.mod & KMOD_SHIFT) capture_clip_toggle();
            else capture_screenshot();
        }
        // Save states: F5 saves, F7 loads, F6 picks the next slot (Shift+F6 the previous).
        if (e.type == SDL_KEYDOWN && !e.key.repeat && (e.key.keysym.scancode == SDL_SCANCODE_F5 || e.key.keysym.scancode == SDL_SCANCODE_F7)) {
            blitz_savestate_request(e.key.keysym.scancode == SDL_SCANCODE_F5 ? 1 : 2);
        }
        if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.scancode == SDL_SCANCODE_F8) {
            blitz_redo_request();  // Redo Play
        }
        if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.scancode == SDL_SCANCODE_F10) {
            blitz::screen_shape_next();  // Screen Shape: 4:3 → 16:9 → Full Screen (config.cpp)
        }
        if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.scancode == SDL_SCANCODE_F6) {
            blitz_savestate_slot_step((e.key.keysym.mod & KMOD_SHIFT) ? -1 : 1);
        }
        if (e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.button == SDL_CONTROLLER_BUTTON_MISC1) {
            capture_screenshot();  // SDL's MISC1: Xbox Share, Switch Capture, DualSense mic button
        }
    }

    void capture_shutdown() {
        if (clip_recording()) capture_clip_toggle();
    }
}
