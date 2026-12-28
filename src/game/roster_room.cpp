// Roster Room (Modern; Settings → Season → Roster Room): a page in your browser, served by the app on this
// computer only (127.0.0.1), for setting any team's default crew: who plays each of the 15 slots, over the weekly
// lineup. LOCK IN saves the crews (the same crews.json Pick Your Crew uses; crew.cpp) and closes the room; they're
// laid over the lineup at the next game (content_pack_tp.cpp) and go into an exported ROM too.
// Since 1.1.7 it also makes Custom Rosters: your own name, number, skin tone and picture in any slot (custom_roster.h has
// the rules, custom_store.h the files), by hand, from a friend's file, or with an AI: Copy for AI and its answer pasted
// back, or an AI on this computer that reads /ai and sends its work to /api. All of it is a draft until LOCK IN.
// A console has no browser for this (include/blitz_platform.h: no local browser): there the room is served on the local
// network for a phone or a computer to open (the address is shown), and closes at LOCK IN like everywhere else.
// A phone does both: the address is copied, and two seconds later its own browser opens, unless the card saying so is
// tapped. Its system would suspend the game behind the browser, and the page with it, so the game is kept running while the
// editor is open (blitz_host.h keep_running) and let go at LOCK IN, Close, or ten minutes without the page.
#if BLITZ_MODERN
#include "blitz_platform.h"
#include "blitz_host.h"
#include "../main/net_compat.h"
#define SDL_MAIN_HANDLED
#include "SDL2/SDL.h"

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include <fstream>
#include <iterator>

#include "json/json.hpp"
#include "util/file.h"
#include "rosters_live.h"
#include "custom_store.h"
#include "roster_room_page.h"

namespace blitz {
    bool blitz_portrait(int skin, const std::string& franchise, std::vector<char>& rgba, uint32_t& w, uint32_t& h);  // portraits.cpp
    std::vector<std::string> team_franchises();  // content_pack_tp.cpp
    std::string team_display_name(const std::string& franchise);  // content_pack_tp.cpp
    std::string crews_json();                           // crew.cpp
    int crews_lock_in(const std::string& body);
    void crews_forget_custom(const std::vector<custom::Change>& changed);  // crew.cpp
    void post_status(const std::string& msg);           // notices.cpp
    void toast_countdown(const std::string& top, const std::string& main, const std::string& detail, const std::string& action,
                         int seconds, std::function<void()> on_stay, std::function<void()> on_go);  // toast.cpp
}
extern "C" int blitz_app_in_background(void);  // savestate.cpp
extern "C" int blitz_play_mode(void);          // savestate.cpp: 0 the menus, 1 play select, 2 a play

namespace blitz {
    std::atomic<bool> crews_changed{false};  // team select re-applies the lineup and crews (uniform_picker.cpp)
}

namespace {
    using json = nlohmann::json;
    std::atomic<int> listen_fd{-1};
    std::atomic<int> port{0};
    std::atomic<bool> running{false};
    std::atomic<bool> leave_asked{false};      // Open was pressed on a phone: the card is due (roster_room_update)
    std::atomic<int64_t> last_request{0};      // when the page last asked for anything (seconds)

    // BLITZ_EDITOR_AS_PHONE=1: what a phone does, on a computer (tests).
    bool as_phone() {
        static const bool on = blitz::platform::phone || std::getenv("BLITZ_EDITOR_AS_PHONE") != nullptr;
        return on;
    }

