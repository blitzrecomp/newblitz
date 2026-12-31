// tests/recorder_soft_test.sh: the software recorder on made-up pictures and sound, at the game's rate. A white flash and a
// click together every second. args: <out.mp4> <seconds> <width> <height> <plain|kill|hole|fast>
#include "recorder_backend.h"
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace blitz::recorder;
int main(int argc, char** argv) {
    if (argc < 6) return 2;
    std::signal(SIGXFSZ, SIG_IGN);  // past ulimit -f, a write fails as on a full disk
    const std::string mode = argv[5];
    Config c;
    c.path = argv[1];
    c.width = atoi(argv[3]);
    c.height = atoi(argv[4]);
    auto b = make_soft_backend();
    std::string error;
    if (!b->open(c, error)) { printf("open failed: %s\n", error.c_str()); return 3; }
    const int frames = atoi(argv[2]) * 30, stride = c.width * 4 + 256;
    std::vector<uint8_t> base(size_t(stride) * c.height), p(base.size());
    for (int y = 0; y < c.height; y++) for (int x = 0; x < c.width; x++) {
        uint8_t* q = &base[size_t(y) * stride + size_t(x) * 4];
        q[0] = uint8_t(40 + ((x / 40 + y / 40) % 2) * 60); q[1] = uint8_t(110 + (x * 60) / c.width); q[2] = uint8_t(30 + (rand() & 15)); q[3] = 255;
    }
    const int first = 7;  // the first picture isn't at the clip's very start, nor is the sound
    const auto t0 = std::chrono::steady_clock::now();
    int64_t end = 0;
    std::vector<float> s(1600 * 2);
    for (int i = 0; i < frames; i++) {
        if (i % 30 == 15) std::memset(p.data(), 255, p.size());
        else {
            const size_t shift = size_t(i % 50) * 8;
            for (int y = 0; y < c.height; y++) {
                std::memcpy(&p[size_t(y) * stride + shift * 4], &base[size_t(y) * stride], size_t(c.width - shift) * 4);
                std::memcpy(&p[size_t(y) * stride], &base[size_t(y) * stride], shift * 4);
            }
        }
        const int64_t tick = first + i * 2;
        b->push_video_cpu(p.data(), stride, MediaTime{tick, 60});
        end = tick + 2;
        for (int k = 0; k < 1600; k++) s[k * 2] = s[k * 2 + 1] = (i % 30 == 15 && k < 96) ? (k & 8 ? 0.9f : -0.9f) : 0.02f * std::sin(float(k) * 0.05f);
        const bool lost = mode == "hole" && i >= 70 && i < 100;  // a second of sound never comes
        if (!lost) b->push_audio(s.data(), 1600, MediaTime{tick * 800, 48000});
        std::string why;
        if (b->failure(why)) { printf("failure after %.1f s: %s\n", i / 30.0, why.c_str()); break; }
        if (mode == "kill" && i == frames - 1) { printf("killed\n"); fflush(stdout); std::_Exit(9); }
        if (mode != "fast") std::this_thread::sleep_until(t0 + std::chrono::microseconds(int64_t(i + 1) * 33333));
        else while (b->stats().queue_depth > 3) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const Stats st = b->stats();
    const bool ok = b->close(MediaTime{end, 60}, error);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("%s: %s%s, written %llu, dropped %llu, sound dropped %llu, %.2f ms a frame, %.1f s in all\n", b->name(), ok ? "ok" : "FAILED ", error.c_str(),
           (unsigned long long)st.video_written, (unsigned long long)st.video_dropped, (unsigned long long)st.audio_dropped, st.work_frames ? double(st.work_us) / st.work_frames / 1000 : 0.0, secs);
    return ok ? 0 : 1;
}
