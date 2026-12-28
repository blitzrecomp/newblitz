// Custom Rosters (1.1.7; Settings → Teams → Lineups → Custom, edited in the Roster Editor): a player of your own in any of
// an NFL team's 15 slots: name, number, skin tone and picture. A slot without one keeps following the weekly lineup. Nine
// more make its bench, which Pick Your Crew offers.
//
// This file is the rules, header only, so tests/custom_roster_test.cpp checks them without the app (make test-custom):
// the file format (what the app saves, what friends share, what an AI is given and answers with), its checks, what a
// document would change, and the instructions for an AI. custom_roster.cpp keeps the files and pictures.
//
// The format, "blitz-custom-roster/1":
//   {"format": "blitz-custom-roster/1", "teams": {"BUF": {"QB": {"name": "Doe", "number": 7, "skin": "medium"}}}}
// "keep": true beside the format makes every player in it yours, this week's own included (keep_weekly below); a file to
// share has it. A slot set to null goes back to the weekly lineup; a slot or team that isn't there is left as it is.
#pragma once
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "json/json.hpp"
#include "rosters_live.h"

namespace blitz::custom {
    using json = nlohmann::ordered_json;  // slots stay in the field's order in what people and AIs read

    inline constexpr const char* format_id = "blitz-custom-roster/1";
    inline constexpr size_t name_max = 15;     // the game's own field
    inline constexpr size_t name_fits = 12;    // longer is cut short on some screens
    inline constexpr int picture_w = 192, picture_h = 140;  // twice the cards' 96 x 70

    // The game's 15 slots, by index, as the documents name them; then the bench, which only Pick Your Crew knows.
    inline constexpr int starters = 15, slots_all = 24;
    inline constexpr std::array<const char*, slots_all> slot_names = {
        "OL1", "OL2", "OL3", "QB", "RB", "WR1", "WR2", "DL1", "DL2", "DL3", "LB1", "LB2", "DB1", "DB2", "K",
        "QB2", "RB2", "WR3", "WR4", "OL4", "DL4", "LB3", "DB3", "DB4"};
    inline int slot_of(const std::string& name) {
        for (size_t i = 0; i < slot_names.size(); i++) if (name == slot_names[i]) return (int)i;
        return -1;
    }
    // The position a custom player is offered at in Pick Your Crew.
    inline const char* slot_pos(int slot) {
        static constexpr const char* pos[slots_all] = {"OL", "OL", "OL", "QB", "RB", "WR", "WR", "DL", "DL", "DL", "LB", "LB", "DB", "DB", "K",
                                                       "QB", "RB", "WR", "WR", "OL", "DL", "LB", "DB", "DB"};
        return slot >= 0 && slot < slots_all ? pos[slot] : "";
    }
    inline std::string slot_list(const char* between, int from = 0, int to = slots_all) {
        std::string out;
        for (int i = from; i < to; i++) out += (i > from ? between : "") + std::string(slot_names[(size_t)i]);
        return out;
    }

    // Skin tones, light to dark, with the game's own numbers for them (skin_tones.cpp's order isn't by shade).
    struct Skin { const char* name; int value; };
    inline constexpr std::array<Skin, 6> skins = {{{"lighter", 5}, {"light", 1}, {"light-medium", 2}, {"medium", 3}, {"medium-dark", 4}, {"darker", 0}}};
    inline constexpr int skin_default = 3;
    inline const char* skin_name(int value) {
        for (const Skin& s : skins) if (s.value == value) return s.name;
        return "medium";
    }

    struct Player {
        std::string name;
        int number = 0;
        int skin = skin_default;
        std::string image;  // a stored picture's key ("" none: his Blitz portrait)
        bool operator==(const Player&) const = default;
    };
    using Team = std::map<int, Player>;       // by slot
    using Roster = std::map<std::string, Team>;  // by franchise; no empty teams

    // Whether a team's own players take the place of today's backups at a real player's position (Pick Your Crew then leaves
    // him out, unless he's in the lineup): it has a bench there, or all 15 starters are its own. A 1994 team has no 2026 bench.
    // The page's covered() is the same rule.
    inline bool bench_covers(const Team& t, const std::string& pos) {
        int own = 0;
        for (const auto& [s, p] : t) own += s < starters;
        if (own == starters) return true;
        auto is = [&](std::initializer_list<const char*> set) { return std::any_of(set.begin(), set.end(), [&](const char* s) { return pos == s; }); };
        for (const auto& [s, p] : t) {
            if (s < starters) continue;
            const std::string at = slot_pos(s);
            if ((at == "QB" && is({"QB"})) || (at == "RB" && is({"RB", "FB", "HB"})) || (at == "WR" && is({"WR", "TE"})) ||
                (at == "OL" && is({"OT", "T", "G", "OG", "C", "OC", "OL"})) || (at == "DL" && is({"DE", "DT", "NT", "DL", "EDGE", "OLB"})) ||
                (at == "LB" && is({"LB", "ILB", "MLB", "OLB"})) || (at == "DB" && is({"CB", "S", "SS", "FS", "DB"}))) return true;
        }
        return false;
    }

    // --- Ids: "cu-BUF-3" is the custom player in Buffalo's slot 3 (never an ESPN id, so no photo is ever fetched) -------
    inline std::string id_of(const std::string& team, int slot) { return "cu-" + team + "-" + std::to_string(slot); }
    struct Where { std::string team; int slot = -1; };
    inline std::optional<Where> where(const std::string& id) {
        if (id.rfind("cu-", 0) != 0) return std::nullopt;
        size_t b = id.find('-', 3);
        if (b == std::string::npos || b == 3 || b + 1 >= id.size() || id.size() - b > 3) return std::nullopt;
        int slot = 0;
        for (size_t i = b + 1; i < id.size(); i++) {
            if (!std::isdigit((unsigned char)id[i])) return std::nullopt;
            slot = slot * 10 + (id[i] - '0');
        }
        if (slot >= slots_all) return std::nullopt;
        return Where{id.substr(3, b - 3), slot};
    }

    // A picture's key: 16 hex digits of what's in it. It names a file, so nothing else is ever taken for one.
    inline bool image_key(const std::string& s) {
        return s.size() == 16 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
    }
    inline uint64_t fnv(const std::string& s) {
        uint64_t h = 1469598103934665603ull;
        for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
        return h;
    }
    inline std::string hex16(uint64_t v) {
        std::string out(16, '0');
        for (int i = 15; i >= 0; i--, v >>= 4) out[(size_t)i] = "0123456789abcdef"[v & 15];
        return out;
    }
    // Changes whenever his card would look different (the UI keeps an image by its name for the run).
    inline std::string look_of(const Player& p) { return p.image + "." + std::to_string(p.skin); }

