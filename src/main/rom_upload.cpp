// The page behind rom_upload.h, on the app's small web server (local_web.cpp).
// Everything it reads comes from the network: nothing here may throw past handle(), block for good or fill the disk.
//   GET  /<code>            the page (rom_upload_page.h)
//   POST /<code>/rom?name=  the file as the request's body; answered once the app has checked it
// Anything without the code is a 404, so only someone who can see the TV gets in.
#include "rom_upload.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

#include "local_web.h"
#include "net_compat.h"
#include "rom_upload_page.h"

namespace blitz::rom_upload {
    namespace {
        namespace fs = std::filesystem;
        using local_web::header, local_web::reply, local_web::send_all;
        constexpr uint64_t max_file = 64u << 20;  // the ROM is 16 MB; the page says the same number

        std::atomic<int> percent{-1};
        std::atomic<bool> receiving{false};  // one file at a time

        std::mutex mutex;  // everything below
        std::condition_variable answered;
        fs::path folder;
        enum class Got { None, Waiting, Answered } got = Got::None;
        fs::path got_file;
        std::string got_name, answer_text;
        bool answer_ok = false;

        std::string json(bool ok, const std::string& message) {
            std::string out = std::string("{\"ok\":") + (ok ? "true" : "false") + ",\"message\":\"";
            for (char c : message) {
                if (c == '"' || c == '\\') out += '\\';
                out += (unsigned char)c < 0x20 ? ' ' : c;
            }
            return out + "\"}";
        }

        void serve(const local_web::Request& r);
        local_web::Server server{"rom-upload", 8760, serve};

        // The name for the messages only (never a path): %XX undone, anything odd dropped.
        std::string shown_name(const std::string& target) {
            const size_t at = target.find("?name=");
            std::string out;
            for (size_t i = at == std::string::npos ? target.size() : at + 6; i < target.size() && out.size() < 80; i++) {
                int c = (unsigned char)target[i];
                if (c == '%' && i + 2 < target.size() && std::isxdigit((unsigned char)target[i + 1]) && std::isxdigit((unsigned char)target[i + 2])) {
                    c = (int)std::strtol(target.substr(i + 1, 2).c_str(), nullptr, 16);
                    i += 2;
                }
                if (c >= 0x20 && c < 0x7f && c != '/' && c != '\\' && c != '<' && c != '>' && c != '&') out += (char)c;
            }
            return out.empty() ? "Your file" : out;
        }

        // Reads what's left of a refused file for a moment: a phone that is still sending when the connection closes shows its own
        // network error, not the answer.
        void drain(int fd, uint64_t left) {
            std::vector<char> buf(64 * 1024);
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            while (left > 0 && std::chrono::steady_clock::now() < until) {
                ssize_t n = blitz::net::recv_some(fd, buf.data(), (size_t)std::min<uint64_t>(left, buf.size()));
                if (n <= 0) return;
                left -= std::min<uint64_t>(left, (uint64_t)n);
            }
        }