    int64_t now_s() {
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // Something answers at the port: a phone that suspended the game can have taken its sockets away.
    bool answers(int p) {
        int fd = blitz::net::open_tcp();
        if (fd < 0) return false;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons((uint16_t)p);
        const bool ok = ::connect(fd, (sockaddr*)&addr, sizeof(addr)) == 0;
        blitz::net::close_socket(fd);
        return ok;
    }

    json draft_json() { return json::parse(blitz::custom::to_json(blitz::custom::draft(), blitz::custom::stored_ref, true).dump()); }

    std::string data_json() {
        json out;
        auto week = blitz::lineup_for_export(false), full = blitz::lineup_for_export(true);
        out["teams"] = json::array();
        out["players"] = json::object();
        out["live"] = json::object();
        out["full"] = json::object();
        out["names"] = json::object();  // the game's own team names (no club's name is written into the app)
        for (const std::string& f : blitz::team_franchises()) {
            out["teams"].push_back(f);
            out["names"][f] = blitz::team_display_name(f);
            json list = json::array();
            for (const auto& p : blitz::roster_of(f)) {
                if (blitz::custom::where(p.id)) continue;  // your own (Lineups on Custom): the draft has them
                list.push_back({{"id", p.id}, {"first", p.first}, {"last", p.last}, {"number", p.number}, {"pos", p.pos},
                                {"depth", p.depth}, {"status", p.status}, {"skin", p.skin}});
            }
            out["players"][f] = list;
            for (const auto& [key, lineup] : {std::pair{"live", week}, std::pair{"full", full}}) {
                std::vector<std::string> ids(15);
                if (lineup)
                    if (auto it = lineup->ids.find(f); it != lineup->ids.end()) ids.assign(it->second.begin(), it->second.end());
                out[key][f] = ids;
            }
        }
        out["ready"] = json::array();
        for (const auto& r : blitz::custom::ready) out["ready"].push_back({{"id", r.id}, {"label", r.label}, {"text", r.text}, {"league", r.league}});
        out["crews"] = json::parse(blitz::crews_json(), nullptr, false);
        out["week"] = week ? week->label : "as packed";
        out["lineups"] = blitz::lineups_custom() ? 2 : blitz::lineups_full() ? 1 : 0;
        out["unsaved"] = blitz::custom::draft_unsaved();
        out["custom"] = draft_json();
        out["revision"] = blitz::custom::draft_revision();
        return out.dump(-1, ' ', false, json::error_handler_t::replace);
    }

    json notes_json(const std::vector<blitz::custom::Note>& notes) {
        json out = json::array();
        for (const auto& n : notes) out.push_back({{"where", n.where}, {"text", n.text}});
        return out;
    }
    json change_player(const std::optional<blitz::custom::Player>& p) {
        return p ? json::parse(blitz::custom::player_json(*p, blitz::custom::stored_ref).dump()) : json();
    }
    // The answer to a document (POST /api/check, /api/custom).
    std::string result_json(const blitz::custom::Result& r) {
        json out = {{"ok", r.parsed.ok()}, {"errors", notes_json(r.parsed.errors)}, {"warnings", notes_json(r.parsed.warnings)},
                    {"changes", json::array()}, {"saved", r.saved}};
        for (const auto& c : r.changes)
            out["changes"].push_back({{"team", c.team}, {"slot", blitz::custom::slot_names[(size_t)c.slot]}, {"from", change_player(c.from)}, {"to", change_player(c.to)}});
        std::map<std::string, int> sent;  // how much of each team is in the document (a league that comes in steps)
        for (const auto& e : r.parsed.edits) sent[e.team]++;
        out["sent"] = sent;
        if (r.saved) {
            out["custom"] = draft_json();
            out["revision"] = blitz::custom::draft_revision();
        }
        return out.dump(-1, ' ', false, json::error_handler_t::replace);
    }
    std::string error_json(const std::string& what) {
        return json{{"ok", false}, {"errors", json::array({{{"where", ""}, {"text", what}}})}, {"warnings", json::array()}, {"changes", json::array()}}
            .dump(-1, ' ', false, json::error_handler_t::replace);
    }
    std::string team_codes(bool steps = false, const std::vector<std::string>& only = {}) {
        std::vector<std::pair<std::string, std::string>> teams;
        for (const std::string& f : blitz::team_franchises())
            if (only.empty() || std::find(only.begin(), only.end(), f) != only.end()) teams.emplace_back(f, blitz::team_display_name(f));
        return steps ? blitz::custom::team_steps(teams) : blitz::custom::team_codes(teams);
    }
    // Every slot as it would play with the draft in: `teams`, or all.
    std::string roster_text(bool pictures, const std::vector<std::string>& teams = {}, bool brief = false) {
        auto week = blitz::lineup_for_export(false);
        auto all = blitz::custom::whole(week.get(), blitz::custom::draft(), teams);
        if (brief) return blitz::custom::compact(blitz::custom::to_json(all, blitz::custom::no_image));
        return blitz::custom::pretty(blitz::custom::to_json(all, pictures ? blitz::custom::stored_ref : blitz::custom::no_image));
    }

    // "BUF: QB Doe 7, RB Roe 22, ..." a line for each team, with the draft in.
    std::string players_text(const std::vector<std::string>& teams) {
        std::string out;
        auto week = blitz::lineup_for_export(false);
        for (const auto& [team, slots] : blitz::custom::whole(week.get(), blitz::custom::draft(), teams)) {
            out += team + ":";
            const char* comma = " ";
            for (const auto& [slot, p] : slots) {
                out += comma + std::string(blitz::custom::slot_names[(size_t)slot]) + " " + p.name + " " + std::to_string(p.number);
                comma = ", ";
            }
            out += "\n";
        }
        return out;
    }

    void send_all(int fd, const std::string& s) {
        size_t sent = 0;
        while (sent < s.size()) {
            ssize_t n = blitz::net::send_some(fd, s.data() + sent, s.size() - sent);
            if (n <= 0) return;
            sent += (size_t)n;
        }
    }

    void reply(int fd, const char* type, const std::string& body, int code = 200, const std::string& extra = "") {
        const char* status = code == 200 ? "200 OK" : code == 403 ? "403 Forbidden" : code == 404 ? "404 Not Found" : code == 413 ? "413 Content Too Large"
                           : code == 500 ? "500 Internal Server Error" : "400 Bad Request";
        // (X-Frame-Options: no other page may put the room in a frame and have you click in it)
        send_all(fd, std::string("HTTP/1.1 ") + status + "\r\nContent-Type: " + type + extra +
                         "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
    }

    // A player's Blitz portrait (portraits.cpp) as a 24-bit BMP on the cards' navy, for GET /p/<id>: the page shows the
    // game's own faces, as the app does, rather than photos. Empty for an unknown player or without a ROM.
    std::string portrait_bmp(const std::string& id) {
        auto p = blitz::roster_player(id);
        // "tone-3-BUF": the face a custom player without a picture gets, in his skin tone on his team's colour.
        if (id.size() > 7 && id.rfind("tone-", 0) == 0 && id[5] >= '0' && id[5] <= '5' && id[6] == '-') {
            p.emplace();
            p->skin = id[5] - '0';
            p->team = id.substr(7);
        }
        if (!p) return {};
        std::vector<char> rgba;
        uint32_t w = 0, h = 0;
        if (!blitz::blitz_portrait(p->skin, p->team, rgba, w, h)) return {};
        uint32_t row = (w * 3 + 3) & ~3u, size = 54 + row * h;
        std::string out(size, '\0');
        auto put32 = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; i++) out[at + (size_t)i] = (char)(v >> (8 * i)); };
        out[0] = 'B';
        out[1] = 'M';
        put32(2, size);
        put32(10, 54);
        put32(14, 40);
        put32(18, w);
        put32(22, h);
        out[26] = 1;
        out[28] = 24;
        const uint8_t navy[3] = {24, 40, 78};  // .slot img's background
        for (uint32_t y = 0; y < h; y++) {
            for (uint32_t x = 0; x < w; x++) {
                const uint8_t* src = (const uint8_t*)rgba.data() + ((h - 1 - y) * w + x) * 4;  // bottom row first
                float a = src[3] / 255.0f;
                for (int c = 0; c < 3; c++) {  // BGR
                    out[54 + y * row + x * 3 + (uint32_t)c] = (char)(uint8_t)(src[2 - c] * a + navy[2 - c] * (1 - a));
                }
            }
        }
        return out;
    }

