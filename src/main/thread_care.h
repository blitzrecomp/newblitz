// Which cores and priority the game's threads get on Android (thread_care.cpp). Pure, for tests/thread_care_test.cpp.
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace thread_care {
    // How to treat them, bits: priorities, everything on the fast cores, except background work
    // (which gets every core, or with Clear only the slow ones).
    enum : int { Priority = 1, Fast = 2, Clear = 4 };

    // The cores above the slowest kind, as a mask. 0: all the same, or too few to put a frame's threads on.
    inline uint32_t fast_cores(const std::vector<long>& speed) {
        if (speed.empty() || speed.size() > 32) return 0;
        const long least = *std::min_element(speed.begin(), speed.end());
        if (least <= 0) return 0;  // one couldn't be read
        uint32_t mask = 0;
        int n = 0;
        for (size_t c = 0; c < speed.size(); c++) if (speed[c] > least) { mask |= 1u << c; n++; }
        return n >= 2 ? mask : 0;
    }

    // A thread that makes a frame, by its name (at most 15 letters): its nice value. 0: any other thread.
    inline int frame_nice(const std::string& name) {
        if (name == "VI Thread") return -10;
        if (name == "Gfx Thread" || name.rfind("[Game] ", 0) == 0) return -8;
        if (name == "RT64 Workload" || name == "RT64 Present") return -6;
        return 0;
    }
    // Ours, and never urgent.
    inline bool background(const std::string& name) {
        return name == "RT64 Shader" || name == "RT64 Stream" || name == "Blitz Cache" || name == "RT64 Idle" || name == "Thread Care";
    }
}
