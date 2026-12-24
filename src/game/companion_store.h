// The companion log's file: one game's plays, as JSON lines (companion_log.cpp; docs/COMPANION_LOG.md). Header only and
// free of the recompiler, for tests/companion_log_test.cpp.
//
// <app folder>/companion/<game id>.jsonl, append-only (a kill loses at most the line being written; a torn last line is
// skipped when read):
//   {"t":"game","v":1,"id":"...","teams":["ARI","DAL"],"since":"kickoff","created":<unix ms>,"q":0,"clock":120,"score":[0,0]}
//   {"t":"play","seg":0,"n":0,"ev":"kickoff",...}           one a play, n counting from 0 along its line
//   {"t":"seg","seg":1,"parent":0,"from":12}                a new line: seg 0's first 12 plays, then its own
// A save state names its game, line (seg) and how many plays it had seen (companion_log.cpp's Track). Loading one and
// playing on from an earlier point starts a new seg rather than rewriting the file, so a later save state from the old
// line still finds its plays.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <map>
#include <string>
#include <vector>

#include "companion_events.h"
#include "json/json.hpp"

namespace blitz::companion {
    struct Play {
        int seg = 0;
        int n = 0;                       // its place along the line, from 0
        int event = EvNone;
        int quarter = 0;                 // 0-3, 4-6 overtime (after the play)
        int clock_before = -1;           // seconds left in the quarter at the snap (-1: not seen)
        int clock_after = 0;             // and at the whistle
        int side = 0;                    // the offense at the snap (the kicking side for a kick)
        std::string team;                // its letters
        int down = 0, togo = 0, spot = 0, kind = 0;  // the snap: down (0 for a kick or a try), yards to go, own-goal yards, play type
        bool has_gain = false;
        int gain = 0;
        bool first_down = false, turnover = false, touchdown = false;
        int td_side = -1;
        int scored[2] = {0, 0};          // points each side got on it
        int score[2] = {0, 0};           // the score after it
        int ball_after = 0;              // who has it next
        int next_down = 0, next_togo = 0, next_spot = 0, next_kind = 0;
        int result = -1;                 // play_result (-1: a marker, not a play)
        uint32_t flags = 0;              // game_flags
        int confidence = 0;
        std::string how;
        int64_t wall_ms = 0;             // unix ms when it was logged
        int64_t snap_ms = 0;             // when the play's top was seen (0: not seen)

        bool marker() const { return event == EvQuarterEnd || event == EvHalfEnd || event == EvGameEnd; }
    };

    struct Header {
        std::string id;
        std::string teams[2];
        std::string since = "kickoff";   // "kickoff", or "pick-up" (history starts at a loaded point)
        int64_t created = 0;
        int quarter = 0, clock = 0;
        int score[2] = {0, 0};
    };

    struct Seg {
        int parent = -1, from = 0;
        std::vector<Play> plays;         // n from `from` on, in order
        int length() const { return from + (int)plays.size(); }
    };

    struct GameFile {
        Header head;
        std::map<int, Seg> segs;
        bool valid = false;

        // The plays seen along a seg, up to count of them.
        std::vector<Play> line(int seg, int count) const {
            std::vector<Play> out;
            collect(seg, count, out, 0);
            return out;
        }
        int length(int seg) const {
            auto it = segs.find(seg);
            return it == segs.end() ? 0 : it->second.length();
        }
        int next_seg() const { return segs.empty() ? 0 : segs.rbegin()->first + 1; }

    private:
        void collect(int seg, int count, std::vector<Play>& out, int depth) const {
            auto it = segs.find(seg);
            if (it == segs.end() || depth > 64) return;
            const Seg& s = it->second;
            if (s.parent >= 0) collect(s.parent, std::min(count, s.from), out, depth + 1);
            for (const Play& p : s.plays) {
                if (p.n >= count) break;
                if (p.n == (int)out.size()) out.push_back(p);
            }
        }
    };