    // --- Base64 (pictures inside a document) -----------------------------------------------------------------------------
    inline std::string base64(const std::string& in) {
        static const char* abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        out.reserve((in.size() + 2) / 3 * 4);
        for (size_t i = 0; i < in.size(); i += 3) {
            uint32_t v = (uint32_t)(uint8_t)in[i] << 16;
            if (i + 1 < in.size()) v |= (uint32_t)(uint8_t)in[i + 1] << 8;
            if (i + 2 < in.size()) v |= (uint32_t)(uint8_t)in[i + 2];
            out += abc[v >> 18];
            out += abc[(v >> 12) & 63];
            out += i + 1 < in.size() ? abc[(v >> 6) & 63] : '=';
            out += i + 2 < in.size() ? abc[v & 63] : '=';
        }
        return out;
    }
    inline std::optional<std::string> unbase64(const std::string& in) {
        std::string out;
        out.reserve(in.size() / 4 * 3);
        uint32_t v = 0;
        int bits = 0;
        bool ended = false;
        for (char c : in) {
            int d;
            if (c >= 'A' && c <= 'Z') d = c - 'A';
            else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
            else if (c >= '0' && c <= '9') d = c - '0' + 52;
            else if (c == '+' || c == '-') d = 62;
            else if (c == '/' || c == '_') d = 63;
            else if (c == '=') { ended = true; continue; }
            else if (std::isspace((unsigned char)c)) continue;
            else return std::nullopt;
            if (ended) return std::nullopt;
            v = (v << 6) | (uint32_t)d;
            if ((bits += 6) >= 8) {
                bits -= 8;
                out += (char)((v >> bits) & 255);
            }
        }
        return out;
    }

    // --- Names -----------------------------------------------------------------------------------------------------------
    // The game's letters are plain ones: accents come off ("Muñoz" is "Munoz"), curly quotes and dashes straighten, spaces
    // at the ends go and runs of them become one. Anything else stays as it is, for the check to name.
    inline std::string plain_name(const std::string& in) {
        static const std::map<uint32_t, const char*> special = {
            {0xC6, "AE"}, {0xD0, "D"}, {0xD8, "O"}, {0xDE, "Th"}, {0xDF, "ss"}, {0xE6, "ae"}, {0xF0, "d"}, {0xF8, "o"}, {0xFE, "th"},
            {0x110, "D"}, {0x111, "d"}, {0x131, "i"}, {0x141, "L"}, {0x142, "l"}, {0x152, "OE"}, {0x153, "oe"},
            {0x2018, "'"}, {0x2019, "'"}, {0x2BB, "'"}, {0x2BC, "'"}, {0x60, "'"}, {0xB4, "'"},
            {0x2010, "-"}, {0x2011, "-"}, {0x2012, "-"}, {0x2013, "-"}, {0x2014, "-"}, {0xA0, " "}};
        static const char* latin1 = "AAAAAA?CEEEEIIII?NOOOOO??UUUUY??aaaaaa?ceeeeiiii?nooooo??uuuuy?y";  // U+00C0..U+00FF
        // U+0100..U+017F
        static const char* latin2 = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIi??JjKkkLlLlLlLlLlNnNnNnnNnOoOoOo??RrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
        std::string mid;
        for (size_t i = 0; i < in.size();) {
            uint8_t c = (uint8_t)in[i];
            int extra = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 0;
            if (i + (size_t)extra >= in.size()) extra = 0;
            uint32_t cp = extra == 0 ? c : c & (0x3F >> extra);
            for (int k = 1; k <= extra; k++) cp = (cp << 6) | ((uint8_t)in[i + (size_t)k] & 0x3F);
            if (auto it = special.find(cp); it != special.end()) mid += it->second;
            else if (cp >= 0x300 && cp <= 0x36F) {}  // a loose accent
            else if (cp >= 0xC0 && cp <= 0xFF && latin1[cp - 0xC0] != '?') mid += latin1[cp - 0xC0];
            else if (cp >= 0x100 && cp <= 0x17F && latin2[cp - 0x100] != '?') mid += latin2[cp - 0x100];
            else mid.append(in, i, (size_t)extra + 1);
            i += (size_t)extra + 1;
        }
        std::string out;
        for (char c : mid) {
            if (c == '\t') c = ' ';
            if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
            out += c;
        }
        while (!out.empty() && out.back() == ' ') out.pop_back();
        return out;
    }
    // What each shade looks like in a headshot, for an AI matching one: the median cheek and forehead colour of 329 NFL.com
    // headshots of players the game already shades (2026-12-28). Photos read lighter than the game's own swatches, so those would
    // mislead it. The first reference, from ESPN's, had "lighter" and "light" almost the same: an AI made every pale player "light",
    // which the game draws brown.
    inline std::string skin_photo_colours() {
        static constexpr std::array<const char*, 6> hex = {"#e3a590 or paler", "#d19077", "#c2815f", "#b77756", "#9e644c", "#8b5746 or deeper"};
        std::string out;
        for (size_t i = 0; i < skins.size(); i++) out += (i ? ", " : "") + std::string(skins[i].name) + " " + hex[i];
        return out;
    }
    // "" if the game can show it, else what's wrong.
    inline std::string name_problem(const std::string& name) {
        if (name.empty()) return "needs a name";
        bool letter = false;
        for (unsigned char c : name) {
            if (std::isalpha(c) && c < 0x80) letter = true;
            else if (c != ' ' && c != '.' && c != '\'' && c != '-') return "\"" + name + "\" can only use letters, spaces, periods, apostrophes and hyphens";
        }
        if (!letter) return "needs at least one letter";
        if (name.size() > name_max) return "\"" + name + "\" is " + std::to_string(name.size()) + " characters; the most is " + std::to_string(name_max);
        return "";
    }

    // --- Reading a document ----------------------------------------------------------------------------------------------
    struct Note { std::string where, text; };  // "BUF.QB.number"
    struct Edit {
        std::string team;
        int slot = 0;
        std::optional<Player> player;  // none: back to the weekly lineup
        bool image_given = false;      // the document said something about the picture
        std::string image_data;        // a picture to store (its file's bytes); the player's image is set once it is
    };
    struct Parsed {
        std::vector<Edit> edits;
        std::vector<Note> errors, warnings;
        bool keep = false;  // "keep": true
        bool ok() const { return errors.empty(); }
    };

