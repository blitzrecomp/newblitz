// Content packs for the 2026 flavour ("blitz-pack/2"; docs/BLITZ2026.md, packs/README.md).
//
// team+ keeps everything about a team in one 0x220-byte block in ovl_b's data (32 used, up to 60):
// 16 player records, uniform/logo/endzone asset indices, CPU play lists, CPU skill, ratings and
// names. The only per-team data outside the blocks is the uniform-clash bit matrix. Like the
// Classic loader, packs are applied right after every ovl_b DMA (hook at dma_read 0x80001748);
// ovl_b's copier later hands the chosen teams to gameplay.
//
// Teams are identified by franchise (from the nickname in the loaded ROM: "Raiders" is LV whether
// the ROM says Oakland or Las Vegas), so a pack works on team+ itself or on a community update
// built on it. A pack can also set the menu order: blocks are permuted whole and the clash matrix
// with them, so every per-team setting stays with its franchise.
#if BLITZ_MODERN
#include "../main/platform_compat.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "json/json.hpp"

#include "recomp.h"
#include "librecomp/game.hpp"
#include "util/file.h"
#include "season_data.h"
#include "season_pak.h"
#include "rosters_live.h"
#include "custom_store.h"
#include "team_store.h"
#include "league_sets.h"
#include "league_rules.h"
#include "playoff_bracket.h"
#include "uv_overrides.h"
#include "blitz_soft_reset.h"
namespace blitz {
    std::map<int, LineupPlayer> crew_players(const std::string& franchise);  // crew.cpp: the saved crew, slot by slot
}

namespace blitz {
    void post_notice(const std::string& msg);  // notices.cpp
    bool art_active();                          // art_dropin.cpp
    int announcer_vs_pause(const std::string& bank);  // art_dropin.cpp
    const std::vector<uint8_t>* art_assets_of(const std::string& franchise);  // art_dropin.cpp
    bool advanced_mode();                       // adv_mode.cpp
    bool rom_rebranded();                       // art_dropin.cpp
    uint32_t rosters_setting();                 // season_settings.cpp: 0 Auto, 1 Blitz 2026, 2 the ROM's own
    std::string rosters_pack_id();              // season_settings.cpp: League's pack id ("" the NFL)
    bool league_selected();                     // season_settings.cpp
    std::string league_id();                    // season_settings.cpp
    bool league_lineup_current();               // season_settings.cpp: League Lineups says Current (not 2026 opening day)
    std::string league_title(const std::string& id);  // season_settings.cpp: "CFL 2026", NFL 2026 for ""
    void league_menu_notice(const std::string& title, const std::string& modes);  // season_settings.cpp
    void league_notice(const std::string& header, const std::string& msg);       // season_settings.cpp: our modal
    void adv_on_ovl_b(uint8_t* rdram, const std::vector<std::string>& franchise_of_slot);  // adv_season.cpp
    void adv_playoffs_menu_words(uint8_t* rdram);  // adv_engine.cpp
    bool playoffs_only_mode();                     // adv_mode.cpp
    bool fs_register_file(const std::string& name, std::vector<uint8_t> data);  // art_dropin.cpp: added game files
    int32_t fs_file_index(const std::string& name);
    uint32_t fs_ram_count(uint8_t* rdram);
    void s32_on_ovl_b(uint8_t* rdram, const std::vector<std::string>& franchise_of_slot);  // season32.cpp
    int team_of_slot(int slot);                 // below: the store's team in a game slot
    void uniform_coming_sets(uint8_t* rdram, std::string coming[2]);  // uniform_picker.cpp: the sets the kickoff will pick
}

namespace {
    using json = nlohmann::json;

    constexpr uint32_t block_base = 0x80330C9C, block_size = 0x220, max_blocks = 60;
    constexpr uint32_t clash_matrix = 0x8032D5E0, clash_row = 16;
    constexpr uint32_t ovl_b_rom_end = 0x129A90, ovl_b_ram_end = 0x8033B5B0;

    // Block layout (docs/BLITZ2026.md).
    constexpr uint32_t player_size = 0x18, players_per_team = 16;
    constexpr uint32_t p_scale = 0x0, p_heavy = 0x4, p_skin = 0x5, p_number = 0x6, p_call = 0x7, p_last = 0x8;
    constexpr uint32_t t_ratings = 0x1D0, t_vs_pause = 0x1D6, t_name = 0x1E0, t_select = 0x1F0, t_city = 0x200, t_abbr = 0x210;
    constexpr uint32_t t_uniform = 0x180, t_cpu_skill = 0x1D5, t_vs_right = 0x21E;  // uniform: 10 parts x (home, away) u16 file ids
    // League paks (build/analysis/league_paks.md): the team count team select and the attract demo read
    // (bytes 0 and 2; tp_count_teams recounts byte 0 from the blocks), and the 1-player CPU ladder.
    constexpr uint32_t team_count_bytes = 0x800248FC, ladder_tiers = 0x802AB0E0, ladder_done_teams = 0x80338C28;

    struct Franchise {
        const char* id;
        std::vector<const char*> nicknames;  // as found in team+ / community ROMs (team +0x1E0)
    };
    const std::vector<Franchise> franchises = {
        {"ARI", {"Cardinals"}}, {"ATL", {"Falcons"}}, {"BAL", {"Ravens"}}, {"BUF", {"Bills"}},
        {"CAR", {"Panthers"}}, {"CHI", {"Bears"}}, {"CIN", {"Bengals"}}, {"CLE", {"Browns"}},
        {"DAL", {"Cowboys"}}, {"DEN", {"Broncos"}}, {"DET", {"Lions"}}, {"GB", {"Packers"}},
        {"HOU", {"Texans"}}, {"IND", {"Colts"}}, {"JAX", {"Jaguars"}}, {"KC", {"Chiefs"}},
        {"LV", {"Raiders"}}, {"LAC", {"Chargers"}}, {"LAR", {"Rams"}}, {"MIA", {"Dolphins"}},
        {"MIN", {"Vikings"}}, {"NE", {"Patriots"}}, {"NO", {"Saints"}}, {"NYG", {"Giants"}},
        {"NYJ", {"Jets"}}, {"PHI", {"Eagles"}}, {"PIT", {"Steelers"}}, {"SF", {"49ers"}},
        {"SEA", {"Seahawks"}}, {"TB", {"Buccaneers"}}, {"TEN", {"Titans", "Oilers"}},
        {"WAS", {"Redskins", "Commanders"}},
    };
    const char* const rating_names[5] = {"passing", "rushing", "linemen", "defense", "special_teams"};

    struct PlayerEdit {
        int slot;
        std::optional<std::string> last;
        std::optional<int> number;
        std::optional<float> size;
        std::optional<int> skin, heavy;
        bool clear_call;
        std::optional<std::string> expect_last;
    };
    struct TeamEdit {
        std::string franchise;
        std::optional<std::string> city, nickname, select, abbr;
        std::array<std::optional<int>, 5> ratings;
        std::vector<PlayerEdit> players;
    };
    // A set's "uv_override" (uv_ref): its table, its texture ("" for the set's own) and per-cap textures.
    struct UvRef {
        std::string table, file;
        std::vector<std::pair<std::string, std::string>> caps;  // cap name -> texture file
    };
    // A league pak's team: a whole new team in slot k, built on an NFL franchise's block (CPU plays,
    // skill, uniforms and art). Its images come from the pak's files/ folder, named after the base
    // team's files (no NFL team is on the field in a league pak, so replacing theirs is safe).
    struct LeagueTeam {
        std::string id, base, city, nickname, select, abbr;
        std::string announcer = "none";  // "none" (silent) or "base" (the base franchise's calls)
        std::optional<int> cpu_skill;
        std::optional<std::string> uniform_home, uniform_away;  // "PIT", "PIT.home", "PIT.away"
        std::vector<std::string> clashes_with;
        std::optional<std::string> vs_helmet_right;  // files/added/<name>.wms: its own right-side VS helmet
        // "set_vs_helmets": a set's own VS helmet pair (files/added, left and right), by set id ("home", "away", an
        // alternate's); a set without one shows the team's (the team's left image and vs_helmet_right).
        std::map<std::string, std::pair<std::string, std::string>> set_vs;
        std::map<uint32_t, std::string> uniform_files;  // part*2 + side (0 home, 1 away) -> files/added/<name>.wms
        std::vector<blitz::LeagueUniformSet> uniform_sets;  // its alternates, after home and away in the Uniform Picker
        std::map<std::string, UvRef> uv;  // set ("home", "away", an alternate's id) -> its override
        std::map<std::string, std::array<std::string, 10>> cart;  // set -> per part: the file an exported cart wears instead ("" none)
        std::array<std::optional<int>, 5> ratings;
        std::vector<PlayerEdit> players;
        std::vector<PlayerEdit> bench;  // Pick Your Crew's extra players, each at the starter's slot he backs up
        // "uniform_sets": the team's sets for the Uniform Picker and the clash check. "home" and "away" (the
        // uniform_files) carry a name, dark flag and clashes; every other set is an alternate with its own parts.
        struct Set {
            std::string id, name;
            std::optional<bool> dark;
            std::array<std::string, 10> files;  // alternates: files/added/<name>.wms per part ("" keeps the away part)
            std::vector<std::pair<std::string, std::string>> clashes;  // (team id, set id) this set mustn't meet
        };
        std::vector<Set> sets;
    };
    struct League {
        std::string name;
        bool tournament = false, play_editor = false;  // Arcade is always on, Season never
        std::vector<std::vector<std::string>> ladder;  // CPU tiers, easiest first
        std::vector<std::string> ladder_done;          // the 4 picks once every team is beaten
        std::vector<LeagueTeam> teams;
        std::vector<std::pair<std::string, std::string>> cart_files;  // Export ROM: (a set's own part file, the cart's)
        // The "current" lineup (packs/<id>/lineups/current.json, a file 1.0.6 never reads): per team id, its players and
        // optional ratings, laid over the opening roster by Settings -> Teams -> League Lineups (lineup_overlay).
        struct CurrentTeam {
            std::array<std::optional<int>, 5> ratings{};
            std::vector<PlayerEdit> players;
        };
        std::map<std::string, CurrentTeam> current;
        std::string current_label;  // "Nov 28": the date (or text) the button shows
        std::optional<blitz::LeagueRules> rules;      // "rules": the league's own (league_rules.h), app only
        std::optional<blitz::LeaguePlayoff> playoff;  // "playoff": the pak's own bracket (league_rules.h)
    };
    struct Pack {
        std::string id, title, version;
        std::vector<std::string> order;  // franchise ids in menu order (empty: keep the ROM's)
        std::vector<TeamEdit> teams;
        std::optional<blitz::SeasonData> season;
        std::optional<League> league;
        std::optional<blitz::UvOverrides> uv;  // a league's per-set texture coordinates (uv_overrides.h)
    };

    std::once_flag load_once;
    std::optional<Pack> active;
    bool reported = false;
    std::optional<blitz::SeasonData> builtin_season;  // pack_season's fallback: the built-in pack's
    std::once_flag builtin_once;

    // Restart in place (soft_restart.cpp): the pack (rosters, a league pak, the 2026 Season) is read again, as a fresh
    // start reads it.
    [[maybe_unused]] const bool pack_soft_reset = blitz::on_soft_reset("roster pack", [] {
        blitz::reset_once(load_once);
        active.reset();
        reported = false;
        blitz::reset_once(builtin_once);
        builtin_season.reset();
    });

    struct PackError {
        std::string msg;
    };
    [[noreturn]] void fail(const std::string& msg) { throw PackError{msg}; }

    bool known_franchise(const std::string& id) {
        return std::any_of(franchises.begin(), franchises.end(), [&](const Franchise& f) { return id == f.id; });
    }

    void only_keys(const json& obj, std::initializer_list<const char*> allowed, const std::string& where) {
        if (!obj.is_object()) {
            fail(where + " must be an object");
        }
        for (auto& [k, v] : obj.items()) {
            if (std::none_of(allowed.begin(), allowed.end(), [&](const char* a) { return k == a; })) {
                fail(where + ": unknown key \"" + k + "\"");
            }
        }
    }

    bool drawable(const std::string& s, bool name) {
        return std::all_of(s.begin(), s.end(), [&](char c) {
            return std::isalpha((unsigned char)c) || (!name && std::isdigit((unsigned char)c)) || c == ' ' || c == '.' || c == '\'' || c == '-';
        });
    }

    std::string text(const json& obj, const char* key, size_t max_len, bool name, const std::string& where) {
        if (!obj.is_object() || !obj.contains(key)) {  // const operator[] on a missing key is undefined
            fail(where + ": missing \"" + key + "\"");
        }
        if (!obj[key].is_string()) {
            fail(where + ": \"" + key + "\" must be a string");
        }
        std::string s = obj[key].get<std::string>();
        if (s.empty() || s.size() > max_len) {
            fail(where + ": \"" + key + "\" must be 1-" + std::to_string(max_len) + " characters (\"" + s + "\")");
        }
        if (!drawable(s, name)) {
            fail(where + ": \"" + key + "\" has characters the game can't draw (\"" + s + "\")");
        }
        return s;
    }

    int integer(const json& obj, const char* key, int lo, int hi, const std::string& where) {
        if (!obj.is_object() || !obj.contains(key)) {
            fail(where + ": missing \"" + key + "\"");
        }
        if (!obj[key].is_number_integer()) {
            fail(where + ": \"" + key + "\" must be a whole number");
        }
        int v = obj[key].get<int>();
        if (v < lo || v > hi) {
            fail(where + ": \"" + key + "\" must be " + std::to_string(lo) + "-" + std::to_string(hi) + " (got " + std::to_string(v) + ")");
        }
        return v;
    }