        void take_file(int fd, const std::string& head, const std::string& target, const std::string& early) {
            const std::string length = header(head, "content-length");
            const bool digits = !length.empty() && length.size() < 13 &&
                                std::all_of(length.begin(), length.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
            const uint64_t size = digits ? std::strtoull(length.c_str(), nullptr, 10) : 0;
            if (size == 0) return reply(fd, "400 Bad Request", "application/json", json(false, "That file is empty."));
            if (size > max_file) {
                drain(fd, std::min<uint64_t>(size - std::min<uint64_t>(size, early.size()), max_file));
                return reply(fd, "413 Payload Too Large", "application/json", json(false, "That file is too big to be NFL Blitz 2000, which is 16 MB."));
            }
            if (receiving.exchange(true)) {
                drain(fd, size - std::min<uint64_t>(size, early.size()));
                return reply(fd, "409 Conflict", "application/json", json(false, "Another phone is sending a file. Wait for it, then try again."));
            }
            struct Done { ~Done() { percent = -1; receiving = false; } } done;
            if (header(head, "expect").find("100-") != std::string::npos) {
                const std::string go = "HTTP/1.1 100 Continue\r\n\r\n";
                send_all(fd, go.data(), go.size());
            }
            const std::string name = shown_name(target);
            fs::path dir;
            {
                std::lock_guard lock{mutex};
                dir = folder;
            }
            std::error_code ec;
            fs::create_directories(dir, ec);
            const fs::path part = dir / ".phone-rom.part";
            FILE* f = std::fopen(part.string().c_str(), "wb");
            uint64_t have = 0;
            bool written = f != nullptr;
            unsigned char first[4] = {};
            auto keep = [&](const char* data, size_t n) {
                n = (size_t)std::min<uint64_t>(n, size - have);
                for (size_t i = 0; i < n && have + i < 4; i++) first[have + i] = (unsigned char)data[i];
                if (written && std::fwrite(data, 1, n, f) != n) written = false;  // a full disk: the rest is still read, then said
                have += n;
                percent = (int)(have * 100 / size);
            };
            percent = 0;
            keep(early.data(), early.size());
            blitz::net::set_timeouts(fd, 20000);  // a phone that locks or walks off
            std::vector<char> buf(64 * 1024);
            while (have < size && server.running()) {
                ssize_t n = blitz::net::recv_some(fd, buf.data(), (size_t)std::min<uint64_t>(buf.size(), size - have));
                if (n <= 0) break;
                keep(buf.data(), (size_t)n);
            }
            if (f != nullptr && std::fclose(f) != 0) written = false;
            if (have < size || !written) {
                fs::remove(part, ec);
                fprintf(stderr, "[rom-upload] stopped at %llu of %llu bytes%s\n", (unsigned long long)have, (unsigned long long)size,
                        written ? "" : " (couldn't write it)");
                return reply(fd, "500 Internal Server Error", "application/json",
                             json(false, written ? "Only part of the file arrived. Try again." : "Your PS5 couldn't save the file. Check that it has free space."));
            }
            // What's in it decides the extension: the app's check opens a .zip and reads the rest in any byte order.
            const bool zip = first[0] == 'P' && first[1] == 'K' && first[2] == 3 && first[3] == 4;
            const fs::path file = dir / (zip ? "phone-rom.zip" : "phone-rom.z64");
            fs::rename(part, file, ec);
            if (ec) {
                fs::remove(part, ec);
                return reply(fd, "500 Internal Server Error", "application/json", json(false, "Your PS5 couldn't save the file. Try again."));
            }
            fprintf(stderr, "[rom-upload] %llu bytes from a phone (%s)\n", (unsigned long long)size, zip ? "zip" : "ROM");
            std::unique_lock lock{mutex};
            got = Got::Waiting;
            got_file = file;
            got_name = name;
            const bool in_time = answered.wait_for(lock, std::chrono::seconds(60), [] { return got == Got::Answered; });
            const std::string body = in_time ? json(answer_ok, answer_text) : json(false, "Your PS5 took too long to check it. Try again.");
            got = Got::None;
            lock.unlock();
            fs::remove(file, ec);
            reply(fd, "200 OK", "application/json", body);
        }

        void serve(const local_web::Request& r) {
            if (r.method == "GET" && (r.path.empty() || r.path == "/")) reply(r.fd, "200 OK", "text/html; charset=utf-8", rom_upload_page_html);
            else if (r.method == "POST" && r.path == "/rom") take_file(r.fd, r.head, r.target, r.early);
            else reply(r.fd, "404 Not Found", "text/plain; charset=utf-8", "Scan the code on the TV again: this address is an old one.");
        }
    }

    bool start(const fs::path& to) {
        if (server.running()) return true;
        {
            std::lock_guard lock{mutex};
            folder = to;
            got = Got::None;
        }
        return server.start();
    }

    void stop() { server.stop(); }

    std::string url() { return server.url(); }

    int progress() { return percent; }

    bool take(fs::path& file, std::string& name) {
        std::lock_guard lock{mutex};
        if (got != Got::Waiting) return false;
        file = got_file;
        name = got_name;
        return true;
    }

    void answer(bool ok, const std::string& message) {
        {
            std::lock_guard lock{mutex};
            if (got != Got::Waiting) return;
            got = Got::Answered;
            answer_ok = ok;
            answer_text = message;
        }
        answered.notify_all();
    }
}
