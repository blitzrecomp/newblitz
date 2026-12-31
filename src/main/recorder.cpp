// The in-game recorder's core (docs/RECORDER.md): start and stop, the clip's clock, A/V sync, file naming and the
// [record] log, the same on every platform. The pictures come from RT64's present thread (rt64_blitz_record.cpp: each new
// game frame, without the UI, at the clip's size), the sound from audio.cpp as it's queued for the device; an encoder
// backend (recorder_backend.h; recorder_apple.mm on macOS and iOS, recorder_android.cpp on Android, recorder_windows.cpp
// on Windows) writes them.
//
// Times: every frame and buffer is placed on one clock, std::chrono::steady_clock from the moment RECORD started. A frame
// at the time it was presented, rounded to the VI (1/60 s: the game swaps every 2, so a clip runs at 30 a second) and
// held to that 2-VI step through the present thread's jitter (video_pts); audio at the time it'll be heard (now plus what's queued ahead of it), then
// sample by sample, re-placed only if it wanders more than 100 ms from that.
//
//   [record] start: <file>, 1920x1080 at 30 fps, H.264 (AVFoundation), audio AAC 48000 Hz stereo, mic off
//   [record] renderer Metal: GPU path (no readback)
//   [record] 5.0 s: 150 frames (30.0/s), dropped 0 (renderer 0, encoder 0), audio dropped 0, queue 0, hook 0.31 ms/frame (max 0.80), audio drift +2 ms
//   [record] stop (RECORD stop): 62.4 s, 1872 frames, 118.3 MB, <file>
#include "recorder.h"
#include "clip_info.h"
#include "recorder_backend.h"

#if defined(__PROSPERO__)
#include <fcntl.h>
#include <sys/param.h>
#include <sys/mount.h>
#include <unistd.h>
extern "C" int _fstatfs(int fd, struct statfs* out) __attribute__((weak));
#endif
#include <algorithm>
#include <cerrno>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "util/file.h"  // recompui::file::get_app_folder_path
#include "SDL2/SDL.h"     // the window's shape (Picture: Screen shape)
#include "blitz_host.h"  // blitz::rom_drop_folder (iOS: Documents)
#include "blitz_media.h"  // Settings → Media: the rows that are the options' defaults
#if defined(BLITZ_IOS) || defined(__ANDROID__)
#include "recorder_ui.h"  // hold(): the pill
#endif

namespace blitz {
    bool recorder_bar_toggle();  // recorder_bar.cpp
    void post_status(const std::string& msg);  // notices.cpp: a toast ("Creator Mode: Recording")
    float game_picture_ratio(SDL_Window* window);  // widescreen.cpp: the game's picture's shape (4:3 in Original)
}
extern SDL_Window* window;  // main.cpp: the game's window

extern "C" {
    // lib/rt64 rt64_blitz_record.cpp: the same struct.
    struct BlitzRecordSink {
        void* user;
        uint32_t width;
        uint32_t height;
        int (*acquire)(void* user, const char* api, void* native_device, void** native_texture, void** surface);
        void (*surface_done)(void* user, void* surface, int64_t host_ns);
        void (*cpu_frame)(void* user, const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t stride, int64_t host_ns);
        void (*note)(void* user, const char* api, const char* path);
        uint32_t layout;  // recorder_backend.h Layout
        int (*window)(void* user, const char* api, void** native_window);
        void (*window_frame)(void* user, int64_t host_ns, int64_t queued_ns);
        uint32_t fill;  // rt64 patch 0052: the game's picture covering the clip (Fill), not fitted whole
    };
    void blitz_rt64_record_set(const BlitzRecordSink* sink);
    void blitz_rt64_record_stats(uint64_t* frames, uint64_t* skipped, uint64_t* hook_us, uint64_t* hook_max_us);
}

namespace blitz::recorder {
    namespace {
        using Clock = std::chrono::steady_clock;
        enum class State { Idle, Recording, Stopping };

        std::mutex mutex;  // everything below; the present thread holds RT64's lock while it calls in (take it second)
        std::condition_variable changed;
        State state = State::Idle;
        std::unique_ptr<Backend> backend;
        Config config;
        int64_t start_ns = 0;
        // Video: the last frame's VI tick (1/60 s).
        bool video_started = false;
        int64_t last_tick = 0;
        uint64_t frames_pushed = 0;
        // Audio: where the next sample goes (samples from the start), placed by the first buffer's hearing time.
        bool audio_started = false;
        int64_t audio_origin = 0;
        int64_t audio_written = 0;
        int64_t audio_drift = 0;        // the last buffer's, in samples
        double audio_drift_ema = 0;     // smoothed (~0.5 s): a stall's swing isn't acted on, a steady offset is
        int64_t audio_off_since = 0;    // since when the smoothed drift's been past 30 ms (0: it isn't)
        int64_t audio_trim_left = 0;    // a re-anchor ahead: samples still to leave out of the next buffers
        uint64_t audio_reanchors = 0;
        uint64_t audio_resyncs = 0;
        uint64_t audio_skipped = 0;
        std::atomic_bool audio_on{false};  // audio.cpp reads it without the lock
        // Pause (the pill, RECORD pause): while paused nothing's written; every time after it is placed paused_total_ns
        // earlier (all the pauses so far), so the clip goes straight on from where it paused.
        bool paused_now = false;
        int64_t pause_began_ns = 0;   // the pause going on (or the last one)
        int64_t resumed_ns = 0;       // the last resume: what the renderer or audio hands over from before it is left out
        int64_t paused_total_ns = 0;
        std::atomic_bool paused_flag{false};  // audio_wanted reads it without the lock
        bool align_next = false;      // resumed, waiting for the first frame (video_pts) to settle where the pause ends
        bool audio_reanchor = false;  // the first game sound after a pause goes exactly at its own time (audio_tap)
        constexpr int64_t resume_wait_ns = 1000000000;  // resumed: how long the first frame is waited for
        uint64_t skipped_at_pause = 0, skipped_paused = 0;  // RT64's frames refused while paused aren't "dropped"
        bool mic_muted_now = false, camera_hidden_now = false;
        bool throw_away = false;  // discard(): the clip's files go once it's finished (finish)
        std::atomic_bool background_ended{false};  // app_background ended the last clip (cleared as one starts)
        uint64_t clip_number = 0;          // the stats loop of this clip alone
        std::thread finisher;

        int64_t now_ns() {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
        }

        std::string stamp() {
            std::time_t t = std::time(nullptr);
            std::tm tm{};
#if defined(_WIN32)
            localtime_s(&tm, &t);
#else
            localtime_r(&t, &tm);
#endif
            char buf[32];
            std::strftime(buf, sizeof buf, "%Y%m%d-%H%M%S", &tm);
            return buf;
        }