    void stop() {
        running = false;
        int fd = listen_fd.exchange(-1);
        if (fd >= 0) {
            blitz::net::shutdown_socket(fd);
            blitz::net::close_socket(fd);
        }
        if (as_phone()) blitz::keep_running(false);
    }

    // What a query string says for a key ("" if it isn't there).
    std::string query(const std::string& target, const std::string& key) {
        size_t at = target.find('?');
        while (at != std::string::npos) {
            size_t end = target.find('&', at + 1);
            std::string part = target.substr(at + 1, end == std::string::npos ? std::string::npos : end - at - 1);
            if (part.rfind(key + "=", 0) == 0) return part.substr(key.size() + 1);
            at = end;
        }
        return "";
    }

    // One request a connection. The page: GET /, /a/ (its art), /data, /p/<id> (a portrait), /c/<key> (a custom picture),
    // POST /lockin, /close. Custom Rosters, for the page and for an AI on this computer: GET /ai (how), /api/roster,
    // /api/custom, /api/export, POST /api/check, /api/custom, /api/image/<team>/<slot>, /api/chat (Copy for AI).
    void handle(int fd) {
        last_request = now_s();
        std::string req;
        char buf[16384];
        size_t header_end = std::string::npos;
        while (req.size() < (64u << 10) && header_end == std::string::npos) {
            ssize_t n = blitz::net::recv_some(fd, buf, sizeof(buf));
            if (n <= 0) break;
            req.append(buf, (size_t)n);
            header_end = req.find("\r\n\r\n");
        }
        if (header_end == std::string::npos) {
            blitz::net::close_socket(fd);
            return;
        }
        const std::string head = req.substr(0, header_end + 2);
        const std::string line = head.substr(0, head.find("\r\n"));
        const std::string target = line.substr(std::min(line.size(), line.find(' ') + 1), line.rfind(' ') - line.find(' ') - 1);
        std::string body = req.substr(header_end + 4);
        // Any web page open in the browser can send requests here: only the room's own (and programs on this device).
        if (std::string no = blitz::custom::refusal(head); !no.empty()) {
            fprintf(stderr, "[roster-room] refused %s\n", line.substr(0, 60).c_str());
            reply(fd, "application/json", error_json(no), 403);
            blitz::net::close_socket(fd);
            return;
        }
        constexpr size_t body_max = 32u << 20;  // 768 players, each with a picture
        const std::string length = blitz::custom::header(head, "Content-Length");
        const size_t want = length.empty() ? 0 : (size_t)std::strtoull(length.c_str(), nullptr, 10);
        if (want > body_max) {
            reply(fd, "application/json", error_json("That's over 32 MB"), 413);
            blitz::net::close_socket(fd);
            return;
        }
        if (blitz::custom::lower(blitz::custom::header(head, "Expect")) == "100-continue") send_all(fd, "HTTP/1.1 100 Continue\r\n\r\n");  // curl, with a big body
        while (body.size() < want) {
            ssize_t n = blitz::net::recv_some(fd, buf, sizeof(buf));
            if (n <= 0) break;
            body.append(buf, (size_t)n);
        }
        if (body.size() < want) {  // cut off on the way
            blitz::net::close_socket(fd);
            return;
        }
        // Its own thread: nothing may escape (a player file string that isn't UTF-8 makes the JSON dump throw).
        try {
            if (line.rfind("GET / ", 0) == 0 || line.rfind("GET /?", 0) == 0) reply(fd, "text/html; charset=utf-8", blitz::roster_room_page());
            else if (line.rfind("GET /a/", 0) == 0) {  // the app's own fonts and Blitz '27 art (Resources/assets)
                std::string path = line.substr(7, line.find(' ', 7) - 7);
                bool ok = path.find("..") == std::string::npos && (path.rfind("ui/", 0) == 0 || path.find(".ttf") != std::string::npos);
                std::ifstream in{recompui::file::get_program_path() / "assets" / path, std::ios::binary};
                if (!ok || !in) reply(fd, "text/plain", "not found", 400);
                else {
                    std::string data{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
                    const char* type = path.find(".png") != std::string::npos ? "image/png" : "font/ttf";
                    send_all(fd, std::string("HTTP/1.1 200 OK\r\nContent-Type: ") + type + "\r\nCache-Control: max-age=3600\r\nContent-Length: " +
                                     std::to_string(data.size()) + "\r\nConnection: close\r\n\r\n" + data);
                }
            }
            else if (line.rfind("GET /data", 0) == 0) reply(fd, "application/json", data_json());
            else if (line.rfind("GET /p/", 0) == 0) {  // a player's portrait
                std::string id = line.substr(7, line.find(' ', 7) - 7);
                for (size_t at; (at = id.find("%3A")) != std::string::npos;) id.replace(at, 3, ":");  // nfl:<gsis id>
                bool ok = !id.empty() && std::all_of(id.begin(), id.end(), [](char c) { return std::isalnum((unsigned char)c) || c == ':' || c == '-'; });
                std::string bmp = ok ? portrait_bmp(id) : std::string();
                if (bmp.empty()) reply(fd, "text/plain", "not found", 400);
                else send_all(fd, "HTTP/1.1 200 OK\r\nContent-Type: image/bmp\r\nCache-Control: max-age=3600\r\nContent-Length: " +
                                      std::to_string(bmp.size()) + "\r\nConnection: close\r\n\r\n" + bmp);
            }
            else if (line.rfind("GET /c/", 0) == 0) {  // a custom player's picture: its name is what's in it, so it never changes
                std::string jpg = blitz::custom::picture(target.substr(3));
                if (jpg.empty()) reply(fd, "text/plain", "not found", 404);
                else send_all(fd, "HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nX-Content-Type-Options: nosniff\r\nCache-Control: max-age=86400\r\nContent-Length: " +
                                      std::to_string(jpg.size()) + "\r\nConnection: close\r\n\r\n" + jpg);
            }
            else if (line.rfind("GET /ai ", 0) == 0)
                reply(fd, "text/markdown; charset=utf-8", blitz::custom::local_text("http://" + blitz::custom::header(head, "Host")));
            else if (line.rfind("GET /api/roster ", 0) == 0) reply(fd, "application/json", roster_text(true));
            else if (line.rfind("GET /api/custom ", 0) == 0)
                reply(fd, "application/json", blitz::custom::pretty(blitz::custom::to_json(blitz::custom::draft(), blitz::custom::stored_ref, true)));
            else if (line.rfind("GET /api/state ", 0) == 0)  // the page, when the revision has moved
                reply(fd, "application/json", json{{"revision", blitz::custom::draft_revision()}, {"custom", draft_json()}}.dump());
            else if (line.rfind("GET /api/revision ", 0) == 0) reply(fd, "application/json", json{{"revision", blitz::custom::draft_revision()}}.dump());
            else if (line.rfind("GET /api/export ", 0) == 0)  // the whole custom roster, pictures inside, to share
                reply(fd, "application/json", blitz::custom::pretty(blitz::custom::to_json(blitz::custom::draft(), blitz::custom::picture_url, true)), 200,
                      "\r\nContent-Disposition: attachment; filename=\"new-blitz-custom-roster.json\"");
            else if (line.rfind("POST /api/check", 0) == 0 || line.rfind("POST /api/custom", 0) == 0) {
                const bool save = line.rfind("POST /api/custom", 0) == 0;
                auto week = blitz::lineup_for_export(false);
                auto r = blitz::custom::submit(body, week.get(), query(target, "replace") == "1", save);
                if (save) fprintf(stderr, "[roster-room] custom roster: %zu slot(s) changed, %zu problem(s)\n", r.changes.size(), r.parsed.errors.size());
                reply(fd, "application/json", result_json(r), r.parsed.ok() ? 200 : 400);
            }
            else if (line.rfind("POST /api/image/", 0) == 0) {
                std::string where = target.substr(11);
                size_t cut = where.find('/');
                int slot = cut == std::string::npos ? -1 : blitz::custom::slot_of(where.substr(cut + 1));
                std::string no = slot < 0 ? "The address is /api/image/<team>/<slot>, such as /api/image/BUF/QB" : blitz::custom::set_picture(where.substr(0, cut), slot, body);
                reply(fd, "application/json", no.empty() ? "{\"ok\":true}" : error_json(no), no.empty() ? 200 : 400);
            }
            else if (line.rfind("POST /api/chat", 0) == 0) {
                json ask = json::parse(body, nullptr, false);
                std::vector<std::string> teams;
                std::string wish;
                bool fresh = false;  // a ready-made request: it doesn't build on the players there now
                bool league = false;  // every team at once
                bool steps = true;    // ... eight teams an answer, not all in one
                if (ask.is_object()) {
                    league = ask.contains("league") && ask["league"].is_boolean() && ask["league"].get<bool>();
                    steps = !ask.contains("steps") || ask["steps"] != json(false);
                    fresh = ask.contains("fresh") && ask["fresh"].is_boolean() && ask["fresh"].get<bool>();
                    if (ask.contains("teams") && ask["teams"].is_array())
                        for (const auto& t : ask["teams"]) if (t.is_string()) teams.push_back(t.get<std::string>());
                    if (ask.contains("wish") && ask["wish"].is_string()) wish = ask["wish"].get<std::string>();
                }
                if (ask.is_object() && ask.value("photos", json()) == json(true))
                    reply(fd, "text/plain; charset=utf-8", blitz::custom::photos_text(players_text(teams), team_codes()));
                else reply(fd, "text/plain; charset=utf-8", blitz::custom::chat_text(fresh ? "" : roster_text(false, teams, league), wish, team_codes(league && steps, league ? teams : std::vector<std::string>{}), league, steps));
            }
            else if (line.rfind("POST /lockin", 0) == 0) {
                json in = json::parse(body, nullptr, false);
                const bool good = in.is_object() && in.contains("crews") && in["crews"].is_object();
                int lineups = good && in.contains("lineups") && in["lineups"].is_number_integer() ? in["lineups"].get<int>() : -1;
                auto changed = good && lineups >= 0 && lineups <= 2 ? blitz::custom::lock_in() : std::nullopt;
                int n = changed ? blitz::crews_lock_in(in["crews"].dump()) : -1;
                reply(fd, "application/json", n >= 0 ? "{\"ok\":true}" : error_json("New Blitz couldn't save that"), n >= 0 ? 200 : 400);
                if (n >= 0) {
                    blitz::crews_forget_custom(*changed);
                    blitz::lineups_choose(lineups);  // and team select lays them again (crews_changed), on the UI thread
                    blitz::post_status(lineups == 2 ? "Roster Editor: custom rosters locked in for the next game" : "Roster Editor: crews locked in for the next game");
                    fprintf(stderr, "[roster-room] locked in (lineups %d, %d teams' crews, %zu custom slots changed)\n", lineups, n, changed->size());
                    blitz::net::close_socket(fd);
                    stop();
                    return;
                }
            }
            else if (line.rfind("POST /close", 0) == 0) {
                blitz::custom::discard_draft();
                reply(fd, "application/json", "{\"ok\":true}");
                blitz::net::close_socket(fd);
                stop();
                return;
            }
            else reply(fd, "application/json", error_json("There's nothing at " + line.substr(0, 60) + ". See /ai"), 404);
        }
        catch (const std::exception& e) {
            fprintf(stderr, "[roster-room] %s: %s\n", line.c_str(), e.what());
            reply(fd, "text/plain", "error", 500);
        }
        blitz::net::close_socket(fd);
    }
}

namespace blitz {
    // Settings → Season → Roster Room: starts the room (once) and opens it in the browser.
    void roster_room_open() {
        if (running && as_phone() && !answers(port)) {
            fprintf(stderr, "[roster-room] nothing answers at %d any more: starting again\n", port.load());
            stop();
        }
        if (!running) {
            int fd = blitz::net::open_tcp();
            if (fd < 0) return;
            blitz::net::harden(fd);
            blitz::net::reuse_port(fd);
            int p = 0;
            for (int tryp = 8780; tryp < 8790 && !p; tryp++) {
                sockaddr_in addr{};
                addr.sin_family = AF_INET;
#if !BLITZ_HAS_LOCAL_BROWSER
                addr.sin_addr.s_addr = htonl(INADDR_ANY);  // a phone or computer on the network opens it
#else
                addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // this computer only
#endif
                addr.sin_port = htons((uint16_t)tryp);
                if (::bind(fd, (sockaddr*)&addr, sizeof(addr)) == 0) p = tryp;
            }
            if (!p || ::listen(fd, 8) != 0) {
                blitz::net::close_socket(fd);
                post_status("Roster Editor couldn't start");
                return;
            }
            listen_fd = fd;
            port = p;
            running = true;
            std::thread([fd] {
                while (running && listen_fd.load() == fd) {
                    int c = blitz::net::accept_one(fd);
                    if (c < 0) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));  // closed, or taken away while suspended
                        continue;
                    }
                    blitz::net::set_timeouts(c, 10000);  // a stalled browser can't hold the room
                    handle(c);
                }
            }).detach();
            fprintf(stderr, "[roster-room] http://127.0.0.1:%d/\n", p);
            if (as_phone()) {
                last_request = now_s();
                blitz::keep_running(true);
                // Left behind with the page closed: the game mustn't be kept running (and the battery used) for nothing. The
                // draft is on disk, so opening the editor again goes on from it.
                // Back in the game and then away again mid-game, with the page not touched in between: that's a player leaving a
                // game, not going to the editor, so it closes at once (the team's iPhone, 2026-12-28: it kept the game running behind
                // everything for the rest of the evening).
                std::thread([fd] {
                    int64_t back_at = 0;  // when the game was last come back to
                    bool was_away = false;
                    while (running && listen_fd.load() == fd) {
                        std::this_thread::sleep_for(std::chrono::seconds(1));
                        const bool away = blitz_app_in_background() != 0;
                        if (was_away && !away) back_at = now_s();
                        was_away = away;
                        const bool left_a_game = blitz_play_mode() != 0 && back_at > last_request;
                        if (!away || (!left_a_game && now_s() - last_request < 600)) continue;
                        if (!running || listen_fd.load() != fd) break;
                        fprintf(stderr, "[roster-room] in the background, %s: closed\n", left_a_game ? "a game left since the page was used" : "ten minutes without the page");
                        stop();
                    }
                }).detach();
            }
        }
        if (as_phone()) {
            last_request = now_s();  // Open tapped again counts as using it
            leave_asked = true;
            return;
        }
