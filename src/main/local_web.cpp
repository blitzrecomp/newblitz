// See local_web.h. On the same plain sockets as the phone controllers' (phone_pads.cpp). Everything it reads comes from the
// network: nothing here may throw past handle() or block for good.
#include "local_web.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <random>
#include <thread>

#include "net_compat.h"

namespace blitz::local_web {
    bool send_all(int fd, const char* data, size_t size) {
        while (size > 0) {
            ssize_t n = blitz::net::send_some(fd, data, size);
            if (n <= 0) return false;
            data += n;
            size -= (size_t)n;
        }
        return true;
    }

    void reply(int fd, const char* status, const char* type, const std::string& body) {
        std::string all = std::string("HTTP/1.1 ") + status + "\r\nContent-Type: " + type +
                          "\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nContent-Length: " +
                          std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        send_all(fd, all.data(), all.size());
    }

    std::string header(const std::string& head, const char* name) {
        std::string lower = head;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        const std::string key = std::string("\r\n") + name + ":";
        const size_t at = lower.find(key);
        if (at == std::string::npos) return {};
        const size_t start = head.find_first_not_of(" \t", at + key.size());
        const size_t end = head.find("\r\n", at + 2);
        return start == std::string::npos || end == std::string::npos || start >= end ? std::string() : head.substr(start, end - start);
    }

    void Server::handle(int fd) {
        blitz::net::harden(fd);
        blitz::net::set_timeouts(fd, 5000);
        std::string req;
        char buf[4096];
        size_t end;
        while ((end = req.find("\r\n\r\n")) == std::string::npos) {
            if (req.size() > 16384) return;
            ssize_t n = blitz::net::recv_some(fd, buf, sizeof(buf));
            if (n <= 0) return;
            req.append(buf, (size_t)n);
        }
        const std::string head = req.substr(0, end + 2);
        const size_t a = head.find(' '), b = a == std::string::npos ? a : head.find(' ', a + 1);
        if (b == std::string::npos) return;
        const std::string method = head.substr(0, a), target = head.substr(a + 1, b - a - 1);
        std::string mine;
        {
            std::lock_guard lock{mutex};
            mine = "/" + code;
        }
        const std::string path = target.substr(0, target.find('?'));
        if (path != mine && path.rfind(mine + "/", 0) != 0) {
            return reply(fd, "404 Not Found", "text/plain; charset=utf-8", "Scan the code on the TV again: this address is an old one.");
        }
        handle_request({fd, method, head, target, path.substr(mine.size()), req.substr(end + 4)});
    }

    void Server::serve(int fd) {
        while (on && listen_fd == fd) {
            int c = blitz::net::accept_one(fd);
            if (c < 0) {
                if (!on || listen_fd != fd) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }
            if (handlers.load() >= 8) {
                blitz::net::close_socket(c);
                continue;
            }
            handlers++;
            try {
                std::thread([this, c] {
                    try { handle(c); } catch (...) {}
                    blitz::net::close_socket(c);
                    handlers--;
                }).detach();
            } catch (...) {
                handlers--;
                blitz::net::close_socket(c);
            }
        }
    }

    bool Server::start() {
        if (on) return true;
        const int fd = blitz::net::open_tcp();
        if (fd < 0) return false;
        blitz::net::harden(fd);
        blitz::net::reuse_port(fd);
        int found = 0;
        for (int p = first; p < first + 10 && found == 0; p++) {
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_ANY);
            addr.sin_port = htons((uint16_t)p);
            if (::bind(fd, (sockaddr*)&addr, sizeof(addr)) == 0) found = p;
        }
        if (found == 0 || ::listen(fd, 8) != 0) {
            fprintf(stderr, "[%s] couldn't open a port\n", name);
            blitz::net::close_socket(fd);
            return false;
        }
        {
            static const char letters[] = "23456789ABCDEFGHJKMNPQRSTVWXYZ";  // none that look alike: it can be typed
            std::random_device rd;
            std::uniform_int_distribution<int> pick(0, (int)sizeof(letters) - 2);
            std::lock_guard lock{mutex};
            code.clear();
            for (int i = 0; i < 8; i++) code += letters[pick(rd)];
        }
        port = found;
        listen_fd = fd;
        on = true;
        std::thread([this, fd] { serve(fd); }).detach();
        fprintf(stderr, "[%s] on, port %d\n", name, found);  // not the code: logs get shared
        return true;
    }

    void Server::stop() {
        if (!on.exchange(false)) return;
        const int fd = listen_fd.exchange(-1);
        blitz::net::shutdown_socket(fd);
        blitz::net::close_socket(fd);
        fprintf(stderr, "[%s] off\n", name);
    }

    std::string Server::url() {
        if (!on) return {};
        const std::string ip = blitz::net::local_address();
        std::lock_guard lock{mutex};
        return ip.empty() ? std::string() : "http://" + ip + ":" + std::to_string(port.load()) + "/" + code;
    }
}