        // With the lock: a frame presented at host_ns, on the clip's VI grid, always after the one before. The game swaps
        // every 2 VIs, but its frames reach the present thread up to ~15 ms early or late (iPhone, 2026-11-29: the clip
        // alternated 1 and 3 VIs and looked choppy while the screen was smooth). So a frame 0 to 3 VIs after the last goes
        // exactly 2 after it; a later one (a real stall, or a frame RT64 dropped) keeps its own time. The clip is then at
        // most a VI behind the clock or 2 ahead of it (33 ms; audio's placed on its own).
        void end_pause(int64_t off_ns);

        MediaTime video_pts(int64_t host_ns) {
            if (align_next) {
                // The first frame after a resume. The last frame before the pause had some of its 2 VIs left at the pause,
                // and this one came some way into a frame after the resume: together up to 4 VIs, a frame shown twice in
                // the clip (measured: 67 ms once a pause). Back from Settings the game draws nothing new for a moment
                // too (83-133 ms on the Mac: one frame held that long). The pause is made that much longer (or, by up to
                // 2 VIs, shorter) so this frame is exactly 2 VIs on; the sound, the mic and the camera, held back till now,
                // go on from the same moment (end_pause). Nothing's been written since the pause, so this is still the cut.
                const int64_t want_ns = (last_tick + 2) * (int64_t)1000000000 / 60;
                const int64_t off_ns = (host_ns - start_ns - paused_total_ns) - want_ns;
                end_pause(video_started && off_ns >= -34000000 && off_ns <= resume_wait_ns + 34000000 && paused_total_ns + off_ns >= 0 ? off_ns : 0);
            }
            int64_t tick = (int64_t)std::llround(double(host_ns - start_ns - paused_total_ns) * 60.0 / 1e9);
            if (tick < 0) tick = 0;
            if (video_started) {
                const int64_t expected = last_tick + 2;
                if (tick <= expected + 1 && expected <= tick + 2) tick = expected;
            }
            if (video_started && tick <= last_tick) tick = last_tick + 1;
            video_started = true;
            last_tick = tick;
            frames_pushed++;
            return MediaTime{tick, 60};
        }

        // With the lock: the pause is over for every track, made off_ns longer (video_pts lined the first frame up). The
        // game's sound and the backend's mic and camera were held back until now so all of them go on from one moment,
        // each re-placed at its own time once (a cut is where a few ms of silence, or a few ms trimmed, can't be heard).
        void end_pause(int64_t off_ns) {
            align_next = false;
            paused_total_ns += off_ns;
            paused_flag = false;
            audio_reanchor = true;
            const int64_t this_pause = resumed_ns + off_ns - pause_began_ns;
            if (backend) backend->set_paused(false, pause_began_ns, std::max(pause_began_ns, resumed_ns + off_ns), paused_total_ns);
            fprintf(stderr, "[record] resumed after %.1f s (%.1f s paused in all, taken out of every track; the first frame lined up %+.1f ms on)\n",
                    double(this_pause) / 1e9, double(paused_total_ns) / 1e9, double(off_ns) / 1e6);
        }

        // With the lock: a frame presented (or a buffer heard) at host_ns isn't for the clip: paused, or from inside the
        // last pause (handed over just after the resume).
        bool in_pause(int64_t host_ns) {
            return paused_now || (paused_total_ns > 0 && host_ns < resumed_ns);
        }

#if defined(BLITZ_SOFT_RECORDER)
        // The software encoder (recorder_soft.cpp): always on a PS5, on a Mac with BLITZ_RECORD_SOFT=1.
        bool soft_in_use() {
#   if defined(__APPLE__)
            return getenv("BLITZ_RECORD_SOFT") != nullptr;
#   else
            return true;
#   endif
        }
#endif

        // RT64's sink, on the present thread.
        int sink_acquire(void*, const char* api, void* native_device, void** native_texture, void** surface) {
            std::lock_guard lock(mutex);
            if (state != State::Recording || !backend || paused_now) return 0;  // paused: nothing drawn for it
            GpuSurface s;
            if (!backend->acquire_surface(api, native_device, s)) return 0;
            *native_texture = s.native;
            *surface = s.handle;
            return 1;
        }

        void sink_surface_done(void*, void* surface, int64_t host_ns) {
            std::lock_guard lock(mutex);
            if (!backend) return;
            GpuSurface s;
            s.handle = surface;
            if (host_ns < 0 || state != State::Recording || in_pause(host_ns)) {
                backend->release_surface(s);
                return;
            }
            backend->push_surface(s, video_pts(host_ns));
        }

        void sink_cpu_frame(void*, const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t stride, int64_t host_ns) {
            std::lock_guard lock(mutex);
            if (state != State::Recording || !backend) return;
            if ((int)width != config.width || (int)height != config.height) return;
            if (in_pause(host_ns)) return;
            backend->push_video_cpu(bgra, (int)stride, video_pts(host_ns));
        }

        int sink_window(void*, const char* api, void** native_window) {
            std::lock_guard lock(mutex);
            if (state != State::Recording || !backend) return 0;
            *native_window = backend->input_window(api);
            return *native_window != nullptr ? 1 : 0;
        }

        void sink_window_frame(void*, int64_t host_ns, int64_t queued_ns) {
            std::lock_guard lock(mutex);
            if (state != State::Recording || !backend) return;
            // The encoder's surface takes every frame drawn to it: one from a pause is marked (a negative time) for the
            // backend to leave out of the file.
            if (in_pause(host_ns)) {
                backend->window_frame(MediaTime{-1, 60}, queued_ns);
                return;
            }
            backend->window_frame(video_pts(host_ns), queued_ns);
        }

        void sink_note(void*, const char* api, const char* path) {
            const bool gpu = std::strcmp(path, "gpu") == 0, window = std::strcmp(path, "window") == 0;
            fprintf(stderr, "[record] renderer %s: %s\n", api, gpu ? "GPU path (the encoder's own surfaces, no readback)" :
                    window ? "GPU path (drawn to the encoder's input surface, no readback)" : "CPU path (read back, copied to the encoder)");
        }