    // "season": {"year", "divisions": 8 x {"name", "teams": 4 franchises} (AFC East, North, South,
    // West, then the NFC's), "schedule": up to 18 weeks of [away, home] pairs}.
    blitz::SeasonData parse_season(const json& s) {
        using blitz::SeasonData;
        SeasonData out;
        only_keys(s, {"year", "divisions", "schedule"}, "season");
        out.year = integer(s, "year", 2000, 2100, "season");
        if (!s.contains("divisions") || !s["divisions"].is_array() || s["divisions"].size() != SeasonData::division_count) {
            fail("season: \"divisions\" must list 8 divisions (AFC East, North, South, West, then the NFC's)");
        }
        std::vector<std::string> placed;
        for (int d = 0; d < SeasonData::division_count; d++) {
            const json& div = s["divisions"][d];
            std::string where = "season division " + std::to_string(d + 1);
            only_keys(div, {"name", "teams"}, where);
            out.division_names[d] = text(div, "name", 15, false, where);
            if (!div.contains("teams") || !div["teams"].is_array() || div["teams"].size() != SeasonData::division_size) {
                fail(where + ": \"teams\" must list 4 franchises");
            }
            for (int k = 0; k < SeasonData::division_size; k++) {
                const json& f = div["teams"][k];
                if (!f.is_string() || !known_franchise(f.get<std::string>())) {
                    fail(where + ": unknown franchise " + f.dump());
                }
                std::string id = f.get<std::string>();
                if (std::find(placed.begin(), placed.end(), id) != placed.end()) {
                    fail("season: " + id + " is in two divisions");
                }
                placed.push_back(id);
                out.divisions[d][k] = id;
            }
        }
        if (!s.contains("schedule") || !s["schedule"].is_array() || s["schedule"].empty() || s["schedule"].size() > SeasonData::max_weeks) {
            fail("season: \"schedule\" must list 1-18 weeks");
        }
        for (size_t w = 0; w < s["schedule"].size(); w++) {
            const json& week = s["schedule"][w];
            std::string where = "season week " + std::to_string(w + 1);
            if (!week.is_array() || week.size() > SeasonData::max_games) {
                fail(where + " must be a list of at most 16 games");
            }
            std::vector<std::string> playing;
            auto& games = out.weeks.emplace_back();
            for (const json& g : week) {
                if (!g.is_array() || g.size() != 2 || !g[0].is_string() || !g[1].is_string() ||
                    !known_franchise(g[0].get<std::string>()) || !known_franchise(g[1].get<std::string>())) {
                    fail(where + ": each game must be [away, home] franchise ids (got " + g.dump() + ")");
                }
                for (const json& f : g) {
                    if (std::find(playing.begin(), playing.end(), f.get<std::string>()) != playing.end()) {
                        fail(where + ": " + f.get<std::string>() + " plays twice");
                    }
                    playing.push_back(f.get<std::string>());
                }
                games.emplace_back(g[0].get<std::string>(), g[1].get<std::string>());
            }
        }
        return out;
    }

    // "players", or a league team's "bench" (Pick Your Crew's extra players, 1.0.12): the same player object, its "slot"
    // the starter's (0-14) he backs up, which several may share; a bench player has a name and a number, no "expect".
    std::vector<PlayerEdit> parse_players(const json& t, const std::string& where, const char* key = "players") {
        std::vector<PlayerEdit> out;
        const bool bench = std::string(key) == "bench";
        if (t.contains(key)) {
            if (!t[key].is_array()) {
                fail(where + ": \"" + key + "\" must be a list");
            }
            for (const json& p : t[key]) {
                if (bench) only_keys(p, {"slot", "last", "number", "size", "skin", "heavy", "announcer_call"}, where + " bench player");
                else only_keys(p, {"slot", "expect", "last", "number", "size", "skin", "heavy", "announcer_call"}, where + " player");
                PlayerEdit pe{};
                pe.slot = integer(p, "slot", 0, bench ? 14 : players_per_team - 1, where + (bench ? " bench player" : " player"));
                std::string pw = where + (bench ? " bench, slot " : " slot ") + std::to_string(pe.slot);
                if (bench && (!p.contains("last") || !p.contains("number"))) {
                    fail(pw + ": a bench player needs \"last\" and \"number\"");
                }
                if (!bench && std::any_of(out.begin(), out.end(), [&](const PlayerEdit& o) { return o.slot == pe.slot; })) {
                    fail(pw + " appears twice");
                }
                if (p.contains("expect")) {
                    only_keys(p["expect"], {"last"}, pw + " expect");
                    pe.expect_last = text(p["expect"], "last", 15, true, pw + " expect");
                }
                if (p.contains("last")) pe.last = text(p, "last", 15, true, pw);
                if (p.contains("number")) pe.number = integer(p, "number", 0, 99, pw);
                if (p.contains("skin")) pe.skin = integer(p, "skin", 0, 5, pw);  // 0 Darker, 1 Light, 2-4 in between, 5 Lighter (skin_tones.cpp)
                if (p.contains("heavy")) pe.heavy = integer(p, "heavy", 0, 1, pw);
                if (p.contains("size")) {
                    if (!p["size"].is_number()) {
                        fail(pw + ": \"size\" must be a number");
                    }
                    float s = p["size"].get<float>();
                    if (!(s >= 0.9f && s <= 1.3f)) {
                        fail(pw + ": \"size\" must be 0.90-1.30 (vanilla 1.05)");
                    }
                    pe.size = s;
                }
                // A renamed player must not keep the old name call (+7, the announcer sample id).
                std::string call = p.value("announcer_call", pe.last ? "none" : "keep");
                if (call != "none" && call != "keep") {
                    fail(pw + ": \"announcer_call\" must be \"none\" or \"keep\"");
                }
                pe.clear_call = call == "none";
                out.push_back(pe);
            }
        }
        return out;
    }

    // A set's "uv_override": {"table": <a "uv_overrides" name>, "file"?: <its texture in files/added>, "caps"?:
    // {"<one of the table's caps>": <the texture on that cap>}}. Without "file" the set's own part texture is drawn
    // wherever no cap texture is (a set needs "file", "caps" or both).
    UvRef uv_ref(const json& r, const std::string& where) {
        only_keys(r, {"table", "file", "caps"}, where);
        auto wms_name = [&](const json& v, const std::string& what) {
            std::string f = v.is_string() ? v.get<std::string>() : "";
            for (char& c : f) c = (char)std::tolower((unsigned char)c);
            if (f.size() < 5 || f.size() > 14 || f.substr(f.size() - 4) != ".wms") fail(where + ": " + what + " is a .wms in files/added, at most 14 characters");
            return f;
        };
        UvRef out;
        out.table = r.contains("table") && r["table"].is_string() ? r["table"].get<std::string>() : "";
        if (out.table.empty()) fail(where + ": \"table\" names one of the pack's \"uv_overrides\"");
        if (r.contains("file")) out.file = wms_name(r["file"], "\"file\"");
        if (r.contains("caps")) {
            if (!r["caps"].is_object() || r["caps"].empty() || r["caps"].size() > 4) fail(where + ": \"caps\" gives 1-4 caps a texture each");
            for (auto& [cap, f] : r["caps"].items()) out.caps.emplace_back(cap, wms_name(f, "cap \"" + cap + "\""));
        }
        if (out.file.empty() && out.caps.empty()) fail(where + ": a set's override needs \"file\", \"caps\" or both");
        return out;
    }

    // A set's "cart_files": {"<part>": <a texture in files/added>}: what Export ROM puts on the cart for that part of the
    // set instead of its own file. The cart runs the game's own code, so app-only drawing (a "uv_override"'s texture
    // coordinates) doesn't come along: such a set needs a texture drawn for the stock coordinates. The app never draws it.
    std::array<std::string, 10> cart_ref(const json& r, const std::string& where) {
        static const char* const parts[10] = {"helmet_side", "helmet_stripe_front", "helmet_stripe_back", "facemask", "shoulder",
                                              "jersey", "pant_stripe", "pants", "socks", "numbers"};
        if (!r.is_object() || r.empty()) fail(where + ": \"cart_files\" must be an object of part: file (e.g. \"shoulder\")");
        std::array<std::string, 10> out;
        for (auto& [key, val] : r.items()) {
            int k = -1;
            for (int p = 0; p < 10; p++) if (key == parts[p]) k = p;
            if (k < 0) fail(where + ": unknown uniform part \"" + key + "\" (e.g. shoulder, jersey)");
            std::string f = val.is_string() ? val.get<std::string>() : "";
            for (char& c : f) c = (char)std::tolower((unsigned char)c);
            if (f.size() < 5 || f.size() > 14 || f.substr(f.size() - 4) != ".wms") fail(where + " " + key + ": a .wms in files/added, at most 14 characters");
            out[(size_t)k] = f;
        }
        return out;
    }

    // "uv_overrides": {"<name>": {"part": "shoulder", "source"?: {...}, "meshes": [{"model", "block", "end",
    // "vertices": [{"at", "st": [[S, T], ...], "uv": [[S, T], ...]}]}]}} (tools/uv_override.py): per model block of
    // main's player models, the vertex buffers' stock S/T (checked in RDRAM before use) and the set's S/T.
    blitz::UvOverrides parse_uv_overrides(const json& u) {
        blitz::UvOverrides out;
        if (!u.is_object() || u.size() > 4) fail("\"uv_overrides\" must be an object of at most 4 tables");
        auto hex = [](const json& v, const std::string& where) {
            std::string s = v.is_string() ? v.get<std::string>() : "";
            uint32_t a = 0;
            if (s.size() != 8 || std::sscanf(s.c_str(), "%8X", &a) != 1) fail(where + ": an address is 8 hex digits");
            if (a < 0x80240000u || a >= 0x802B0000u || (a & 7)) fail(where + ": " + s + " isn't in main's player models");
            return a;
        };
        for (auto& [name, t] : u.items()) {
            std::string where = "uv_overrides " + name;
            only_keys(t, {"part", "source", "caps", "meshes"}, where);
            blitz::UvTable table;
            table.name = name;
            table.part = t.value("part", "");
            if (table.part != "shoulder") fail(where + ": \"part\" must be \"shoulder\" (the one this build draws)");
            if (t.contains("caps")) {
                // {"right": "0B000300", "left": "0B000340"}: each cap's G_MTX (segment 11's bone matrices).
                if (!t["caps"].is_object() || t["caps"].empty() || t["caps"].size() > 4) fail(where + ": \"caps\" names 1-4 caps");
                for (auto& [cap, v] : t["caps"].items()) {
                    std::string s = v.is_string() ? v.get<std::string>() : "";
                    uint32_t a = 0;
                    if (s.size() != 8 || std::sscanf(s.c_str(), "%8X", &a) != 1 || (a >> 24) != 0x0B || (a & 0x3F)) {
                        fail(where + ": cap \"" + cap + "\" is a bone matrix's G_MTX address, 0Bxxxxxx (8 hex digits)");
                    }
                    for (const blitz::UvCap& c : table.caps) if (c.mtx == a) fail(where + ": two caps on one bone");
                    table.caps.push_back({cap, a});
                }
            }
            if (!t.contains("meshes") || !t["meshes"].is_array() || t["meshes"].size() > 16) fail(where + ": \"meshes\" must list at most 16 blocks");
            for (const json& m : t["meshes"]) {
                only_keys(m, {"model", "block", "end", "vertices"}, where + " mesh");
                blitz::UvMesh mesh;
                mesh.model = m.contains("model") && m["model"].is_number_integer() ? m["model"].get<int>() : -1;
                mesh.block = hex(m.value("block", json()), where + " block");
                mesh.end = hex(m.value("end", json()), where + " end");
                if (mesh.end <= mesh.block || mesh.end - mesh.block > 8 * 48) fail(where + ": a block of 1-48 commands");
                if (!m.contains("vertices") || !m["vertices"].is_array() || m["vertices"].empty() || m["vertices"].size() > 4) {
                    fail(where + ": each block lists 1-4 vertex buffers");
                }
                for (const json& v : m["vertices"]) {
                    only_keys(v, {"at", "st", "uv"}, where + " vertices");
                    blitz::UvVerts vs;
                    vs.at = hex(v.value("at", json()), where + " vertices");
                    auto pairs = [&](const char* key) {
                        std::vector<std::array<int16_t, 2>> out;
                        if (!v.contains(key) || !v[key].is_array() || v[key].empty() || v[key].size() > 32) fail(where + ": \"" + key + "\" lists 1-32 [S, T]");
                        for (const json& p : v[key]) {
                            if (!p.is_array() || p.size() != 2 || !p[0].is_number_integer() || !p[1].is_number_integer() ||
                                p[0].get<int>() < -32768 || p[0].get<int>() > 32767 || p[1].get<int>() < -32768 || p[1].get<int>() > 32767) {
                                fail(where + ": \"" + key + "\" entries are [S, T], 16-bit");
                            }
                            out.push_back({(int16_t)p[0].get<int>(), (int16_t)p[1].get<int>()});
                        }
                        return out;
                    };
                    vs.st = pairs("st");
                    vs.uv = pairs("uv");
                    if (vs.st.size() != vs.uv.size()) fail(where + ": \"st\" and \"uv\" list the same vertices");
                    mesh.verts.push_back(std::move(vs));
                }
                table.meshes.push_back(std::move(mesh));
            }
            out.tables.push_back(std::move(table));
        }
        return out;
    }

