// Android: the game runs on the fast cores, and the threads that make a frame get a higher priority. The runtime asks for priorities, but on Linux
// that does nothing, and a 30 fps game is light enough for the scheduler to leave on the slow cores, where some frames miss their
// vblank: 30 fps on average, but uneven (an onn tablet, 2 fast and 6 slow cores, 2026-12-24: 10% of frames held a vblank too
// long, under 2% on the fast ones). All
// of the game's threads and not only the frame's: with those alone on them it was as uneven as before (11% against 2%, in play). Every few seconds, since threads come and go. BLITZ_THREAD_CARE=<bits> (thread_care.h), 0 off;
// live: "CARE <bits>", which also logs each busy thread's time run and time spent waiting for a core.
#ifdef __ANDROID__
#include "thread_care.h"

#include <sched.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <thread>

namespace {
    std::atomic<int> care{thread_care::Priority | thread_care::Fast};
    std::atomic<bool> say{false};
    int refused = 0;

    long number(const std::string& path) {
        std::ifstream f{path};
        long v = 0;
        f >> v;
        return f ? v : 0;
    }
    std::vector<long> core_speeds() {
        const int n = (int)sysconf(_SC_NPROCESSORS_CONF);
        for (const char* file : {"/cpu_capacity", "/cpufreq/cpuinfo_max_freq"}) {
            std::vector<long> v;
            for (int c = 0; c < n; c++) v.push_back(number("/sys/devices/system/cpu/cpu" + std::to_string(c) + file));
            if (!v.empty() && std::find(v.begin(), v.end(), 0) == v.end()) return v;
        }
        return {};
    }
    void put_on(pid_t tid, uint32_t mask) {
        cpu_set_t set;
        CPU_ZERO(&set);
        for (int c = 0; c < 32; c++) if (mask & (1u << c)) CPU_SET(c, &set);
        if (sched_setaffinity(tid, sizeof(set), &set) != 0) refused++;  // or the thread's gone: as it was
    }

    // What each thread called itself. Android renames one that attaches to Java (the Gfx Thread shows up as "Thread-5").
    std::mutex names_mutex;
    std::map<pid_t, std::string> names;

    struct Seen { std::string name; int mode = 0; uint64_t ran = 0, waited = 0; };

    bool gone(pid_t tid) { return access(("/proc/self/task/" + std::to_string(tid)).c_str(), F_OK) != 0; }

    void run() {
        using namespace thread_care;
        prctl(PR_SET_NAME, "Thread Care");
        setpriority(PRIO_PROCESS, 0, 10);
        const std::vector<long> speed = core_speeds();
        const uint32_t fast = fast_cores(speed), all = speed.empty() ? 0 : (uint32_t)((1ull << std::min<size_t>(speed.size(), 32)) - 1);
        fprintf(stderr, "[threads] cores:");
        for (long s : speed) fprintf(stderr, " %ld", s);
        fprintf(stderr, "; fast %x, care %d\n", fast, care.load());
        std::map<pid_t, Seen> seen;
        while (true) {
            const int mode = care.load();
            std::map<pid_t, Seen> now;
            std::string line;
            std::error_code ec;
            for (auto it = std::filesystem::directory_iterator("/proc/self/task", ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
                const std::string dir = it->path().string();
                const pid_t tid = (pid_t)atoi(it->path().filename().c_str());
                Seen t;
                std::ifstream f{dir + "/comm"};
                if (!std::getline(f, t.name)) continue;
                {
                    std::lock_guard lock{names_mutex};
                    const auto said = names.find(tid);
                    if (said != names.end()) t.name = said->second;
                }
                const int nice = frame_nice(t.name);
                const bool back = background(t.name);
                const auto old = seen.find(tid);
                const bool same = old != seen.end() && old->second.name == t.name;
                if (same) t = old->second;
                if (!same || t.mode != mode) {
                    // Untouched until there's something to do, or to undo.
                    if (nice != 0 && ((mode & Priority) || (same && (t.mode & Priority)))) refused += setpriority(PRIO_PROCESS, (id_t)tid, (mode & Priority) ? nice : 0) != 0;
                    const uint32_t want = !(mode & Fast) ? all : !back ? fast : (mode & Clear) ? all & ~fast : all;
                    if (fast != 0 && (want != all || same)) put_on(tid, want);
                    t.mode = mode;
                }
                if (say) {
                    uint64_t ran = 0, waited = 0;
                    std::ifstream s{dir + "/schedstat"};
                    s >> ran >> waited;
                    if (same && t.ran != 0 && ran - t.ran > 40000000) {  // 40 ms or more of work since the last
                        char part[80];
                        snprintf(part, sizeof(part), " %s %llu+%llu", t.name.c_str(), (unsigned long long)(ran - t.ran) / 1000000, (unsigned long long)(waited - t.waited) / 1000000);
                        line += part;
                    }
                    t.ran = ran;
                    t.waited = waited;
                }
                now[tid] = t;
            }
            seen.swap(now);
            {   // a thread that's gone: its number can come back as another's
                std::lock_guard lock{names_mutex};
                for (auto it = names.begin(); it != names.end();) it = gone(it->first) ? names.erase(it) : std::next(it);
            }
            if (!line.empty()) fprintf(stderr, "[threads] care %d, %d refused, ms run+waiting:%s\n", mode, refused, line.c_str());
            for (int i = 0; i < 30 && care.load() == mode; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

extern "C" void blitz_thread_named(const char* name) {
    std::lock_guard lock{names_mutex};
    names[gettid()] = std::string{name}.substr(0, 15);
}
extern "C" void blitz_thread_care_start(void) {
    if (const char* e = getenv("BLITZ_THREAD_CARE"); e && *e) care = atoi(e);
    std::thread(run).detach();
}
extern "C" void blitz_thread_care(int mode) {
    say = true;
    care = mode;
    fprintf(stderr, "[threads] care %d\n", mode);
}
#endif