        // The disk's free space where the clips go, in bytes; -1 if it can't be told.
        int64_t free_bytes() {
            const std::filesystem::path folder = std::filesystem::path(config.path).parent_path();
#if defined(__PROSPERO__)
            // std::filesystem::space says 16 GB there whatever is free (683 GB on a real one, 2026-12-30): the system's own call.
            // (_fstatfs is the only one of its family a title gets; statfs links and crashes.)
            if (_fstatfs == nullptr) return -1;
            const int fd = ::open(folder.string().c_str(), O_RDONLY | O_DIRECTORY);
            if (fd < 0) {
                static bool said = false;
                if (!std::exchange(said, true)) fprintf(stderr, "[record] free space: unknown (can't open the folder: error %d)\n", errno);
                return -1;
            }
            struct statfs fs{};
            const int got = _fstatfs(fd, &fs), why = errno;
            ::close(fd);
            if (got != 0 || fs.f_bsize <= 0 || fs.f_bavail <= 0) {
                static bool said = false;
                if (!std::exchange(said, true)) {
                    fprintf(stderr, "[record] free space: unknown (%d, error %d, block %lld, free %lld)\n", got, why, (long long)fs.f_bsize, (long long)fs.f_bavail);
                }
                return -1;
            }
            return (int64_t)fs.f_bavail * (int64_t)fs.f_bsize;
#else
            std::error_code ec;
            const auto s = std::filesystem::space(folder, ec);
            return ec ? -1 : (int64_t)s.available;
#endif
        }

        // A clip that can't go on is ended there and then, and the player told now, not after the game.
        constexpr int64_t least_free = 300ll << 20;  // the end of a clip needs a little of it
        std::string trouble;  // why it was ended (finish says it)
        constexpr auto picture_wait = std::chrono::seconds(4);  // no picture this long: the player's told

        // Every 5 seconds while recording.
        void stats_loop(uint64_t clip) {
            auto last = Clock::now();
            uint64_t base_frames = 0, base_pushed = 0, base_hook_us = 0, base_work_us = 0, base_work_frames = 0;
            int64_t base_paused_ns = 0;
            uint64_t seen_frames = 0;
            auto frame_seen = Clock::now();
            bool still_said = false;
            std::unique_lock lock(mutex);
            while (state == State::Recording && clip == clip_number) {
                changed.wait_for(lock, std::chrono::milliseconds(250));
                if (state != State::Recording || clip != clip_number) break;
                {
                    std::string why;
                    const auto t = Clock::now();
                    static Clock::time_point looked{};
                    if (backend && backend->failure(why)) trouble = why;
                    else if (t - looked >= std::chrono::seconds(5)) {
                        looked = t;
                        const int64_t left = free_bytes();
                        if (left >= 0 && left < least_free) trouble = "storage is full";
                    }
                    // A clip nothing's drawn into isn't left to be found out after the game: none from the start ends it,
                    // one that stops later is told once and goes on (the game may only be busy).
                    if (paused_now || frames_pushed != seen_frames) {
                        seen_frames = frames_pushed;
                        frame_seen = t;
                        still_said = false;
                    }
                    else if (trouble.empty() && t - frame_seen >= picture_wait) {
                        if (frames_pushed == 0) trouble = "no picture came from the game";
                        else if (!still_said) {
                            still_said = true;
                            fprintf(stderr, "[record] no new picture for 4 s (%llu frames so far)\n", (unsigned long long)frames_pushed);
                            lock.unlock();
                            blitz::post_status("Creator Mode: The picture has stopped coming. Check this clip");
                            lock.lock();
                            if (state != State::Recording || clip != clip_number) break;
                        }
                    }
                    if (!trouble.empty()) {
                        fprintf(stderr, "[record] ending the clip: %s\n", trouble.c_str());
                        lock.unlock();
                        stop_clip("it can't go on", false);
                        return;
                    }
                }
                if (paused_now) continue;  // nothing's written; the line after it leaves the pause out of its rate
                const auto now = Clock::now();
                const double secs = std::chrono::duration<double>(now - last).count() - double(paused_total_ns - base_paused_ns) / 1e9;
                if (secs < 5.0) continue;
                last = now;
                base_paused_ns = paused_total_ns;
                uint64_t frames, skipped, hook_us, hook_max_us;
                blitz_rt64_record_stats(&frames, &skipped, &hook_us, &hook_max_us);
                const Stats s = backend ? backend->stats() : Stats{};
                const uint64_t f = frames - base_frames;
                const uint64_t pushed = frames_pushed - base_pushed;
                char mic[96] = "";
                if (config.mic) std::snprintf(mic, sizeof mic, ", mic %llu buffers (dropped %llu, drift %+lld ms)", (unsigned long long)s.mic_written,
                                              (unsigned long long)s.mic_dropped, (long long)s.mic_drift_ms);
                char cam[160] = "";
                if (config.camera == CameraMode::Clip) {
                    std::snprintf(cam, sizeof cam, ", camera %llu frames (%llu written)", (unsigned long long)s.camera_frames, (unsigned long long)s.camera_written);
                }
                else if (config.camera == CameraMode::PiP) {
                    std::snprintf(cam, sizeof cam, ", camera %llu frames (%llu drawn in, GPU %.2f ms, present thread %.3f ms a frame)",
                                  (unsigned long long)s.camera_frames, (unsigned long long)s.camera_written, s.overlay_gpu_ms, s.overlay_cpu_ms);
                }
                char work[96] = "";
                if (s.work_frames > base_work_frames) {
                    std::snprintf(work, sizeof work, ", encoder thread %.2f ms/frame (max %.2f)",
                                  double(s.work_us - base_work_us) / double(s.work_frames - base_work_frames) / 1000.0, double(s.work_max_us) / 1000.0);
                }
                base_work_us = s.work_us;
                base_work_frames = s.work_frames;
                fprintf(stderr, "[record] %.1f s: %llu frames (%.1f/s), dropped %llu (renderer %llu, encoder %llu), audio dropped %llu (encoder %llu, left out ahead %llu), queue %d, "
                                "hook %.2f ms/frame (max %.2f)%s, audio drift %+lld ms (smoothed %+lld), resyncs %llu, re-anchored %llu%s%s\n",
                        double(now_ns() - start_ns - paused_total_ns) / 1e9, (unsigned long long)pushed, pushed / secs,
                        (unsigned long long)(skipped - skipped_paused + s.video_dropped), (unsigned long long)(skipped - skipped_paused), (unsigned long long)s.video_dropped,
                        (unsigned long long)(s.audio_dropped + audio_skipped), (unsigned long long)s.audio_dropped, (unsigned long long)audio_skipped, s.queue_depth,
                        f > 0 ? double(hook_us - base_hook_us) / double(f) / 1000.0 : 0.0, double(hook_max_us) / 1000.0, work,
                        (long long)(config.audio_rate > 0 ? audio_drift * 1000 / config.audio_rate : 0),
                        (long long)(config.audio_rate > 0 ? (int64_t)audio_drift_ema * 1000 / config.audio_rate : 0), (unsigned long long)audio_resyncs,
                        (unsigned long long)audio_reanchors, mic, cam);
                base_frames = frames;
                base_pushed = frames_pushed;
                base_hook_us = hook_us;
            }
        }

