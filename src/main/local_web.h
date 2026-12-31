// A small web server for a phone or computer on the same network, behind an address with a random code in it: only someone who
// can see the TV gets in. The ROM's page (rom_upload.cpp) and the clips' page (clip_share.cpp) are each one of these.
#pragma once
#include <atomic>
#include <functional>
#include <mutex>
#include <string>

namespace blitz::local_web {
    struct Request {
        int fd = -1;
        std::string method, head, target;  // target: the whole address asked for, its ?query included
        std::string path;                  // what's after the code: "" or "/rom"
        std::string early;                 // the start of a body that came with the header
    };

    bool send_all(int fd, const char* data, size_t size);
    void reply(int fd, const char* status, const char* type, const std::string& body);
    std::string header(const std::string& head, const char* name);  // name in lower case; "" without it

    class Server {
    public:
        using Handler = std::function<void(const Request&)>;  // on the connection's own thread; it answers
        Server(const char* log_name, int first_port, Handler handler) : name(log_name), first(first_port), handle_request(std::move(handler)) {}
        bool start();  // a new code each time; false when no port opens. Port `first`, or one of the nine after it.
        void stop();
        bool running() const { return on; }
        std::string url();  // "http://192.168.1.20:8760/K7QM2XWP", or "" when stopped or off the network
    private:
        void serve(int fd);
        void handle(int fd);
        const char* name;
        const int first;
        const Handler handle_request;
        std::atomic<bool> on{false};
        std::atomic<int> listen_fd{-1}, port{0}, handlers{0};
        std::mutex mutex;
        std::string code;
    };
}
