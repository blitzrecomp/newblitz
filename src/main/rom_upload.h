// A ROM sent from a phone's browser (2026-12-30): the PS5's "Add your ROM" screen shows a QR code, the phone that scans it
// gets a page with one button, and the file it picks comes straight here over the local network. firstrun.cpp shows the
// screen, checks what arrived with the app's own ROM check and answers the phone.
#pragma once
#include <filesystem>
#include <string>

namespace blitz::rom_upload {
    // Opens the page's server (port 8760, or the next free one) with a new random code in its address. `folder` takes the file
    // while it arrives. False when no port opens. Runs only while the screen that shows its address is up.
    bool start(const std::filesystem::path& folder);
    void stop();
    std::string url();    // "http://192.168.1.20:8760/K7QM2XWP", or "" when stopped or off the network
    int progress();       // 0-100 while a file is arriving, else -1
    // A file that has all arrived and waits for its answer (main thread): its path (the extension fits what's in it) and the
    // name it had on the phone. Then answer() tells the phone, and deletes the file.
    bool take(std::filesystem::path& file, std::string& name);
    void answer(bool ok, const std::string& message);
}
