// See clip_share.h.
//   GET /<code>               the page: a row for each clip
//   GET /<code>/f/<name>      the clip, whole or a Range of it (a browser's player and a resumed download ask for parts);
//                             ?save=1 as a download
//   GET /<code>/p/<name>      its picture
//   POST /<code>/x/<name>     deletes it (the page asks first)
// A name is looked up in the list, never joined to a path.
#include "clip_share.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>

#include "clip_info.h"
#include "local_web.h"
#include "net_compat.h"

namespace blitz::clip_share {
    namespace {
        using local_web::header, local_web::reply, local_web::send_all;

        void serve(const local_web::Request& r);
        local_web::Server server{"clips", 8780, serve};

        std::mutex mutex;  // everything below
        std::function<std::vector<Item>()> lister;
        std::function<bool(const std::filesystem::path&)> remover;
        std::string sending_name;
        std::atomic<bool> news{false};
        std::atomic<int> active{0}, percent{0};
        std::atomic<int64_t> touched_ms{0};

        void touch() {
            touched_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        std::vector<Item> items() {
            std::function<std::vector<Item>()> l;
            {
                std::lock_guard lock{mutex};
                l = lister;
            }
            return l ? l() : std::vector<Item>{};
        }

        std::string escaped(const std::string& s) {
            std::string out;
            for (char c : s) {
                if (c == '<') out += "&lt;";
                else if (c == '&') out += "&amp;";
                else if (c == '"') out += "&quot;";
                else out += c;
            }
            return out;
        }

        const char* page_top = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
<meta name="robots" content="noindex"><title>New Blitz: Your Clips</title>
<style>
*{box-sizing:border-box}
html{background:#071231;color:#f2f2f2;font:17px/1.45 -apple-system,system-ui,Roboto,"Segoe UI",sans-serif}
body{margin:0;padding:28px max(20px,env(safe-area-inset-left)) calc(28px + env(safe-area-inset-bottom))}
main{width:100%;max-width:560px;margin:0 auto}
h1{margin:0;color:#f6d400;font-size:34px;line-height:1.1;font-weight:900;font-style:italic;text-transform:uppercase}
hr{height:4px;border:0;margin:12px 0 18px;background:linear-gradient(90deg,#e8402a,#f6d400 60%,transparent)}
p{margin:0 0 16px}
.small{color:#b8c4da;font-size:15px}
ul{list-style:none;margin:0 0 20px;padding:0}
li{padding:16px 0;border-bottom:1px solid #22366b}
.clip{display:flex;gap:14px;margin-bottom:12px}
.pic{flex:none;width:128px;height:72px;background:#020712;border-radius:6px;object-fit:contain}
.name{font-weight:800;line-height:1.25}
.line{color:#b8c4da;font-size:15px}
.sent{color:#f6d400;font-size:14px;font-weight:700}
.do{display:flex;gap:10px}
button{min-height:50px;padding:0 16px;border:0;background:none;color:#b8c4da;font:inherit;font-size:15px;text-decoration:underline}
a{flex:1;display:flex;align-items:center;justify-content:center;min-height:50px;border:2px solid #f6d400;border-radius:8px;color:#fff;font-weight:800;text-decoration:none}
a.save{background:#d62f3f}
a:active{opacity:.75}
a:focus-visible,button:focus-visible{outline:3px solid #8feff5;outline-offset:3px}
</style></head><body><main>
<h1>Your clips</h1><hr>
)HTML";
        const char* page_end = R"HTML(<p class="small" id="ios" hidden>On an iPhone or iPad, a download goes to the Files app. To put it in Photos, open it there, tap Share, then Save Video.</p>
<p class="small">Keep New Blitz open on the PS5 until your downloads finish. They come straight over your own network, not the internet.</p>
</main><script>
if(/iPhone|iPad|iPod/.test(navigator.userAgent)||(navigator.platform==='MacIntel'&&navigator.maxTouchPoints>1))document.getElementById('ios').hidden=false;
document.addEventListener('click',async e=>{
const b=e.target.closest('button[data-x]');if(!b)return;
if(!confirm('Delete '+b.dataset.n+' from the PS5? This can\'t be undone.'))return;
b.disabled=true;
try{const r=await fetch(b.dataset.x,{method:'POST'});if(!r.ok)throw 0;b.closest('li').remove();}
catch(_){b.disabled=false;alert('It couldn\'t be deleted. Is New Blitz still open on the PS5?');}
});
</script></body></html>
)HTML";

        std::string page(const std::string& base) {
            std::string out = page_top;
            const std::vector<Item> all = items();
            if (all.empty()) out += "<p>No clips yet. Record one with Creator Mode, then load this page again.</p>";
            else {
                out += "<ul>";
                for (const Item& i : all) {
                    const std::string file = escaped(i.file.filename().string()), at = base + "/f/" + file;
                    out += "<li><div class=\"clip\">";
                    out += i.picture.empty() ? "<div class=\"pic\"></div>" : "<img class=\"pic\" alt=\"\" src=\"" + base + "/p/" + file + "\">";
                    out += "<div><div class=\"name\">" + escaped(i.name) + "</div><div class=\"line\">" + escaped(i.line) + "</div>" +
                           (i.sent ? "<div class=\"sent\">Downloaded</div>" : "") + "</div></div><div class=\"do\"><a class=\"save\" href=\"" + at +
                           "?save=1\">Download</a><a href=\"" + at + "\" target=\"_blank\">Watch</a><button data-x=\"" + base + "/x/" + file + "\" data-n=\"" + escaped(i.name) +
                           "\">Delete</button></div></li>";
                }
                out += "</ul>";
            }
            return out + page_end;
        }

        // "bytes=100-", "bytes=100-199", "bytes=-500": the part asked for. False: not one this answers (the whole file goes).
        bool parse_range(const std::string& text, uint64_t size, uint64_t& from, uint64_t& to, bool& bad) {
            bad = false;
            if (text.rfind("bytes=", 0) != 0 || text.find(',') != std::string::npos) return false;
            const std::string r = text.substr(6);
            const size_t dash = r.find('-');
            if (dash == std::string::npos) return false;
            const std::string a = r.substr(0, dash), b = r.substr(dash + 1);
            auto number = [](const std::string& s) { return !s.empty() && s.size() < 16 && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; }); };
            if ((!a.empty() && !number(a)) || (!b.empty() && !number(b)) || (a.empty() && b.empty())) return false;
            if (a.empty()) {
                const uint64_t last = std::strtoull(b.c_str(), nullptr, 10);
                bad = last == 0 || size == 0;
                from = last >= size ? 0 : size - last;
                to = size - 1;
            }
            else {
                from = std::strtoull(a.c_str(), nullptr, 10);
                to = b.empty() ? size - 1 : std::min<uint64_t>(std::strtoull(b.c_str(), nullptr, 10), size - 1);
                bad = from >= size || to < from;
            }
            return true;
        }

        bool seek_to(FILE* f, uint64_t at) {
#if defined(_WIN32)
            return _fseeki64(f, (__int64)at, SEEK_SET) == 0;
#else
            return fseeko(f, (off_t)at, SEEK_SET) == 0;
#endif
        }

        void send_file(const local_web::Request& r, const Item& item, bool body) {
            std::error_code ec;
            const uint64_t size = std::filesystem::file_size(item.file, ec);
            FILE* f = ec ? nullptr : std::fopen(item.file.string().c_str(), "rb");
            if (f == nullptr) return reply(r.fd, "404 Not Found", "text/plain; charset=utf-8", "That clip isn't on the PS5 any more.");
            struct Close { FILE* f; ~Close() { std::fclose(f); } } close{f};
            uint64_t from = 0, to = size == 0 ? 0 : size - 1;
            bool bad = false;
            const bool part = parse_range(header(r.head, "range"), size, from, to, bad);
            if (bad || (part && !seek_to(f, from))) {
                const std::string no = "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */" + std::to_string(size) + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
                send_all(r.fd, no.data(), no.size());
                return;
            }
            const std::string name = item.file.filename().string();
            uint64_t left = size == 0 ? 0 : to - from + 1;
            std::string head = part ? "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " + std::to_string(from) + "-" + std::to_string(to) + "/" + std::to_string(size) + "\r\n"
                                    : std::string("HTTP/1.1 200 OK\r\n");
            head += std::string("Content-Type: ") + (item.file.extension() == ".mov" ? "video/quicktime" : "video/mp4") + "\r\nAccept-Ranges: bytes\r\nCache-Control: no-store\r\nContent-Length: " +
                    std::to_string(left) + "\r\n";
            if (r.target.find("?save=1") != std::string::npos) head += "Content-Disposition: attachment; filename=\"" + name + "\"\r\n";
            head += "Connection: close\r\n\r\n";
            blitz::net::set_timeouts(r.fd, 30000);
            blitz::net::set_int_option(r.fd, SOL_SOCKET, SO_SNDBUF, 1 << 20);
            if (!send_all(r.fd, head.data(), head.size()) || !body) return;
            {
                std::lock_guard lock{mutex};
                sending_name = item.name;
            }
            struct Count { Count() { active++; } ~Count() { active--; touch(); } } count;
            const auto began = std::chrono::steady_clock::now();
            std::vector<char> buf(256 * 1024);
            uint64_t sent = 0;
            while (left > 0 && server.running()) {
                const size_t n = std::fread(buf.data(), 1, (size_t)std::min<uint64_t>(left, buf.size()), f);
                if (n == 0 || !send_all(r.fd, buf.data(), n)) break;
                left -= n;
                sent += n;
                percent = (int)((from + sent) * 100 / size);
            }
            const double secs = std::max(0.001, std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count());
            // Downloaded to the end, in one go or picked up again: sent. (Watch isn't: it's played, not kept.)
            if (left == 0 && to + 1 == size && r.target.find("?save=1") != std::string::npos) {
                blitz::clip_info::mark_sent(item.file);
                news = true;
            }
            if (sent > (8u << 20) || left > 0) {
                fprintf(stderr, "[clips] %s %.1f MB of %s in %.1f s (%.1f MB/s)%s\n", left == 0 ? "sent" : "stopped after", double(sent) / 1e6, name.c_str(), secs,
                        double(sent) / 1e6 / secs, part ? ", a part" : "");
            }
        }

        void serve(const local_web::Request& r) {
            touch();
            const bool get = r.method == "GET", head = r.method == "HEAD";
            if ((get || head) && r.path.rfind("/f/", 0) == 0) {
                const std::string name = r.path.substr(3);
                for (const Item& i : items()) {
                    if (i.file.filename().string() == name) return send_file(r, i, get);
                }
                return reply(r.fd, "404 Not Found", "text/plain; charset=utf-8", "That clip isn't on the PS5 any more.");
            }
            if (get && r.path.rfind("/p/", 0) == 0) {
                const std::string name = r.path.substr(3);
                for (const Item& i : items()) {
                    if (i.file.filename().string() != name || i.picture.empty()) continue;
                    std::ifstream in(i.picture, std::ios::binary);
                    const std::string jpg{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
                    if (!jpg.empty()) return reply(r.fd, "200 OK", "image/jpeg", jpg);
                }
                return reply(r.fd, "404 Not Found", "text/plain; charset=utf-8", "No picture.");
            }
            if (r.method == "POST" && r.path.rfind("/x/", 0) == 0) {
                const std::string name = r.path.substr(3);
                std::function<bool(const std::filesystem::path&)> remove;
                {
                    std::lock_guard lock{mutex};
                    remove = remover;
                }
                for (const Item& i : items()) {
                    if (i.file.filename().string() != name) continue;
                    const bool ok = remove && remove(i.file);
                    if (ok) news = true;
                    return reply(r.fd, ok ? "200 OK" : "500 Internal Server Error", "text/plain; charset=utf-8", ok ? "Deleted." : "It couldn't be deleted.");
                }
                return reply(r.fd, "404 Not Found", "text/plain; charset=utf-8", "That clip isn't on the PS5 any more.");
            }
            if (get && (r.path.empty() || r.path == "/")) {
                std::string base = r.target.substr(0, r.target.find('?'));
                while (!base.empty() && base.back() == '/') base.pop_back();
                return reply(r.fd, "200 OK", "text/html; charset=utf-8", page(base));
            }
            reply(r.fd, "404 Not Found", "text/plain; charset=utf-8", "Scan the code on the TV again: this address is an old one.");
        }
    }

    bool start(std::function<std::vector<Item>()> list, std::function<bool(const std::filesystem::path&)> remove) {
        {
            std::lock_guard lock{mutex};
            lister = std::move(list);
            remover = std::move(remove);
        }
        touch();
        return server.start();
    }

    void stop() { server.stop(); }

    std::string url() { return server.url(); }

    bool sending(std::string& name, int& pct) {
        if (active.load() == 0) return false;
        std::lock_guard lock{mutex};
        name = sending_name;
        pct = percent;
        return true;
    }

    bool changed() { return news.exchange(false); }

    double idle_seconds() {
        if (active.load() > 0) return 0;
        return double(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() - touched_ms.load()) / 1000.0;
    }
}