        // On its own thread: the file finished, then idle again.
        void finish(std::string why) {
            std::unique_ptr<Backend> b;
            MediaTime end;
            uint64_t frames;
            bool thrown = false;
            {
                std::lock_guard lock(mutex);
                thrown = throw_away;
                b = std::move(backend);
                end = MediaTime{last_tick + 2, 60};  // the last frame's end: it's on screen for 2 VIs
                frames = frames_pushed;
            }
            std::string error;
            const bool ok = b ? b->close(end, error) : false;
            b.reset();
            std::error_code ec;
            const auto bytes = std::filesystem::file_size(config.path, ec);
            fprintf(stderr, "[record] stop (%s): %.1f s, %llu frames, %.1f MB, %s%s%s\n", why.c_str(), end.seconds(), (unsigned long long)frames,
                    ec ? 0.0 : double(bytes) / (1024.0 * 1024.0), config.path.c_str(), ok ? "" : ", FAILED: ", ok ? "" : error.c_str());
            if (config.camera == CameraMode::Clip) {
                std::error_code cec;
                const auto cam_bytes = std::filesystem::file_size(config.camera_path, cec);
                fprintf(stderr, "[record] the camera's clip: %s, %.1f MB\n", cec ? "none (no frames from the camera)" : config.camera_path.c_str(),
                        cec ? 0.0 : double(cam_bytes) / (1024.0 * 1024.0));
            }
            if (thrown) {
                // The pill's trash (discard): finished first (the writer's done with the files), then deleted, the camera's
                // clip too. Nothing went to Photos or the gallery (Backend::discard).
                std::error_code e1, e2;
                std::filesystem::remove(config.path, e1);
                if (config.camera == CameraMode::Clip) std::filesystem::remove(config.camera_path, e2);
                blitz::clip_info::remove(config.path);
                fprintf(stderr, "[record] thrown away (the pill's trash): %s%s\n", config.path.c_str(), e1 ? ", but it couldn't be deleted" : ", deleted");
                blitz::post_status("Creator Mode: clip thrown away");
            }
            else {
                char what[64] = "";
                if (!ec) {
                    const int s = (int)end.seconds();
                    const double mb = double(bytes) / 1e6;
                    std::snprintf(what, sizeof what, mb >= 1000 ? " (%d:%02d, %.1f GB)" : " (%d:%02d, %.0f MB)", s / 60, s % 60, mb >= 1000 ? mb / 1000 : mb);
                }
                std::string why;
                {
                    std::lock_guard lock(mutex);
                    why = trouble;
                }
                // Not finished cleanly, but written as it went (a fragmented file): what's there still plays.
                const bool some = !ec && bytes > 100000 && frames > 0;
                if (!ok && frames == 0) {  // nothing in it to keep, or to find in the list later
                    std::error_code rec;
                    std::filesystem::remove(config.path, rec);
                }
                if (!why.empty()) blitz::post_status("Creator Mode: Recording stopped, " + why + (ok || some ? ". Saved up to there" + std::string(what) : ". Nothing was saved"));
                else if (ok) blitz::post_status("Creator Mode: Clip saved" + std::string(what));
                else blitz::post_status(some ? "Creator Mode: The clip didn't finish cleanly. Check it before you rely on it" : "Creator Mode: Clip not saved");
            }
            blitz::media_changed();  // Settings → Media shows once there's a clip
            std::lock_guard lock(mutex);
            state = State::Idle;
            changed.notify_all();
        }
    }

    std::string recordings_folder() {
#if defined(BLITZ_IOS)
        // The app folder (Library/Application Support) isn't one the Files app can show; Documents is (Info.plist's
        // UIFileSharingEnabled and LSSupportsOpeningDocumentsInPlace): Files → On My iPhone → New Blitz → Recordings,
        // and Finder's device page. Written there as it's recorded, so a clip cut off still plays to its last fragment.
        const std::filesystem::path docs = blitz::rom_drop_folder();
        if (!docs.empty()) return (docs / "Recordings").string();
#endif
        return (recompui::file::get_app_folder_path() / "recordings").string();
    }

