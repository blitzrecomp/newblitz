// See clip_info.h. While a clip's recorded, a small picture of the game every so often (RT64's own screenshot, 480 wide, no UI
// over it), kept in memory; the one nearest the middle is written with the notes. When there are too many every other one goes
// and they come half as often, so a whole game takes no more memory than a minute. All of the disk's part is on a thread of its
// own: a PS5's drive can take seconds.
#include "clip_info.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#include "recomp.h"

#include "blitz_media.h"
#include "recorder.h"

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"

namespace blitz {
    uint8_t* monitor_rdram();  // dev_monitor.cpp
    bool small_shot(uint32_t max_edge, void (*done)(void*, const uint8_t*, uint32_t, uint32_t, uint32_t));  // capture.cpp
}

namespace {
    namespace fs = std::filesystem;
    using Clock = std::chrono::steady_clock;

    constexpr uint32_t phase_at = 0x802EA420, quarter_at = 0x802EA424, points_at = 0x802EA43C;
#if BLITZ_TEAMPLUS
    constexpr uint32_t abbr_at[2] = {0x802E9448, 0x802E94AC};
#else
    constexpr uint32_t abbr_at[2] = {0x802E9458, 0x802E94BC};
#endif
    constexpr size_t most = 24;       // pictures kept
    constexpr double first_gap = 5;   // seconds between them, to begin with
    constexpr double write_gap = 15;  // seconds between writes of the notes

    std::mutex files;  // the .info folder
    fs::path folder(const fs::path& clip) { return clip.parent_path() / ".info"; }
    fs::path notes_of(const fs::path& clip) { return folder(clip) / (clip.stem().string() + ".txt"); }
    fs::path picture_of(const fs::path& clip) { return folder(clip) / (clip.stem().string() + ".jpg"); }

    blitz::clip_info::Info read_now(const fs::path& clip) {
        blitz::clip_info::Info out;
        std::ifstream in(notes_of(clip));
        for (std::string line; std::getline(in, line);) {
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
            if (key == "title") out.title = value.substr(0, 60);
            else if (key == "seconds") out.seconds = std::max(0, std::atoi(value.c_str()));
            else if (key == "sent") out.sent = value == "1";
            else if (key == "picture") std::sscanf(value.c_str(), "%dx%d", &out.width, &out.height);
        }
        std::error_code ec;
        if (out.width > 0 && out.height > 0 && fs::exists(picture_of(clip), ec)) out.picture = picture_of(clip);
        return out;
    }

    void write_now(const fs::path& clip, const blitz::clip_info::Info& i) {
        std::error_code ec;
        fs::create_directories(folder(clip), ec);
        const fs::path to = notes_of(clip), part = to.string() + ".part";
        {
            std::ofstream out(part, std::ios::trunc);
            out << "title=" << i.title << "\nseconds=" << i.seconds << "\nsent=" << (i.sent ? 1 : 0) << "\npicture=" << i.width << "x" << i.height << "\n";
            if (!out) return;
        }
        fs::rename(part, to, ec);
    }

    // ---- The clip being recorded ----
    struct Shot { double at = 0; std::string jpg; int width = 0, height = 0; };
    struct Job {
        fs::path clip;
        std::string title;
        int seconds = 0;
        Shot shot;       // no jpg: the picture there stays
        std::vector<uint8_t> bgra;  // a picture just taken, to be made a JPEG
        double at = 0;
        int width = 0, height = 0;
        bool drop = false;  // the clip was thrown away
    };
    std::mutex mutex;  // everything here to the UI tick's own
    std::condition_variable work, idle;
    bool busy = false;         // the thread's on a job
    std::deque<Job> jobs;
    std::vector<Shot> shots;   // the clip's, in order
    std::string shots_clip;    // whose they are
    double gap = first_gap;
    double asked_at = 0;       // the clip's time as the picture was asked for
    std::atomic<bool> over{false};

