// Which cores and threads thread_care.cpp picks:  make test-threads
#include "../src/main/thread_care.h"
#include <cstdio>
#include <cstdlib>
using namespace thread_care;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
int main() {
    CHECK(fast_cores({1800, 1800, 1800, 1800, 1800, 1800, 2000, 2000}) == 0xC0);        // the onn tablet
    CHECK(fast_cores({261, 261, 261, 261, 871, 871, 871, 1024}) == 0xF0);              // a Snapdragon 855 (the Surface Duo)
    CHECK(fast_cores({1024, 1024, 1024, 1024}) == 0);                                 // an RG DS: all the same
    CHECK(fast_cores({400, 400, 400, 1024}) == 0);                                    // one fast core isn't enough
    CHECK(fast_cores({1024, 1024, 400, 400}) == 0x3);
    CHECK(fast_cores({}) == 0 && fast_cores({0, 1024, 1024}) == 0);
    CHECK(frame_nice("VI Thread") < frame_nice("Gfx Thread") && frame_nice("[Game] GAME") == frame_nice("Gfx Thread"));
    CHECK(frame_nice("RT64 Workload") < 0 && frame_nice("RT64 Shader") == 0 && frame_nice("AudioTrack") == 0);
    for (const char* n : {"VI Thread", "Gfx Thread", "[Game] GAME", "RT64 Present", "SDLAudioP1", "mali-cmar-backe"}) CHECK(!background(n));
    CHECK(background("RT64 Stream"));
    printf("thread care OK\n");
}