#if !BLITZ_HAS_LOCAL_BROWSER
        // A console: another device opens it.
        std::string ip = blitz::net::local_address();
        if (ip.empty()) post_status("Roster Editor: connect to your network first");
        else post_status("Roster Editor: open http://" + ip + ":" + std::to_string(port.load()) + " on a phone or computer");
#else
        std::string url = "http://127.0.0.1:" + std::to_string(port.load()) + "/";
#ifdef BLITZ_MACOS
        if (getenv("BLITZ_NO_BROWSER") == nullptr) std::system(("open " + url).c_str());
#else
        if (getenv("BLITZ_NO_BROWSER") == nullptr) SDL_OpenURL(url.c_str());
#endif
        post_status("Roster Editor: open in your browser");
#endif
    }

    // Every UI tick (main.cpp), on the main thread, which the clipboard and the browser need. On a phone, after Open: the
    // address is copied (the one other devices can use, on a network), the card counts two seconds, and the browser opens.
    void roster_room_update() {
        if (!leave_asked.exchange(false) || !running) return;
        const std::string at = ":" + std::to_string(port.load());
        const std::string ip = blitz::net::local_address();
        const std::string here = "http://127.0.0.1" + at + "/", link = ip.empty() ? here : "http://" + ip + at;
        const bool copied = SDL_SetClipboardText(link.c_str()) == 0;
        toast_countdown(
            "Roster Editor", copied ? "Link copied. Opening your browser" : "Opening your browser", link,
            copied ? "Tap to stay here (link still copied)" : "Tap to stay here", 2,
            [link, ip, copied] {
                fprintf(stderr, "[roster-room] stayed in the game\n");
                if (ip.empty()) post_status(copied ? "Roster Editor: Link copied" : "Roster Editor: Press Open again when you're ready");
                else post_status("Roster Editor: " + std::string(copied ? "Link copied. It works on any device on your Wi-Fi" : "Open " + link + " on any device on your Wi-Fi"));
            },
            [here, link, ip] {
                if (std::getenv("BLITZ_NO_BROWSER") != nullptr) fprintf(stderr, "[roster-room] would open %s\n", here.c_str());
                else if (SDL_OpenURL(here.c_str()) != 0) {
                    fprintf(stderr, "[roster-room] no browser: %s\n", SDL_GetError());
                    post_status("Roster Editor: open " + (ip.empty() ? here : link) + " in a browser");
                }
            });
    }

    int roster_room_port() { return running ? port.load() : 0; }
}
#else
#include <atomic>
#include <string>
namespace blitz {
    void roster_room_open() {}  // Classic has no Roster Room
    void roster_room_update() {}
    std::atomic<bool> crews_changed{false};
}
#endif