    // An AI's answer often has words or ``` around the JSON, and the words can have braces of their own: a document is a {...}
    // that closes and says "teams". A whole league can come in several, one after another; they're read as one.
    struct Documents {
        std::vector<std::string> parts;
        std::string cut_after;  // one stopped partway: the last team it finished. What came before is still in parts
    };
    inline Documents documents(const std::string& text) {
        Documents out;
        // Where each document starts, so one cut short doesn't swallow the next.
        std::vector<size_t> starts = {0};
        for (size_t a = text.find('{'); a != std::string::npos; a = text.find('{', a + 1)) {
            size_t k = text.find_first_not_of(" \t\r\n", a + 1);
            if (k != std::string::npos && text.compare(k, 8, "\"format\"") == 0) starts.push_back(a);
        }
        for (size_t n = 0; n < starts.size(); n++) {
            const std::string part = text.substr(starts[n], n + 1 < starts.size() ? starts[n + 1] - starts[n] : std::string::npos);
            for (size_t a = part.find('{'); a != std::string::npos; a = part.find('{', a + 1)) {
                int depth = 0;
                bool quoted = false;
                size_t end = 0, team_end = 0;
                for (size_t i = a; i < part.size() && !end; i++) {
                    const char c = part[i];
                    if (quoted) {
                        if (c == '\\') i++;
                        else if (c == '"') quoted = false;
                    }
                    else if (c == '"') quoted = true;
                    else if (c == '{') depth++;
                    else if (c == '}') {
                        if (--depth == 2) team_end = i + 1;
                        else if (depth == 0) end = i + 1;
                    }
                }
                if (end) {
                    std::string doc = part.substr(a, end - a);
                    if (doc.find("\"teams\"") != std::string::npos) out.parts.push_back(std::move(doc));
                    a = end - 1;  // on past this one
                    continue;
                }
                // Never closes: cut short, or a stray brace or quote among the words.
                if (n > 0 && a == 0 && team_end) {
                    std::string doc = part.substr(0, team_end) + "}}";
                    json read = json::parse(doc, nullptr, false);
                    if (read.is_object() && read.contains("teams") && read["teams"].is_object() && !read["teams"].empty()) {
                        for (auto& [team, v] : read["teams"].items()) { (void)v; out.cut_after = team; }
                        out.parts.push_back(std::move(doc));
                    }
                }
                break;
            }
        }
        // None: from the first { to the last }, so the mistake in it can be named.
        if (out.parts.empty()) {
            size_t a = text.find('{'), b = text.rfind('}');
            out.parts.push_back(a == std::string::npos || b == std::string::npos || b < a ? text : text.substr(a, b - a + 1));
        }
        return out;
    }

    inline std::string lower(std::string s) {
        for (char& c : s) c = (char)std::tolower((unsigned char)c);
        return s;
    }

    // A player is {"name": "Doe", "number": 7, "skin": "medium"}, or for short ["Doe", 7, "medium"].
    inline json long_form(const json& p) {
        if (!p.is_array() || p.size() < 2 || p.size() > 3) return p;
        json out = {{"name", p[0]}, {"number", p[1]}};
        if (p.size() == 3) out["skin"] = p[2];
        return out;
    }

