// What the Clips screen and the clips' page say about a clip besides its file (2026-12-30, the team's ideas): the game ("DET 21, NYJ 14,
// Final"), its length, a picture from its middle, and whether it's been sent to a phone or computer. Written while the clip is
// recorded, into .info beside it (<recordings>/.info/<clip>.txt and .jpg); a clip from before has none.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>

namespace blitz::clip_info {
    struct Info {
        std::string title;     // "" when it isn't known
        int seconds = 0;       // 0 when it isn't
        bool sent = false;
        std::filesystem::path picture;  // "" without one
        int width = 0, height = 0;      // the picture's
    };
    Info read(const std::filesystem::path& clip);      // any thread
    void mark_sent(const std::filesystem::path& clip);  // any thread
    void remove(const std::filesystem::path& clip);     // the clip's been deleted: its notes go too
    std::string length(int seconds);                    // "14:39"

    void update();  // the UI tick (main.cpp): notes the clip being recorded
    void finish();  // quitting (main.cpp), after the last clip's been saved and the last tick: its notes too
}
extern "C" void blitz_clip_info_over(void);  // the final whistle (checkpoint.cpp, the game's thread)