    void worker() {
        std::string written;    // the clip and the time of the picture last written
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex);
                busy = false;
                if (jobs.empty()) idle.notify_all();
                work.wait(lock, [] { return !jobs.empty(); });
                job = std::move(jobs.front());
                jobs.pop_front();
                busy = true;
            }
            if (!job.bgra.empty()) {
                std::vector<uint8_t> rgb(size_t(job.width) * job.height * 3);
                for (size_t i = 0, n = size_t(job.width) * job.height; i < n; i++) {
                    rgb[i * 3] = job.bgra[i * 4 + 2];
                    rgb[i * 3 + 1] = job.bgra[i * 4 + 1];
                    rgb[i * 3 + 2] = job.bgra[i * 4];
                }
                Shot s{job.at, {}, job.width, job.height};
                stbi_write_jpg_to_func([](void* to, void* data, int size) { static_cast<std::string*>(to)->append((const char*)data, (size_t)size); }, &s.jpg, job.width, job.height, 3,
                                       rgb.data(), 82);
                std::lock_guard lock(mutex);
                if (shots_clip != job.clip.string()) continue;  // the clip's over
                shots.push_back(std::move(s));
                if (shots.size() >= most) {
                    std::vector<Shot> half;
                    for (size_t i = 0; i < shots.size(); i += 2) half.push_back(std::move(shots[i]));
                    shots = std::move(half);
                    gap *= 2;
                }
                continue;
            }
            std::lock_guard lock(files);
            std::error_code ec;
            if (job.drop) {
                fs::remove(notes_of(job.clip), ec);
                fs::remove(picture_of(job.clip), ec);
                continue;
            }
            blitz::clip_info::Info i = read_now(job.clip);
            i.title = job.title;
            i.seconds = job.seconds;
            const std::string which = job.clip.string() + "@" + std::to_string(job.shot.at);
            if (!job.shot.jpg.empty() && which != written) {
                fs::create_directories(folder(job.clip), ec);
                std::ofstream out(picture_of(job.clip), std::ios::binary | std::ios::trunc);
                out.write(job.shot.jpg.data(), (std::streamsize)job.shot.jpg.size());
                if (out) {
                    written = which;
                    i.width = job.shot.width;
                    i.height = job.shot.height;
                }
            }
            write_now(job.clip, i);
        }
    }

    void queue(Job job) {
        static std::once_flag once;
        std::call_once(once, [] { std::thread(worker).detach(); });
        std::lock_guard lock(mutex);
        jobs.push_back(std::move(job));
        work.notify_one();
    }

    // RT64's present thread.
    void taken(void*, const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t stride) {
        Job job;
        job.width = (int)width;
        job.height = (int)height;
        job.bgra.resize(size_t(width) * height * 4);
        for (uint32_t y = 0; y < height; y++) std::copy_n(bgra + size_t(y) * stride, size_t(width) * 4, job.bgra.data() + size_t(y) * width * 4);
        {
            std::lock_guard lock(mutex);
            if (shots_clip.empty()) return;
            job.clip = shots_clip;
            job.at = asked_at;
        }
        queue(std::move(job));
    }

    int32_t rd(uint8_t* rdram, uint32_t a) { return MEM_W(0, (gpr)(int32_t)a); }

    // "DET 21, NYJ 14, Q3"; "" out of a game.
    std::string title_now(uint8_t* rdram, bool final) {
        std::string out;
        for (int side = 0; side < 2; side++) {
            std::string team;
            for (int i = 0; i < 4; i++) {
                const char c = (char)MEM_B(0, (gpr)(int32_t)(abbr_at[side] + (uint32_t)i));
                if (c == 0) break;
                if ((c < 'A' || c > 'Z') && (c < '0' || c > '9') && c != '&' && c != ' ') return "";  // not a team yet
                team += c;
            }
            if (team.empty()) return "";
            int points = 0;
            for (uint32_t q = 0; q < 7; q++) points += rd(rdram, points_at + (uint32_t)side * 0x1C + q * 4);
            if (points < 0 || points > 999) return "";
            out += team + " " + std::to_string(points) + ", ";
        }
        const int q = rd(rdram, quarter_at);
        return out + (final ? "Final" : q >= 4 ? "OT" : "Q" + std::to_string(std::max(0, q) + 1));
    }

    // The UI tick's own.
    std::string clip;           // the one being recorded
    std::string title;
    double seconds = 0, shot_at = 0, written_at = 0;
    Clock::time_point looked{};

    void note(bool whole) {
        Job job;
        job.clip = clip;
        job.title = title;
        job.seconds = (int)seconds;
        {
            std::lock_guard lock(mutex);
            const Shot* best = nullptr;
            for (const Shot& s : shots) if (best == nullptr || std::fabs(s.at - seconds / 2) < std::fabs(best->at - seconds / 2)) best = &s;
            if (best != nullptr) job.shot = *best;
            if (whole) {
                shots.clear();
                shots_clip.clear();
            }
        }
        queue(std::move(job));
        written_at = seconds;
    }
}

