// tools/windows/remote_test/rules.h: what a remote test on a PC may and may not do. make test-remote
#include "../tools/windows/remote_test/rules.h"
#include <cstdio>
static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); bad++; } } while (0)
int main() {
    using namespace rules;
    CHECK(path_ok("blitz.log")); CHECK(path_ok("savestates/quit.state")); CHECK(path_ok("a\\b.txt")); CHECK(path_ok("."));
    for (const char* p : {"", "/x", "\\x", "..", "a/../../b", "..\\b", "C:\\x", "C:x", "a//b", "a/", "x.txt:evil", "a\"b", "x.exe.", "x ", "%s\n"})
        CHECK(!path_ok(p));
    CHECK(writable("general.json")); CHECK(writable("savestates/quit.state")); CHECK(writable("X.JSON"));
    for (const char* p : {"a.exe", "a.dll", "a.bat", "a.cmd", "a.ps1", "a.json.exe", "a", "d.json/a", "../a.json", "a.exe.", "a.lnk", "a.vbs", "portable"})
        CHECK(!writable(p));
    CHECK(live_ok("A 0.2")); CHECK(live_ok("P2:A")); CHECK(live_ok("AUTOPILOT loop")); CHECK(live_ok("GFX ar=Expand msaa=2")); CHECK(live_ok("STICK -1,0"));
    CHECK(!live_ok("")); CHECK(!live_ok("PASSDUMP 9 C:x")); CHECK(!live_ok("passdump 1")); CHECK(!live_ok("X ../a")); CHECK(!live_ok("X C:\\a")); CHECK(!live_ok("X /tmp"));
    CHECK(env_ok("BLITZ_FIT_WIDTH=0")); CHECK(env_ok("BLITZ_WINDOW_SIZE=1280x720")); CHECK(env_ok("BLITZ_GRAPHICS_API=Vulkan"));
    for (const char* e : {"PATH=x", "BLITZ_", "BLITZ_=1", "BLITZ_A", "BLITZ_SHOTS_DIR=x", "BLITZ_INPUT_LIVE=x", "BLITZ_INPUT_LIVE_FROM_END=1", "BLITZ_X=C:\\a", "BLITZ_X=a/b", "BLITZ_x=1"})
        CHECK(!env_ok(e));
    CHECK(name_ok("log-1.txt")); CHECK(!name_ok("a/b")); CHECK(!name_ok(""));
    Command c = split("live A 0.2 x"); CHECK(c.verb == "live" && c.name == "A" && c.rest == "0.2 x");
    c = split("status"); CHECK(c.verb == "status" && c.name.empty() && c.rest.empty());
    CHECK(words(" a  b ").size() == 2);
    std::string h, b;
    CHECK(address("https://h.example/KEY/up\n", h, b) && h == "h.example" && b == "/KEY");
    for (const char* a : {"http://h/k/up", "https://h/up", "https://h/k", "https:///k/up", "", "/up"}) CHECK(!address(a, h, b));
    printf(bad ? "%d failed\n" : "remote rules: OK\n", bad);
    return bad != 0;
}