    Options options_from_env() {
        // <recordings folder>/options.txt: the same names, for a phone launched from its home screen (no environment).
        std::map<std::string, std::string> file;
        {
            std::ifstream in(std::filesystem::path(recordings_folder()) / "options.txt");
            std::string line;
            while (std::getline(in, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                const size_t eq = line.find('=');
                if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
                file[line.substr(0, eq)] = line.substr(eq + 1);
            }
        }
        std::string held;
        auto get = [&](const char* name) -> const char* {
            if (const char* v = getenv(name)) return v;
            auto it = file.find(name);
            if (it == file.end()) return nullptr;
            held = it->second;
            return held.c_str();
        };
        Options o;
        // Settings → Media's rows are the defaults (src/main/media.cpp); the environment and options.txt win over them.
        o.photos = blitz::media_auto_save();
        o.mic = blitz::media_setting_bool("mic", false);
        {
            static const char* cameras[] = {"off", "clip", "pip"};
            static const char* corners[] = {"br", "bl", "tr", "tl"};
            o.camera = cameras[std::min(blitz::media_setting_choice("camera", 0), 2u)];
            o.camera_preview = blitz::media_setting_bool("camera_preview", false);
            static const char* pictures[] = {"match", "fill", "fit", "screen"};
            o.picture = pictures[std::min(blitz::media_setting_choice("clip_picture", 0), 3u)];
            o.mic_cleanup = blitz::media_setting_bool("mic_cleanup", true);
            o.pip_corner = corners[std::min(blitz::media_setting_choice("camera_corner", 0), 3u)];
            // 1080p is the platform's own default size (b->default_size); 720p is set.
            if (blitz::media_setting_choice("size", 1) == 0) {
                o.width = 1280;
                o.height = 720;
            }
            else if (blitz::media_setting_choice("size", 1) == 2) {  // 4K, where it's offered (a PS5)
                o.width = 3840;
                o.height = 2160;
            }
#if defined(__APPLE__)
            o.codec = blitz::media_setting_choice("format", 1) == 1 ? "hevc" : "h264";
#else
            o.codec = blitz::media_setting_choice("format", 0) == 1 ? "hevc" : "h264";
#endif
        }
        if (const char* v = get("BLITZ_RECORD_SIZE")) {
            int w = 0, h = 0;
            if (std::sscanf(v, "%dx%d", &w, &h) == 2 && w >= 64 && h >= 64) {
                o.width = w & ~1;
                o.height = h & ~1;
            }
        }
        if (const char* v = get("BLITZ_RECORD_CODEC")) o.codec = v;
        if (const char* v = get("BLITZ_RECORD_KBPS")) o.video_kbps = atoi(v);
        if (const char* v = get("BLITZ_RECORD_MIC")) o.mic = v[0] == '1';
        if (const char* v = get("BLITZ_RECORD_MIC_VP")) o.mic_vp = v[0] == '1';
        if (const char* v = get("BLITZ_RECORD_PHOTOS")) o.photos = v[0] == '1';
        if (const char* v = get("BLITZ_RECORD_CAMERA")) o.camera = v;
        if (const char* v = get("BLITZ_RECORD_PIP_SIZE")) o.pip_size = (float)atof(v);
        if (const char* v = get("BLITZ_RECORD_PIP_CORNER")) o.pip_corner = v;
        if (const char* v = get("BLITZ_RECORD_CAMERA_PREVIEW")) o.camera_preview = v[0] == '1';
        if (const char* v = get("BLITZ_RECORD_SCREENS")) o.screens = v;
        if (const char* v = get("BLITZ_RECORD_PICTURE")) o.picture = v;
        if (const char* v = get("BLITZ_RECORD_MIC_CLEANUP")) o.mic_cleanup = v[0] == '1';
        return o;
    }

    bool start(const Options& options) {
        std::unique_lock lock(mutex);
        if (state == State::Stopping) {
            fprintf(stderr, "[record] still finishing the last clip; try again in a moment\n");
            return false;
        }
        if (state == State::Recording) {
            fprintf(stderr, "[record] already recording %s\n", config.path.c_str());
            return false;
        }
        if (finisher.joinable()) finisher.join();
#if defined(BLITZ_SOFT_RECORDER) && defined(__APPLE__)
        // A Mac built with the software encoder (make app-modern SOFT_RECORDER=1): BLITZ_RECORD_SOFT=1 tests the PS5's path.
        std::unique_ptr<Backend> b = soft_in_use() ? make_soft_backend() : make_platform_backend();
#else
        std::unique_ptr<Backend> b = make_platform_backend();
#endif
        if (!b) {
            fprintf(stderr, "[record] no encoder on this platform yet (docs/RECORDER.md)\n");
            return false;
        }
        const std::filesystem::path dir = recordings_folder();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        Config c;
        c.path = (dir / ("NewBlitz-" + stamp() + b->extension())).string();
        c.layout = options.screens == "stacked" || options.screens == "both" ? Layout::Stacked : options.screens == "side" ? Layout::SideBySide : Layout::Game;
        int width = options.width, height = options.height;
        if (width <= 0 || height <= 0) b->default_size(c.layout, width, height);
        // Picture (Settings → Media; the game's picture alone): Match the game (the default; the team's phone, 2026-11-29: Fill
        // cut the top and bottom off a 4:3 game) makes the clip 16:9 when the game is drawn wide (Expand, about 16:9 or
        // wider; filled, so a wider phone's sides are cut a little) and 4:3 when it isn't (Original: 1440x1080 at 1080p,
        // nothing cut), decided here and kept for the clip; Fill covers a 16:9 clip (the sides or top and bottom cut), Fit
        // shows it whole (bars), Screen shape makes the clip the window's shape at the size's height (a widescreen game fills
        // it, a 4:3 one has bars beside it).
        const bool game_alone = c.layout == Layout::Game;
        std::string picture = !game_alone ? "fit"
                              : options.picture == "fit" || options.picture == "screen" || options.picture == "fill" ? options.picture
                                                                                                                       : "match";
        const float game_ratio = blitz::game_picture_ratio(window);
        // Halfway between 4:3 (1.33) and 16:9 (1.78): a 16:10 Mac window in Expand is "wide".
        const bool game_wide = game_ratio >= 1.55f;
        bool fill = picture != "fit";
        if (picture == "match" && !game_wide) width = (int)std::lround(double(height) * 4.0 / 3.0);
        if (picture == "screen") {
            int ww = 0, wh = 0;
            if (window != nullptr) SDL_GetWindowSize(window, &ww, &wh);
            if (ww > 0 && wh > 0) {
                width = std::min(4096, (int)std::lround(double(height) * double(ww) / double(wh)) & ~1);
                // The game in the window's shape (Expand) fills it, nothing cut but a rounding's pixel; a 4:3 game in a wider
                // window is fitted (bars beside it), not cut.
                const double window_ratio = double(ww) / double(wh);
                fill = std::fabs(double(game_ratio) - window_ratio) <= window_ratio * 0.03;
            }
        }
        c.fill = fill;
        c.width = std::max(64, width & ~1);
        c.height = std::max(64, height & ~1);
        c.fps = 30;
        c.codec = (options.codec == "hevc" || options.codec == "h265") ? Codec::HEVC : Codec::H264;
#if defined(BLITZ_SOFT_RECORDER)
        if (soft_in_use()) c.codec = Codec::H264;  // x264's only one
#endif
        c.video_kbps = options.video_kbps;
        c.audio_rate = 48000;
        c.audio_channels = 2;
        c.mic = options.mic;
        c.mic_voice_processing = options.mic_vp;
        c.photos = options.photos;
        c.camera = options.camera == "pip" ? CameraMode::PiP : (options.camera == "clip" || options.camera == "1" || options.camera == "on") ? CameraMode::Clip : CameraMode::Off;
        c.camera_path = c.path.substr(0, c.path.size() - 4) + "-cam.mov";
        c.pip_size = std::clamp(options.pip_size > 0 ? options.pip_size : 0.25f, 0.08f, 0.6f);
        c.pip_corner = options.pip_corner == "tl" ? 0 : options.pip_corner == "tr" ? 1 : options.pip_corner == "bl" ? 2 : 3;
        c.camera_preview = options.camera_preview;
        c.mic_cleanup = options.mic_cleanup;
        c.clock_start_ns = now_ns();
        std::string error;
        // Room for it: none, and it isn't started; not a whole game's (30 minutes; a PS5's game at 1080p was 72 MB a minute), and it says how much.
        trouble.clear();
        int room_minutes = -1;
        {
            const std::string before = std::exchange(config.path, c.path);
            const int64_t left = free_bytes();
            config.path = before;
            const double a_minute = 80e6 * double(c.width) * c.height / (1920.0 * 1080.0);
            if (left >= 0) {
                fprintf(stderr, "[record] free: %.1f GB\n", double(left) / 1e9);
                if (left < least_free * 2) {
                    lock.unlock();
                    blitz::post_status("Creator Mode: Not recording, storage is full");
                    return false;
                }
                const double minutes = double(left - least_free) / a_minute;
                if (minutes < 30) room_minutes = std::max(1, (int)minutes);
            }
        }
        if (!b->open(c, error)) {
            fprintf(stderr, "[record] couldn't start %s: %s\n", c.path.c_str(), error.c_str());
            lock.unlock();
            blitz::post_status("Creator Mode: Not recording, " + error);
            return false;
        }
        config = c;
        backend = std::move(b);
        start_ns = c.clock_start_ns;
        video_started = false;
        last_tick = 0;
        frames_pushed = 0;
        audio_started = false;
        audio_origin = audio_written = audio_drift = 0;
        audio_resyncs = audio_skipped = 0;
        audio_drift_ema = 0;
        audio_off_since = audio_trim_left = 0;
        audio_reanchors = 0;
        paused_now = false;
        paused_flag = false;
        pause_began_ns = resumed_ns = paused_total_ns = 0;
        align_next = audio_reanchor = false;
        skipped_at_pause = skipped_paused = 0;  // RT64's count starts again at blitz_rt64_record_set
        mic_muted_now = camera_hidden_now = false;
        throw_away = false;
        background_ended = false;
        state = State::Recording;
        const bool backend_asks_mic = backend->mic_asking(), backend_asks_cam = backend->camera_asking();
        const bool mic_on = c.mic && backend->mic_running();
        const bool cam_on = c.camera != CameraMode::Off && backend->camera_running();
        fprintf(stderr, "[record] start: %s, %dx%d at %d fps (picture: %s), %s (%s), audio AAC %d Hz stereo, mic %s, camera %s%s%s%s\n", c.path.c_str(), c.width, c.height, c.fps,
                picture == "screen" ? (fill ? "the screen's shape" : "the screen's shape, the 4:3 game fitted")
                : picture == "match" ? (game_wide ? "match the game, wide" : "match the game, 4:3") : picture.c_str(),
                c.codec == Codec::HEVC ? "HEVC" : "H.264", backend->name(), c.audio_rate, !c.mic ? "off" : mic_on ? "on" : "asked for, but not available",
                c.camera == CameraMode::Off ? "off" : !cam_on ? "asked for, but not available" : c.camera == CameraMode::PiP ? "drawn in (PiP)" : "its own clip",
                cam_on && c.camera_preview ? ", previewed on screen" : "", c.photos ? ", and into Photos when it's done" : "",
                c.layout == Layout::Stacked ? ", both screens stacked" : c.layout == Layout::SideBySide ? ", both screens side by side" : "");
        audio_on = true;
        std::thread(stats_loop, ++clip_number).detach();
        lock.unlock();
        // Windows' first clip (never tested on a real PC before 1.0.8): the beta note, once (windows_first_use; or the
        // Media tab's, whichever comes first).
        std::string toast = windows_first_use() ? "Creator Mode (beta): Recording. Not tested on Windows yet: if something goes wrong, tell us on Discord"
                                                : "Creator Mode: Recording";
        const bool mic_ask = mic_on && backend_asks_mic, cam_ask = cam_on && backend_asks_cam;
        if (mic_on) toast += mic_ask ? ", allow the mic to add it" : ", mic on";
        if (cam_on) toast += cam_ask ? ", allow the camera to add it" : ", camera on";
        if (room_minutes > 0) toast += ", room for about " + std::to_string(room_minutes) + (room_minutes == 1 ? " minute" : " minutes");
        blitz::post_status(toast);

        static BlitzRecordSink sink;
        sink = BlitzRecordSink{};
        sink.width = (uint32_t)c.width;
        sink.height = (uint32_t)c.height;
        sink.acquire = sink_acquire;
#if defined(BLITZ_SOFT_RECORDER)
        // It takes pixels, not a surface: the CPU path on Metal too. BLITZ_RECORD_SOFT=nopicture leaves that out, so no
        // frame ever comes (a test of the check in stats_loop).
        const char* soft_test = getenv("BLITZ_RECORD_SOFT");
        if (soft_in_use() && (soft_test == nullptr || std::strcmp(soft_test, "nopicture") != 0)) sink.acquire = nullptr;
#endif
        sink.surface_done = sink_surface_done;
        sink.cpu_frame = sink_cpu_frame;
        sink.note = sink_note;
        sink.layout = (uint32_t)c.layout;
        sink.window = sink_window;
        sink.window_frame = sink_window_frame;
        sink.fill = c.fill ? 1u : 0u;
        blitz_rt64_record_set(&sink);
        return true;
    }

    void stop(const char* why) { stop_clip(why, false); }

    void discard(const char* why) { stop_clip(why, true); }

    bool available() {
#if defined(__APPLE__) || defined(__ANDROID__) || defined(_WIN32) || defined(BLITZ_SOFT_RECORDER)
        // Not in Potato Mode (BLITZ_LEAN, BlitzActivity; from the launch after it's switched): Creator Mode is for
        // stronger devices. It crashed the RG DS (team, 2026-11-29), which runs at its memory's edge as it is. The shortcut,
        // the hint, the computer keys and Settings → Media all go by this.
        if (getenv("BLITZ_LEAN") != nullptr) return false;
        return true;
#else
        return false;  // no encoder here (make_platform_backend)
#endif
    }

    bool windows_first_use() {
#if defined(_WIN32)
        static std::atomic<int> seen{-1};  // -1 not looked at yet, 0 not seen, 1 seen
        if (seen.load() == 1) return false;
        static std::mutex m;
        std::lock_guard lock(m);
        if (seen.load() == 1) return false;
        const std::filesystem::path marker = recompui::file::get_app_folder_path() / "creator_mode_windows_note";
        std::error_code ec;
        const bool had = std::filesystem::exists(marker, ec);
        seen = 1;
        if (had) return false;
        std::ofstream(marker) << "Creator Mode's one-time note that it's untested on Windows has been shown.\n";
        return true;
#else
        return false;
#endif
    }

    void hold(const char* who) {
        if (!available()) {
            fprintf(stderr, "[record] the shortcut held (%s): Creator Mode isn't on this platform\n", who);
            return;
        }
#if defined(BLITZ_IOS) || defined(__ANDROID__)
        // A touch screen: the hold brings up the recorder's pill (recording starts from its ● button), puts it away, or,
        // while recording, stops and saves the clip (recorder_ui_ios.mm; Android: recorder_ui_android.cpp and the activity's
        // BlitzRecorderPill). Android without a touch screen (a TV) has no pill: toggled below.
        const bool was_active = active();
        if (blitz::recorder_ui::hold()) {
            fprintf(stderr, "[record] the shortcut held (%s): the pill (%s)\n", who, was_active ? "stop and save" : "open or close");
            return;
        }
#endif
        // A controller without a touch screen (a PS5, a Mac, a PC): the bar, on or off (recorder_bar.cpp).
        const bool recording = active();
        if (blitz::recorder_bar_toggle()) {
            fprintf(stderr, "[record] the shortcut held (%s): the bar%s\n", who, recording ? " (stop, save and off)" : "");
            return;
        }
        fprintf(stderr, "[record] the shortcut held (%s): %s\n", who, recording ? "stop" : "start");
        toggle();
    }

    void stop_clip(const char* why, bool throw_it) {
        {
            std::lock_guard lock(mutex);
            if (state != State::Recording) return;
            state = State::Stopping;
            throw_away = throw_it;
            if (throw_it && backend) backend->discard();  // before close: not into Photos or the gallery
            audio_on = false;
            if (backend) backend->will_close();  // before the caller goes on (iOS: background time to finish the file)
            changed.notify_all();
        }
        // No lock held: the present thread may be waiting for it inside RT64's. Once this returns, no more frames come.
        blitz_rt64_record_set(nullptr);
        std::lock_guard lock(mutex);
        if (finisher.joinable()) finisher.detach();
        finisher = std::thread(finish, std::string(why ? why : "stop"));
    }

    void toggle() {
        if (active()) stop("toggled");
        else start(options_from_env());
    }

    bool active() {
        std::lock_guard lock(mutex);
        return state == State::Recording;
    }

    bool clip_clock(double& seconds, bool& is_paused) {
        std::lock_guard lock(mutex);
        if (state != State::Recording) return false;
        is_paused = paused_now;
        seconds = std::max(0.0, double((paused_now ? pause_began_ns : now_ns()) - start_ns - paused_total_ns) / 1e9);
        return true;
    }

    bool game_clip(int& width, int& height, bool& fill) {
        std::lock_guard lock(mutex);
        if (state != State::Recording || config.layout != Layout::Game) return false;
        width = config.width;
        height = config.height;
        fill = config.fill;
        return true;
    }

    std::string current_clip() {
        std::lock_guard lock(mutex);
        return state == State::Idle ? std::string() : config.path;
    }

    std::string status() {
        std::lock_guard lock(mutex);
        if (state == State::Idle) return "idle";
        char buf[512];
        const int64_t paused_ns = paused_total_ns + (paused_now ? now_ns() - pause_began_ns : 0);
        std::snprintf(buf, sizeof buf, "%s %s, %.1f s, %llu frames%s%s%s", state != State::Recording ? "finishing" : paused_now ? "paused" : "recording",
                      config.path.c_str(), double(now_ns() - start_ns - paused_ns) / 1e9, (unsigned long long)frames_pushed,
                      paused_total_ns > 0 || paused_now ? ", paused time taken out" : "", mic_muted_now ? ", mic muted" : "", camera_hidden_now ? ", camera off" : "");
        return buf;
    }

    bool audio_wanted() { return audio_on.load(std::memory_order_relaxed); }  // kept while paused: its resampler stays warm

    bool pause() {
        std::lock_guard lock(mutex);
        if (state != State::Recording || paused_now) return false;
        if (align_next) end_pause(0);  // paused again before a frame came: that resume ends here
        paused_now = true;
        paused_flag = true;
        pause_began_ns = now_ns();
        {
            uint64_t f = 0, h = 0, hm = 0;
            blitz_rt64_record_stats(&f, &skipped_at_pause, &h, &hm);
        }
        if (backend) backend->set_paused(true, pause_began_ns, resumed_ns, paused_total_ns);
        fprintf(stderr, "[record] paused (%.1f s into the clip)\n", double(pause_began_ns - start_ns - paused_total_ns) / 1e9);
        changed.notify_all();
        return true;
    }

    bool resume() {
        std::lock_guard lock(mutex);
        if (state != State::Recording || !paused_now) return false;
        resumed_ns = now_ns();
        paused_total_ns += resumed_ns - pause_began_ns;
        // Frames are taken again; the sound and the backend wait for the first (end_pause), at most a second (audio_tap).
        paused_now = false;
        align_next = true;
        {
            uint64_t f = 0, skipped = 0, h = 0, hm = 0;
            blitz_rt64_record_stats(&f, &skipped, &h, &hm);
            skipped_paused += skipped - skipped_at_pause;
        }
        changed.notify_all();
        return true;
    }

    bool paused() {
        std::lock_guard lock(mutex);
        return state == State::Recording && paused_now;
    }

    void set_mic_muted(bool muted) {
        std::lock_guard lock(mutex);
        if (state != State::Recording) return;
        if (!config.mic) {
            // Turned on in a clip started without it: the mic from now, mixed into the game's track (the backend's).
            if (muted || !backend || !backend->add_mic()) return;
            config.mic = true;
            mic_muted_now = false;
            fprintf(stderr, "[record] mic added mid-clip (mixed into the game's sound from now)\n");
            return;
        }
        if (mic_muted_now == muted) return;
        mic_muted_now = muted;
        if (backend) backend->set_mic_muted(muted);
        fprintf(stderr, "[record] mic %s\n", muted ? "muted (silent from here)" : "back on");
    }

    bool mic_muted() {
        std::lock_guard lock(mutex);
        return state == State::Recording && mic_muted_now;
    }

    void set_camera_hidden(bool hidden) {
        bool preview = false;
        if (!hidden) preview = options_from_env().camera_preview;  // Settings → Media's Camera Bubble, for one added now
        std::lock_guard lock(mutex);
        if (state != State::Recording) return;
        if (config.camera == CameraMode::Off) {
            // Turned on in a clip started without it: drawn into the picture from now (PiP: an own clip can't start late).
            if (hidden || !backend || !backend->add_camera(preview)) return;
            config.camera = CameraMode::PiP;
            config.camera_preview = preview;
            camera_hidden_now = false;
            fprintf(stderr, "[record] camera added mid-clip (drawn into the picture from now%s)\n", preview ? ", the bubble on screen" : "");
            return;
        }
        if (camera_hidden_now == hidden) return;
        camera_hidden_now = hidden;
        if (backend) backend->set_camera_hidden(hidden);
        fprintf(stderr, "[record] camera %s\n", hidden ? "off (left out of the clip from here)" : "back on");
    }

    bool camera_hidden() {
        std::lock_guard lock(mutex);
        return state == State::Recording && camera_hidden_now;
    }

    bool clip_has_mic() {
        std::lock_guard lock(mutex);
        return state == State::Recording && backend && config.mic && backend->mic_running();
    }

    bool clip_has_camera() {
        std::lock_guard lock(mutex);
        return state == State::Recording && backend && config.camera != CameraMode::Off && backend->camera_running();
    }

    bool clip_has_preview() {
        std::lock_guard lock(mutex);
        return state == State::Recording && backend && config.camera != CameraMode::Off && config.camera_preview && backend->camera_running();
    }

    void audio_tap(const float* interleaved, size_t frames, int channels, int rate, int64_t hear_ns) {
        if (!audio_on.load(std::memory_order_relaxed) || frames == 0) return;
        std::lock_guard lock(mutex);
        if (state != State::Recording || !backend || paused_now) return;
        if (align_next) {
            // Resumed, no frame yet: held back until the first (end_pause); if none comes in a second, the pause ends now.
            if (now_ns() - resumed_ns < resume_wait_ns) return;
            end_pause(0);
        }
        if (rate != config.audio_rate || channels != config.audio_channels) return;
        {
            // BLITZ_RECORD_TEST_DRIFT_MS=N: from 5 s into the clip, the sound's hearing time N ms early (a steady offset,
            // as an iPhone's mic start left): the re-anchor's test.
            static const int test_ms = getenv("BLITZ_RECORD_TEST_DRIFT_MS") ? atoi(getenv("BLITZ_RECORD_TEST_DRIFT_MS")) : 0;
            if (test_ms != 0 && now_ns() - start_ns > 5000000000) hear_ns -= (int64_t)test_ms * 1000000;
        }
        const int64_t expected = (int64_t)std::llround(double(hear_ns - start_ns - paused_total_ns) * double(rate) / 1e9);
        if (!audio_started) {
            audio_started = true;
            audio_origin = expected;
        }
        int64_t pos = audio_origin + audio_written;
        if (audio_reanchor && audio_started) {
            // The first sound after a pause: exactly at its own time. Behind it, silence up to it (the track has no hole);
            // ahead of it, its start left out.
            const int64_t d = pos - expected;
            if (d >= (int64_t)frames) return;  // all of it before where the track's got to: the next one
            audio_reanchor = false;
            if (d > 0) {
                interleaved += size_t(d) * size_t(channels);
                frames -= size_t(d);
            }
            else if (d < 0 && -d <= rate) {
                std::vector<float> silence(size_t(-d) * size_t(channels), 0.0f);
                backend->push_audio(silence.data(), (int)-d, MediaTime{pos, rate});
                audio_written += -d;
            }
            else if (d < 0) {
                audio_origin += -d;  // a second or more (it can't be, but): a hole, as a re-place
            }
            fprintf(stderr, "[record] audio after the pause: %s %.1f ms\n", d > 0 ? "trimmed" : "silence", double(d > 0 ? d : -d) * 1000.0 / rate);
            pos = audio_origin + audio_written;
            audio_drift_ema = 0;
            audio_off_since = audio_trim_left = 0;
        }
        audio_drift = pos - expected;
        // The drift (where the track's got to against when this will be heard) jumps about when the device stalls: the
        // iPhone's session switch for the mic stalled it ~0.4 s (team, 2026-11-29): the queue grew unheard (the drift ran
        // 408 ms behind and was re-placed), then drained (it ran ahead, 12 buffers were left out) and settled at +59-78 ms,
        // inside the 100 ms slack, for the rest of the clip: a lip-sync error. So the swings are judged by the smoothed
        // drift, and a steady offset is put right.
        const int64_t slack = rate / 10;  // 100 ms
        const int64_t now = now_ns();
        audio_drift_ema += (double(audio_drift) - audio_drift_ema) * 0.04;
        if (audio_drift < -slack && (audio_drift_ema < -double(slack) || audio_drift < -rate)) {
            // Behind for real (buffers went missing, the device was lost), or a second or more: a gap, then on from here.
            audio_origin += -audio_drift;
            pos = expected;
            audio_resyncs++;
            fprintf(stderr, "[record] audio re-placed: %lld ms behind\n", (long long)(-audio_drift * 1000 / rate));
            audio_drift = 0;
            audio_drift_ema = 0;
            audio_off_since = 0;
        }
        else if (audio_drift > slack && audio_drift_ema > double(slack)) {
            audio_skipped++;  // ahead for real: this buffer's left out until the clock catches up
            return;
        }
        else if (std::fabs(audio_drift_ema) > double(rate) * 0.03) {
            // Off by more than 30 ms, smoothed, for 2 s: put right once (silence if behind, the start trimmed if ahead).
            if (audio_off_since == 0) audio_off_since = now;
            else if (now - audio_off_since > 2000000000) {
                const int64_t d = (int64_t)std::llround(audio_drift_ema);
                audio_reanchors++;
                fprintf(stderr, "[record] audio re-anchored: %+.0f ms off for 2 s (%s)\n", double(d) * 1000.0 / rate, d > 0 ? "trimmed" : "silence");
                if (d < 0) {
                    std::vector<float> silence(size_t(-d) * size_t(channels), 0.0f);
                    backend->push_audio(silence.data(), (int)-d, MediaTime{pos, rate});
                    audio_written += -d;
                    pos += -d;
                }
                else {
                    audio_trim_left = d;
                }
                audio_drift_ema -= double(d);
                audio_off_since = 0;
            }
        }
        else {
            audio_off_since = 0;
        }
        if (audio_trim_left > 0) {  // a re-anchor ahead: this much left out, from the start of the next buffers
            const int64_t t = std::min<int64_t>(audio_trim_left, (int64_t)frames);
            audio_trim_left -= t;
            interleaved += size_t(t) * size_t(channels);
            frames -= size_t(t);
            if (frames == 0) return;
        }
        if (pos < 0) return;
        backend->push_audio(interleaved, (int)frames, MediaTime{pos, rate});
        audio_written += (int64_t)frames;
    }

    void startup() {
        const char* v = getenv("BLITZ_RECORD");
        if (v != nullptr && v[0] == '1') start(options_from_env());
    }

    void shutdown() {
        stop("quit");
        std::unique_lock lock(mutex);
        changed.wait_for(lock, std::chrono::seconds(20), [] { return state == State::Idle; });
        if (finisher.joinable()) finisher.detach();
    }

    void app_background() {
        if (active()) background_ended = true;
        stop("the app went to the background");
    }

    bool ended_in_background() { return background_ended.load(); }

#if !defined(__APPLE__) && !defined(__ANDROID__) && !defined(_WIN32)
#if defined(BLITZ_SOFT_RECORDER)
    std::unique_ptr<Backend> make_platform_backend() { return make_soft_backend(); }  // recorder_soft.cpp: the PS5
#else
    std::unique_ptr<Backend> make_platform_backend() { return nullptr; }
#endif
#endif
}
