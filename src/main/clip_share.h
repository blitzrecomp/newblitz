// Creator Mode's clips, sent to a phone or computer's browser over the local network (2026-12-30): a PS5 has no other way to
// get them off without a file manager. Settings → Media → Clips shows the address and its QR code (media.cpp). A clip can be deleted from the page too; nothing else is written.
#pragma once
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace blitz::clip_share {
    struct Item {
        std::filesystem::path file;
        std::string name, line;         // "DET 21, NYJ 14, Final", "Dec 30, 9:24 PM · 14:39 · 1.4 GB"
        std::filesystem::path picture;  // a JPEG, "" without one
        bool sent = false;              // downloaded whole before
    };
    // Port 8780, or the next free one. `list`: the clips there are, asked on each page (any thread).
    // `remove`: deletes one of them.
    bool start(std::function<std::vector<Item>()> list, std::function<bool(const std::filesystem::path&)> remove);
    void stop();
    std::string url();  // "" when stopped or off the network
    // The transfer going on: false when there's none. percent of the file sent.
    bool sending(std::string& name, int& percent);
    bool changed();  // a clip's been sent or deleted since the last call
    double idle_seconds();  // since anything was asked for or sent
}