    // "league": {"name", "modes": ["arcade", "tournament"?, "play_editor"?], "ladder"?: tiers of team ids,
    // "ladder_done"?: 4 ids}, with "teams" as the complete list of the league's teams (2-31).
    // "rules": {"name"?, "downs"? 3|4, "first_down"? 30|20|10, "two_point_from"? 10|3|2, "touchback"? 20|25|35,
    // "single"? "off"|"2026"|"classic", "single_spot"? 20-45, "interception_touchback"? 20-45, "pat_miss"? bool}
    // (league_rules.h). Only values Settings → Rules → Realism can show, so the player can change each one afterwards.
    blitz::LeagueRules parse_league_rules(const json& r) {
        blitz::LeagueRules out;
        const std::string where = "league rules";
        only_keys(r, {"name", "downs", "first_down", "two_point_from", "touchback", "single", "single_spot", "interception_touchback", "pat_miss", "overtime"}, where);
        if (r.contains("name")) out.name = text(r, "name", 20, false, where);
        auto one_of = [&](const char* key, std::initializer_list<int> ok) {
            int v = integer(r, key, -1000, 1000, where);
            if (std::find(ok.begin(), ok.end(), v) == ok.end()) {
                std::string list;
                for (int o : ok) list += (list.empty() ? "" : ", ") + std::to_string(o);
                fail(where + ": \"" + key + "\" must be one of " + list + " (got " + std::to_string(v) + ")");
            }
            return v;
        };
        if (r.contains("downs")) out.downs = one_of("downs", {3, 4});
        if (r.contains("first_down")) out.first_down = one_of("first_down", {30, 20, 10});
        if (r.contains("two_point_from")) out.two_point = 100 - one_of("two_point_from", {10, 3, 2});
        if (r.contains("touchback")) out.touchback = one_of("touchback", {20, 25, 35});
        if (r.contains("single")) {
            std::string v = r["single"].is_string() ? r["single"].get<std::string>() : "";
            if (v == "off") out.single = 0;
            else if (v == "2026") out.single = 1;
            else if (v == "classic") out.single = 2;
            else fail(where + ": \"single\" is \"off\", \"2026\" or \"classic\" (got " + r["single"].dump() + ")");
        }
        if (r.contains("single_spot")) out.single_spot = integer(r, "single_spot", 20, 45, where);
        if (r.contains("interception_touchback")) out.interception_touchback = integer(r, "interception_touchback", 20, 45, where);
        if (r.contains("pat_miss")) {
            if (!r["pat_miss"].is_boolean()) fail(where + ": \"pat_miss\" must be true or false");
            out.pat_miss = r["pat_miss"].get<bool>();
        }
        if (r.contains("overtime")) {  // Realism → Overtime's values (house_rules.cpp): 3 Blitz's, 1 one then a tie, 0 college
            std::string v = r["overtime"].is_string() ? r["overtime"].get<std::string>() : "";
            if (v == "blitz") out.overtime = 3;
            else if (v == "one") out.overtime = 1;
            else if (v == "college") out.overtime = 0;
            else fail(where + ": \"overtime\" is \"blitz\", \"one\" or \"college\" (got " + r["overtime"].dump() + ")");
        }
        out.fingerprint = r.dump();
        return out;
    }

    League parse_league(const json& l, const json& teams) {
        League out;
        only_keys(l, {"name", "modes", "ladder", "ladder_done", "rules", "playoff"}, "league");
        if (l.contains("rules")) out.rules = parse_league_rules(l["rules"]);
        out.name = text(l, "name", 15, false, "league");
        if (l.contains("modes")) {
            if (!l["modes"].is_array()) fail("league: \"modes\" must be a list");
            for (const json& m : l["modes"]) {
                std::string mode = m.is_string() ? m.get<std::string>() : "";
                if (mode == "tournament") out.tournament = true;
                else if (mode == "play_editor") out.play_editor = true;
                else if (mode != "arcade") fail("league: modes are \"arcade\", \"tournament\" and \"play_editor\" (got " + m.dump() + ")");
            }
        }
        if (!teams.is_array() || teams.size() < 2 || teams.size() > 31) {
            fail("a league pak's \"teams\" must list 2-31 teams");
        }
        for (const json& t : teams) {
            only_keys(t, {"id", "base", "city", "nickname", "select", "abbr", "announcer", "cpu_skill", "uniform", "uniform_files", "uniform_sets", "clashes_with", "vs_helmet_right", "set_vs_helmets", "uv_override", "cart_files", "ratings", "players", "bench"}, "league team");
            LeagueTeam lt;
            lt.id = text(t, "id", 4, false, "league team");
            std::string where = "team " + lt.id;
            if (known_franchise(lt.id)) fail(where + ": use an id that isn't an NFL franchise's");
            if (std::any_of(out.teams.begin(), out.teams.end(), [&](const LeagueTeam& o) { return o.id == lt.id; })) fail(where + " appears twice");
            if (!t.contains("base") || !t["base"].is_string() || !known_franchise(t["base"].get<std::string>())) {
                fail(where + ": \"base\" must be an NFL franchise id (ARI ... WAS): its CPU plays, skill and art");
            }
            lt.base = t["base"].get<std::string>();
            lt.city = text(t, "city", 15, false, where);
            lt.nickname = text(t, "nickname", 15, false, where);
            lt.select = t.contains("select") ? text(t, "select", 15, false, where) : lt.city;
            lt.abbr = text(t, "abbr", 3, false, where);
            if (t.contains("announcer")) {
                lt.announcer = t["announcer"].is_string() ? t["announcer"].get<std::string>() : "";
                if (lt.announcer != "none" && lt.announcer != "base") fail(where + ": \"announcer\" must be \"none\" or \"base\"");
            }
            if (t.contains("cpu_skill")) lt.cpu_skill = integer(t, "cpu_skill", 3, 11, where);
            if (t.contains("uniform_files")) {
                // "jersey_home": "bsu_jer_h.wms", ...: the team's own uniform textures (files/added), same sizes as the base's.
                static const char* const parts[10] = {"helmet_side", "helmet_stripe_front", "helmet_stripe_back", "facemask", "shoulder",
                                                      "jersey", "pant_stripe", "pants", "socks", "numbers"};
                if (!t["uniform_files"].is_object()) fail(where + ": \"uniform_files\" must be an object");
                for (auto& [key, val] : t["uniform_files"].items()) {
                    std::string f = val.is_string() ? val.get<std::string>() : "";
                    for (char& c : f) c = (char)std::tolower((unsigned char)c);
                    bool found = false;
                    for (uint32_t k = 0; k < 10 && !found; k++) {
                        for (uint32_t side = 0; side < 2 && !found; side++) {
                            if (key == std::string(parts[k]) + (side ? "_away" : "_home")) {
                                lt.uniform_files[k * 2 + side] = f;
                                found = true;
                            }
                        }
                    }
                    if (!found) fail(where + ": unknown uniform part \"" + key + "\" (e.g. jersey_home, pants_away)");
                    if (f.size() < 5 || f.size() > 14 || f.substr(f.size() - 4) != ".wms") fail(where + " " + key + ": a .wms in files/added, at most 14 characters");
                }
            }
            if (t.contains("uniform_sets")) {
                // [{"id": "home"|"away"|<alternate>, "name", "dark"?, "files"? {part: file}, "clashes"? ["TEAM.set", ...]}]
                static const char* const parts[10] = {"helmet_side", "helmet_stripe_front", "helmet_stripe_back", "facemask", "shoulder",
                                                      "jersey", "pant_stripe", "pants", "socks", "numbers"};
                if (!t["uniform_sets"].is_array() || t["uniform_sets"].size() > 12) fail(where + ": \"uniform_sets\" must be a list of at most 12 sets");
                for (const json& s : t["uniform_sets"]) {
                    only_keys(s, {"id", "name", "dark", "files", "clashes", "uv_override", "cart_files"}, where + " uniform set");
                    LeagueTeam::Set set;
                    // The id and name are the app's (toasts, logs), never drawn by the game: any printable ASCII.
                    auto ascii = [&](const char* key, size_t max, bool id_chars, const std::string& w) {
                        std::string v = s.contains(key) && s[key].is_string() ? s[key].get<std::string>() : "";
                        if (v.empty() || v.size() > max ||
                            !std::all_of(v.begin(), v.end(), [&](char c) {
                                return id_chars ? (std::isalnum((unsigned char)c) || c == '_' || c == '-') : (c >= 0x20 && c < 0x7F);
                            })) {
                            fail(w + ": \"" + key + "\" must be 1-" + std::to_string(max) + (id_chars ? " letters, digits, _ or -" : " ASCII characters"));
                        }
                        return v;
                    };
                    set.id = ascii("id", 24, true, where + " uniform set");
                    std::string sw = where + " set " + set.id;
                    if (std::any_of(lt.sets.begin(), lt.sets.end(), [&](const LeagueTeam::Set& o) { return o.id == set.id; })) fail(sw + " appears twice");
                    set.name = s.contains("name") ? ascii("name", 31, false, sw) : set.id;
                    if (s.contains("dark")) {
                        if (!s["dark"].is_boolean()) fail(sw + ": \"dark\" must be true or false");
                        set.dark = s["dark"].get<bool>();
                    }
                    bool base_set = set.id == "home" || set.id == "away";
                    if (s.contains("files")) {
                        if (base_set) fail(sw + ": home and away take their parts from \"uniform_files\"");
                        if (!s["files"].is_object()) fail(sw + ": \"files\" must be an object");
                        for (auto& [key, val] : s["files"].items()) {
                            std::string f = val.is_string() ? val.get<std::string>() : "";
                            for (char& c : f) c = (char)std::tolower((unsigned char)c);
                            int k = -1;
                            for (int p = 0; p < 10; p++) if (key == parts[p]) k = p;
                            if (k < 0) fail(sw + ": unknown uniform part \"" + key + "\" (e.g. jersey, pants)");
                            if (f.size() < 5 || f.size() > 14 || f.substr(f.size() - 4) != ".wms") fail(sw + " " + key + ": a .wms in files/added, at most 14 characters");
                            set.files[(size_t)k] = f;
                        }
                    }
                    else if (!base_set) fail(sw + ": an alternate set needs \"files\"");
                    if (s.contains("clashes")) {
                        if (!s["clashes"].is_array()) fail(sw + ": \"clashes\" must be a list of \"TEAM.set\"");
                        for (const json& c : s["clashes"]) {
                            std::string v = c.is_string() ? c.get<std::string>() : "";
                            size_t dot = v.find('.');
                            if (dot == std::string::npos || dot == 0 || dot + 1 == v.size()) fail(sw + ": clash \"" + v + "\" isn't \"TEAM.set\"");
                            set.clashes.emplace_back(v.substr(0, dot), v.substr(dot + 1));
                        }
                    }
                    if (s.contains("uv_override")) lt.uv[set.id] = uv_ref(s["uv_override"], sw + " " + set.id);
                    if (s.contains("cart_files")) lt.cart[set.id] = cart_ref(s["cart_files"], sw + " cart_files");
                    if (!base_set) {  // the picker's alternates (league_sets.h)
                        blitz::LeagueUniformSet alt;
                        alt.id = set.id;
                        alt.name = set.name;
                        alt.dark = set.dark.value_or(true);
                        alt.files = set.files;
                        lt.uniform_sets.push_back(std::move(alt));
                    }
                    lt.sets.push_back(std::move(set));
                }
            }
            if (t.contains("uv_override")) {
                // {"home": {"table": "shoulder_caps", "file": "csu_shu_h.wms"}, "away": {...}} (tools/uv_override.py)
                only_keys(t["uv_override"], {"home", "away"}, where + " uv_override");
                for (auto& [side, ref] : t["uv_override"].items()) lt.uv[side] = uv_ref(ref, where + " uv_override " + side);
            }
            if (t.contains("cart_files")) {
                // {"home": {"shoulder": "csu_shl_hc.wms"}, "away": {...}} (tools/make_league_pak.py --cart)
                only_keys(t["cart_files"], {"home", "away"}, where + " cart_files");
                for (auto& [side, ref] : t["cart_files"].items()) {
                    if (lt.cart.count(side)) fail(where + " " + side + ": \"cart_files\" given twice (the team's and its set's)");
                    lt.cart[side] = cart_ref(ref, where + " cart_files " + side);
                }
            }
            if (t.contains("vs_helmet_right")) {
                std::string f = t["vs_helmet_right"].is_string() ? t["vs_helmet_right"].get<std::string>() : "";
                for (char& c : f) c = (char)std::tolower((unsigned char)c);
                if (f.size() < 5 || f.size() > 14 || f.substr(f.size() - 4) != ".wms") {
                    fail(where + ": \"vs_helmet_right\" names a .wms in files/added, at most 14 characters");
                }
                lt.vs_helmet_right = f;
            }
            if (t.contains("set_vs_helmets")) {
                // {"away": {"left": "utah_v1l.wms", "right": "utah_v1r.wms"}, "all_black": {...}}: the VS screen follows the
                // set the side wears (after the Uniform Picker and the clash check), as both images, not one mirrored.
                const json& m = t["set_vs_helmets"];
                if (!m.is_object()) fail(where + ": \"set_vs_helmets\" must be an object of set id -> {\"left\", \"right\"}");
                for (auto& [set, pair] : m.items()) {
                    std::string sw = where + " set_vs_helmets " + set;
                    if (set != "home" && set != "away" &&
                        std::none_of(lt.sets.begin(), lt.sets.end(), [&](const LeagueTeam::Set& x) { return x.id == set; })) {
                        fail(sw + ": the team has no set \"" + set + "\"");
                    }
                    only_keys(pair, {"left", "right"}, sw);
                    auto file = [&](const char* key) {
                        std::string f = pair.contains(key) && pair[key].is_string() ? pair[key].get<std::string>() : "";
                        for (char& c : f) c = (char)std::tolower((unsigned char)c);
                        if (f.size() < 5 || f.size() > 14 || f.substr(f.size() - 4) != ".wms") {
                            fail(sw + ": \"" + key + "\" names a .wms in files/added, at most 14 characters");
                        }
                        return f;
                    };
                    lt.set_vs[set] = {file("left"), file("right")};
                }
            }
            if (t.contains("uniform")) {
                only_keys(t["uniform"], {"home", "away"}, where + " uniform");
                for (const char* side : {"home", "away"}) {
                    if (!t["uniform"].contains(side)) continue;
                    const json& u = t["uniform"][side];
                    std::string v = u.is_string() ? u.get<std::string>() : "";
                    std::string f = v.substr(0, v.find('.')), part = v.find('.') == std::string::npos ? "" : v.substr(v.find('.') + 1);
                    if (!known_franchise(f) || (part != "" && part != "home" && part != "away")) {
                        fail(where + " uniform: \"" + side + "\" must be a franchise id, optionally with .home or .away (got " + u.dump() + ")");
                    }
                    (std::string(side) == "home" ? lt.uniform_home : lt.uniform_away) = v;
                }
            }
            if (t.contains("ratings")) {
                only_keys(t["ratings"], {"passing", "rushing", "linemen", "defense", "special_teams"}, where + " ratings");
                for (int k = 0; k < 5; k++) {
                    if (t["ratings"].contains(rating_names[k])) lt.ratings[k] = integer(t["ratings"], rating_names[k], 0, 5, where + " ratings");
                }
            }
            lt.players = parse_players(t, where);
            lt.bench = parse_players(t, where, "bench");
            if (lt.bench.size() > 30) fail(where + ": at most 30 bench players");
            if (std::none_of(lt.players.begin(), lt.players.end(), [](const PlayerEdit& pe) { return pe.slot == 3 && pe.last; })) {
                fail(where + ": name at least the quarterback (slot 3), who stands at team select");
            }
            out.teams.push_back(std::move(lt));
        }
        auto team_id = [&](const json& v, const std::string& where) {
            std::string id = v.is_string() ? v.get<std::string>() : "";
            if (std::none_of(out.teams.begin(), out.teams.end(), [&](const LeagueTeam& t) { return t.id == id; })) fail(where + ": unknown team " + v.dump());
            return id;
        };
        for (size_t k = 0; k < out.teams.size(); k++) {
            if (!teams[k].contains("clashes_with")) continue;
            if (!teams[k]["clashes_with"].is_array()) fail("team " + out.teams[k].id + ": \"clashes_with\" must be a list of team ids");
            for (const json& c : teams[k]["clashes_with"]) out.teams[k].clashes_with.push_back(team_id(c, "team " + out.teams[k].id + " clashes_with"));
        }
        for (const LeagueTeam& t : out.teams) {
            for (const LeagueTeam::Set& s : t.sets) {
                for (const auto& [team, set] : s.clashes) {
                    team_id(json(team), "team " + t.id + " set " + s.id + " clashes");
                    const LeagueTeam& o = *std::find_if(out.teams.begin(), out.teams.end(), [&](const LeagueTeam& x) { return x.id == team; });
                    if (set != "home" && set != "away" &&
                        std::none_of(o.sets.begin(), o.sets.end(), [&](const LeagueTeam::Set& x) { return x.id == set; })) {
                        fail("team " + t.id + " set " + s.id + " clashes: " + team + " has no set \"" + set + "\"");
                    }
                }
            }
        }
        if (l.contains("ladder")) {
            if (!l["ladder"].is_array() || l["ladder"].empty() || l["ladder"].size() > 9) fail("league: \"ladder\" must list 1-9 tiers");
            for (const json& tier : l["ladder"]) {
                if (!tier.is_array() || tier.empty() || tier.size() > 4) fail("league: each ladder tier lists 1-4 teams");
                auto& row = out.ladder.emplace_back();
                for (const json& v : tier) row.push_back(team_id(v, "league ladder"));
            }
        }
        if (l.contains("ladder_done")) {
            if (!l["ladder_done"].is_array() || l["ladder_done"].size() != 4) fail("league: \"ladder_done\" must list 4 teams");
            for (const json& v : l["ladder_done"]) out.ladder_done.push_back(team_id(v, "league ladder_done"));
        }
        // "playoff": {"format": "cfp12" | "nfl14" | "nfl12" | "single<N>" | "single<N>r", "seeds": [team ids, 1 seed first],
        // "rounds"?: [a name per round, first round first, up to 15 characters], "title"?: up to 15 characters}.
        // The field for Playoffs (playoff.cpp) and for an exported cart's Playoffs-only season (src/cart/season.c).
        // Lenient (docs/PLAYOFF_MODE.md "The playoff object"): a playoff this app can't use (a format it doesn't know, a
        // field that doesn't fit it, a bad entry) leaves the pak playable for Arcade and Tournament; only Playoffs is off,
        // with the reason (league_playoff_problem). Keys it doesn't know are skipped, for paks made for later apps.
        if (l.contains("playoff")) {
            blitz::LeaguePlayoff lp;
            try {
                const json& po = l["playoff"];
                if (!po.is_object()) fail("\"playoff\" must be an object");
                lp.format = po.contains("format") && po["format"].is_string() ? po["format"].get<std::string>() : "";
                if (lp.format.empty() || lp.format.size() > 24) fail("\"format\" is cfp12, nfl14, nfl12, single<N> or single<N>r");
                if (!po.contains("seeds") || !po["seeds"].is_array() || po["seeds"].size() < 2 || po["seeds"].size() > out.teams.size()) {
                    fail("\"seeds\" must list 2 or more of the league's teams, the 1 seed first");
                }
                for (const json& v : po["seeds"]) {
                    std::string id = team_id(v, "league playoff seeds");
                    if (std::find(lp.seeds.begin(), lp.seeds.end(), id) != lp.seeds.end()) fail(id + " is seeded twice");
                    lp.seeds.push_back(id);
                }
                if (po.contains("rounds")) {
                    if (!po["rounds"].is_array() || po["rounds"].empty() || po["rounds"].size() > 8) fail("\"rounds\" lists 1-8 names");
                    for (const json& r : po["rounds"]) {
                        if (!r.is_string() || r.get<std::string>().empty() || r.get<std::string>().size() > 15) fail("a round's name is 1-15 characters");
                        lp.rounds.push_back(r.get<std::string>());
                    }
                }
                if (po.contains("title")) lp.title = text(po, "title", 15, false, "league playoff");
                auto f = playoff::format(lp.format);
                if (!f) fail("its format \"" + lp.format + "\" needs a newer New Blitz");
                if ((size_t)(f->groups * f->per_group) != lp.seeds.size())
                    fail(f->title + " needs " + std::to_string(f->groups * f->per_group) + " seeds, not " + std::to_string(lp.seeds.size()));
            }
            catch (const PackError& e) {
                lp.problem = e.msg;
                fprintf(stderr, "[pack] league playoff not used: %s\n", e.msg.c_str());
            }
            out.playoff = std::move(lp);
        }
        return out;
    }