extern "C" void blitz_clip_info_over(void) { over = true; }

namespace blitz::clip_info {
    Info read(const fs::path& c) {
        std::lock_guard lock(files);
        return read_now(c);
    }

    void mark_sent(const fs::path& c) {
        std::lock_guard lock(files);
        Info i = read_now(c);
        if (i.sent) return;
        i.sent = true;
        write_now(c, i);
    }

    void remove(const fs::path& c) {
        Job job;
        job.clip = c;
        job.drop = true;
        queue(std::move(job));  // after whatever's still to be written for it
    }

    std::string length(int s) {
        char out[24];
        if (s >= 3600) std::snprintf(out, sizeof out, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
        else std::snprintf(out, sizeof out, "%d:%02d", s / 60, s % 60);
        return out;
    }

    void finish() {
        if (!clip.empty()) note(true);
        clip.clear();
        std::unique_lock lock(mutex);
        idle.wait_for(lock, std::chrono::seconds(2), [] { return jobs.empty() && !busy; });
    }

    void update() {
        double secs = 0;
        bool paused = false;
        const std::string now_clip = recorder::clip_clock(secs, paused) ? recorder::current_clip() : "";
        if (now_clip != clip) {
            if (!clip.empty()) note(true);  // it's ended; one thrown away is taken out again by recorder.cpp's finish
            clip = now_clip;
            if (clip.empty()) return;
            title.clear();
            seconds = shot_at = written_at = 0;
            over = false;
            std::lock_guard lock(mutex);
            shots.clear();
            shots_clip = clip;
            gap = first_gap;
        }
        if (clip.empty()) return;
        seconds = secs;
        const auto now = Clock::now();
        if (now - looked > std::chrono::milliseconds(300)) {
            looked = now;
            if (uint8_t* rdram = monitor_rdram(); rdram != nullptr) {
                static bool final = false;
                if (over.exchange(false)) final = true;
                const int phase = rd(rdram, phase_at);
                if (phase == 2 || phase == 3) {
                    // The final's score stays: what's read after it is on its way to the next game.
                    if (final) {
                        if (title.empty() || title.find("Final") == std::string::npos) title = title_now(rdram, true);
                    }
                    else if (const std::string t = title_now(rdram, false); !t.empty()) title = t;
                }
                else final = false;
            }
        }
        if (paused) return;
        double every;
        {
            std::lock_guard lock(mutex);
            every = gap;
        }
        if (secs >= (shot_at == 0 ? 1.5 : shot_at + every)) {
            {
                std::lock_guard lock(mutex);
                asked_at = secs;
            }
            if (small_shot(480, taken)) shot_at = secs;
        }
        if (secs - written_at > write_gap) note(false);
    }
}