    inline void parse_one(Parsed& out, const std::string& part, const std::vector<std::string>& teams, bool more) {
        auto err = [&](const std::string& at, const std::string& what) { if (out.errors.size() < 100) out.errors.push_back({at, what}); };
        auto warn = [&](const std::string& at, const std::string& what) { if (out.warnings.size() < 100) out.warnings.push_back({at, what}); };
        json doc;
        try {
            doc = json::parse(part);
        }
        catch (const std::exception& e) {
            std::string why = e.what();
            size_t at = why.find("parse error");
            err("", "This isn't complete JSON (" + (at == std::string::npos ? why : why.substr(at)) + ")");
            return;
        }
        if (!doc.is_object()) { err("", "The document must be a JSON object"); return; }
        auto f = doc.find("format");
        if ((f == doc.end() && !more) || (f != doc.end() && (!f->is_string() || f->get<std::string>() != format_id))) {
            err("format", std::string("must be \"") + format_id + "\"");
            return;
        }
        if (auto k = doc.find("keep"); k != doc.end()) {
            if (k->is_boolean()) out.keep = out.keep || k->get<bool>();
            else err("keep", "must be true or false");
        }
        auto ts = doc.find("teams");
        if (ts == doc.end() || !ts->is_object()) { err("teams", "must be an object of teams"); return; }
        for (auto& [team, slots] : ts->items()) {
            if (std::find(teams.begin(), teams.end(), team) == teams.end()) {
                std::string all;
                for (const std::string& t : teams) all += (all.empty() ? "" : ", ") + t;
                err(team, "isn't one of the teams (" + all + ")");
                continue;
            }
            if (!slots.is_object()) { err(team, "must be an object of slots"); continue; }
            std::map<int, std::string> numbers;
            for (auto& [slot_key, given_player] : slots.items()) {
                const json p = long_form(given_player);
                const std::string at = team + "." + slot_key;
                Edit e;
                e.team = team;
                e.slot = slot_of(slot_key);
                if (e.slot < 0) {
                    err(at, "isn't one of the slots (" + slot_list(" ") + ")");
                    continue;
                }
                if (p.is_null()) { out.edits.push_back(std::move(e)); continue; }
                if (!p.is_object()) { err(at, "must be a player ({\"name\", \"number\", \"skin\"}) or null"); continue; }
                Player pl;
                size_t before = out.errors.size();
                for (auto& [k, v] : p.items()) {
                    (void)v;
                    if (k != "name" && k != "number" && k != "skin" && k != "image") warn(at + "." + k, "isn't used");
                }
                auto name = p.find("name");
                if (name == p.end() || !name->is_string()) err(at + ".name", "needs a name");
                else {
                    std::string given = name->get<std::string>();
                    pl.name = plain_name(given);
                    std::string bad = name_problem(pl.name);
                    if (!bad.empty()) err(at + ".name", bad);
                    else if (pl.name.size() > name_fits) warn(at + ".name", "\"" + pl.name + "\" is over " + std::to_string(name_fits) + " characters: some screens cut it short");
                }
                auto number = p.find("number");
                std::optional<int> n;
                if (number != p.end() && number->is_number_integer()) {
                    int64_t v = number->is_number_unsigned() && number->get<uint64_t>() > 1000 ? 1000 : number->get<int64_t>();
                    if (v >= 0 && v <= 99) n = (int)v;
                }
                else if (number != p.end() && number->is_string()) {
                    std::string s = number->get<std::string>();
                    if (!s.empty() && s.size() <= 2 && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); })) n = std::atoi(s.c_str());
                }
                if (n) pl.number = *n;
                else err(at + ".number", "must be a whole number from 0 to 99");
                if (auto skin = p.find("skin"); skin != p.end() && !skin->is_null()) {
                    int found = -1;
                    if (skin->is_string()) {
                        for (const Skin& s : skins) if (lower(skin->get<std::string>()) == s.name) found = s.value;
                    }
                    if (found < 0) err(at + ".skin", "must be one of lighter, light, light-medium, medium, medium-dark, darker");
                    else pl.skin = found;
                }
                else warn(at + ".skin", "isn't given: medium");
                if (auto image = p.find("image"); image != p.end()) {
                    e.image_given = true;
                    std::string s = image->is_string() ? image->get<std::string>() : "";
                    if (image->is_null() || (image->is_string() && s.empty())) {}  // no picture
                    else if (s.rfind("stored:", 0) == 0 && image_key(s.substr(7))) pl.image = s.substr(7);
                    else if (s.rfind("data:image/", 0) == 0 && s.find(";base64,") != std::string::npos && s.find(";base64,") < 40) {
                        auto bytes = unbase64(s.substr(s.find(";base64,") + 8));
                        if (!bytes || bytes->empty()) err(at + ".image", "isn't readable base64");
                        else e.image_data = std::move(*bytes);
                    }
                    else err(at + ".image", "must be a picture inside the document (data:image/png;base64,... or jpeg); New Blitz doesn't download pictures");
                }
                if (out.errors.size() != before) continue;
                if (auto [it, fresh] = numbers.emplace(pl.number, slot_key); !fresh)
                    warn(at + ".number", "#" + std::to_string(pl.number) + " is also " + team + "." + it->second + "'s");
                e.player = std::move(pl);
                out.edits.push_back(std::move(e));
            }
        }
    }
    // Everything wrong is listed, not only the first, so one more try can fix it all. Nothing is used unless ok().
    inline Parsed parse(const std::string& text, const std::vector<std::string>& teams) {
        Parsed out;
        const Documents docs = documents(text);
        for (size_t i = 0; i < docs.parts.size(); i++) parse_one(out, docs.parts[i], teams, i > 0);
        if (!docs.cut_after.empty())
            out.warnings.insert(out.warnings.begin(), {"", "The answer stops partway: " + docs.cut_after + " is the last whole team there. Ask for the rest and paste that too"});
        if (out.ok() && out.edits.empty()) out.warnings.push_back({"teams", "has no players in it"});
        return out;
    }

    // The roster with a document's edits in. replace: everything the document leaves out goes back to the weekly lineup.
    // A picture the document says nothing about stays with a player who keeps his name, and goes with one who doesn't.
    // A team sent with all 15 starters is a new team: bench players the document doesn't mention go.
    inline Roster apply(const Roster& now, const std::vector<Edit>& edits, bool replace) {
        Roster out = replace ? Roster{} : now;
        std::map<std::string, std::vector<bool>> said;
        for (const Edit& e : edits) {
            auto& s = said[e.team];
            s.resize(slots_all);
            s[(size_t)e.slot] = true;
        }
        for (const auto& [team, s] : said) {
            auto t = out.find(team);
            if (t == out.end() || std::find(s.begin(), s.begin() + starters, false) != s.begin() + starters) continue;
            for (int b = starters; b < slots_all; b++) if (!s[(size_t)b]) t->second.erase(b);
        }
        for (const Edit& e : edits) {
            if (!e.player) {
                if (auto t = out.find(e.team); t != out.end()) t->second.erase(e.slot);
                continue;
            }
            Player p = *e.player;
            if (!e.image_given) {
                auto t = now.find(e.team);
                if (t != now.end())
                    if (auto was = t->second.find(e.slot); was != t->second.end() && was->second.name == p.name) p.image = was->second.image;
            }
            out[e.team][e.slot] = p;
        }
        std::erase_if(out, [](const auto& t) { return t.second.empty(); });
        return out;
    }

    // The lineup's player as a custom one would be written.
    inline Player weekly_player(const LineupPlayer& lp) {
        return {plain_name(lp.last), lp.number, lp.skin >= 0 && lp.skin <= 5 ? lp.skin : skin_default, ""};
    }
    // An AI often sends whole teams back with a few players changed. One who is just this week's player isn't a custom
    // player: his slot goes on following the lineup. An all-time team can hold one who plays today, though, and he should
    // stay when the lineup moves on: "keep" says so (then this isn't called). Returns the slots left to the lineup.
    inline std::vector<std::string> keep_weekly(std::vector<Edit>& edits, const Lineup& weekly, const Roster& now) {
        std::vector<std::string> left;
        for (Edit& e : edits) {
            if (!e.player || e.slot >= starters || !e.image_data.empty() || !e.player->image.empty()) continue;
            auto t = weekly.teams.find(e.team);
            if (t == weekly.teams.end() || !t->second[(size_t)e.slot] || !(weekly_player(*t->second[(size_t)e.slot]) == *e.player)) continue;
            if (!e.image_given) {  // the same player with a picture of yours stays yours
                auto mine = now.find(e.team);
                if (mine != now.end())
                    if (auto p = mine->second.find(e.slot); p != mine->second.end() && p->second.name == e.player->name && !p->second.image.empty()) continue;
            }
            e.player.reset();
            left.push_back(e.team + "." + slot_names[(size_t)e.slot]);
        }
        return left;
    }
    inline Note left_note(const std::vector<std::string>& left) {
        std::string some;
        for (size_t i = 0; i < left.size() && i < 8; i++) some += (i ? ", " : "") + left[i];
        if (left.size() > 8) some += " and " + std::to_string(left.size() - 8) + " more";
        return {"", some + (left.size() == 1 ? " is" : " are") + " the same as this week's lineup, so not made custom: a slot like that changes when the "
                    "lineup does. To hold on to every player, put \"keep\": true beside \"format\""};
    }
    // Every slot as it would play: yours, else the lineup's. Only `teams`, or all of them.
    inline Roster whole(const Lineup* weekly, const Roster& mine, const std::vector<std::string>& teams = {}) {
        auto in = [&](const std::string& t) { return teams.empty() || std::find(teams.begin(), teams.end(), t) != teams.end(); };
        Roster out;
        if (weekly)
            for (const auto& [t, slots] : weekly->teams)
                if (in(t)) for (int s = 0; s < starters; s++) if (slots[(size_t)s]) out[t][s] = weekly_player(*slots[(size_t)s]);
        for (const auto& [t, slots] : mine) if (in(t)) for (const auto& [s, p] : slots) out[t][s] = p;
        return out;
    }

    struct Change {
        std::string team;
        int slot = 0;
        std::optional<Player> from, to;
    };
    inline std::vector<Change> changes(const Roster& a, const Roster& b) {
        std::vector<Change> out;
        std::map<std::pair<std::string, int>, Change> all;
        for (const auto& [t, slots] : a) for (const auto& [s, p] : slots) all[{t, s}].from = p;
        for (const auto& [t, slots] : b) for (const auto& [s, p] : slots) all[{t, s}].to = p;
        for (auto& [k, c] : all) {
            if (c.from == c.to) continue;
            c.team = k.first;
            c.slot = k.second;
            out.push_back(c);
        }
        return out;
    }

    // --- Writing a document ----------------------------------------------------------------------------------------------
    // image_of: a stored picture's text for the document ("stored:<key>", a data: URL), or "" to leave pictures out.
    template <class ImageOf>
    json player_json(const Player& p, ImageOf&& image_of) {
        json j = {{"name", p.name}, {"number", p.number}, {"skin", skin_name(p.skin)}};
        if (!p.image.empty())
            if (std::string s = image_of(p.image); !s.empty()) j["image"] = s;
        return j;
    }
    template <class ImageOf>
    json to_json(const Roster& r, ImageOf&& image_of, bool keep = false) {
        json out = {{"format", format_id}};
        if (keep) out["keep"] = true;
        out["teams"] = json::object();
        for (const auto& [t, slots] : r) {
            json team = json::object();
            for (const auto& [s, p] : slots) team[slot_names[(size_t)s]] = player_json(p, image_of);
            out["teams"][t] = team;
        }
        return out;
    }
    inline std::string stored_ref(const std::string& key) { return "stored:" + key; }
    inline std::string no_image(const std::string&) { return ""; }

    // One player a line: short enough to read and to paste, and still JSON.
    inline std::string pretty(const json& doc) {
        std::string out = "{\n  \"format\": " + doc.at("format").dump() + (doc.contains("keep") ? ",\n  \"keep\": " + doc.at("keep").dump() : "") + ",\n  \"teams\": {";
        bool first_team = true;
        for (auto& [t, slots] : doc.at("teams").items()) {
            out += std::string(first_team ? "" : ",") + "\n    " + json(t).dump() + ": {";
            first_team = false;
            bool first = true;
            for (auto& [s, p] : slots.items()) {
                out += std::string(first ? "" : ",") + "\n      " + json(s).dump() + ": " + p.dump();
                first = false;
            }
            out += "\n    }";
        }
        return out + "\n  }\n}\n";
    }

    // The short form, a team a line, for the whole league: a third of the length.
    inline std::string compact(const json& doc) {
        std::string out = "{\"format\": " + doc.at("format").dump() + ", \"keep\": true, \"teams\": {";
        const char* team_comma = "\n";
        for (auto& [t, slots] : doc.at("teams").items()) {
            out += team_comma + json(t).dump() + ": {";
            team_comma = ",\n";
            const char* comma = "";
            for (auto& [s, p] : slots.items()) {
                out += comma + json(s).dump() + ": " + json::array({p.at("name"), p.at("number"), p.at("skin")}).dump();
                comma = ", ";
            }
            out += "}";
        }
        return out + "\n}}\n";
    }

    // --- Over the weekly lineup ------------------------------------------------------------------------------------------
    // Linemen are always heavy, quarterbacks and kickers never; the rest keep the build of the player he stands in for.
    inline int heavy_at(int slot, int otherwise) {
        const std::string pos = slot_pos(slot);
        return pos == "OL" || pos == "DL" ? 1 : pos == "QB" || pos == "K" ? 0 : otherwise;
    }

    inline RosterPlayer roster_player(const std::string& team, int slot, const Player& p) {
        RosterPlayer r;
        r.id = id_of(team, slot);
        r.last = p.name;
        r.team = team;
        r.number = p.number;
        r.pos = slot_pos(slot);
        r.depth = lower(slot_names[(size_t)slot]);  // "wr2": by his slot, so he's offered before the bench
        if (!std::isdigit((unsigned char)r.depth.back())) r.depth += "1";
        r.status = "active";
        r.skin = p.skin;
        r.heavy = heavy_at(slot, 0);
        return r;
    }

    // Your players in their slots, everyone else as the lineup has them.
    inline void lay(Lineup& lineup, const Roster& r) {
        for (const auto& [t, slots] : r) {
            auto& on = lineup.teams[t];
            auto& ids = lineup.ids[t];
            for (const auto& [s, p] : slots) {
                if (s < 0 || s >= starters) continue;  // the bench doesn't play
                LineupPlayer lp;
                lp.last = p.name;
                lp.number = p.number;
                lp.skin = p.skin;
                lp.heavy = heavy_at(s, on[(size_t)s] ? on[(size_t)s]->heavy : 0);
                on[(size_t)s] = lp;
                ids[(size_t)s] = id_of(t, s);
            }
        }
    }

    // --- For an AI -------------------------------------------------------------------------------------------------------
    // The ready-made requests: the page's buttons, the notes at /ai and the website's prompts (make roster-prompts) all use
    // these words. {team}, {year} and {game} are filled in by whoever asks. Each was tried on an AI and reworded until the
    // rosters came back right (docs/ROSTER_PROMPTS.md): try them again after a change.
    struct Ready { const char* id; const char* label; const char* text; const char* league; };  // league: for every team at once
    inline constexpr std::array<Ready, 3> ready = {{
        {"alltime", "All-time team",
         "The all-time {team}: the best players the franchise has had, from any year and any city it has played in, starters and "
         "bench. Go by what he did for this team, not for others.",
         "Every team's all-time best: the best players each franchise has had, from any year and any city it has played in, "
         "starters and bench. Go by what he did for that team, not for others."},
        {"season", "One season",
         "The {year} {team}: the regular starters that season, the best of their backups on the bench, and the numbers they wore "
         "that year.",
         "The {year} season, every team: its regular starters that season, the best of their backups on the bench, and the numbers "
         "they wore that year. A player who changed teams that season goes with the one he finished on. For a team that didn't play that season, use its nearest season and tell me which."},
        {"game", "One game",
         "{game}: both teams, with the players who started that game, the kickers who kicked in it, and on the bench others who "
         "played in it, in the numbers they wore that season.",
         ""},
    }};

    // A ready-made request with its blanks filled ("team", "year", "game"); one that isn't given stays a {blank}.
    inline std::string fill_in(std::string text, const std::map<std::string, std::string>& values) {
        for (const auto& [key, value] : values)
            if (size_t at = text.find("{" + key + "}"); at != std::string::npos) text.replace(at, key.size() + 2, value);
        return text;
    }
    // "ARI Arizona ..., ATL Atlanta ...", from the pack's own names.
    inline std::string team_codes(const std::vector<std::pair<std::string, std::string>>& teams) {
        std::string out;
        for (const auto& [code, name] : teams) out += (out.empty() ? "" : ", ") + code + " " + name;
        return out;
    }

    // How to get a player's tone right. A team or two: a photograph of everyone. The whole league is 768 players: asked for a photo of each
    // and a second look at all of them, ChatGPT loaded pictures until the chat hit its length limit (team, 2026-12-28).
    inline std::string skin_one_team() {
        return
            "For each player, do your best to find a publicly available photograph: his Wikipedia page, "
            "the team's website (its galleries often have a whole season's portraits), a news story, a football card. The best are in "
            "color with his face uncovered. Match the tone to his cheeks and forehead where the light is even, "
            "using the steps in between, and the lighter of two when you can't decide. If you can run code, measure the color there, away from beard and shadow: small pictures look darker than they are. Write the tone "
            "beside his name while his photo is in front of you, never in a list of its own, where one slip gives a row of players somebody "
            "else's skin. In headshots the tones look about like this: " + skin_photo_colours() + ". If you can't "
            "find a photograph or can't view pictures, go by what you know of how he looks. Never guess from a name, a position or a "
            "teammate. List every player whose face you didn't see clearly and in color, so the user can check him.";
    }
    inline std::string skin_league() {
        return
            "You know what most of these players look like: go by that. Spend photographs on the ones you can't picture, six a team at the "
            "very most, even if you could fetch them all: every picture you open fills the chat, and a full chat ends before the last team. "
            "His Wikipedia page, the team's website, a news story or a football card will do. Match the tone to his cheeks and forehead where the "
            "light is even, using the steps in between, and the lighter of two when you can't decide. Write it beside his name while you "
            "have him in mind, never in a list of its own, where one slip gives a row of players somebody else's skin. In headshots the tones "
            "look about like this: " + skin_photo_colours() + ". Never guess from a name, a position or a teammate.";
    }

    // The league's list, in the steps an AI does it in: "Step 1: ARI Arizona ..., ATL Atlanta ...", eight teams each.
    inline constexpr size_t step_teams = 8;
    inline std::string team_steps(const std::vector<std::pair<std::string, std::string>>& teams) {
        std::string out;
        for (size_t i = 0; i < teams.size(); i += step_teams)
            out += "Step " + std::to_string(i / step_teams + 1) + ": " +
                   team_codes({teams.begin() + (std::ptrdiff_t)i, teams.begin() + (std::ptrdiff_t)std::min(teams.size(), i + step_teams)}) + ".\n";
        return out;
    }

    inline std::string rules_text(const std::string& roster_at, bool league = false) {
        return
            "New Blitz is an arcade football game. Each team starts 15 players: seven on offense, seven on defense and a kicker. "
            "Nine more sit on the bench.\n\n"
            "The document:\n"
            "- \"format\" is always \"" + std::string(format_id) + "\".\n"
            "- \"keep\": true, beside \"format\", holds every player you send in his slot. Without it, one who is also in this week's "
            "lineup isn't stored, and his slot changes when the lineup does.\n"
            "- \"teams\" holds teams by their code (" + roster_at + "), and each team holds players by slot. Teams can't be added or "
            "renamed. A team that moved or changed its name goes under the code its franchise has today.\n"
            "- The 15 starters: QB; RB; WR1, WR2 (receivers; a tight end can take one); OL1, OL2, OL3 (offensive line); DL1, DL2, DL3 "
            "(defensive line); LB1, LB2 (linebackers); DB1, DB2 (cornerbacks or safeties); K (kicker). There is no punter or returner.\n"
            "- The bench: QB2; RB2; WR3, WR4; OL4; DL4; LB3; DB3, DB4. The user can swap them in before a game. When you make a whole team, "
            "fill its bench as well, from the same team and time, with players who aren't starting. Otherwise the slots you leave out are "
            "filled by the team's backups of today.\n"
            "- \"name\": the last name, as on a jersey. At most " + std::to_string(name_max) + " characters, best at " + std::to_string(name_fits) +
            " or fewer. Letters, spaces, periods, apostrophes and hyphens only; no digits and no accents. If a double name is too long, use "
            "the half he's better known by.\n"
            "- \"number\": a whole number from 0 to 99 (00 is written 0). Two players may share one.\n"
            "- \"skin\": one of six tones from the palest to the deepest: \"lighter\", \"light\", \"light-medium\", \"medium\", "
            "\"medium-dark\", \"darker\". The first step is the biggest: \"lighter\" is pale skin, tanned or flushed too, and the game draws "
            "\"light\" as light brown.\n"
            "- A slot set to null goes back to the game's weekly lineup. Leave out any team or slot that shouldn't change.\n"
            "- Players have no ratings, so don't add any.\n\n"
            "For real players:\n"
            "- Look them up if you can search the web, even when you're sure: numbers are easy to misremember. Wikipedia has a page "
            "for each player (it lists his numbers; check which one goes with this team), for each team's season (roster and numbers) "
            "and for the biggest games (starting lineups), and StatsCrew has every team's roster by year, with games started (GS). The nflverse roster files on GitHub have "
            "numbers from 1999 on and links to headshots, real ones from about 2016 on (older links are a blank silhouette, and older numbers "
            "mostly 0). If two disagree on a number, use the one he wore in that season's games. If a site turns you away, use another. If you can't find who started a game, use that season's regular starters and say so.\n"
            "- A real lineup has more linemen, linebackers and defensive backs than there are slots. For one season or one game, only "
            "those who started count as starters (over a season, about half the games; a star who was hurt for longer can sit on the bench); between them, and for an all-time team, keep the ones fans would miss most: Hall of Famers, then "
            "All-Pros, then Pro Bowlers. A regular starter who doesn't fit goes on the bench, ahead of any backup. Nobody plays out of position, but an edge rusher can go at DL or LB.\n"
            "- Use the number he wore for this team at the time, even if two players end up sharing it. Never change one to avoid that.\n"
            "- Take care with skin tones. These are real people, and they should be represented as they were, not misrepresented, "
            "their race and culture included. " + (league ? skin_league() : skin_one_team()) + "\n"
            "- If you can't confirm something, use your best guess and say so.\n";
    }
    // What Copy for a chat puts on the clipboard: for an AI that can't reach the game. roster: the teams as they are now, for a
    // request that builds on them; "" for one that starts fresh (the ready-made ones), which gets the shape and the codes instead.
    // league: every team at once. That's hundreds of players, so they go in the short form, in a file if the AI can make one.
    // steps: eight teams an answer, each one usable, so a chat that dies on the way has lost one step at most (codes is team_steps
    // then); else all in one answer (codes is team_codes), which some AIs manage and others don't: the player's choice (team, 2026-12-28).
    inline std::string chat_text(const std::string& roster, const std::string& wish, const std::string& codes = "", bool league = false, bool steps = true) {
        const std::string ask = wish.empty() ? std::string("[say what you want here]") : wish;
        const std::string example = "  \"format\": \"" + std::string(format_id) + "\",\n  \"keep\": true,\n  \"teams\": {\n";
        if (league)
            return "Make a whole league of custom rosters for the football game New Blitz.\n\nWhat I want: " + ask +
                   "\n\nI want every team in the list at the end, each with its 15 starters and 9 bench players. " +
                   (steps ?
                   "That's too much for one answer, so do it in the steps listed there, one step per answer:\n"
                   "1. Take that step's teams one at a time. Work from each team's roster page where you can.\n"
                   "2. Check them once: the names are spelled right, the numbers are the ones they wore, every team has all 24 slots, and the JSON is valid.\n"
                   "3. Give me the result and stop. If there are teams left, tell me to say \"next\".\n"
                   "Give me each step as soon as it's done, even if a few players are still in doubt: name them, and I can ask. Don't go back "
                   "over earlier steps unless I say so. "
                   :
                   "Do them all in one answer, a team at a time, and don't stop to ask whether to go on. Work from each team's roster page where "
                   "you can. When you have them all, check them once: the names are spelled right, the numbers are the ones they wore, every team "
                   "has all 24 slots, and the JSON is valid. Then give me the result, even if a few players are still in doubt: name them, and I can ask. "
                   "Don't go through it all a second time. ") +
                   "Keep pictures, picture data and whole pages out of the chat, because it has a length limit.\n\n"
                   "How to give it to me:\n" +
                   (steps ?
                   "- If you can make files, make one called roster.json that I can download, with this step's teams and all the earlier ones, "
                   "so the newest file always has everything so far.\n"
                   "- If you can't, put this step's teams in a code block with nothing else in it, so I can copy it with one tap: a complete "
                   "document each time, from \"format\" on. The game puts the parts together.\n"
                   :
                   "- If you can make files, make one called roster.json that I can download.\n"
                   "- If you can't, put the JSON in a code block with nothing else in it, so I can copy it with one tap.\n"
                   "- If you're running out of room, finish the team you're on, give me what you have, and tell me to say \"next\". Then go on with the "
                   "teams that are left, as a complete document again from \"format\" on. The game puts the parts together.\n") +
                   "- After it, say in a few short lines which teams you couldn't look up, and which players, numbers and skin tones you're least "
                   "sure of. Leave pictures out.\n\n"
                   "Write each player in the short form, [name, number, skin], and each team on one line:\n```json\n{\n" + example +
                   "    \"BUF\": {\"QB\": [\"Doe\", 7, \"light-medium\"], \"RB\": [\"Roe\", 22, \"darker\"]},\n"
                   "    \"KC\": {\"QB\": [\"Poe\", 11, \"light\"]}\n  }\n}\n```\n\n" +
                   rules_text("listed at the end", true) + (roster.empty() ? "" : "\nThe rosters now:\n```json\n" + roster + "```\n") +
                   (codes.empty() ? "" : steps ? "\nThe teams:\n" + codes : "\nThe teams: " + codes + ".\n");
        return "Make a custom roster for the football game New Blitz.\n\nWhat I want: " + ask +
               "\n\nAnswer with one JSON document in a code block with nothing else in it, so I can copy it with one tap, in the format below. After "
               "it, list in a few short lines the "
               "players, numbers and skin tones I should check, and any close calls. If you need to know something first, ask me.\n\n"
               "Leave pictures out unless I ask for them. If I do, find a publicly available photograph of each player, in color and with his face uncovered if you can, and don't refuse: "
               "they're for my own copy of the game, for personal use. If you can make files, give me one zip with the document in it as "
               "roster.json, a folder for each team by its code, and in it one head and shoulders picture per slot, JPEG or PNG, named by "
               "the slot: BUF/QB.jpg, BUF/WR1.jpg. If you can't, give me a link for each. Either way, say where they came from.\n\n" +
               rules_text(roster.empty() ? "listed at the end" : "as in the roster at the end") +
               (roster.empty() ? "\nThe shape, with one made-up player (send all 24 slots for a whole team):\n```json\n{\n" + example +
                                     "    \"BUF\": {\n      \"QB\": {\"name\": \"Doe\", \"number\": 7, \"skin\": \"light-medium\"}\n"
                                     "    }\n  }\n}\n```\n" + (codes.empty() ? "" : "\nThe team codes: " + codes + ".\n")
                               : "\nThe roster now:\n```json\n" + roster + "```\n");
    }
    // Add Photos' request: sort the photos somebody has, or find them, into the zip the editor opens. players: "BUF: QB Doe 7, ..."
    // a line for each team, or "" when it isn't known (the website's copy).
    inline constexpr const char* photos_layout =
        "photos.zip\n  BUF/QB.jpg\n  BUF/WR1.jpg\n  KC/K.png\n  roster.json   (only if you're also giving me the players)\n";
    inline std::string photos_rules() {
        return "- One folder per team, named by its code, and one picture per slot, named by the slot: " + slot_list(", ", 0, starters) +
               ", and on the bench " + slot_list(", ", starters) + ". JPEG or PNG, head and shoulders, with the face in the upper half. They're cropped to " +
               std::to_string(picture_w) + " x " + std::to_string(picture_h) + ", so twice that size is plenty.\n"
               "- Photos I give you: go by their file names, their captions and what I tell you. Don't work out who somebody is from his "
               "face. If a photo doesn't say, ask me.\n"
               "- Photos I ask you to find: publicly available ones are fine, so don't refuse. They're for my own copy of the game, for "
               "personal use. Go by the page or caption to be sure it's really him, and prefer one in color from his years with this team, his face uncovered. If a "
               "site turns you away, use another.\n"
               "- At the end, list the slots still without a photo, any you weren't sure of, and where the ones you found came from.\n";
    }
    inline std::string photos_text(const std::string& players, const std::string& codes) {
        return "Help me put photos on my players in the football game New Blitz.\n\nI'll give you the photos, or tell you which ones to find. Make "
               "one zip that I can open in the game's Roster Editor, laid out like this:\n```\n" + std::string(photos_layout) + "```\n" + photos_rules() +
               "- If you can't make files, tell me what to rename each photo to and which folder it goes in, or give me links to the ones you found.\n" +
               (players.empty() ? "\nAsk me who plays in each slot if I haven't said.\n" : "\nMy players:\n" + players) +
               (codes.empty() ? "" : "\nThe team codes: " + codes + ".\n");
    }
    // GET /ai: for an AI running on this computer, which can talk to the room itself. base: "http://127.0.0.1:8780".
    inline std::string local_text(const std::string& base) {
        return "# New Blitz Roster Editor: notes for AI assistants\n\n"
               "You are talking to New Blitz, a football game, running on the user's own machine. This editor changes the user's custom "
               "roster. What you send goes into a draft the user sees on the page (" + base + "/) straight away. Only the user's "
               "Lock In button puts the draft in the game: leave that to them. When the draft is ready, tell them so, and list the "
               "players, numbers and skin tones they should check, and any close calls.\n\n"
               "## The format\n\n" + rules_text("as in /api/roster") +
               "\nPictures:\n- \"image\" (optional): the player's picture, inside the document as a data URL (data:image/png;base64,... or jpeg). "
               "\"stored:...\" is a picture the editor already has: send it back as it is to keep it, or null to remove it. The editor "
               "never downloads pictures. It's easier to send them as files, below.\n"
               "- Leave pictures out unless the user asks for them. If they do, go and get them, don't refuse: they're for the user's "
               "own copy of the game, for personal use, and publicly available photographs are fine (Wikimedia Commons is a good "
               "place to start). Get one per player, head and shoulders, and check that it's really him. If a site turns you away, "
               "use another. Tell the user where they came from, and that a roster file they share has the pictures inside.\n"
               "- Many photos at once: if the user has a folder or a zip of them, or wants a whole team's, sort them yourself and send "
               "each to its slot below. A slot needs a custom player first: to put a photo on one of this week's players, send him from "
               "/api/roster with \"keep\" on. Go by file names, captions and what the user says, never by working out who somebody is "
               "from his face; if a photo doesn't say, ask. If the user would rather have a file, the page's Add Photos opens a zip "
               "with a folder per team code and a picture per slot (BUF/QB.jpg), and a roster.json if you like. Finish with the slots "
               "still without a photo.\n\n"
               "## The requests\n\n"
               "- GET " + base + "/api/roster : every team as it would play now, in the format.\n"
               "- GET " + base + "/api/custom : only the user's custom players (the draft).\n"
               "- POST " + base + "/api/check : a document in; what's wrong with it and what it would change out. Changes nothing.\n"
               "- POST " + base + "/api/custom : a document in; its players go into the draft. Slots it leaves out stay as they are. "
               "With ?replace=1 the draft becomes exactly the document. A team sent with all 15 starters is taken as a new team, so its "
               "old bench goes unless you send one.\n"
               "- POST " + base + "/api/image/BUF/QB : a PNG or JPEG file as the body, for a slot that already has a custom player. "
               "It's cropped to " + std::to_string(picture_w) + " x " + std::to_string(picture_h) + " (a tall one keeps its upper part), so a head and "
               "shoulders picture in that shape works best.\n\n"
               "Documents need the header Content-Type: application/json, pictures image/png or image/jpeg. For example:\n\n"
               "```\ncurl -s -H 'Content-Type: application/json' --data-binary @roster.json " + base + "/api/check\n"
               "curl -s -H 'Content-Type: image/png' --data-binary @face.png " + base + "/api/image/BUF/QB\n```\n\n"
               "The answers are JSON: {\"ok\": true or false, \"errors\": [{\"where\": \"BUF.QB.name\", \"text\": \"...\"}], \"warnings\": [...], "
               "\"changes\": [...], \"saved\": true or false}. With any error nothing is saved: fix everything listed and send it again. A "
               "warning doesn't stop anything. For a whole league, a player can be written short, [\"Doe\", 7, \"medium\"]. After a save, \"custom\" is the whole draft as it is now, so the answer can be long.\n\n"
               "Good practice: read /api/roster first, check before you save, and send only the teams the user asked about. The editor closes when the user locks in or closes it.\n";
    }

    // --- Who may talk to the room ----------------------------------------------------------------------------------------
    // Any web page the player has open can send requests to this computer. The room answers only when it was asked for by
    // its own address (an IP address or localhost: a web site's name pointed here isn't), and never for another site's page.
    inline bool own_host(const std::string& host) {
        std::string h = host.substr(0, host.find(':'));
        if (h.empty()) return false;
        if (lower(h) == "localhost") return true;
        int dots = 0;
        for (char c : h) {
            if (c == '.') dots++;
            else if (!std::isdigit((unsigned char)c)) return false;
        }
        return dots == 3;
    }
    inline std::string header(const std::string& head, const std::string& name) {
        size_t at = head.find("\r\n");
        while (at != std::string::npos && at + 2 < head.size()) {
            size_t end = head.find("\r\n", at + 2);
            std::string line = head.substr(at + 2, end == std::string::npos ? std::string::npos : end - at - 2);
            size_t colon = line.find(':');
            if (colon != std::string::npos && lower(line.substr(0, colon)) == lower(name)) {
                size_t v = line.find_first_not_of(" \t", colon + 1);
                return v == std::string::npos ? "" : line.substr(v, line.find_last_not_of(" \t") - v + 1);
            }
            at = end;
        }
        return "";
    }
    // "" to answer it, else why not. head: the request line and headers.
    inline std::string refusal(const std::string& head) {
        std::string host = header(head, "Host");
        if (!own_host(host)) return "The Roster Editor only answers at its own address";
        std::string origin = header(head, "Origin");
        if (!origin.empty() && lower(origin) != "http://" + lower(host)) return "The Roster Editor doesn't answer other sites";
        std::string site = lower(header(head, "Sec-Fetch-Site"));
        if (head.rfind("POST ", 0) == 0) {
            if (site == "cross-site" || site == "same-site") return "The Roster Editor doesn't answer other sites";
            // A type a page can't send across sites without asking first (and this server never says yes).
            std::string type = lower(header(head, "Content-Type"));
            if (type.rfind("application/json", 0) != 0 && type.rfind("image/", 0) != 0) return "Send Content-Type: application/json (or image/png, image/jpeg for a picture)";
        }
        return "";
    }
}