    // "2026-11-28" -> "Nov 28"; anything else is shown as written.
    std::string lineup_date(const std::string& iso) {
        static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        int y = 0, m = 0, d = 0;
        if (std::sscanf(iso.c_str(), "%d-%d-%d", &y, &m, &d) == 3 && m >= 1 && m <= 12 && d >= 1 && d <= 31)
            return std::string(months[m - 1]) + " " + std::to_string(d);
        return iso;
    }

    // A league pak's current lineup (packs/<id>/lineups/current.json, built by tools/league_roster.py --current):
    //   {"format": "blitz-lineup/1", "as_of": "2026-11-28", "as_of_text"?: "end of season",
    //    "teams": {"<team id>": {"ratings"?: {...}, "players": [...]}}}
    // Teams it leaves out keep their opening roster. A team's players are the whole list (slot 3 named), as in pack.json.
    // Kept apart from pack.json on purpose: 1.0.6 rejects unknown pack.json keys but never opens this file.
    void parse_lineup(const json& root, League& lg) {
        if (!root.is_object()) fail("lineups/current.json isn't an object");
        only_keys(root, {"format", "as_of", "as_of_text", "teams"}, "current lineup");
        if (root.value("format", "") != "blitz-lineup/1") fail("current lineup: \"format\" must be \"blitz-lineup/1\"");
        std::string text_label = root.value("as_of_text", "");
        std::string as_of = root.value("as_of", "");
        if (as_of.empty() && text_label.empty()) fail("current lineup: \"as_of\" (a date) is missing");
        lg.current_label = text_label.empty() ? "as of " + lineup_date(as_of) : text_label;
        if (!root.contains("teams") || !root["teams"].is_object()) fail("current lineup: \"teams\" must be an object by team id");
        for (const auto& [id, t] : root["teams"].items()) {
            std::string where = "current lineup " + id;
            if (std::none_of(lg.teams.begin(), lg.teams.end(), [&](const LeagueTeam& x) { return x.id == id; }))
                fail(where + ": not a team of this pak");
            only_keys(t, {"ratings", "players"}, where);
            League::CurrentTeam ct;
            if (t.contains("ratings")) {
                only_keys(t["ratings"], {"passing", "rushing", "linemen", "defense", "special_teams"}, where + " ratings");
                for (int k = 0; k < 5; k++)
                    if (t["ratings"].contains(rating_names[k])) ct.ratings[k] = integer(t["ratings"], rating_names[k], 0, 5, where + " ratings");
            }
            ct.players = parse_players(t, where);
            if (std::none_of(ct.players.begin(), ct.players.end(), [](const PlayerEdit& pe) { return pe.slot == 3 && pe.last; }))
                fail(where + ": name at least the quarterback (slot 3)");
            lg.current[id] = std::move(ct);
        }
        if (lg.current.empty()) fail("current lineup: no teams");
    }

    Pack parse(const json& root) {
        Pack pack;
        only_keys(root, {"format", "id", "title", "version", "requires_rom", "order", "teams", "season", "league", "uv_overrides"}, "pack");
        if (root.value("format", "") != "blitz-pack/2") {
            fail("\"format\" must be \"blitz-pack/2\" for the 2026 build");
        }
        if (root.value("requires_rom", "") != "blitz2000-teamplus") {
            fail("\"requires_rom\" must be \"blitz2000-teamplus\"");
        }
        pack.id = root.value("id", "");
        if (pack.id.empty() || pack.id.size() > 40 ||
            !std::all_of(pack.id.begin(), pack.id.end(), [](char c) { return std::isalnum((unsigned char)c) || c == '-' || c == '_'; })) {
            fail("\"id\" must be 1-40 letters, digits, '-' or '_'");
        }
        pack.title = root.value("title", pack.id);
        if (root.contains("version") && !root["version"].is_string()) {
            fail("\"version\" must be text, e.g. \"2026.10.16\"");
        }
        pack.version = root.value("version", "");

        if (root.contains("league")) {
            if (root.contains("order") || root.contains("season")) {
                fail("a league pak has no \"order\" or \"season\" (it plays Arcade, not Season)");
            }
            pack.league = parse_league(root["league"], root.contains("teams") ? root["teams"] : json::array());
            if (root.contains("uv_overrides")) pack.uv = parse_uv_overrides(root["uv_overrides"]);
            // Each set with an override: keyed on the set's own part file (what the side is dressed in).
            for (const LeagueTeam& t : pack.league->teams) {
                for (const auto& [set, ref] : t.uv) {
                    std::string where = "team " + t.id + " " + set + " uv_override";
                    if (!pack.uv) fail(where + ": the pack has no \"uv_overrides\"");
                    auto table = std::find_if(pack.uv->tables.begin(), pack.uv->tables.end(), [&](const blitz::UvTable& x) { return x.name == ref.table; });
                    if (table == pack.uv->tables.end()) fail(where + ": no table \"" + ref.table + "\"");
                    std::vector<blitz::UvCapTexture> caps;
                    for (const auto& [cap, file] : ref.caps) {
                        auto c = std::find_if(table->caps.begin(), table->caps.end(), [&](const blitz::UvCap& x) { return x.name == cap; });
                        if (c == table->caps.end()) fail(where + ": table \"" + ref.table + "\" has no cap \"" + cap + "\"");
                        caps.push_back({cap, file, c->mtx, {}});
                    }
                    constexpr uint32_t part = 4;  // shoulder (the one part a table draws in this build)
                    std::string stock;
                    if (set == "home" || set == "away") {
                        auto f = t.uniform_files.find(part * 2 + (set == "away" ? 1 : 0));
                        if (f != t.uniform_files.end()) stock = f->second;
                    } else {
                        for (const blitz::LeagueUniformSet& s : t.uniform_sets) if (s.id == set) stock = s.files[part];
                    }
                    if (stock.empty()) fail(where + ": the set needs its own shoulder file to be told apart");
                    pack.uv->entries.push_back({t.id, set, stock, ref.file, (size_t)(table - pack.uv->tables.begin()), {}, std::move(caps)});
                }
            }
            // Each set's cart textures: keyed on the set's own part file (what its side's block points at).
            for (const LeagueTeam& t : pack.league->teams) {
                for (const auto& [set, files] : t.cart) {
                    for (uint32_t part = 0; part < 10; part++) {
                        const std::string& cart = files[part];
                        if (cart.empty()) continue;
                        std::string where = "team " + t.id + " " + set + " cart_files", stock;
                        if (set == "home" || set == "away") {
                            auto f = t.uniform_files.find(part * 2 + (set == "away" ? 1 : 0));
                            if (f != t.uniform_files.end()) stock = f->second;
                        } else {
                            auto s = std::find_if(t.uniform_sets.begin(), t.uniform_sets.end(), [&](const blitz::LeagueUniformSet& u) { return u.id == set; });
                            if (s == t.uniform_sets.end()) fail(where + ": the team has no set \"" + set + "\"");
                            stock = s->files[part];
                        }
                        if (stock.empty()) fail(where + ": the set needs its own file for that part to be told apart");
                        if (stock == cart) fail(where + ": the cart file is the set's own");
                        auto& list = pack.league->cart_files;
                        auto same = std::find_if(list.begin(), list.end(), [&](const auto& e) { return e.first == stock; });
                        if (same == list.end()) list.emplace_back(stock, cart);
                        else if (same->second != cart) fail(where + ": " + stock + " already goes to the cart as " + same->second);
                    }
                }
            }
            return pack;
        }
        if (root.contains("uv_overrides")) fail("\"uv_overrides\" belong to a league pak");

        if (root.contains("order")) {
            if (!root["order"].is_array()) {
                fail("\"order\" must be a list of franchise ids");
            }
            for (const json& f : root["order"]) {
                if (!f.is_string() || !known_franchise(f.get<std::string>())) {
                    fail("\"order\": unknown franchise " + f.dump());
                }
                std::string id = f.get<std::string>();
                if (std::find(pack.order.begin(), pack.order.end(), id) != pack.order.end()) {
                    fail("\"order\": " + id + " appears twice");
                }
                pack.order.push_back(id);
            }
            if (pack.order.size() != franchises.size()) {
                fail("\"order\" must list all " + std::to_string(franchises.size()) + " franchises");
            }
        }

        if (root.contains("teams")) {
            if (!root["teams"].is_array()) {
                fail("\"teams\" must be a list");
            }
            for (const json& t : root["teams"]) {
                only_keys(t, {"franchise", "city", "nickname", "select", "abbr", "ratings", "players"}, "team entry");
                if (!t.contains("franchise") || !t["franchise"].is_string() || !known_franchise(t["franchise"].get<std::string>())) {
                    fail("team entry: \"franchise\" must be one of ARI ATL ... WAS");
                }
                TeamEdit te;
                te.franchise = t["franchise"].get<std::string>();
                std::string where = "team " + te.franchise;
                if (std::any_of(pack.teams.begin(), pack.teams.end(), [&](const TeamEdit& o) { return o.franchise == te.franchise; })) {
                    fail(where + " appears twice");
                }
                if (t.contains("city")) te.city = text(t, "city", 15, false, where);
                if (t.contains("nickname")) te.nickname = text(t, "nickname", 15, false, where);
                if (t.contains("select")) te.select = text(t, "select", 15, false, where);
                if (t.contains("abbr")) te.abbr = text(t, "abbr", 3, false, where);
                if (t.contains("ratings")) {
                    only_keys(t["ratings"], {"passing", "rushing", "linemen", "defense", "special_teams"}, where + " ratings");
                    for (int k = 0; k < 5; k++) {
                        if (t["ratings"].contains(rating_names[k])) {
                            te.ratings[k] = integer(t["ratings"], rating_names[k], 0, 5, where + " ratings");
                        }
                    }
                }
                te.players = parse_players(t, where);
                pack.teams.push_back(std::move(te));
            }
        }
        if (root.contains("season")) {
            pack.season = parse_season(root["season"]);
        }
        return pack;
    }