    inline nlohmann::json to_json(const Play& p) {
        nlohmann::json j = {
            {"t", "play"}, {"seg", p.seg}, {"n", p.n}, {"ev", event_name(p.event)}, {"q", p.quarter},
            {"clk0", p.clock_before}, {"clk1", p.clock_after}, {"side", p.side}, {"team", p.team},
            {"down", p.down}, {"togo", p.togo}, {"spot", p.spot}, {"kind", p.kind},
            {"scored", {p.scored[0], p.scored[1]}}, {"score", {p.score[0], p.score[1]}},
            {"next", {{"side", p.ball_after}, {"down", p.next_down}, {"togo", p.next_togo}, {"spot", p.next_spot}, {"kind", p.next_kind}}},
            {"res", p.result}, {"flags", p.flags}, {"conf", p.confidence}, {"wall", p.wall_ms},
        };
        if (p.has_gain) j["gain"] = p.gain;
        if (p.first_down) j["first"] = 1;
        if (p.turnover) j["turnover"] = 1;
        if (p.touchdown) {
            j["td"] = 1;
            j["td_side"] = p.td_side;
        }
        if (!p.how.empty()) j["how"] = p.how;
        if (p.snap_ms != 0) j["snap"] = p.snap_ms;
        return j;
    }

    inline bool from_json(const nlohmann::json& j, Play& p) {
        try {
            p.seg = j.value("seg", 0);
            p.n = j.at("n").get<int>();
            p.event = event_from_name(j.value("ev", std::string("none")));
            p.quarter = j.value("q", 0);
            p.clock_before = j.value("clk0", -1);
            p.clock_after = j.value("clk1", 0);
            p.side = j.value("side", 0);
            p.team = j.value("team", std::string());
            p.down = j.value("down", 0);
            p.togo = j.value("togo", 0);
            p.spot = j.value("spot", 0);
            p.kind = j.value("kind", 0);
            if (j.contains("scored")) for (int s = 0; s < 2; s++) p.scored[s] = j["scored"].at(s).get<int>();
            if (j.contains("score")) for (int s = 0; s < 2; s++) p.score[s] = j["score"].at(s).get<int>();
            if (j.contains("next")) {
                const auto& x = j["next"];
                p.ball_after = x.value("side", 0);
                p.next_down = x.value("down", 0);
                p.next_togo = x.value("togo", 0);
                p.next_spot = x.value("spot", 0);
                p.next_kind = x.value("kind", 0);
            }
            p.result = j.value("res", -1);
            p.flags = j.value("flags", 0u);
            p.confidence = j.value("conf", 0);
            p.wall_ms = j.value("wall", (int64_t)0);
            p.snap_ms = j.value("snap", (int64_t)0);
            p.has_gain = j.contains("gain");
            p.gain = j.value("gain", 0);
            p.first_down = j.value("first", 0) != 0;
            p.turnover = j.value("turnover", 0) != 0;
            p.touchdown = j.value("td", 0) != 0;
            p.td_side = j.value("td_side", -1);
            p.how = j.value("how", std::string());
            return p.n >= 0;
        }
        catch (...) {
            return false;
        }
    }

    inline std::string header_line(const Header& h) {
        nlohmann::json j = {{"t", "game"}, {"v", 1}, {"id", h.id}, {"teams", {h.teams[0], h.teams[1]}}, {"since", h.since},
                            {"created", h.created}, {"q", h.quarter}, {"clock", h.clock}, {"score", {h.score[0], h.score[1]}}};
        return j.dump() + "\n";
    }
    inline std::string seg_line(int seg, int parent, int from) {
        return nlohmann::json{{"t", "seg"}, {"seg", seg}, {"parent", parent}, {"from", from}}.dump() + "\n";
    }
    inline std::string play_line(const Play& p) { return to_json(p).dump() + "\n"; }

    // Adds a play to the file's image (as appending its line does to the file). A play at a place its seg already has, or
    // past its end, is refused: the caller starts a seg first (begin_seg).
    inline bool add_play(GameFile& g, const Play& p) {
        auto it = g.segs.find(p.seg);
        if (it == g.segs.end() || p.n != it->second.length()) return false;
        it->second.plays.push_back(p);
        return true;
    }
    inline void begin_seg(GameFile& g, int seg, int parent, int from) {
        Seg s;
        s.parent = parent;
        s.from = from;
        g.segs[seg] = s;
    }