    // A pack the app carries: the installed season pak's, else the bundle's (season_pak.h content_dirs; the 2026
    // Season pak brings packs/blitz2026 to a public build, 2026-11-13). Empty when neither has it.
    std::filesystem::path content_pack_file(const std::string& id) {
        for (const std::filesystem::path& root : blitz::content_dirs_newest_first()) {
            std::filesystem::path f = root / "packs" / id / "pack.json";
            if (blitz::file_exists(f)) return f;
        }
        return {};
    }

    std::filesystem::path find_pack_file() {
        if (const char* env = getenv("BLITZ_PACK"); env != nullptr && *env != '\0') {
            std::filesystem::path p{env};
            return blitz::is_folder(p) ? p / "pack.json" : p;
        }
        // <app folder>/packs/active.txt picks a pack by id ("none" = the ROM's own teams), for pack authors.
        // Without it, Settings → Season → Rosters decides between the built-in Blitz 2026 roster pack
        // (Resources/packs/blitz2026) and the ROM's own teams.
        std::filesystem::path packs = recomp::get_config_path() / "packs";
        std::ifstream active_file{packs / "active.txt"};
        std::string id;
        if (active_file && std::getline(active_file, id)) {
            id.erase(std::remove_if(id.begin(), id.end(), [](char c) { return std::isspace((unsigned char)c); }), id.end());
        }
        if (id.empty()) {
            uint32_t rosters = blitz::rosters_setting();
            id = blitz::rosters_pack_id();
            bool own = id.empty() && (rosters == 2 || (rosters == 0 && blitz::rom_rebranded()));
            fprintf(stderr, "[pack] rosters: %s\n", own ? "the ROM's own" : !id.empty() ? id.c_str()
                    : blitz::season_content() ? "Blitz 2026 (built in)" : "Blitz 2026, not here: the ROM's own (no 2026 Season)");
            if (own) return {};
        }
        if (id == "none") {
            return {};
        }
        if (!id.empty()) {
            std::filesystem::path user = packs / id / "pack.json";
            if (blitz::file_exists(user)) return user;
            std::filesystem::path bundled = content_pack_file(id);
            return bundled.empty() ? user : bundled;
        }
        return content_pack_file("blitz2026");
    }

    std::string label(const std::filesystem::path& file) {
        return file.filename() == "pack.json" && file.has_parent_path() ? file.parent_path().filename().string() : file.filename().string();
    }

    // The pack file `active` was parsed from. A pack that failed to load never sets it, so nothing of that pack (its
    // files/added, art, sets, team edits) is picked up anywhere (active_pack_dir).
    std::filesystem::path loaded_file;

    // Parses `file` into `active`; throws PackError / json::exception, leaving `active` and `loaded_file` untouched.
    std::string lineup_problem;
    void load_pack_file(const std::filesystem::path& file) {
        std::ifstream in{file};
        if (!in) {
            fail("can't open it");
        }
        json root;
        try {
            root = json::parse(in);
        }
        catch (const json::exception& e) {
            fail(std::string("not valid JSON: ") + e.what());
        }
        std::optional<Pack> parsed = parse(root);
        if (parsed->uv) {
            // Each override's texture, from the pak's files/added (a set without one just stays stock).
            auto read = [&](const std::string& name, std::vector<uint8_t>& to) {
                if (name.empty()) return;
                std::ifstream t{file.parent_path() / "files" / "added" / name, std::ios::binary};
                to.assign(std::istreambuf_iterator<char>(t), {});
            };
            for (blitz::UvEntry& e : parsed->uv->entries) {
                read(e.texture_file, e.texture);
                for (blitz::UvCapTexture& c : e.caps) read(c.file, c.texture);
            }
        }
        // A league pak's current lineup, beside pack.json. One that doesn't read is left out (the opening roster plays), with a
        // notice: it never stops the pak.
        if (parsed->league) {
            std::filesystem::path cur = file.parent_path() / "lineups" / "current.json";
            if (blitz::file_exists(cur)) {
                try {
                    std::ifstream cin_{cur};
                    parse_lineup(json::parse(cin_), *parsed->league);
                }
                catch (const PackError& e) { lineup_problem = e.msg; }
                catch (const json::exception& e) { lineup_problem = e.what(); }
                if (!lineup_problem.empty()) {
                    parsed->league->current.clear();
                    parsed->league->current_label.clear();
                    fprintf(stderr, "[pack] current lineup not used: %s\n", lineup_problem.c_str());
                    blitz::league_notice("League Pak", blitz::league_title(blitz::league_id()) + "'s current lineup couldn't be read: " +
                                                           lineup_problem + ". Playing the opening-day lineup.");
                    lineup_problem.clear();
                }
            }
        }
        active = std::move(parsed);
        loaded_file = file;
        fprintf(stderr, "[pack] '%s' (%s%s%s): %zu %s\n", active->title.c_str(), active->id.c_str(),
                active->version.empty() ? "" : ", version ", active->version.c_str(),
                active->league ? active->league->teams.size() : active->teams.size(), active->league ? "league teams" : "team edits");
    }

    void load_pack() {
        std::filesystem::path file = find_pack_file();
        if (file.empty()) {
            return;
        }
        std::string why;
        try {
            load_pack_file(file);
            return;
        }
        catch (const PackError& e) { why = e.msg; }
        catch (const json::exception& e) { why = e.what(); }
        // A pack that fails contributes nothing: no files, art, sets or team edits (active_pack_dir needs loaded_file).
        active.reset();
        loaded_file.clear();
        if (!blitz::league_selected()) {
            blitz::league_notice("Content Pack", "Content pack \"" + label(file) + "\" wasn't loaded: " + why + ". Playing without it.");
            return;
        }
        // A League pak: our modal, then the NFL 2026 roster pack (the same one League = NFL 2026 plays) if there is one.
        blitz::league_notice("League Pak", blitz::league_title(blitz::league_id()) + " couldn't be loaded: " + why + ". Playing " + "NFL 2026" + ".");
        std::filesystem::path nfl = content_pack_file("blitz2026");
        if (nfl.empty() || nfl == file) return;
        try { load_pack_file(nfl); }
        catch (...) { active.reset(); loaded_file.clear(); }
    }

    // Guest memory access (sign-extended KSEG0 addresses, as the recompiled code holds them).
    gpr guest(uint32_t vaddr) { return (gpr)(int32_t)vaddr; }
    uint8_t rd8(uint8_t* rdram, uint32_t a) { return (uint8_t)MEM_B(0, guest(a)); }
    void wr8(uint8_t* rdram, uint32_t a, uint8_t v) { MEM_B(0, guest(a)) = (int8_t)v; }

    std::string rd_text(uint8_t* rdram, uint32_t a, uint32_t len) {
        std::string s;
        for (uint32_t i = 0; i < len; i++) {
            char c = (char)rd8(rdram, a + i);
            if (c == '\0') break;
            s += c;
        }
        return s;
    }
    void wr_text(uint8_t* rdram, uint32_t a, const std::string& s, uint32_t len) {
        for (uint32_t i = 0; i < len; i++) {
            wr8(rdram, a + i, i < s.size() ? (uint8_t)s[i] : 0);
        }
    }

    std::optional<std::string> franchise_of(const std::string& nickname) {
        for (const Franchise& f : franchises) {
            for (const char* n : f.nicknames) {
                if (nickname == n) return std::string{f.id};
            }
        }
        return std::nullopt;
    }

    uint32_t block(uint32_t index) { return block_base + index * block_size; }


    std::vector<std::string> franchise_by_slot;  // after the latest apply(); written on the game thread only
    std::mutex franchise_mutex;                  // held for writes, and for team_franchises() (the Roster Room's thread)
    void set_franchises(std::vector<std::string> v) {
        std::lock_guard lock{franchise_mutex};
        franchise_by_slot = std::move(v);
    }

    // The pack's team edits on the store's records (both engines), and each replaced announcer bank's VS pause.
    void edit_teams(blitz::teamdata::Store& st, const Pack& pack) {
        for (const TeamEdit& te : pack.teams) {
            blitz::teamdata::Team* t = st.find(te.franchise);
            if (!t) continue;
            if (te.city) t->set_city(*te.city);
            if (te.nickname) t->set_nickname(*te.nickname);
            if (te.select) t->set_select(*te.select);
            if (te.abbr) t->set_abbr(*te.abbr);
            for (int k = 0; k < 5; k++) {
                if (te.ratings[k]) t->set_rating(k, *te.ratings[k]);
            }
            for (const PlayerEdit& pe : te.players) {
                if (pe.last) t->set_last(pe.slot, *pe.last);
                if (pe.number) t->set_number(pe.slot, *pe.number);
                if (pe.size) t->set_scale(pe.slot, *pe.size);
                if (pe.skin) t->set_skin(pe.slot, *pe.skin);
                if (pe.heavy) t->set_heavy(pe.slot, *pe.heavy);
                if (pe.clear_call) t->clear_call(pe.slot);
            }
        }
        // Replaced announcer calls: the VS pause after the full name follows the new call's length.
        for (const blitz::teamdata::Team& t0 : st.slots()) {
            blitz::teamdata::Team* t = st.find(t0.franchise);
            std::string bank = t->nickname().substr(0, 8);
            for (char& c : bank) c = (char)std::tolower((unsigned char)c);
            int pause = blitz::announcer_vs_pause(bank);
            if (pause > 0) t->set_vs_pause(pause);
        }
    }

    // Every expected name the pack checks (its players' "expect"), or the first that doesn't match.
    std::optional<std::string> check_expects(blitz::teamdata::Store& st, const Pack& pack) {
        for (const TeamEdit& te : pack.teams) {
            const blitz::teamdata::Team* t = st.find(te.franchise);
            for (const PlayerEdit& pe : te.players) {
                if (!pe.expect_last || !t) continue;
                std::string have = t->last(pe.slot);
                if (have != *pe.expect_last)
                    return te.franchise + " slot " + std::to_string(pe.slot) + " is \"" + have + "\", not \"" + *pe.expect_last + "\"";
            }
        }
        return std::nullopt;
    }

    void wr32(uint8_t* rdram, uint32_t a, uint32_t v) { MEM_W(0, guest(a)) = (int32_t)v; }

    // A league team's players: the base team's go (unnamed slots are blank, and no NFL name calls), then the list's.
    void set_league_players(blitz::teamdata::Team& lt, const std::vector<PlayerEdit>& players) {
        for (int slot = 0; slot < (int)players_per_team; slot++) {
            if (slot < 15) lt.set_last(slot, "");
            lt.clear_call(slot);
        }
        for (const PlayerEdit& pe : players) {
            if (pe.last) lt.set_last(pe.slot, *pe.last);
            if (pe.number) lt.set_number(pe.slot, *pe.number);
            if (pe.size) lt.set_scale(pe.slot, *pe.size);
            if (pe.skin) lt.set_skin(pe.slot, *pe.skin);
            if (pe.heavy) lt.set_heavy(pe.slot, *pe.heavy);
        }
    }

    // A league pak's teams, each built on its base franchise's record in `st` (the NFL teams as loaded): the records
    // and their clash matrix. Both engines (team+ blocks, the original game's tables) take them as they are.
    std::pair<std::vector<blitz::teamdata::Team>, std::vector<std::vector<bool>>> build_league(uint8_t* rdram, const League& lg,
                                                                                            blitz::teamdata::Store& st) {
        std::map<std::string, size_t> slot_of;  // franchise -> its index in the store
        {
            std::vector<std::string> by = st.franchise_of_slot();
            for (size_t i = 0; i < by.size(); i++) if (!by[i].empty()) slot_of[by[i]] = i;
        }
        const uint32_t n = (uint32_t)lg.teams.size();
        std::vector<std::string> owner(n);   // whose home uniform each team wears (for the clash matrix)
        std::vector<uint16_t> jersey(n);
        std::vector<bool> own_jersey(n, false);  // its own home jersey file: no NFL base clash rule
        std::vector<blitz::teamdata::Team> league(n);
        for (uint32_t k = 0; k < n; k++) {
            const LeagueTeam& t = lg.teams[k];
            blitz::teamdata::Team& lt = league[k];
            lt = *st.find(t.base);
            lt.franchise.clear();  // a league team, not an NFL franchise
            owner[k] = t.base;
            auto uniform = [&](const std::optional<std::string>& ref, int side) {
                if (!ref) return;
                std::string f = ref->substr(0, ref->find('.'));
                int from = ref->find(".away") != std::string::npos ? 1 : ref->find(".home") != std::string::npos ? 0 : side;
                const blitz::teamdata::Team* src = st.find(f);
                for (int part = 0; part < 10; part++) lt.set_uniform_part(part, side, src->uniform_part(part, from));
                if (side == 0) owner[k] = f;
            };
            uniform(t.uniform_home, 0);
            uniform(t.uniform_away, 1);
            for (auto& [slot, name] : t.uniform_files) {
                int32_t idx = blitz::fs_file_index(name);
                if (idx < 0 || (uint32_t)idx >= blitz::fs_ram_count(rdram)) continue;  // not added (or an old save state)
                lt.set_uniform_part((int)(slot / 2), (int)(slot % 2), (uint16_t)(idx + 1));
                if (slot == 5 * 2) own_jersey[k] = true;
            }
            jersey[k] = lt.uniform_part(5, 0);
            lt.set_city(t.city);
            lt.set_nickname(t.nickname);
            lt.set_select(t.select);
            lt.set_abbr(t.abbr);
            for (int i = 0; i < 5; i++) {
                if (t.ratings[i]) lt.set_rating(i, *t.ratings[i]);
            }
            if (t.cpu_skill) lt.set_cpu_skill(*t.cpu_skill);
            // The right side's VS helmet: its own image (facing left) instead of the left one mirrored.
            if (t.vs_helmet_right) {
                int32_t idx = blitz::fs_file_index(*t.vs_helmet_right);
                if (idx >= 0 && (uint32_t)idx < blitz::fs_ram_count(rdram)) lt.set_vs_helmet_right((uint16_t)(idx + 1));
            }
            set_league_players(lt, t.players);
        }
        // Uniform clashes: the same home jersey always clashes; otherwise as the owners' NFL teams do,
        // plus any the pak lists.
        auto listed = [&](uint32_t a, uint32_t b) {
            const auto& c = lg.teams[a].clashes_with;
            return std::find(c.begin(), c.end(), lg.teams[b].id) != c.end();
        };
        std::vector<std::vector<bool>> clash(n, std::vector<bool>(n, false));
        for (uint32_t i = 0; i < n; i++)
            for (uint32_t j = i; j < n; j++)
                clash[i][j] = clash[j][i] = i == j || jersey[i] == jersey[j] || listed(i, j) || listed(j, i) ||
                                            (!own_jersey[i] && !own_jersey[j] && st.clashes(slot_of.at(owner[i]), slot_of.at(owner[j])));
        return {std::move(league), std::move(clash)};
    }

    // The 1-player CPU ladder (main, resident) and its last picks (ovl_b): the pak's tiers, or its teams two at a time
    // in pak order.
    void write_league_ladder(uint8_t* rdram, const League& lg) {
        const uint32_t n = (uint32_t)lg.teams.size();
        auto index_of = [&](const std::string& id) {
            for (uint32_t k = 0; k < n; k++) if (lg.teams[k].id == id) return (int32_t)k;
            return (int32_t)0;
        };
        std::vector<std::vector<int32_t>> tiers;
        for (const auto& tier : lg.ladder) {
            auto& row = tiers.emplace_back();
            for (const std::string& id : tier) row.push_back(index_of(id));
        }
        if (tiers.empty()) {
            for (uint32_t k = 0; k < n && tiers.size() < 9; k += 2) {
                auto& row = tiers.emplace_back();
                for (uint32_t i = k; i < std::min(n, k + 2); i++) row.push_back((int32_t)i);
            }
        }
        for (uint32_t tier = 0; tier < 9; tier++) {
            for (uint32_t w = 0; w < 5; w++) {
                int32_t v = tier < tiers.size() && w < tiers[tier].size() ? tiers[tier][w] : -1;
                wr32(rdram, ladder_tiers + tier * 0x14 + 4 * w, (uint32_t)v);
            }
        }
        for (uint32_t w = 0; w < 4; w++) {
            int32_t v = w < lg.ladder_done.size() ? index_of(lg.ladder_done[w]) : (int32_t)((n - 1 - w % n + n) % n);
            wr32(rdram, ladder_done_teams + 4 * w, (uint32_t)v);
        }
    }

#if BLITZ_TEAMPLUS
    // A league pak: its teams take slots 0..n-1, each built on its base franchise's block, and a
    // terminator at slot n ends the list (as team+ ends its own at 32). Idempotent per ovl_b load.
    std::optional<std::string> apply_league(uint8_t* rdram, const League& lg) {
        blitz::teamdata::Store& st = blitz::teamdata::store();  // the NFL teams as loaded, to build the league's on
        st.write(rdram);  // the NFL teams (with any drop-in art) stay in the blocks past the league's, as before
        const uint32_t n = (uint32_t)lg.teams.size();
        auto [league, clash] = build_league(rdram, lg, st);
        st.replace(std::move(league), clash);
        st.write(rdram);
        wr32(rdram, block(n), 0xFFFFFFFF);

        wr8(rdram, team_count_bytes, (uint8_t)n);
        wr8(rdram, team_count_bytes + 2, (uint8_t)n);
        write_league_ladder(rdram, lg);
        set_franchises(std::vector<std::string>(n));
        return std::nullopt;
    }

    // Each block's franchise, read only (no pack applied); empty unless the ROM's teams are exactly
    // the franchises this build knows. Standard's 32-team Season needs it with or without a pack.
    std::vector<std::string> recognise(uint8_t* rdram) {
        uint32_t count = 0;
        while (count < max_blocks && (int32_t)MEM_W(0, guest(block(count))) >= 0) {
            count++;
        }
        if (count != franchises.size()) return {};
        std::vector<std::string> out(count);
        for (uint32_t i = 0; i < count; i++) {
            auto f = franchise_of(rd_text(rdram, block(i) + t_name, 16));
            if (!f || std::find(out.begin(), out.end(), *f) != out.end()) return {};
            out[i] = *f;
        }
        return out;
    }

    // Apply the pack to the freshly loaded ovl_b data. Returns a problem description, or nothing.
    std::optional<std::string> apply(uint8_t* rdram, const Pack* pack_ptr) {
        static const Pack no_pack{};
        const Pack& pack = pack_ptr ? *pack_ptr : no_pack;
        // Read the blocks the ROM has (until a negative first word, as tp_count_teams does).
        uint32_t count = 0;
        while (count < max_blocks && (int32_t)MEM_W(0, guest(block(count))) >= 0) {
            count++;
        }
        if (count != franchises.size()) {
            return "the ROM has " + std::to_string(count) + " teams; this pack needs " + std::to_string(franchises.size());
        }
        std::map<std::string, uint32_t> slot_of;  // franchise -> current slot
        for (uint32_t i = 0; i < count; i++) {
            std::string nick = rd_text(rdram, block(i) + t_name, 16);
            auto f = franchise_of(nick);
            if (!f || slot_of.count(*f)) {
                return "team " + std::to_string(i) + " (\"" + nick + "\") isn't a franchise this build knows";
            }
            slot_of[*f] = i;
        }
        // From here the teams are edited in the team store (team_store.h) and written back once.
        std::vector<std::string> by_slot(count);
        for (auto& [f, i] : slot_of) by_slot[i] = f;
        blitz::teamdata::Store& st = blitz::teamdata::store();
        st.load(rdram, by_slot);
        // Art drop-in: each franchise's asset ids from the drop-in ROM (league teams are built on them too).
        if (blitz::art_active()) {
            for (const std::string& f : by_slot)
                if (const auto* ids = blitz::art_assets_of(f)) st.find(f)->set_art(*ids);
        }
        if (auto problem = check_expects(st, pack)) return problem;

        if (pack.league) {
            return apply_league(rdram, *pack.league);
        }

        // Reorder: the store's slot order and the clash matrix. Advanced only: Standard keeps the ROM's
        // slots, since a saved Season names teams by slot (team+'s 31-team seasons, and ours with
        // Houston, whose divisions season32.cpp assigns by franchise).
        if (!pack.order.empty() && blitz::advanced_mode()) st.reorder(pack.order);  // the clash rows go with the teams
        set_franchises(st.franchise_of_slot());

        edit_teams(st, pack);
        st.keep_packed();
        st.write(rdram);
        return std::nullopt;
    }
#endif
}

namespace blitz {
    std::optional<std::string> franchise_of_nickname(const std::string& nickname) {
        return franchise_of(nickname);
    }

    // A team's full name as the game has it: the ROM's city and nickname with the pack's edits ("Las Vegas Raiders",
    // Houston's from the 2026 Season pak). The crew panel and the Roster Room show it; no club's name is written into
    // the app for them (2026-11-13). The franchise id when the team isn't in the store.
    std::string team_display_name(const std::string& franchise) {
        for (const blitz::teamdata::Team& t : blitz::teamdata::store().slots()) {
            if (t.franchise != franchise) continue;
            std::string city(t.city_name.data(), strnlen(t.city_name.data(), t.city_name.size()));
            std::string nick = t.nickname();
            return city.empty() ? nick : nick.empty() ? city : city + " " + nick;
        }
        return franchise;
    }

    // Franchise id of each team index, as of the latest ovl_b load (empty before the first).
    // A copy: the Roster Room reads it from its own thread while an ovl_b load can replace it.
    std::vector<std::string> team_franchises() {
        std::lock_guard lock{franchise_mutex};
        return franchise_by_slot;
    }

    // The active pack's season; a pack without one (or no pack) uses the built-in pack's.
    const SeasonData* pack_season() {
        std::call_once(load_once, load_pack);
        if (active && active->season) {
            return &*active->season;
        }
        std::optional<SeasonData>& builtin = builtin_season;
        std::call_once(builtin_once, [] {
            std::optional<SeasonData>& builtin = builtin_season;
            std::filesystem::path file = content_pack_file("blitz2026");
            if (file.empty()) {
                fprintf(stderr, "[pack] no built-in season (no 2026 Season: Advanced steps aside)\n");
                return;
            }
            try {
                std::ifstream in{file};
                builtin = parse(json::parse(in)).season;
            }
            catch (...) {
                fprintf(stderr, "[pack] no built-in season (%s)\n", file.string().c_str());
            }
        });
        return builtin ? &*builtin : nullptr;
    }

    std::string active_pack_id() {
        std::call_once(load_once, load_pack);
        return active ? active->id : std::string{};
    }

    // The active pack's folder (its files/ are game images, applied at art_init), or empty.
    std::filesystem::path active_pack_dir() {
        std::call_once(load_once, load_pack);  // only a pack that parsed: a rejected one adds nothing
        return !active || loaded_file.empty() || !blitz::file_exists(loaded_file) ? std::filesystem::path{} : loaded_file.parent_path();
    }

    // At on_init, before the file system loads: a league pak's files/added/*.wms become new game files
    // (found by index; the team's block points at them), e.g. each team's right-side VS helmet.
    void league_register_files() {
        std::filesystem::path dir = active_pack_dir();
        if (dir.empty()) return;
        std::error_code ec;
        if (!std::filesystem::is_directory(dir / "files" / "added", ec)) return;
        size_t n = 0;
        for (const auto& e : std::filesystem::directory_iterator(dir / "files" / "added", ec)) {
            std::string name = e.path().filename().string();
            for (char& c : name) c = (char)std::tolower((unsigned char)c);
            if (e.path().extension() != ".wms" && e.path().extension() != ".WMS") continue;
            std::ifstream f{e.path(), std::ios::binary};
            std::vector<uint8_t> data{std::istreambuf_iterator<char>(f), {}};
            if (data.size() < 32 || data[0] != 'w' || data[1] != 'n' || !blitz::fs_register_file(name, std::move(data))) {
                blitz::league_notice("League Pak", "League pak file \"" + name + "\" wasn't added (a .wms of at most 14 characters).");
                continue;
            }
            n++;
        }
        if (n) fprintf(stderr, "[pack] %zu league file(s) added\n", n);
    }

    // A league pak (Arcade only, no Advanced, no Season) is active.
    bool league_active() {
        std::call_once(load_once, load_pack);
        return active && active->league;
    }

    const LeagueRules* league_rules() {
        if (!league_active() || !active->league->rules) return nullptr;
        return &*active->league->rules;
    }

    const LeaguePlayoff* league_playoff() {
        if (!league_active() || !active->league->playoff || !active->league->playoff->problem.empty()) return nullptr;
        return &*active->league->playoff;
    }

    std::string league_playoff_problem() {
        if (!league_active() || !active->league->playoff) return "";
        return active->league->playoff->problem;
    }

    // The active league pak's team ids in store order (a team's index is its slot), or empty. Playoffs (playoff.cpp)
    // finds its teams by these: a pak's scoreboard codes may repeat.
    std::vector<std::string> league_team_ids() {
        std::vector<std::string> ids;
        if (!league_active()) return ids;
        for (const LeagueTeam& t : active->league->teams) ids.push_back(t.id);
        return ids;
    }

    std::vector<LeagueTeamBrief> league_team_briefs() {
        std::vector<LeagueTeamBrief> out;
        if (!league_active()) return out;
        for (const LeagueTeam& t : active->league->teams) out.push_back({t.id, t.base, t.city, t.nickname, t.abbr});
        return out;
    }

    // The active league's team with this pak id: its index in the store (the pak's order), or -1. Export ROM's playoff
    // field (export_rom.cpp install_cart_season).
    int league_team_index(const std::string& id) {
        if (!league_active()) return -1;
        const auto& teams = active->league->teams;
        for (size_t k = 0; k < teams.size(); k++)
            if (teams[k].id == id) return (int)k;
        return -1;
    }

    // Pick Your Crew (crew.cpp): the team's opening players, its bench, then its current lineup's (a field a current
    // player leaves out is the opening one's at that slot).
    std::vector<LeagueCrewPlayer> league_crew_players(const std::string& id) {
        std::vector<LeagueCrewPlayer> out;
        int k = league_team_index(id);
        if (k < 0) return out;
        const LeagueTeam& lt = active->league->teams[(size_t)k];
        auto add = [&](const PlayerEdit& pe, const PlayerEdit* under, bool current) {
            LeagueCrewPlayer p;
            p.slot = pe.slot;
            p.current = current;
            p.last = pe.last ? *pe.last : under && under->last ? *under->last : "";
            p.number = pe.number ? *pe.number : under && under->number ? *under->number : -1;
            p.skin = pe.skin ? *pe.skin : under && under->skin ? *under->skin : -1;
            p.heavy = pe.heavy ? *pe.heavy : under && under->heavy ? *under->heavy : 0;
            out.push_back(p);
        };
        for (const PlayerEdit& pe : lt.players) add(pe, nullptr, false);
        for (const PlayerEdit& pe : lt.bench) {
            add(pe, nullptr, false);
            out.back().bench = true;
        }
        auto it = active->league->current.find(id);
        if (it != active->league->current.end()) {
            for (const PlayerEdit& pe : it->second.players) {
                const PlayerEdit* under = nullptr;
                for (const PlayerEdit& o : lt.players) if (o.slot == pe.slot) under = &o;
                add(pe, under, true);
            }
        }
        return out;
    }

    // The active league's team count (0 without one).
    int league_team_count() { return league_active() ? (int)active->league->teams.size() : 0; }