    // The whole file read back. Lines that don't parse (a torn last line after a kill) are skipped.
    inline GameFile parse(const std::string& text) {
        GameFile g;
        size_t at = 0;
        while (at < text.size()) {
            size_t nl = text.find('\n', at);
            if (nl == std::string::npos) break;  // no newline: a line cut short
            std::string line = text.substr(at, nl - at);
            at = nl + 1;
            nlohmann::json j = nlohmann::json::parse(line, nullptr, false);
            if (j.is_discarded() || !j.is_object()) continue;
            const std::string t = j.value("t", std::string());
            if (t == "game") {
                g.head.id = j.value("id", std::string());
                if (j.contains("teams") && j["teams"].is_array() && j["teams"].size() == 2) {
                    g.head.teams[0] = j["teams"][0].get<std::string>();
                    g.head.teams[1] = j["teams"][1].get<std::string>();
                }
                g.head.since = j.value("since", std::string("kickoff"));
                g.head.created = j.value("created", (int64_t)0);
                g.head.quarter = j.value("q", 0);
                g.head.clock = j.value("clock", 0);
                if (j.contains("score") && j["score"].is_array() && j["score"].size() == 2)
                    for (int s = 0; s < 2; s++) g.head.score[s] = j["score"][s].get<int>();
                if (g.segs.empty()) begin_seg(g, 0, -1, 0);
                g.valid = true;
            }
            else if (t == "seg" && g.valid) {
                const int seg = j.value("seg", -1), parent = j.value("parent", -1), from = j.value("from", 0);
                if (seg > 0 && g.segs.count(seg) == 0 && g.segs.count(parent) != 0 && from >= 0 && from <= g.length(parent))
                    begin_seg(g, seg, parent, from);
            }
            else if (t == "play" && g.valid) {
                Play p;
                if (from_json(j, p)) add_play(g, p);
            }
        }
        return g;
    }

    // A file name for a game: the date, the time and the teams, plus a few letters so two in a minute don't meet.
    inline std::string make_id(int64_t unix_ms, const std::string& a, const std::string& b, uint32_t salt) {
        time_t t = (time_t)(unix_ms / 1000);
        struct tm tmv {};
#ifdef _WIN32
        localtime_s(&tmv, &t);
#else
        localtime_r(&t, &tmv);
#endif
        auto clean = [](const std::string& s) {
            std::string o;
            for (char c : s)
                if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) o += c;
            return o.empty() ? std::string("X") : o.substr(0, 4);
        };
        char buf[96];
        snprintf(buf, sizeof buf, "%04d%02d%02d-%02d%02d%02d-%s-%s-%04x", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour,
                 tmv.tm_min, tmv.tm_sec, clean(a).c_str(), clean(b).c_str(), salt & 0xFFFF);
        return buf;
    }

    // A play in words, for the log and the panels: "ARI 2nd & 18 at own 37: pass +12, FIRST DOWN".
    inline std::string describe(const Play& p) {
        static const char* const quarters[] = {"Q1", "Q2", "Q3", "Q4", "OT1", "OT2", "OT3"};
        const char* q = quarters[p.quarter >= 0 && p.quarter <= 6 ? p.quarter : 0];
        char buf[160];
        if (p.marker()) {
            if (p.event == EvGameEnd)
                snprintf(buf, sizeof buf, "final%s%s, %d-%d", p.quarter >= 4 ? " " : "", p.quarter >= 4 ? q : "", p.score[0], p.score[1]);
            else
                snprintf(buf, sizeof buf, "end of %s, %d-%d", p.event == EvHalfEnd ? "the half" : q, p.score[0], p.score[1]);
            return buf;
        }
        static const char* const downs[] = {"", "1st", "2nd", "3rd", "4th"};
        std::string snap;
        if (p.kind == PtKickoff) snap = "kickoff";
        else if (p.kind == PtExtraPoint) snap = "try";
        else {
            snprintf(buf, sizeof buf, "%s & %s at %s %d", downs[p.down >= 1 && p.down <= 4 ? p.down : 0],
                     p.spot + p.togo >= 100 ? "goal" : std::to_string(p.togo).c_str(), p.spot > 50 ? "opp" : "own", p.spot > 50 ? 100 - p.spot : p.spot);
            snap = buf;
        }
        std::string what = event_name(p.event);
        for (char& c : what) if (c == '_') c = ' ';
        if (!p.how.empty()) what += " (" + p.how + ")";
        if (p.has_gain && p.event != EvTouchdown) what += (p.gain >= 0 ? " +" : " ") + std::to_string(p.gain);
        if (p.first_down) what += ", first down";
        if (p.turnover) what += ", TURNOVER";
        snprintf(buf, sizeof buf, "%s %s: %s", p.team.c_str(), snap.c_str(), what.c_str());
        return buf;
    }
}