    // A league team's uniform sets (team: its index in the store, which is the pak's order), numbered as the Uniform
    // Picker counts them: 0 home, 1 away, 2 + k its k-th alternate ("uniform_sets" entries other than home and away).
    namespace {
        const LeagueTeam* league_team(int team) {
            if (!league_active() || team < 0 || (size_t)team >= active->league->teams.size()) return nullptr;
            return &active->league->teams[(size_t)team];
        }
        const LeagueTeam::Set* league_set(const LeagueTeam& t, int set) {
            int alt = -1;
            for (const LeagueTeam::Set& s : t.sets) {
                if (set == 0 && s.id == "home") return &s;
                if (set == 1 && s.id == "away") return &s;
                if (s.id != "home" && s.id != "away" && ++alt == set - 2) return &s;
            }
            return nullptr;
        }
        std::string league_set_id(const LeagueTeam& t, int set) {
            if (set == 0) return "home";
            if (set == 1) return "away";
            const LeagueTeam::Set* s = league_set(t, set);
            return s ? s->id : "";
        }
    }
    // A set's name ("" when the pak gives none) and shade (1 a colour jersey, 0 a white one, -1 not said).
    std::string league_set_name(int team, int set) {
        const LeagueTeam* t = league_team(team);
        const LeagueTeam::Set* s = t ? league_set(*t, set) : nullptr;
        return s ? s->name : "";
    }
    int league_set_dark(int team, int set) {
        const LeagueTeam* t = league_team(team);
        const LeagueTeam::Set* s = t ? league_set(*t, set) : nullptr;
        return s && s->dark ? (*s->dark ? 1 : 0) : -1;
    }
    // Whether the pak lists these two sets as a clash (either way round). False when it lists no set clashes.
    bool league_sets_clash(int team_a, int set_a, int team_b, int set_b) {
        const LeagueTeam* a = league_team(team_a);
        const LeagueTeam* b = league_team(team_b);
        if (!a || !b) return false;
        std::string ia = league_set_id(*a, set_a), ib = league_set_id(*b, set_b);
        auto lists = [](const LeagueTeam& x, const std::string& xs, const LeagueTeam& y, const std::string& ys) {
            for (const LeagueTeam::Set& s : x.sets) {
                if (s.id != xs) continue;
                for (const auto& [team, set] : s.clashes) if (team == y.id && set == ys) return true;
            }
            return false;
        };
        return lists(*a, ia, *b, ib) || lists(*b, ib, *a, ia);
    }
    // The pak lists clashes per set (then they decide; the team-level clash matrix only picks the game's first try).
    bool league_has_set_clashes() {
        if (!league_active()) return false;
        for (const LeagueTeam& t : active->league->teams)
            for (const LeagueTeam::Set& s : t.sets)
                if (!s.clashes.empty()) return true;
        return false;
    }

    // League Lineups (season_settings.cpp): the label of a pak's current lineup ("as of Nov 28") from its file, or "" when
    // there is none (or it can't be read: the pak plays its opening roster and the game says so at launch).
    std::string league_current_label(const std::filesystem::path& pack_dir) {
        try {
            std::ifstream in{pack_dir / "lineups" / "current.json"};
            if (!in) return {};
            json j = json::parse(in);
            if (!j.is_object() || j.value("format", "") != "blitz-lineup/1") return {};
            std::string text = j.value("as_of_text", "");
            if (!text.empty()) return text;
            std::string d = j.value("as_of", "");
            return d.empty() ? std::string{} : "as of " + lineup_date(d);
        }
        catch (...) { return {}; }
    }

    // The active league pak's per-set texture coordinates (uv_overrides.cpp), or nullptr.
    const UvOverrides* league_uv_overrides() {
        if (!league_active() || !active->uv) return nullptr;
        return &*active->uv;
    }

    // Export ROM (export_rom.cpp): a uniform part's file id as the cart wears it: a league set's "cart_files" texture
    // in place of the set's own file (ids are TOC index + 1, as the team blocks hold them); any other id as it is.
    uint16_t league_cart_part(uint16_t id) {
        if (id == 0 || !league_active()) return id;
        for (const auto& [own, cart] : active->league->cart_files) {
            int32_t a = fs_file_index(own), b = fs_file_index(cart);
            if (a >= 0 && b >= 0 && id == (uint16_t)(a + 1)) return (uint16_t)(b + 1);
        }
        return id;
    }
    // How many set parts an exported cart wears from "cart_files" (the export's log).
    size_t league_cart_files() { return league_active() ? active->league->cart_files.size() : 0; }

    // A league team's alternates (uniform_sets), by its index in the store (the pak's order), or nullptr.
    const std::vector<LeagueUniformSet>* league_uniform_sets(int team) {
        if (!league_active() || team < 0 || (size_t)team >= active->league->teams.size()) return nullptr;
        const auto& sets = active->league->teams[(size_t)team].uniform_sets;
        return sets.empty() ? nullptr : &sets;
    }
}

extern "C" void func_8027A808(uint8_t* rdram, recomp_context* ctx);  // a text object's colour (handle, ARGB)

namespace {
    constexpr uint32_t menu_mode = 0x8028B998, menu_direction = 0x802B87B0;  // mode 0 Arcade .. 3 Play Editor; 1 up, 2 down

    bool mode_off(int mode) {
        if (!blitz::league_active()) return false;
        const League& lg = *active->league;
        // Season is the pak's Playoffs when its bracket can be a season (adv_mode.cpp, adv_engine.cpp), else off.
        return (mode == 2 && !blitz::playoffs_only_mode()) || (mode == 1 && !lg.tournament) || (mode == 3 && !lg.play_editor);
    }
    // The app's main menu only (Export ROM asks mode_off: a playoff cart still needs the pak's Tournament): with a
    // league pak's Playoffs, TOURNAMENT is grey and skipped too, so the choice reads Arcade or Playoffs (team, 1.1.0).
    bool menu_off(int mode) { return mode_off(mode) || (mode == 1 && blitz::league_active() && blitz::playoffs_only_mode()); }

    // Darker than the game's unselected grey (0xFF666666), at the entries' handles (sp+0x30 + 4*mode).
    void grey_off_modes(uint8_t* rdram, recomp_context* ctx) {
        recomp_context saved = *ctx;
        int32_t sp = (int32_t)ctx->r29;
        for (int k = 0; k < 4; k++) {
            if (!menu_off(k)) continue;
            ctx->r4 = (gpr)(int32_t)MEM_W(0x30 + 4 * k, (gpr)sp);
            ctx->r5 = (gpr)(int32_t)0xFF2A2A2A;
            func_8027A808(rdram, ctx);
        }
        *ctx = saved;
    }
}

namespace {
    // The main menu's PLAYOFFS entry with no bracket season in play (playoff.cpp): onto Season and into it, the way a
    // player would (a DOWN, which the game steps; the step lands on Season; then A once the menu has redrawn). Writing the
    // mode alone isn't enough: the game's highlight and help follow the step, and confirming without them hangs the menu.
    std::atomic<int> go_season{0};  // 1 DOWN sent, 2 on Season (A next)
}

namespace blitz {
    void inject_press(int port, uint16_t buttons, int ms);  // dev_input.cpp
    void league_menu_go_season() {
        if (!league_active() || mode_off(2)) return;
        go_season = 1;
        inject_press(0, 0x0400, 120);  // D-pad down
    }

    // Export ROM (export_rom.cpp): whether a league pak plays this main-menu mode (0 Arcade .. 3 Play Editor).
    bool league_plays_mode(int mode) { return league_active() && !mode_off(mode); }
}

// Main menu (main func_80256AA0) with a league pak: only its modes can be picked. 0: after the entries
// are made (0x80256D30); 1: where UP and DOWN meet (0x802570E4, v0 stays 0xF); 2: after the redraw's grey
// loop (0x8025712C); 3: before the button dispatch (0x80257250, s0 = the button).
extern "C" void blitz_league_menu(uint8_t* rdram, recomp_context* ctx, int32_t where) {
    if (!blitz::league_active()) return;
    int32_t mode = MEM_W(0, guest(menu_mode));
    switch (where) {
        case 0: {
            if (menu_off(mode)) MEM_W(0, guest(menu_mode)) = 0;
            grey_off_modes(rdram, ctx);
            // Once per league pack (a restart in place can bring another). None for a pak with Playoffs: its menu
            // speaks for itself (Arcade or PLAYOFFS, TOURNAMENT grey; the team, 1.1.0).
            static std::string told;
            if (told != active->id && !blitz::playoffs_only_mode()) {
                told = active->id;
                const League& lg = *active->league;
                std::vector<std::string> on{"Arcade"};
                if (lg.tournament) on.push_back("Tournament");
                if (lg.play_editor) on.push_back("Play Editor");
                std::string modes;
                for (size_t i = 0; i < on.size(); i++) modes += (i == 0 ? "" : i + 1 == on.size() ? " and " : ", ") + on[i];
                blitz::league_menu_notice(active->title, modes);  // our modal, with a way back to NFL 2026 (season_settings.cpp)
            }
            break;
        }
        case 1: {
            int32_t dir = MEM_W(0, guest(menu_direction)) == 1 ? -1 : 1;
            for (int i = 0; i < 4 && menu_off(mode); i++) mode = (mode + dir + 4) % 4;
            if (go_season.load() == 1) {
                mode = 2;
                go_season = 2;
            }
            MEM_W(0, guest(menu_mode)) = mode;
            break;
        }
        case 2:
            grey_off_modes(rdram, ctx);
            if (go_season.load() == 2 && mode == 2) {
                go_season = 0;
                blitz::inject_press(0, 0x8000, 120);  // A on Season
            }
            break;
        case 3:
            if (menu_off(mode)) {
                MEM_W(0, guest(menu_mode)) = 0;
                ctx->r16 = 0;
            }
            break;
    }
}

namespace {
    // VS screen, before it draws (blitz_league_bank): each side's helmet for the set it will wear (pack.json
    // "set_vs_helmets"), else the team's own pair. Only a team with set helmets is touched; the left side sets the slot's
    // left image and the right side its right-facing one, so a team playing itself keeps each side's set. The next menu
    // load puts the store's pair back (only the VS screen reads them).
    void league_vs_helmets(uint8_t* rdram) {
        if (!blitz::league_active()) return;
        std::string coming[2];
        bool asked = false;
        for (int side = 0; side < 2; side++) {
            int32_t slot = MEM_W(0, guest(0x802EA434 + 4 * (uint32_t)side));
            int k = slot >= 0 ? blitz::team_of_slot(slot) : -1;
            if (k < 0 || (size_t)k >= active->league->teams.size()) continue;
            const LeagueTeam& t = active->league->teams[(size_t)k];
            const blitz::teamdata::Team* rec = blitz::teamdata::store().at((size_t)k);
            if (t.set_vs.empty() || !rec) continue;
            if (!asked) {
                blitz::uniform_coming_sets(rdram, coming);
                asked = true;
            }
            uint16_t id = side == 0 ? rec->vs_left : rec->vs_right;
            std::string shown = "the team's";
            if (auto it = t.set_vs.find(coming[side]); it != t.set_vs.end()) {
                int32_t idx = blitz::fs_file_index(side == 0 ? it->second.first : it->second.second);
                if (idx >= 0 && (uint32_t)idx < blitz::fs_ram_count(rdram)) {
                    id = (uint16_t)(idx + 1);
                    shown = side == 0 ? it->second.first : it->second.second;
                }
            }
            blitz::teamdata::live::set_vs_helmet(rdram, slot, side, id);
            fprintf(stderr, "[uniform] VS %s: %s wears %s, helmet %s\n", side == 0 ? "left" : "right", t.id.c_str(),
                    coming[side].empty() ? "?" : coming[side].c_str(), shown.c_str());
        }
    }
}

// VS screen (main 0x8024C528, before the banks load): each team's announcer bank name, nickname[0:8]
// lowercased, at 0x802EF6B5 (team 0) and 0x802EA590 (team 1). A league team is silent ("none", a bank
// that doesn't exist: every call is skipped, as for the Texans) or uses its base franchise's calls.
extern "C" void blitz_league_bank(uint8_t* rdram) {
    if (!blitz::league_active()) return;
    for (uint32_t buf : {0x802EF6B5u, 0x802EA590u}) {
        std::string have = rd_text(rdram, buf, 8);
        for (char& c : have) c = (char)std::tolower((unsigned char)c);
        std::string bank = "zznone";
        for (const LeagueTeam& t : active->league->teams) {
            std::string nick = t.nickname.substr(0, 8);
            for (char& c : nick) c = (char)std::tolower((unsigned char)c);
            if (nick != have || t.announcer != "base") continue;
            for (const Franchise& f : franchises) {
                if (t.base == f.id) bank = f.nicknames.front();
            }
            for (char& c : bank) c = (char)std::tolower((unsigned char)c);
            bank = bank.substr(0, 8);
        }
        wr_text(rdram, buf, bank, 8);
    }
    league_vs_helmets(rdram);
}

namespace {
    constexpr uint32_t adv_rec_week = 0x802EF6F1;  // the season record's week (main bss; adv_season.cpp)
}

namespace blitz {
    // The week whose lineup the game lays (lineup_now's argument): with Advanced on, the season record's week, in every
    // mode; else -1. Pick Your Crew shows the same lineup (crew.cpp), so a row left alone is the player who plays.
    int game_lineup_week(uint8_t* rdram) { return blitz::advanced_mode() ? (int)rd8(rdram, adv_rec_week) : -1; }
}

namespace {

    // The weekly lineup (rosters_live.cpp) over the Blitz 2026 pack's 15 slots per team, then each team's saved crew
    // (Roster Room, Pick Your Crew: crew.cpp) over that: name, number, body and skin shade (where one's been
    // picked). A slot whose player changes loses the announcer's name call. Laid over the packed teams each time
    // (team_store.h), so a crew taken away goes too; only the player records are written.
    void write_player(blitz::teamdata::Team& t, int s, const blitz::LineupPlayer& lp) {
        if (t.last(s) != lp.last) {
            t.set_last(s, lp.last);
            t.clear_call(s);
        }
        t.set_number(s, lp.number);
        t.set_heavy(s, lp.heavy);
        if (lp.skin >= 0) t.set_skin(s, lp.skin);
    }

    // The NFL's live CPU skill (Settings → Teams → CPU Skill, rosters_live.cpp) over the store's teams, or 1999's own (as
    // packed) when it's off or nothing has downloaded. Returns a text for the values in the store now, to compare.
    std::string lay_cpu_skill() {
        blitz::teamdata::Store& st = blitz::teamdata::store();
        auto live = blitz::cpu_skill_live();
        std::string sig = live ? live->label() + ":" : "1999:";
        for (const std::string& f : franchise_by_slot) {
            blitz::teamdata::Team* t = st.find(f);
            if (!t) continue;
            auto it = live ? live->skill.find(f) : std::map<std::string, int>::const_iterator{};
            int v = live && it != live->skill.end() ? it->second : st.packed_cpu(f);
            if (v >= 0) t->set_cpu_skill(v);
            sig += f + std::to_string(v) + ",";
        }
        return sig;
    }
    std::string skill_laid;  // lay_cpu_skill's text for what the game's tables hold (the game thread's)

    void log_cpu_skill(const std::string& sig) {
        static std::string logged;
        if (logged == sig) return;
        logged = sig;
        blitz::teamdata::Store& st = blitz::teamdata::store();
        auto live = blitz::cpu_skill_live();
        std::string line = live ? live->label() : "1999 (the game's own)";
        line += " (";
        bool first = true;
        for (const std::string& f : franchise_by_slot) {
            if (blitz::teamdata::Team* t = st.find(f)) {
                line += (first ? "" : ", ") + f + " " + std::to_string((int)t->cpu);
                first = false;
            }
        }
        fprintf(stderr, "[skill] NFL CPU skill: %s)\n", line.c_str());
    }

    // The lineup's players, then (crews) each team's saved crew, over the packed teams in the store.
    void lay_players(const std::shared_ptr<const blitz::Lineup>& lineup, bool crews) {
        blitz::teamdata::Store& st = blitz::teamdata::store();
        st.restore_packed();
        lay_cpu_skill();
        for (const std::string& f : franchise_by_slot) {
            blitz::teamdata::Team* t = st.find(f);
            if (!t) continue;
            if (lineup) {
                auto it = lineup->teams.find(f);
                if (it != lineup->teams.end()) {
                    for (int s = 0; s < 15; s++)
                        if (it->second[(size_t)s]) write_player(*t, s, *it->second[(size_t)s]);
                }
            }
            if (crews)
                for (const auto& [s, lp] : blitz::crew_players(f))
                    if (s >= 0 && s < 15) write_player(*t, s, lp);
        }
    }

    // A league pak's lineup: the opening roster (pack.json) or, where the pak has one and League Lineups says Current,
    // each listed team's current players (and ratings), over the store's league teams. Laid fresh each time, so the choice
    // flips either way; the next game (or menu load) reads it, like the NFL's Lineups. write: the running game too.
    int league_laid = -1;  // the choice last laid on the store (0 opening, 1 current), -1 before the first
    void league_lineup_lay(uint8_t* rdram, bool write, bool only_if_changed = false) {
        if (!active || !active->league || active->league->current.empty()) return;
        const League& lg = *active->league;
        const bool current = blitz::league_lineup_current();
        if (only_if_changed && league_laid == (int)current) return;
        league_laid = (int)current;
        blitz::teamdata::Store& st = blitz::teamdata::store();
        for (size_t k = 0; k < lg.teams.size(); k++) {
            blitz::teamdata::Team* t = st.at(k);
            if (!t) break;
            const LeagueTeam& lt = lg.teams[k];
            auto it = current ? lg.current.find(lt.id) : lg.current.end();
            const League::CurrentTeam* ct = it == lg.current.end() ? nullptr : &it->second;
            set_league_players(*t, ct ? ct->players : lt.players);
            for (int i = 0; i < 5; i++) {
                const std::optional<int>& r = ct && ct->ratings[i] ? ct->ratings[i] : lt.ratings[i];
                if (r) t->set_rating(i, *r);
            }
        }
        static int logged = -1;
        if (logged != (int)current) {
            logged = (int)current;
            fprintf(stderr, "[rosters] league lineup: %s\n", current ? ("All Starters, " + lg.current_label).c_str() : "2026 (opening day)");
        }
#if BLITZ_TEAMPLUS
        if (write && rdram) st.write(rdram);  // a rating isn't a player record: the whole block
#else
        if (write && rdram) st.write_players(rdram);
#endif
    }

    // Export ROM's Rosters while an export runs, on its thread only (export_rosters below); -1: none. The export applies
    // the pack again on a scratch ovl_b, which comes through here: without this it put the app's own lineup back over the
    // one the export asked for (every export until 1.1.7 had the app's Lineups and crews, whatever Rosters said).
    thread_local int export_mode = -1;
    void lay_for_export() {
        auto lineup = blitz::lineup_for_export(export_mode == 1);
        // Custom (2) takes your Custom Rosters too, while Lineups says Custom.
        lay_players(export_mode == 2 ? blitz::custom::over(lineup) : lineup, export_mode == 2);
    }

    void lineup_overlay(uint8_t* rdram) {
        if (active && active->league) {
            league_lineup_lay(rdram, true);
            return;
        }
        if (!active || active->id != "blitz2026" || active->league || franchise_by_slot.empty()) return;
        if (export_mode >= 0) {
            lay_for_export();
            return;
        }
        auto lineup = blitz::lineup_now(blitz::game_lineup_week(rdram));
        static std::string logged;
        std::string label = lineup ? lineup->label : "as packed";
        if (logged != label) {
            logged = label;
            fprintf(stderr, "[rosters] lineup: %s\n", label.c_str());
        }
        lay_players(lineup, true);
        skill_laid = lay_cpu_skill();
        log_cpu_skill(skill_laid);
#if BLITZ_TEAMPLUS
        blitz::teamdata::store().write(rdram);  // a CPU skill isn't a player record: the whole block
#else
        blitz::teamdata::store().write_players(rdram);
#endif
    }

    // New skill data (a download), or the CPU Skill setting changed, since the tables were written: laid and written now,
    // so this team select shows it (like League Lineups). Only the CPU skill: nothing else in the store is touched.
    [[maybe_unused]] void cpu_skill_refresh(uint8_t* rdram) {
        if (!active || active->id != "blitz2026" || active->league || franchise_by_slot.empty()) return;
        std::string sig = lay_cpu_skill();
        if (sig == skill_laid) return;
        skill_laid = sig;
        log_cpu_skill(sig);
        blitz::teamdata::store().write(rdram);
    }
}

namespace blitz {
    // Each Advanced week, before the games (adv_season.cpp): that week's lineup.
    void lineup_overlay_now(uint8_t* rdram) { lineup_overlay(rdram); }

    uint8_t* monitor_rdram();  // dev_monitor.cpp
    // Export ROM's Rosters (export_rom.cpp), in the store it exports: 0 this week's lineups, 1 full strength, 2 this
    // week's with the Roster Room crews. -1 puts the app's own back (its Lineups setting and crews), in the game too.
    void export_rosters(int mode) {
        if (active && active->league) {  // a league pak's cart wears the League Lineups choice (the store, which the export reads)
            league_lineup_lay(mode < 0 ? monitor_rdram() : nullptr, mode < 0);
            return;
        }
        export_mode = mode;  // first: without a window (--export-rom) the export itself is what loads the teams
        if (!active || active->id != "blitz2026" || active->league || franchise_by_slot.empty()) return;
        if (mode >= 0) lay_for_export();
        else if (uint8_t* rdram = monitor_rdram()) lineup_overlay(rdram);
    }
    void mixed_on_ovl_b(uint8_t* rdram);  // mixed_uniforms.cpp
    void probowl_game_over();             // uniform_picker.cpp
    void probowl_names(uint8_t* rdram);   // crew.cpp: Pro Bowl crews' names, team select to kickoff
}

#if BLITZ_TEAMPLUS
namespace blitz {
    int team_of_slot(int slot) { return slot; }  // team+'s slots are its teams
}

extern "C" void blitz_on_dma_done(uint8_t* rdram, uint32_t rom_end, int32_t ram_end) {
    if (rom_end != ovl_b_rom_end || (uint32_t)ram_end != ovl_b_ram_end) {
        return;
    }
    std::call_once(load_once, load_pack);
    bool adv = blitz::advanced_mode();
    if (!active && !blitz::art_active() && !adv) {
        // No pack: Standard's Season still needs to know the teams (the ROM's own, in its order).
        set_franchises(recognise(rdram));
        if (!franchise_by_slot.empty()) blitz::teamdata::store().load(rdram, franchise_by_slot);  // the store mirrors the ROM's teams
        blitz::s32_on_ovl_b(rdram, franchise_by_slot);
        return;
    }
    if (auto problem = apply(rdram, active ? &*active : nullptr)) {
        if (!reported) {
            reported = true;
            blitz::league_notice("Content Pack", std::string(active ? "Content pack '" + active->title + "'" : adv ? "Advanced mode" : "The art drop-in") +
                               " wasn't applied: " + *problem + ".");
        }
        if (!adv) {
            set_franchises(recognise(rdram));
            blitz::s32_on_ovl_b(rdram, franchise_by_slot);
        }
        return;
    }
    lineup_overlay(rdram);
    blitz::mixed_on_ovl_b(rdram);
    blitz::probowl_game_over();
    blitz::probowl_names(rdram);
    if (adv) {
        blitz::adv_on_ovl_b(rdram, franchise_by_slot);
    }
    else {
        blitz::s32_on_ovl_b(rdram, franchise_by_slot);
    }
    static bool logged = false;
    if (!logged && active) {
        logged = true;
        fprintf(stderr, "[pack] applied '%s' (%zu team edits%s)\n", active->title.c_str(), active->teams.size(), active->order.empty() || !blitz::advanced_mode() ? "" : ", reordered");
    }
}
extern "C" void blitz_e32_team_select(uint8_t*) {}
#else
// The original game (engine32.cpp): the store holds the ROM's 31 teams and Houston with the pack's edits; the slot
// map puts them into the game's 31 slots as team select and each game need them.
namespace blitz {
    void e32_build_store(const std::function<std::string(const std::string&)>& franchise_of);  // engine32.cpp
    int e32_team_of_slot(int slot);
    int team_of_slot(int slot) { return e32_team_of_slot(slot); }
}
extern "C" void blitz_e32_on_ovl_b(uint8_t* rdram);
extern "C" void blitz_e32_on_ovl_a(uint8_t* rdram);

namespace {
    bool teams_built = false;
    // Restart in place (soft_restart.cpp): the store is built again from this boot's pack, or the ROM's own teams.
    [[maybe_unused]] const bool teams_soft_reset = blitz::on_soft_reset("teams", [] { teams_built = false; });

    void build_teams(uint8_t* rdram) {
        blitz::e32_build_store([](const std::string& nick) { auto f = franchise_of(nick); return f ? *f : std::string{}; });
        blitz::teamdata::Store& st = blitz::teamdata::store();
        if (active && active->league) {
            // Its teams replace the NFL's (engine32.cpp fills the game's 31 slots from them).
            auto [league, clash] = build_league(rdram, *active->league, st);
            st.set_all(std::move(league), std::move(clash));
            fprintf(stderr, "[pack] applied '%s' (%zu league teams)\n", active->title.c_str(), active->league->teams.size());
        }
        else if (active) {
            if (auto problem = check_expects(st, *active)) {
                blitz::league_notice("Content Pack", "Content pack '" + active->title + "' wasn't applied: " + *problem + ".");
            }
            else {
                edit_teams(st, *active);
                fprintf(stderr, "[pack] applied '%s' (%zu team edits)\n", active->title.c_str(), active->teams.size());
            }
        }
        st.keep_packed();
        set_franchises(st.franchise_of_slot());
    }
}

namespace {
    constexpr uint32_t first_uniform_part = 0x80720E80u;  // engine32_layout.h: uni_home, team 0
}

// Before team select's loads (ovl_b_func_802F8594): tables found empty are written again, not read as file 0. The
// runtime's dummy framebuffer used to zero them on a slow renderer (patch 0011); this stays as the safety net.
namespace blitz { extern std::atomic<bool> crews_changed; }  // roster_room.cpp
extern "C" void blitz_e32_team_select(uint8_t* rdram) {
    // League Lineups changed since the menus loaded: laid now, so this team select shows it (not only the next game).
    if (teams_built && blitz::league_active()) league_lineup_lay(rdram, true, true);
    // Crews or custom rosters locked in since: before the screen draws its first team. (Its frames look too, uniform_picker.cpp,
    // but by then the team under the cursor was drawn: last roster's quarterback until the cursor moved, 2026-12-28.)
    if (teams_built && blitz::crews_changed.exchange(false)) lineup_overlay(rdram);
    if (teams_built) cpu_skill_refresh(rdram);
    if (!teams_built || MEM_W(0, (gpr)(int32_t)first_uniform_part) != 0) return;
    fprintf(stderr, "[e32] team tables were empty at team select: written again\n");
    fflush(stderr);
    blitz_e32_on_ovl_b(rdram);
    lineup_overlay(rdram);
}

extern "C" void blitz_on_dma_done(uint8_t* rdram, uint32_t rom_end, int32_t ram_end) {
    blitz::adv_playoffs_menu_words(rdram);  // Season as PLAYOFFS on the main menu (a league pak's bracket)
    if (rom_end == 0xDE350u) {  // ovl_a (a game): every slot's in-game tables
        blitz_e32_on_ovl_a(rdram);
        return;
    }
    if (rom_end != ovl_b_rom_end || (uint32_t)ram_end != ovl_b_ram_end) return;
    std::call_once(load_once, load_pack);
    if (!teams_built) {
        teams_built = true;
        build_teams(rdram);
    }
    blitz_e32_on_ovl_b(rdram);  // every team's tables from the store
    if (blitz::league_active()) write_league_ladder(rdram, *active->league);
    lineup_overlay(rdram);      // this week's players and saved crews on the store, written again
    blitz::mixed_on_ovl_b(rdram);
    blitz::probowl_game_over();
    blitz::probowl_names(rdram);
    if (blitz::advanced_mode()) blitz::adv_on_ovl_b(rdram, franchise_by_slot);
    else blitz::s32_on_ovl_b(rdram, franchise_by_slot);
}
#endif

#endif  // BLITZ_MODERN
