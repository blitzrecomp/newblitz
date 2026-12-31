// Settings → Rules: Blitz's VS-screen codes as standing house rules (both apps).
//
// Each code is a 32-bit flag word in main bss (bit n = player slot n; team A = slots 0-1, team B =
// slots 2-3, so 0xF = both teams). The VS screen's code process (main func_8024B784) clears them all
// and then reads the players' Turbo/Jump/Pass + direction entries. A hook right after the clear
// (0x8024B880, blitz2000.toml) sets the chosen rules there, so the game's own pipeline treats them as
// entered: its agreement pass, the weather/stadium resolution and every gameplay reader apply as
// usual, and players can still enter more codes. Like the game, the codes it refuses in Season
// (gameplay-changing ones) are not applied there. Addresses are the same in vanilla and team+.
#include "../main/platform_compat.h"
#include "../main/os_shell.h"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "json/json.hpp"

#include <cctype>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <random>

#include "recomp.h"
#if BLITZ_MODERN
#include "team_store.h"
#endif
#include "recompui/config.h"
#include "util/file.h"
#include <mutex>
#include "league_rules.h"
#include "college_ot.h"
#include "blitz_savestate.h"
namespace blitz {
    void post_status(const std::string& msg);     // notices.cpp: a toast
    void post_status_top(const std::string& msg); // notices.cpp: a toast up by the scoreboard
}
#if BLITZ_MODERN
namespace blitz {
    bool original_game();                         // adv_mode.cpp: Original 1999
    std::string league_id();                      // season_settings.cpp: League's pack id ("" the NFL)
}
#endif
#if BLITZ_ENGINE_ORIGINAL
namespace blitz {
    bool playoffs_only_mode();                    // adv_mode.cpp: a league pak's Season is its bracket (Playoffs)
}
#endif

namespace {
    constexpr uint32_t game_mode = 0x8028B998;  // 2 = Season
    constexpr const char* tab = "rules";

    // Home field: the right-hand team at the VS screen is the home team (its end zone is painted in the
    // stadium; the season builder lists home second). Found by its scoreboard abbreviation, so packs and
    // community ROMs work as long as they use the usual abbreviations.
#if BLITZ_TEAMPLUS
    constexpr uint32_t home_abbr = 0x802E94AC;
#else
    constexpr uint32_t home_abbr = 0x802E94BC;
#endif
    constexpr uint32_t field_grass = 0x80282F60, field_turf = 0x80282F64, weather_clear = 0x80282F30;
    struct Venue {
        const char* abbr;
        bool turf;   // artificial turf (else grass)
        bool roof;   // a dome or a roof that's usually closed: no rain or snow
    };
#if BLITZ_MODERN
    // Today's stadiums (2026 season).
    constexpr Venue venues[] = {
        {"ARI", false, true},  {"ATL", true, true},   {"BAL", false, false}, {"BUF", false, false}, {"CAR", true, false},
        {"CHI", false, false}, {"CIN", true, false},  {"CLE", false, false}, {"DAL", true, true},   {"DEN", false, false},
        {"DET", true, true},   {"GB", false, false},  {"HOU", true, true},   {"IND", true, true},   {"JAX", false, false},
        {"KC", false, false},  {"LV", false, true},   {"LAC", true, true},   {"LAR", true, true},   {"MIA", false, false},
        {"MIN", true, true},   {"NE", true, false},   {"NO", true, true},    {"NYG", true, false},  {"NYJ", true, false},
        {"PHI", false, false}, {"PIT", false, false}, {"SF", false, false},  {"SEA", true, false},  {"TB", false, false},
        {"TEN", true, false},  {"WAS", false, false}, {"WSH", false, false},
    };
#else
    // The 1999 season's stadiums, for Classic's teams.
    constexpr Venue venues[] = {
        {"ARZ", false, false}, {"ATL", true, true},   {"BAL", false, false}, {"BUF", true, false},  {"CAR", false, false},
        {"CHI", false, false}, {"CIN", true, false},  {"CLE", false, false}, {"DAL", true, false},  {"DEN", false, false},
        {"DET", true, true},   {"GB", false, false},  {"IND", true, true},   {"JAC", false, false}, {"KC", false, false},
        {"MIA", false, false}, {"MIN", true, true},   {"NE", false, false},  {"NO", true, true},    {"NYG", true, false},
        {"NYJ", true, false},  {"OAK", false, false}, {"PHI", true, false},  {"PIT", true, false},  {"SD", false, false},
        {"SF", false, false},  {"SEA", true, true},   {"STL", true, true},   {"TB", false, false},  {"TEN", false, false},
        {"WAS", false, false},
    };
#endif

    // The home team's scoreboard abbreviation. At the VS screen the scoreboard copy isn't written yet for a
    // new game, so it's read from the home team's own record (ovl_b, still loaded) by its chosen slot.
    uint32_t home_abbr_addr(uint8_t* rdram) {
        int32_t team = MEM_W(4, (gpr)(int32_t)0x802EA434);  // chosen[1]
#if !BLITZ_MODERN  // Modern reads the team store's live calls (home_venue)
        if (team >= 0 && team < 31) return 0x8033800C + (uint32_t)team * 0x64 + 0x50;    // team table +0x50 (content_pack.cpp)
#endif
        return home_abbr;
    }

    // The home team's scoreboard code as the game has it now.
    std::string home_abbr_text(uint8_t* rdram) {
        std::string raw;
#if BLITZ_MODERN
        int32_t team = MEM_W(4, (gpr)(int32_t)0x802EA434);  // chosen[1]
        if (team >= 0 && team < 60) raw = blitz::teamdata::live::abbr(rdram, team);
        else
#endif
        {
            const uint32_t at = home_abbr_addr(rdram);
            for (int i = 0; i < 4; i++) {
                char ch = (char)MEM_B(i, (gpr)(int32_t)at);
                if (ch == 0) break;
                raw += ch;
            }
        }
        return raw;
    }

    const Venue* home_venue(uint8_t* rdram) {
        std::string abbr;
        for (char ch : home_abbr_text(rdram))
            if (ch != '.' && ch != ' ') abbr += (char)std::toupper((unsigned char)ch);
        if (abbr == "ARI" || abbr == "ARZ") abbr = venues[0].abbr;  // either spelling
        for (const Venue& v : venues) {
            if (abbr == v.abbr) return &v;
        }
        return nullptr;
    }

    struct Toggle {
        const char* id;
        const char* name;
        const char* help;
        uint32_t flag;
        bool not_in_season;
    };
    const std::vector<Toggle> toggles = {
        {"tournament", "Tournament Mode", "No codes or catch-up help in a game between two humans (the game turns the fun codes off at kickoff). Only for human vs human.", 0x80282EB8, true},
        {"no_cpu_assist", "No CPU Assistance", "Turns off the game's catch-up help for the team that's behind: the better catch and interception odds and field goal luck in every game, and the skill boost in a game between two humans. In a 1-player game the CPU's skill still follows the score.", 0x80282EA8, true},
        {"no_fumbles", "No Random Fumbles", "", 0x80282EAC, true},
        {"infinite_turbo", "Infinite Turbo", "", 0x80282EE4, true},
        {"fast_passes", "Fast Passes", "", 0x80282F10, true},
        {"fast_turbo", "Fast Turbo Running", "", 0x80282F14, true},
        {"no_punting", "No Punting", "", 0x80282EE8, true},
        {"no_first_downs", "No First Downs", "", 0x80282EF0, true},
        {"no_interceptions", "No Interceptions", "", 0x80282EEC, true},
        {"late_hits", "Late Hits", "", 0x80282EFC, false},
        {"super_fg", "Super Field Goals", "", 0x80282F28, true},
        {"show_fg", "Show Field Goal %", "", 0x80282EB4, false},
        {"more_field", "Show More Field", "A wider camera.", 0x80282E74, false},
        {"hide_names", "Hide Receiver Names", "", 0x80282E8C, false},
        {"tiny_players", "Tiny Players", "", 0x80282E84, false},
        {"big_football", "Big Football", "", 0x80282E88, false},
        {"night", "Night Game", "", 0x80282E9C, false},
    };

    struct Choice {
        const char* id;
        const char* name;
        const char* help;
        std::vector<std::pair<const char*, uint32_t>> options;  // label, flag word (0 = none)
    };
    const std::vector<Choice> choices = {
        {"heads", "Heads", "", {{"Normal", 0}, {"Big", 0x80282E78}, {"Huge", 0x80282EF4}, {"Headless", 0x80282EA0}}},
        {"weather", "Weather", "\"Game decides\" keeps the game's own random weather.",
         {{"Game decides", 0}, {"Clear", 0x80282F30}, {"Rain", 0x80282E90}, {"Snow", 0x80282ECC}}},
        {"fog", "Fog", "", {{"Game decides", 0}, {"Fog", 0x80282EA4}, {"Thick fog", 0x80282EBC}, {"Lights out", 0x80282ED0}}},
        {"stadium", "Stadium", "",
         {{"Game decides", 0}, {"Day", 0x80282F38}, {"Night", 0x80282F3C}, {"Snow", 0x80282F40}, {"Old day", 0x80282F44},
          {"Old night", 0x80282F48}, {"Old snow", 0x80282F4C}, {"City", 0x80282F50}, {"Future", 0x80282F54},
          {"Roman", 0x80282F58}, {"None", 0x80282F08}}},
        {"field", "Field", "Some stadiums (City, Future, Roman) bring their own field.",
         {{"Game decides", 0}, {"Grass", 0x80282F60}, {"Turf", 0x80282F64}, {"Dirt", 0x80282F5C}, {"Asphalt", 0x80282F6C},
          {"Snow", 0x80282F68}}},
    };

    // Settings → Rules → Quick Setup: sets the toggles and choices below in one pick (the setup itself
    // then reads "Custom" once anything is changed by hand).
    // Shareable presets: every <app folder>/rules/<name>.json is listed too (read at start). Such a file
    // is just {"option id": value}, the same as rules.json: a rules.json someone sends you works as is.
    struct Preset {
        std::string key;
        std::string name;
        std::vector<std::string> on;           // built in: toggles on; everything else off / first choice
        std::map<std::string, nlohmann::json> values;  // from a file: option values as rules.json stores them
        bool from_file = false;
    };
    std::vector<Preset> presets = {
        {"custom", "Custom", {}, {}},
        {"original", "Original", {}, {}},
        {"party", "Party", {"infinite_turbo", "fast_turbo", "late_hits", "big_football", "show_fg"}, {}},
        {"tournament", "Tournament", {"tournament", "no_cpu_assist", "no_fumbles"}, {}},
    };

    std::filesystem::path preset_folder() { return recompui::file::get_app_folder_path() / "rules"; }

    void load_preset_files() {
        std::error_code ec;
        std::filesystem::create_directories(preset_folder(), ec);
        std::vector<std::filesystem::path> files;
        for (const auto& e : std::filesystem::directory_iterator(preset_folder(), ec)) {
            if (e.path().extension() == ".json") files.push_back(e.path());
        }
        std::sort(files.begin(), files.end());
        for (const auto& path : files) {
            try {
                std::ifstream in{path};
                nlohmann::json j = nlohmann::json::parse(in);
                if (!j.is_object()) continue;
                Preset p;
                p.name = path.stem().string();
                p.key = "file:" + p.name;
                p.from_file = true;
                for (auto& [k, v] : j.items()) {
                    if (k != "preset") p.values[k] = v;
                }
                presets.push_back(std::move(p));
            }
            catch (...) {
                fprintf(stderr, "[rules] %s isn't a rules file; skipped\n", path.string().c_str());
            }
        }
    }
    bool applying_preset = false;

    recomp::config::Config& config() {
        return recompui::config::get_config(tab);  // look it up each time; configs live in a growing list
    }

    // Realism (build/analysis/rules_realism.md): NFL-style rules the game keeps as plain numbers. Each
    // option's first value is the game as it shipped. The values are fixed at the VS screen for the game
    // that follows, and not applied in Season (as the game does with its gameplay codes).
    struct Realism {
        int first_down = 30;   // yards for a first down (arcade FDYARDS)
        int touchback = 20;    // kickoff touchback spot
        int two_point = 90;    // spot of the try after a touchdown (90 = the opponent's 10)
        bool pat_miss = false; // the free extra point misses about 6% of the time
        int overtime = blitz::ot::blitz;  // Blitz's (up to 3, then a tie), one then a tie, or college (college_ot.h)
        bool no_ties = false;  // a playoff game (Playoffs: a league pak's bracket season): never ends tied
        // League Rules only (a league pak's "rules", league_rules.h; build/research/CFL_RULES_PLAN.md). Without them
        // these stay as below and every hook that reads them changes nothing.
        int downs = 4;          // 3: the CFL's three downs (the last down reads as the game's 4th)
        int single = 0;         // the single (rouge): 0 none, 1 the 2026 CFL rule, 2 the CFL's rule to 2025
        int single_spot = 40;   // the scored-upon team's spot after a single, or after a kick out of its end zone
        int int_touchback = 20; // an interception or fumble downed in its own end zone
        std::string league;     // "CFL Rules" when a league's rules are on, else ""
    };
    Realism realism;  // the current game's (set at the VS screen)

    struct RealismChoice {
        const char* id;
        const char* name;
        const char* help;
        std::vector<std::pair<const char*, int>> options;  // label, value; the first is Blitz's
    };
    const char* not_in_season_note = " Not in Season, like the game's own gameplay codes. Set before a game; it applies from the next one.";
    // Overtime's choice values (the first is Blitz's), and the rule each one is.
    constexpr int ot_value_blitz = 3, ot_value_one = 1, ot_value_college = 0;
    int ot_mode_of(int value) {
        return value == ot_value_one ? blitz::ot::one : value == ot_value_college ? blitz::ot::college : blitz::ot::blitz;
    }
    const char* ot_mode_name(int mode) {
        return mode == blitz::ot::one ? "one, then a tie" : mode == blitz::ot::college ? "college" : "up to 3";
    }
    const char* overtime_note =
        " Not in Season, except in <b>Playoffs</b> (a league pak's bracket): there the league's overtime applies while League "
        "Rules is on, and a playoff game never ends tied: with Blitz's or the one-overtime rule, overtimes go on until "
        "someone leads. Set before a game; it applies from the next one.";
    const std::vector<RealismChoice> realism_choices = {
        // League Rules only (shown while a league pak with rules is the League): first, under the League Rules switch.
        {"downs", "Downs",
         "Downs to make a first down. Blitz and the NFL have 4; the CFL has 3: on 3rd down you can punt or kick a "
         "field goal, and a 3rd down that comes up short turns the ball over. Only with a league's rules (League Rules "
         "above); NFL 2026 always plays 4.",
         {{"4 (Blitz)", 4}, {"3 (CFL)", 3}}},
        {"single", "Single",
         "The CFL's single point (the rouge) for a kick that ends in the other team's end zone; they then start at "
         "their own 40. <b>2026 CFL</b>: only when the returner is tackled in his end zone or stays there (a kick "
         "through or out of the end zone untouched, or a missed field goal wide of the posts, scores nothing). "
         "<b>Classic CFL</b>: the rule to 2025, every kick that ends in or out of the end zone and every missed field "
         "goal. Only with a league's rules (League Rules above).",
         {{"Off (Blitz)", 0}, {"2026 CFL", 1}, {"Classic CFL", 2}}},
        {"first_down", "First Down",
         "Yards needed for a first down. Blitz uses 30; the NFL uses 10. The down and distance, the first-down "
         "line and the rules help box all follow. The No First Downs code still wins.",
         {{"30 yards (Blitz)", 30}, {"20 yards", 20}, {"10 yards", 10}}},
        {"kick_touchback", "Kickoff Touchback",
         "Where the ball goes after a kickoff touchback (the returner downed in his own end zone). Blitz uses the "
         "20; the NFL has used the 25 and now the 35. Punts and interceptions in the end zone stay at the 20. With "
         "a league's Single on, that kickoff is a single instead.",
         {{"The 20 (Blitz)", 20}, {"The 25", 25}, {"The 35", 35}}},
        {"two_point", "Two-Point Try",
         "Where a two-point try starts after a touchdown. Blitz uses the 10; the NFL uses the 2 and the CFL the 3. "
         "The free extra point is unchanged.",
         {{"From the 10 (Blitz)", 90}, {"From the 2", 98}, {"From the 3 (CFL)", 97}}},
        {"overtime", "Overtime",
         "Blitz plays up to three full overtimes before a tie. <b>One, then a tie</b>: a game still tied after one "
         "overtime ends tied, as in the NFL's regular season. <b>College</b>: today's college rules, no clock and no "
         "kickoff: each team gets the ball at the other's 25 (the order flips every overtime); a possession ends on a "
         "score, a turnover or a failed 4th down, and the 2nd team's go-ahead score wins at once. From the 2nd overtime a "
         "touchdown must go for two; from the 3rd the teams trade two-point plays from the 3 until one scores and the "
         "other doesn't. Never a tie. App only (an exported cart plays Blitz's overtime).",
         {{"Up to 3 (Blitz)", ot_value_blitz}, {"One, then a tie", ot_value_one}, {"College", ot_value_college}}},
    };
    constexpr const char* pat_miss_id = "pat_miss";

    int realism_value(const RealismChoice& ch) {
        uint32_t i = std::get<uint32_t>(config().get_option_value(ch.id));
        return ch.options[i < ch.options.size() ? i : 0].second;
    }

    // ---- League Rules (a league pak's "rules", league_rules.h) ----
    // Realism's options are the player's own while the League is NFL 2026. While a league pak with rules is the League
    // and League Rules is on, the same options hold that league's rules instead: the first time (or when the pak's
    // rules change, or League Rules is turned on again) they start from the pak's values on top of the player's own,
    // and whatever the player changes afterwards is kept for that league. The player's own values come back whenever
    // the league's rules aren't in force (NFL 2026, Original 1999, League Rules off). Both sets are kept in
    // <app folder>/league_rules.json: {"holding": the league whose values the options hold now ("" the player's own),
    // "own": {...}, "leagues": {id: {"rules": the pak's rules as written, "values": {...}}}}.
    constexpr const char* league_rules_id = "league_rules";
    constexpr const char* league_only[] = {"downs", "single"};
    std::recursive_mutex league_mutex;
    bool league_rules_ready = false;          // the pack is loaded (game start): the league's rules can be read
    bool league_rules_fresh_pending = false;  // League Rules was turned on before that
    nlohmann::json league_state;
    bool league_state_read = false;

    std::filesystem::path league_state_file() { return recompui::file::get_app_folder_path() / "league_rules.json"; }

    nlohmann::json& league_file() {
        if (!league_state_read) {
            league_state_read = true;
            try {
                std::ifstream in{league_state_file()};
                if (in) league_state = nlohmann::json::parse(in);
            }
            catch (...) {
                fprintf(stderr, "[rules] league_rules.json unreadable: starting it again\n");
            }
            if (!league_state.is_object()) league_state = nlohmann::json::object();
        }
        return league_state;
    }

    void league_file_save() {
        try {
            std::ofstream(league_state_file()) << league_file().dump(2) << "\n";
        }
        catch (...) {
        }
    }

    // Realism's options as rules.json stores them (each choice's index, Extra Points Can Miss a bool).
    nlohmann::json realism_from_config() {
        nlohmann::json j = nlohmann::json::object();
        for (const RealismChoice& ch : realism_choices) j[ch.id] = std::get<uint32_t>(config().get_option_value(ch.id));
        j[pat_miss_id] = std::get<bool>(config().get_option_value(pat_miss_id));
        return j;
    }
    void realism_to_config(const nlohmann::json& j) {
        for (const RealismChoice& ch : realism_choices) {
            if (j.contains(ch.id) && j[ch.id].is_number_unsigned()) {
                config().update_option_value(ch.id, std::min<uint32_t>(j[ch.id].get<uint32_t>(), (uint32_t)ch.options.size() - 1));
            }
        }
        if (j.contains(pat_miss_id) && j[pat_miss_id].is_boolean()) config().update_option_value(pat_miss_id, j[pat_miss_id].get<bool>());
    }
    // A choice's index for a value, if it's one of its options.
    void realism_set_value(nlohmann::json& j, const char* id, int value) {
        for (const RealismChoice& ch : realism_choices) {
            if (std::string(ch.id) != id) continue;
            for (uint32_t i = 0; i < ch.options.size(); i++) {
                if (ch.options[i].second == value) j[id] = i;
            }
        }
    }

#if BLITZ_MODERN
    const blitz::LeagueRules* league_rules_now() {
        if (!league_rules_ready || blitz::original_game()) return nullptr;  // before game start; Original 1999 has no league paks
        return blitz::league_rules();
    }
#endif

    bool league_rules_switch() {
        try {
            return std::get<bool>(config().get_option_value(league_rules_id));
        }
        catch (...) {
            return false;
        }
    }

    // The league whose rules should be in force now: its pack id, or "" (the player's own Realism).
    std::string league_rules_target() {
#if BLITZ_MODERN
        if (league_rules_now() != nullptr && league_rules_switch()) return blitz::league_id();
#endif
        return {};
    }

    std::string league_rules_summary() {
#if BLITZ_MODERN
        const blitz::LeagueRules* r = league_rules_now();
        if (r == nullptr) return {};
        std::string out;
        auto add = [&](const std::string& part) { out += (out.empty() ? "" : ", ") + part; };
        if (r->downs) add(std::to_string(*r->downs) + " downs");
        if (r->first_down) add(std::to_string(*r->first_down) + " yards for a first down");
        if (r->single) add(*r->single == 0 ? std::string("no single") : *r->single == 1 ? std::string("the 2026 single") : std::string("the classic single"));
        if (r->two_point) add("two-point try from the " + std::to_string(100 - *r->two_point));
        if (r->touchback) add("kickoff touchback at the " + std::to_string(*r->touchback));
        if (r->interception_touchback) add("interception touchback at the " + std::to_string(*r->interception_touchback));
        if (r->pat_miss) add(*r->pat_miss ? "extra points can miss" : "free extra points");
        if (r->overtime) {
            int m = ot_mode_of(*r->overtime);
            add(m == blitz::ot::college ? std::string("college overtime") : m == blitz::ot::one ? std::string("one overtime, then a tie")
                                                                                              : std::string("Blitz's overtime"));
        }
        return out;
#else
        return {};
#endif
    }

    // League Rules' row and the league-only choices: shown only while a league pak with rules is the League.
    void league_rules_visibility() {
#if BLITZ_MODERN
        const blitz::LeagueRules* r = league_rules_now();
        bool show = r != nullptr;
        bool held = show && league_rules_switch();
        config().update_option_hidden(league_rules_id, !show);
        for (const char* id : league_only) config().update_option_hidden(id, !held);
        if (show) {
            config().update_option_description(
                league_rules_id,
                "<b>" + r->name + "</b>, from the league pak: " + league_rules_summary() + ". They become the Realism "
                "options below, and you can still change any of them (your changes are kept for this league). Turn "
                "this off for Blitz's rules and your own Realism; turning it on again starts over from the pak's "
                "rules. Arcade and Tournament, in this app only (an exported cart plays Blitz's rules); in Playoffs only "
                "the overtime rule applies. NFL 2026 always plays your own Realism.");
        }
#endif
    }

    // Puts the right values into Realism's options (see above). fresh: the league's start from the pak's rules again.
    void league_rules_sync(bool fresh) {
        std::lock_guard lock{league_mutex};
        nlohmann::json& st = league_file();
        std::string target = league_rules_target();
        std::string held = st.value("holding", std::string{});
        if (target == held && !fresh) {
            league_rules_visibility();
            return;
        }
        // Keep what the options hold now with the set they belong to.
        if (held.empty()) st["own"] = realism_from_config();
        else st["leagues"][held]["values"] = realism_from_config();
        if (target.empty()) {
            if (st.contains("own")) realism_to_config(st["own"]);
            fprintf(stderr, "[rules] league rules: your own Realism again\n");
        }
#if BLITZ_MODERN
        else {
            const blitz::LeagueRules* r = league_rules_now();
            nlohmann::json& l = st["leagues"][target];
            if (!fresh && l.is_object() && l.value("rules", std::string{}) == r->fingerprint && l.contains("values")) {
                realism_to_config(l["values"]);
                fprintf(stderr, "[rules] league rules: %s with your changes (%s)\n", r->name.c_str(), target.c_str());
            }
            else {
                nlohmann::json v = st.contains("own") ? st["own"] : realism_from_config();
                if (r->downs) realism_set_value(v, "downs", *r->downs);
                if (r->first_down) realism_set_value(v, "first_down", *r->first_down);
                if (r->two_point) realism_set_value(v, "two_point", *r->two_point);
                if (r->touchback) realism_set_value(v, "kick_touchback", *r->touchback);
                if (r->single) realism_set_value(v, "single", *r->single);
                if (r->pat_miss) v[pat_miss_id] = *r->pat_miss;
                if (r->overtime) realism_set_value(v, "overtime", *r->overtime);
                realism_to_config(v);
                l["rules"] = r->fingerprint;
                l["values"] = v;
                fprintf(stderr, "[rules] league rules: %s from the pak (%s): %s\n", r->name.c_str(), target.c_str(), league_rules_summary().c_str());
            }
        }
#endif
        st["holding"] = target;
        league_file_save();
        config().save_config();
        league_rules_visibility();
    }

    // A Season game in Playoffs only (a league pak's bracket played as a season, docs/PLAYOFF_MODE.md 2.9).
    bool playoffs_season(bool season) {
#if BLITZ_ENGINE_ORIGINAL
        return season && blitz::playoffs_only_mode();
#else
        (void)season;
        return false;
#endif
    }

    void lock_realism(bool season) {
        if (league_rules_ready) league_rules_sync(false);
        realism = Realism{};
        if (!season) {
            for (const RealismChoice& ch : realism_choices) {
                int v = realism_value(ch);
                if (std::string(ch.id) == "first_down") realism.first_down = v;
                else if (std::string(ch.id) == "kick_touchback") realism.touchback = v;
                else if (std::string(ch.id) == "two_point") realism.two_point = v;
                else if (std::string(ch.id) == "overtime") realism.overtime = ot_mode_of(v);
                else if (std::string(ch.id) == "downs") realism.downs = v;
                else if (std::string(ch.id) == "single") realism.single = v;
            }
            realism.pat_miss = std::get<bool>(config().get_option_value(pat_miss_id));
        }
        // Playoffs only: the rest of Realism stays as shipped (Season), but the league's overtime applies while League
        // Rules is on (the CFP pak's college overtime), and a playoff game never ends tied whatever the rule.
        const bool playoffs = playoffs_season(season);
        if (playoffs) {
            realism.no_ties = true;
            if (!league_rules_target().empty()) {
                for (const RealismChoice& ch : realism_choices)
                    if (std::string(ch.id) == "overtime") realism.overtime = ot_mode_of(realism_value(ch));
            }
        }
        const blitz::LeagueRules* lr = nullptr;
#if BLITZ_MODERN
        if (!season && !league_rules_target().empty()) lr = league_rules_now();
#endif
        if (lr != nullptr) {
            realism.league = lr->name;
            realism.single_spot = lr->single_spot;
            realism.int_touchback = lr->interception_touchback.value_or(20);
        }
        else {
            realism.downs = 4;  // the league-only rules: never without a league's rules
            realism.single = 0;
        }
        static std::string logged;
        char line[320];
        snprintf(line, sizeof(line), "first down %d, kickoff touchback %d, two-point try at %d, extra points %s, overtime %s%s%s",
                 realism.first_down, realism.touchback, 100 - realism.two_point, realism.pat_miss ? "can miss" : "free",
                 ot_mode_name(realism.overtime), realism.no_ties ? ", no ties" : "",
                 playoffs ? " (Playoffs: as shipped but overtime)" : season ? " (Season: as shipped)" : "");
        std::string full = line;
        if (!realism.league.empty()) {
            snprintf(line, sizeof(line), "; %s: %d downs, single %s (spot %d), interception touchback %d", realism.league.c_str(),
                     realism.downs, realism.single == 0 ? "off" : realism.single == 1 ? "2026" : "classic", realism.single_spot,
                     realism.int_touchback);
            full += line;
        }
        if (logged != full) {
            logged = full;
            fprintf(stderr, "[rules] realism: %s\n", full.c_str());
        }
    }
}

namespace {
    // Each code's description, then "On now: …" (the codes that are on), so the panel is the summary.
    void refresh_code_descriptions() {
        recomp::config::Config& c = config();
        std::string on;
        for (const Toggle& t : toggles) {
            if (!std::get<bool>(c.get_option_value(t.id))) continue;
            on += (on.empty() ? "" : ", ") + std::string(t.name);
        }
        for (const Toggle& t : toggles) {
            std::string help = t.help;
            if (t.not_in_season) help += std::string(help.empty() ? "" : " ") + "Not in Season (the game doesn't allow it there).";
            if (help.empty()) help = "A Blitz code, on for every game.";
            c.update_option_description(t.id, help + "<br /><br /><b>On now:</b> " + (on.empty() ? std::string("none") : on) + ".");
        }
    }
}

namespace blitz {
    void add_cpu_rules(recomp::config::Config& c);                // cpu_smart.cpp: the CPU section
    void add_receiver_option(recomp::config::Config& c);          // receiver_targets.cpp: Receiver Buttons
    void add_onside_option(recomp::config::Config& c);            // onside_assist.cpp: Onside Assist
    void add_play_art_option(recomp::config::Config& c);          // play_art.cpp: Play Art
#if BLITZ_MODERN
    void add_crew_option(recomp::config::Config& c);              // crew.cpp: Pick Your Crew
#endif
    void cpu_rules_vs_screen(uint8_t* rdram, bool season);
    void add_autopilot_option(recomp::config::Config& c);         // autopilot.cpp: Autopilot

    void create_rules_tab() {
        recomp::config::Config& c = recompui::config::create_config_tab("Rules", tab, false);
        load_preset_files();
        std::vector<recomp::config::ConfigOptionEnumOption> preset_opts;
        for (uint32_t i = 0; i < presets.size(); i++) preset_opts.emplace_back(i, presets[i].key, presets[i].name);
        c.add_enum_option("preset", "Quick Setup",
                          "<b>Original</b>: every code off, the game as it shipped. <b>Party</b>: infinite and faster turbo, "
                          "late hits, a big football and field goal odds on screen. <b>Tournament</b>: Tournament Mode, no "
                          "catch-up help, no random fumbles. Change anything below afterwards and this reads Custom.<br /><br />"
                          "<b>Sharing:</b> a setup saved as a file in the app folder's <b>rules</b> folder is listed here by its "
                          "file name (at the next start). Turn on Save Setup to File below to save the current one; send that "
                          "file to a friend to give them your rules.",
                          preset_opts, 0u);
        c.add_bool_option("choose_opponent", "Choose CPU Opponent",
                          "In a 1-player Arcade game, pick the team you play against: after you choose your team, "
                          "the other side's list opens for you. It starts on the team the game would have picked, "
                          "so confirming straight away plays like the original.",
                          true);
        c.add_bool_option("uniform_picker", "Uniform Picker",
                          "At team select, press <b>△</b> (Y on Xbox; UNIFORM on a phone's touch controls) to pick your uniform for the game: <b>Home</b>, "
                          "<b>Away</b>, or back to the game's choice (it gives one team its away set when the jerseys "
                          "clash). Your team re-dresses on the spot.",
                          true);
#if BLITZ_MODERN
        c.add_bool_option("team_select_bar", "Team Select Bar",
                          "A bar along the bottom of team select with what its buttons do: <b>△</b> Change Uniform (with the "
                          "Uniform Picker on), <b>○</b> Random Team (your list jumps to a random team, still yours to pick) and, "
                          "in a 1-player game against the CPU, <b>R1</b> Change Difficulty: <b>Team's</b> (the CPU team's own "
                          "skill, the game's way), <b>Even</b> (the CPU plays at your team's skill) or a level from 3 to 11, "
                          "for the games from that team select (not in Season). Your own buttons are shown if you remapped them. "
                          "Off: no bar, and ○ and R1 do nothing there.",
                          true);
#endif
        blitz::add_receiver_option(c);
        blitz::add_onside_option(c);
        blitz::add_play_art_option(c);
#if BLITZ_MODERN
        c.add_enum_option("cpu_uniforms", "Unpicked Uniforms",
                          "What a team wears when nobody picks with △ (the CPU's team, Season games, or yours if you "
                          "skip it). <b>2026</b>: the team's current home and away. <b>1999</b>: the game's own. "
                          "<b>Random</b>: any of the team's sets, a new one each game (the other team switches to white "
                          "if both would wear colour).",
                          std::vector<recomp::config::ConfigOptionEnumOption>{{1, "current", "2026"}, {0, "default", "1999"}, {2, "surprise", "Random"}},
                          1u);
        blitz::add_crew_option(c);
#endif
        c.add_bool_option("save_setup", "Save Setup to File",
                          "Saves the codes below as a file in the app folder's rules folder (\"My Rules 1.json\", ...) and "
                          "opens the folder. Rename it to name the preset.", false);
        for (const Toggle& t : toggles) {
            std::string help = t.help;
            if (t.not_in_season) help += std::string(help.empty() ? "" : " ") + "Not in Season (the game doesn't allow it there).";
            c.add_bool_option(t.id, t.name, help.empty() ? "A Blitz code, on for every game." : help, false);
        }
        for (const Choice& ch : choices) {
            std::vector<recomp::config::ConfigOptionEnumOption> opts;
            for (uint32_t i = 0; i < ch.options.size(); i++) opts.emplace_back(i, ch.options[i].first, ch.options[i].first);
            c.add_enum_option(ch.id, ch.name, *ch.help ? ch.help : "Applied at every VS screen.", opts, 0u);
        }
        c.add_bool_option("home_field", "Home Field",
                          "The home team (on the right at the VS screen) plays on its real stadium's surface, grass "
                          "or turf, and a stadium with a roof never gets rain or snow. Only when Field and Weather "
                          "are on \"Game decides\".",
#if BLITZ_MODERN
                          true
#else
                          false
#endif
        );
        c.add_enum_option("play_clock", "Play Clock",
                          "How long you have to call a play when the game's Play Timer is on. <b>Normal</b>: 9 seconds "
                          "in the 1st quarter, 5 after, as it shipped. <b>15 s</b> and <b>20 s</b>: the same every quarter "
                          "(the Blitz community's Extended Playbook patch uses 20). Turn the clock off altogether with "
                          "Play Timer in the game's own Options.",
                          {{0u, "normal", "Normal"}, {1u, "15", "15 s"}, {2u, "20", "20 s"}}, 0u);
        c.add_bool_option(league_rules_id, "League Rules",
                          "A league pak's own rules (the CFL's 3 downs, say). Shown while such a pak is the League.", true);
        for (const RealismChoice& ch : realism_choices) {
            if (std::string(ch.id) == "overtime") {
                c.add_bool_option(pat_miss_id, "Extra Points Can Miss",
                                  std::string("The free extra point is good about 94% of the time, like an NFL kick, "
                                              "for both teams (as shipped it only misses now and then in a blowout).") +
                                      not_in_season_note,
                                  false);
            }
            std::vector<recomp::config::ConfigOptionEnumOption> opts;
            for (uint32_t i = 0; i < ch.options.size(); i++) {
                opts.emplace_back(i, std::to_string(ch.options[i].second), ch.options[i].first);
            }
            c.add_enum_option(ch.id, ch.name, std::string(ch.help) + (std::string(ch.id) == "overtime" ? overtime_note : not_in_season_note), opts, 0u);
        }
        add_cpu_rules(c);
        blitz::add_autopilot_option(c);
        c.add_option_change_callback("preset", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                  recomp::config::OptionChangeContext ctx) {
            uint32_t i = std::get<uint32_t>(cur);
            if (ctx != recomp::config::OptionChangeContext::Permanent || i == 0 || i >= presets.size()) return;
            recomp::config::Config& c = config();
            applying_preset = true;
            const Preset& p = presets[i];
            for (const Toggle& t : toggles) {
                bool on = std::find(p.on.begin(), p.on.end(), t.id) != p.on.end();
                if (p.from_file) on = p.values.count(t.id) && p.values.at(t.id).is_boolean() && p.values.at(t.id).get<bool>();
                c.update_option_value(t.id, on);  // update_: the open Rules page redraws the control
            }
            for (const Choice& ch : choices) {
                uint32_t idx = 0;
                if (p.from_file && p.values.count(ch.id) && p.values.at(ch.id).is_string()) {
                    std::string want = p.values.at(ch.id).get<std::string>();
                    for (uint32_t k = 0; k < ch.options.size(); k++) if (want == ch.options[k].first) idx = k;
                }
                c.update_option_value(ch.id, idx);
            }
            if (p.from_file && p.values.count("choose_opponent") && p.values.at("choose_opponent").is_boolean()) {
                c.update_option_value("choose_opponent", p.values.at("choose_opponent").get<bool>());
            }
            if (p.from_file && p.values.count("play_clock") && p.values.at("play_clock").is_number_unsigned()) {
                c.update_option_value("play_clock", std::min<uint32_t>(p.values.at("play_clock").get<uint32_t>(), 2u));
            }
            for (const RealismChoice& ch : realism_choices) {
                if (p.from_file && p.values.count(ch.id) && p.values.at(ch.id).is_number_unsigned()) {
                    uint32_t last = (uint32_t)ch.options.size() - 1;
                    c.update_option_value(ch.id, std::min(p.values.at(ch.id).get<uint32_t>(), last));
                }
            }
            if (p.from_file && p.values.count(pat_miss_id) && p.values.at(pat_miss_id).is_boolean()) {
                c.update_option_value(pat_miss_id, p.values.at(pat_miss_id).get<bool>());
            }
            applying_preset = false;
        });
        auto to_custom = [](recomp::config::ConfigValueVariant, recomp::config::ConfigValueVariant,
                            recomp::config::OptionChangeContext ctx) {
            if (ctx == recomp::config::OptionChangeContext::Permanent && !applying_preset) config().update_option_value("preset", 0u);
        };
        c.add_option_change_callback("save_setup", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                      recomp::config::OptionChangeContext ctx) {
            if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
            recomp::config::Config& c = config();
            nlohmann::json j = nlohmann::json::object();
            for (const Toggle& t : toggles) j[t.id] = std::get<bool>(c.get_option_value(t.id));
            for (const Choice& ch : choices) j[ch.id] = ch.options[std::get<uint32_t>(c.get_option_value(ch.id))].first;
            j["choose_opponent"] = std::get<bool>(c.get_option_value("choose_opponent"));
            j["play_clock"] = std::get<uint32_t>(c.get_option_value("play_clock"));
            for (const RealismChoice& ch : realism_choices) j[ch.id] = std::get<uint32_t>(c.get_option_value(ch.id));
            j[pat_miss_id] = std::get<bool>(c.get_option_value(pat_miss_id));
            std::filesystem::path path;
            for (int n = 1; n < 1000; n++) {
                path = preset_folder() / ("My Rules " + std::to_string(n) + ".json");
                if (!blitz::file_exists(path)) break;
            }
            std::ofstream(path) << j.dump(4) << "\n";
            fprintf(stderr, "[rules] saved %s\n", path.string().c_str());
            c.update_option_value("save_setup", false);
            if (!getenv("BLITZ_QUIET_NOTICES")) blitz::open_in_file_browser(preset_folder());
        });
        for (const Toggle& t : toggles) c.add_option_change_callback(t.id, to_custom);
        for (const Choice& ch : choices) c.add_option_change_callback(ch.id, to_custom);

        // Blitz '27 layout (docs/design/redesign/REVIEW.md S5): SETUP, CODES with a live count, LOOK & FEEL;
        // Save Setup to File is a SAVE button; each code's description ends with which codes are on now.
        recompui::config::set_option_section(tab, "preset", "SETUP");
        recompui::config::set_option_section(tab, toggles.front().id, "CODES \xC2\xB7 ON FOR EVERY GAME", []() {
            int on = 0;
            for (const Toggle& t : toggles) on += std::get<bool>(config().get_option_value(t.id)) ? 1 : 0;
            return on == 0 ? std::string("NONE ON") : std::to_string(on) + " ON";
        });
        recompui::config::set_option_section(tab, choices.front().id, "LOOK & FEEL");
        recompui::config::set_option_section(tab, league_rules_id, "REALISM");
        c.add_option_change_callback(league_rules_id, [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant prev,
                                                         recomp::config::OptionChangeContext ctx) {
            if (ctx != recomp::config::OptionChangeContext::Permanent || cur == prev) return;
            if (!league_rules_ready) {  // before the game has started: at its start (the pack isn't loaded yet)
                league_rules_fresh_pending = std::get<bool>(cur);
                return;
            }
            league_rules_sync(std::get<bool>(cur));  // on: from the pak's rules again; off: the player's own Realism
        });
        // Hidden until the pack is loaded (game_init.cpp's league_rules_sync): asking for the league's rules here would
        // load the pack before the settings are read.
        for (const char* id : {league_rules_id, league_only[0], league_only[1]}) c.update_option_hidden(id, true);
        recompui::config::set_option_action(tab, "save_setup", "Save");
        refresh_code_descriptions();
        for (const Toggle& t : toggles) {
            c.add_option_change_callback(t.id, [](recomp::config::ConfigValueVariant, recomp::config::ConfigValueVariant,
                                                  recomp::config::OptionChangeContext) { refresh_code_descriptions(); });
        }
    }
}

extern "C" void blitz_autopilot_vs_screen(uint8_t* rdram);  // autopilot.cpp
extern "C" void blitz_record_reminder_matchup(uint8_t* rdram);  // record_reminder.cpp

// main 0x8024B880: the VS screen's code process has just cleared every code.
extern "C" void blitz_house_rules(uint8_t* rdram) {
    blitz_autopilot_vs_screen(rdram);  // Autopilot: the CPU plays both sides of this game
    blitz_record_reminder_matchup(rdram);  // "Record this game?"
    bool season = MEM_W(0, (gpr)(int32_t)game_mode) == 2;
    auto set = [&](uint32_t flag) { MEM_W(0, (gpr)(int32_t)flag) = 0xF; };  // both teams
    recomp::config::Config& c = config();
    lock_realism(season);
    for (const Toggle& t : toggles) {
        if (std::get<bool>(c.get_option_value(t.id)) && !(season && t.not_in_season)) set(t.flag);
    }
    for (const Choice& ch : choices) {
        uint32_t i = std::get<uint32_t>(c.get_option_value(ch.id));
        if (i < ch.options.size() && ch.options[i].second != 0) set(ch.options[i].second);
    }
    blitz::cpu_rules_vs_screen(rdram, season);
    if (std::get<bool>(c.get_option_value("home_field"))) {
        const Venue* v = home_venue(rdram);
        bool field_open = std::get<uint32_t>(c.get_option_value("field")) == 0;
        bool weather_open = std::get<uint32_t>(c.get_option_value("weather")) == 0;
        if (v != nullptr) {
            if (field_open) set(v->turf ? field_turf : field_grass);
            if (weather_open && v->roof) set(weather_clear);
        }
        static std::string logged;
        std::string raw;
        for (char ch : home_abbr_text(rdram)) {
            raw += std::isprint((unsigned char)ch) ? ch : '?';
        }
        std::string line = v ? std::string(v->abbr) + (v->turf ? " turf" : " grass") + (v->roof ? ", roof" : "") : "unknown team (\"" + raw + "\")";
        if (line != logged) {
            logged = line;
            fprintf(stderr, "[rules] home field: %s\n", line.c_str());
        }
    }
}

// The VS screen's card ("GRASS FIELD", "NIGHT STADIUM"), main func_8024C264: the game draws the words from its own picks, then
// runs the code process (blitz_house_rules above sets Rules' codes there) and only then turns codes into the field and the
// stadium (0x8024CA48 on). So the card named the game's pick, not the player's (team, 2026-12-24). The same picks go in first
// here, by the same rules; the game's own pass still has the last word, so codes entered by hand work as they did.
namespace {
    constexpr uint32_t vs_field = 0x80282E68;    // 0 grass, 1 AstroTurf, 2 muddy, 3 snow, 4 dirt, 5 asphalt
    constexpr uint32_t vs_stadium = 0x80282E6C;  // 0 day, 1 night, 2 snow, 3 none, 4 old day, 5 old night, 6 old snow, 7 city, 8 future, 9 Roman
    int shown_field = -1, shown_stadium = -1;    // City's and Roman's field as the card named it
}
extern "C" void blitz_vs_card(uint8_t* rdram) {
    shown_field = shown_stadium = -1;
    recomp::config::Config& c = config();
    auto flag_of = [&](const char* id) -> uint32_t {
        for (const Choice& ch : choices) {
            if (std::string_view(ch.id) != id) continue;
            uint32_t i = std::get<uint32_t>(c.get_option_value(ch.id));
            return i < ch.options.size() ? ch.options[i].second : 0;
        }
        return 0;
    };
    int field = MEM_W(0, (gpr)(int32_t)vs_field), stadium = MEM_W(0, (gpr)(int32_t)vs_stadium);
    switch (flag_of("stadium")) {
        case 0x80282F38: stadium = 0; break;
        case 0x80282F3C: stadium = 1; break;
        case 0x80282F40: stadium = 2; break;
        case 0x80282F08: stadium = 3; break;
        case 0x80282F44: stadium = 4; break;
        case 0x80282F48: stadium = 5; break;
        case 0x80282F4C: stadium = 6; break;
        case 0x80282F50: stadium = 7; break;
        case 0x80282F54: stadium = 8; break;
        case 0x80282F58: stadium = 9; break;
    }
    uint32_t field_flag = flag_of("field");
    if (field_flag == 0 && std::get<bool>(c.get_option_value("home_field"))) {
        if (const Venue* v = home_venue(rdram)) field_flag = v->turf ? field_turf : field_grass;
    }
    switch (field_flag) {
        case field_grass: field = 0; break;
        case field_turf: field = 1; break;
        case 0x80282F68: field = 3; break;
        case 0x80282F5C: field = 4; break;
        case 0x80282F6C: field = 5; break;
    }
    if (stadium == 2 || stadium == 6 || field == 3 || flag_of("weather") == 0x80282ECC) field = 3;  // 0x8024CBB0
    else if (stadium == 9 || stadium == 7) {  // rolled with the game's own odds (0x8024CC18, 0x8024CC54), and kept
        const int r = rand() % 100;
        field = stadium == 9 ? (r < 70 ? 4 : 0) : r < 30 ? 0 : r < 60 ? 1 : r < 85 ? 5 : 4;
        shown_field = field;
        shown_stadium = stadium;
    }
    MEM_W(0, (gpr)(int32_t)vs_field) = field;
    MEM_W(0, (gpr)(int32_t)vs_stadium) = stadium;
}
extern "C" void blitz_vs_card_end(uint8_t* rdram) {
    if (shown_field >= 0 && MEM_W(0, (gpr)(int32_t)vs_stadium) == shown_stadium && MEM_W(0, (gpr)(int32_t)vs_field) != 3) {
        MEM_W(0, (gpr)(int32_t)vs_field) = shown_field;
    }
    shown_field = shown_stadium = -1;
}

namespace blitz {
    // At start, once the pack is loaded (game_init.cpp): Realism holds the league's rules or the player's own.
    void league_rules_sync() {
        league_rules_ready = true;
        ::league_rules_sync(league_rules_fresh_pending);
        league_rules_fresh_pending = false;
    }

    // Export ROM (export_rom.cpp): the current Rules as a cart can carry them.
    struct ExportRules {
        std::vector<uint32_t> flags;       // codes on in any game (the choices: heads, weather, stadium ...)
        std::vector<uint32_t> flags_play;  // gameplay codes the game refuses in Season
        bool home_field = false, field_open = false, weather_open = false;
        int play_clock = 0;                // 0: the game's (9, then 5)
        int first_down = 30, touchback = 20, two_point = 90;
        bool pat_miss = false, one_ot = false;
        std::string league_left_out;       // "CFL Rules": a league's rules are on in the app, but not on a cart
        bool college_ot = false;           // Overtime is College: app only, a cart plays Blitz's overtime
    };
    // A stadium for a scoreboard abbreviation: bit 0 known, 1 turf, 2 roof.
    int export_venue(const std::string& abbr_in) {
        std::string abbr;
        for (char ch : abbr_in) if (ch != '.' && ch != ' ' && ch) abbr += (char)std::toupper((unsigned char)ch);
        if (abbr == "ARI" || abbr == "ARZ") abbr = venues[0].abbr;
        for (const Venue& v : venues) if (abbr == v.abbr) return 1 | (v.turf ? 2 : 0) | (v.roof ? 4 : 0);
        return 0;
    }
    ExportRules export_rules() {
        ExportRules e;
        recomp::config::Config& c = config();
        for (const Toggle& t : toggles)
            if (std::get<bool>(c.get_option_value(t.id))) (t.not_in_season ? e.flags_play : e.flags).push_back(t.flag);
        for (const Choice& ch : choices) {
            uint32_t i = std::get<uint32_t>(c.get_option_value(ch.id));
            if (i < ch.options.size() && ch.options[i].second != 0) e.flags.push_back(ch.options[i].second);
        }
        e.home_field = std::get<bool>(c.get_option_value("home_field"));
        e.field_open = std::get<uint32_t>(c.get_option_value("field")) == 0;
        e.weather_open = std::get<uint32_t>(c.get_option_value("weather")) == 0;
        switch (std::get<uint32_t>(c.get_option_value("play_clock"))) {
            case 1: e.play_clock = 15; break;
            case 2: e.play_clock = 20; break;
            default: break;
        }
        // While a league's rules hold Realism's options, a cart gets the player's own Realism instead (Blitz's rules
        // unless they changed them): League Rules are app only.
        nlohmann::json own = realism_from_config();
        {
            std::lock_guard lock{league_mutex};
            nlohmann::json& st = league_file();
            std::string held = st.value("holding", std::string{});
            if (!held.empty()) {
                own = st.contains("own") ? st["own"] : nlohmann::json::object();
                std::string name = "League Rules";
#if BLITZ_MODERN
                if (const LeagueRules* r = league_rules_now()) name = r->name;
#endif
                e.league_left_out = name;
            }
        }
        for (const RealismChoice& ch : realism_choices) {
            uint32_t i = own.contains(ch.id) && own[ch.id].is_number_unsigned() ? own[ch.id].get<uint32_t>() : 0u;
            int v = ch.options[i < ch.options.size() ? i : 0].second;
            if (std::string(ch.id) == "first_down") e.first_down = v;
            else if (std::string(ch.id) == "kick_touchback") e.touchback = v;
            else if (std::string(ch.id) == "two_point") e.two_point = v;
            else if (std::string(ch.id) == "overtime") {
                e.one_ot = v == ot_value_one;
                e.college_ot = v == ot_value_college;
            }
        }
        e.pat_miss = own.contains(pat_miss_id) && own[pat_miss_id].is_boolean() && own[pat_miss_id].get<bool>();
        return e;
    }
}

// ovl_a 0x8032C4C0, play select: a3 is the play clock's start in seconds (9 in the 1st quarter, 5 after),
// just before the "timer" process is created with it. The digits are drawn from the same count.
extern "C" int32_t blitz_play_clock_seconds(uint8_t* rdram, int32_t game_seconds) {
    (void)rdram;
    switch (std::get<uint32_t>(config().get_option_value("play_clock"))) {
        case 1: return 15;
        case 2: return 20;
        default: return game_seconds;
    }
}

// ---- Realism (build/analysis/rules_realism.md). Same addresses in vanilla and team+. ----
namespace {
    constexpr uint32_t gs_phase = 0x802EA420, gs_los = 0x802EA48C, gs_down = 0x802EA498, gs_first_down = 0x802EA49C;
    constexpr uint32_t gs_play_type = 0x802EA508, gs_last_play_type = 0x802EA50C, gs_play_result = 0x802EA514;
    constexpr uint32_t gs_quarter = 0x802EA424, gs_scores = 0x802EA43C, gs_off_side = 0x802EA47C, gs_team = 0x802EA434;
    constexpr uint32_t gs_end_x = 0x802EA4EC, gs_flags = 0x802EA510;  // play_end_pos (f32, world x), game_flags
    constexpr uint32_t code_no_first_downs = 0x80282EF0;
    constexpr uint32_t help_yards = 0x8033809C;  // ovl_a data: "30 YARDS " in the RULES help box
    constexpr uint32_t pat_label = 0x80337E04;   // ovl_a data: "FREE", the extra point's play-select label (both apps)
    // ovl_a data: the touchback result box's two lines (result 15), 10 and 30 bytes with their NULs.
    constexpr uint32_t box_title = 0x80337BA4, box_line = 0x80337BB8;
    constexpr const char* box_title_shipped = "TOUCHBACK";
    constexpr const char* box_line_shipped = "BALL GOES TO THE 20 YARD LINE";
    // game_flags (arcade GAME.H GF_*)
    constexpr int gf_rec_in_ez = 0x1, gf_left_ez = 0x2, gf_punted = 0x100, gf_kicked = 0x200;
    // play_result (arcade PR_*)
    constexpr int pr_missed_kick = 9, pr_punt_oob = 12, pr_downed_punt = 13, pr_kickoff_oob = 14, pr_touchback = 15;
    int32_t& gw(uint8_t* rdram, uint32_t a) { return MEM_W(0, (gpr)(int32_t)a); }

    bool in_game(uint8_t* rdram) { return gw(rdram, gs_phase) == 2; }  // the attract demo runs the same loop

    void write_text(uint8_t* rdram, uint32_t at, const std::string& s, size_t room) {
        for (size_t i = 0; i < room; i++) MEM_B((int)i, (gpr)(int32_t)at) = (int8_t)(i < s.size() ? s[i] : 0);
    }
    bool box_changed = false;  // the touchback box's lines aren't the game's own now

    std::string side_abbr(uint8_t* rdram, int side) {
#if BLITZ_MODERN
        int32_t team = gw(rdram, gs_team + 4 * (uint32_t)side);  // team[side]
        if (team >= 0 && team < 60) return blitz::teamdata::live::abbr(rdram, team);
#endif
        (void)rdram;
        return side ? "the home team" : "the away team";
    }
}

// The down the game's logic should see (build/research/CFL_RULES_PLAN.md §2): with 3 downs, 1st reads as 2nd, 2nd as
// 3rd and 3rd as 4th, so every "4th down" test (punt and field goal offered, the CPU's 4th-down calls, the QB's
// urgency, the announcer, the 4th-down stats) means "the last down". With 4 downs it's the down itself.
extern "C" int32_t blitz_down_seen(uint8_t* rdram, int32_t down) {
    return realism.downs == 3 && down >= 1 && in_game(rdram) ? down + 1 : down;
}

// The game loop's turnover tests (0x803015D8: short of the marker on this down, 0x80301794: an incompletion that
// makes the next down this + 1): the last down, 4 as shipped.
extern "C" int32_t blitz_rules_last_down(uint8_t* rdram) { return realism.downs == 3 && in_game(rdram) ? 3 : 4; }

namespace blitz {
    int rules_last_down() { return realism.downs == 3 ? 3 : 4; }  // cpu_smart.cpp
}

static void blitz_ot_play_ended(uint8_t* rdram);  // below: college overtime

// ovl_a 0x80301E0C, where every play-outcome path of the game loop joins (before plays.log): the game
// has just set down, spot, first-down marker, possession and the next play's kind. Changing them here
// is what the next play select, the HUD and the lineup read (the on-field lines are computed right after).
extern "C" void blitz_rules_play_ended(uint8_t* rdram) {
    if (!in_game(rdram)) return;
    const Realism& r = realism;
    bool no_first_downs = gw(rdram, code_no_first_downs) != 0;
    int kind = gw(rdram, gs_play_type);
    int result = gw(rdram, gs_play_result), last_kind = gw(rdram, gs_last_play_type), flags = gw(rdram, gs_flags);
    // Tests (BLITZ_TEST_SINGLE): a returned punt counts as 1 = fielded and downed in the end zone, 2 = gone out of the end
    // zone untouched (result 15 as the game sets those, so its touchback box shows). The real cases are rare to set up.
    static const int test_single = getenv("BLITZ_TEST_SINGLE") ? std::atoi(getenv("BLITZ_TEST_SINGLE")) : 0;
    if (test_single != 0 && r.single != 0 && result == 4 && (flags & gf_punted)) {
        fprintf(stderr, "[rules] test: punt return (flags 0x%X) taken as %s\n", flags, test_single == 1 ? "downed in the end zone" : "out of the end zone");
        result = gw(rdram, gs_play_result) = pr_touchback;
        flags = test_single == 1 ? (flags | gf_rec_in_ez) & ~gf_left_ez : flags & ~gf_rec_in_ez;
    }
    auto series_at = [&](int spot) {  // first down for the team now on offense, at its own `spot`
        gw(rdram, gs_los) = spot;
        gw(rdram, gs_down) = 1;
        gw(rdram, gs_first_down) = no_first_downs ? 100 : std::min(spot + r.first_down, 100);
    };
    std::string title = box_title_shipped, line = box_line_shipped;
    bool spotted = false;  // the spot after a kick or touchback is set here (the touchback option leaves it alone)

    // The single (rouge) and the CFL's touchbacks (CFL_RULES_PLAN.md §3). At the join the team with the ball is the
    // one the kick went to, so the kicking team is the other.
    if (r.single != 0 && last_kind != 4) {
        int receiver = gw(rdram, gs_off_side) ? 1 : 0, kicker = 1 - receiver;
        uint32_t xb = (uint32_t)gw(rdram, gs_end_x);
        float x;
        std::memcpy(&x, &xb, sizeof(x));
        float end_yard = (390.0f + (kicker ? -x : x)) / 7.8f;  // in the kicking team's yards: 100+ = the receiver's end zone
        bool kick = (flags & (gf_punted | gf_kicked)) != 0 || last_kind == 1;
        bool in_goal = end_yard >= 100.0f;
        // 1: a single, 2: no score but the ball comes out to the 40 (a kick through or dead in the end zone, 2026).
        int outcome = 0;
        const char* what = "";
        if (result == pr_touchback && kick) {
            // The returner downed in his own end zone (a kickoff's touchback always is one), or a punt out of bounds
            // in or through it (the result function hands the ball over without a carrier).
            bool fielded = last_kind == 1 || ((flags & gf_rec_in_ez) && !(flags & gf_left_ez));
            outcome = fielded || r.single == 2 ? 1 : 2;
            what = last_kind == 1 ? "kickoff downed in the end zone" : fielded ? "punt downed in the end zone" : "punt out of the end zone";
        }
        else if (in_goal && result == pr_downed_punt && (flags & gf_punted)) {
            outcome = r.single == 2 ? 1 : 2;
            what = "punt dead in the end zone, untouched";
        }
        else if (result == pr_missed_kick && (flags & gf_kicked)) {
            // Every Blitz miss flies wide at the posts (player.c), so it ends past the goal line; the end spot isn't
            // checked: after a CPU miss it read -100 (Mac, 2026-11-28), after a human's 111.
            outcome = r.single == 2 ? 1 : 2;
            what = "missed field goal";
        }
        else if (in_goal && result == pr_kickoff_oob) {
            outcome = r.single == 2 ? 1 : 2;
            what = "kickoff out of the end zone";
        }
        if (outcome != 0) {
            // After a missed field goal the scored-upon team may take the old line of scrimmage instead (the game's spot).
            int spot = result == pr_missed_kick ? std::max(r.single_spot, (int)gw(rdram, gs_los)) : r.single_spot;
            series_at(spot);
            spotted = true;
            if (outcome == 1) {
                int q = std::clamp<int>(gw(rdram, gs_quarter), 0, 6);
                gw(rdram, gs_scores + (uint32_t)(kicker * 7 + q) * 4) += 1;
                title = "SINGLE";
                line = "1 POINT. BALL ON THE " + std::to_string(spot);
#if BLITZ_MODERN
                blitz::post_status("SINGLE: 1 point to " + side_abbr(rdram, kicker) + ". Ball on the " + std::to_string(spot) + ".");
#endif
            }
            else {
                title = "NO SINGLE";
                line = "BALL GOES TO THE " + std::to_string(spot) + " YARD LINE";
            }
            fprintf(stderr, "[rules] %s (result %d, flags 0x%X, end %.1f): %s, %s ball 1st at its %d\n", what, result, flags,
                    end_yard, outcome == 1 ? "single" : "no single (2026)", side_abbr(rdram, receiver).c_str(), spot);
        }
        else if (result == pr_touchback || result == pr_downed_punt || result == pr_missed_kick || result == pr_kickoff_oob ||
                 result == pr_punt_oob) {
            fprintf(stderr, "[rules] kick play ended: result %d, last kind %d, flags 0x%X, end %.1f: no single\n", result,
                    last_kind, flags, end_yard);
        }
    }
    // An interception or fumble downed in its own end zone (result 15 on a play that wasn't a kick).
    if (!spotted && !r.league.empty() && r.int_touchback != 20 && result == pr_touchback && last_kind == 0 &&
        !(flags & (gf_punted | gf_kicked))) {
        series_at(r.int_touchback);
        spotted = true;
        line = "BALL GOES TO THE " + std::to_string(r.int_touchback) + " YARD LINE";
        fprintf(stderr, "[rules] touchback (no kick): ball at the %d\n", r.int_touchback);
    }
    // Touchback (result 15) after a kickoff (last play kind 1): the game put it at the 20, first down at 50.
    if (!spotted && r.touchback != 20 && result == pr_touchback && last_kind == 1) {
        gw(rdram, gs_los) = r.touchback;
        gw(rdram, gs_first_down) = no_first_downs ? 100 : std::min(r.touchback + 30, 100);
        line = "BALL GOES TO THE " + std::to_string(r.touchback) + " YARD LINE";  // the box said the 20 (fixed 1.0.7)
    }
    // The touchback box says what happened; the game's own lines on every other play.
    if (title != box_title_shipped || line != box_line_shipped || box_changed) {
        write_text(rdram, box_title, title, 10);
        write_text(rdram, box_line, line, 30);
        box_changed = title != box_title_shipped || line != box_line_shipped;
    }
    // Try after a touchdown (kind 4): the game spots it at 90 (the opponent's 10).
    if (r.two_point != 90 && kind == 4) gw(rdram, gs_los) = r.two_point;
    // Every result that starts a series sets down 1 and first down = spot + 30 (or 100 for goal to go).
    if (r.first_down != 30) {
        if (kind == 0 && gw(rdram, gs_down) == 1 && !no_first_downs) {
            gw(rdram, gs_first_down) = std::min<int32_t>(gw(rdram, gs_los) + r.first_down, 100);
        }
        MEM_B(0, (gpr)(int32_t)help_yards) = (int8_t)('0' + r.first_down / 10);  // same length: "10 YARDS "
    }
    // The extra point's label at play select is "FREE" (ovl_a data, like "3 PTS" for a field goal and "PUNT").
    // With Extra Points Can Miss it isn't free (team): "1 PT", the same length.
    {
        const char* label = r.pat_miss ? "1 PT" : "FREE";
        for (int i = 0; i < 4; i++) MEM_B(i, (gpr)(int32_t)pat_label) = (int8_t)label[i];
    }
    blitz_ot_play_ended(rdram);  // college overtime: the possession goes on, switches, or ends the period or game
}

// ovl_a 0x8032CF10: the free extra point's "KICK WAS GOOD!" path (the game's own rare miss jumps to
// 0x8032CEEC instead). Nonzero sends it down the miss path: "KICK WAS NO GOOD!" and no point.
// BLITZ_TEST_PAT_MISS=1 makes every kick miss while the option is on (for tests).
extern "C" int blitz_pat_missed(uint8_t* rdram) {
    (void)rdram;
    if (!realism.pat_miss) return 0;
    static const bool always = getenv("BLITZ_TEST_PAT_MISS") != nullptr;
    static std::mt19937 rng{std::random_device{}()};
    bool miss = always || std::uniform_int_distribution<int>(0, 99)(rng) < 6;
    if (miss) fprintf(stderr, "[rules] extra point no good\n");
    return miss ? 1 : 0;
}

// ---- Overtime (college_ot.h; build/research/COLLEGE_OT.md). Same addresses in vanilla, Modern (engine32) and team+. ----
//   0x802FF684  game init: the game's overtime rule is fixed (blitz_ot_game_init)
//   0x80302128  a period ends tied: end tied, the game's rule, or another period (blitz_rules_end_tied_game)
//   0x80303054  ovl_a 80302F80 has just counted the quarter on: kept at 6 past the 3rd overtime (blitz_ot_quarter_step)
//   0x80302300  a new overtime period, after the coin toss: college places the first possession, no kickoff
//   0x80301E0C  a play's end (blitz_rules_play_ended): college possessions end, switch, or end the period or game
//   0x802FFAB0  a free extra point was taken (it skips the join): the same for the try's end
//   0x80303690  the clock process: college overtime holds the clock, and ends it with the period
//   0x8032C444  play select's page kind: a forced two-point try shows the offense's own pages (no FREE kick)
//   0x8033067C  the CPU's go-for-two (cpu_smart.cpp asks blitz::ot_force_two)
namespace {
    namespace ot = blitz::ot;
    constexpr uint32_t gs_clock = 0x802EA428, gs_off_copy = 0x802EA484;
    constexpr uint32_t page_kind = 0x8033B120;  // play select's pages: 1 the try's (FREE kick in the first slot)

    ot::State ots;  // this game's overtime
    [[maybe_unused]] const bool ots_registered = blitz::savestate_register_pod("overtime", &ots);
    ot::State ots_restored;          // from a resumed game's checkpoint (checkpoint.cpp), for the game init after it
    bool ots_restored_pending = false;

    int32_t total(uint8_t* rdram, int side) {
        int32_t t = 0;
        for (int q = 0; q < 7; q++) t += gw(rdram, gs_scores + (uint32_t)(side * 7 + q) * 4);
        return t;
    }

    void ot_note(uint8_t* rdram, const std::string& msg) {
        (void)rdram;
        fprintf(stderr, "[ot] %s\n", msg.c_str());
        blitz::post_status_top(msg);  // up by the scoreboard: at the bottom right it covered play slots (the team 12-11)
    }

    std::string team_name(uint8_t* rdram, int side) {
        std::string a = side_abbr(rdram, side);
        return a.empty() ? std::string(side ? "Home" : "Away") : a;
    }

    std::string score_line(uint8_t* rdram) {
        return team_name(rdram, 0) + " " + std::to_string(total(rdram, 0)) + ", " + team_name(rdram, 1) + " " +
               std::to_string(total(rdram, 1));
    }

    // College: `side` starts a possession (the series from the 25, or a two-point play from the 3).
    bool ot_test_try = false;  // tests only (live command OTTRY): the next possession starts as a try from the 3

    void ot_place(uint8_t* rdram, int side) {
        ot::Spot sp = ot::possession_spot(ots, gw(rdram, code_no_first_downs) != 0);
        if (ot_test_try) {
            ot_test_try = false;
            sp = {ot::kind_try, ot::spot_3, -1, 100};
            fprintf(stderr, "[ot] test: this possession starts as a try from the 3\n");
        }
        gw(rdram, gs_off_side) = side;
        gw(rdram, gs_off_copy) = side;
        gw(rdram, gs_play_type) = sp.play_type;
        gw(rdram, gs_los) = sp.los;
        gw(rdram, gs_down) = sp.down;
        gw(rdram, gs_first_down) = sp.first_down;
        ots.side = side;
        ots.start_pts[0] = total(rdram, 0);
        ots.start_pts[1] = total(rdram, 1);
    }

    // College: what a finished play (or a free extra point) means for the possession. Returns true when the other team's
    // possession was placed; the period's (or game's) end zeroes the clock, so the game's own end-of-quarter code runs.
    bool ot_after_play(uint8_t* rdram, int play_type, const char* where) {
        if (!ot::college_on(ots) || ots.poss == 0 || !in_game(rdram)) return false;
        ot::Play p{(int)gw(rdram, gs_off_side) & 1, play_type, {total(rdram, 0), total(rdram, 1)}};
        ot::Next n = ot::play_ended(ots, p);
        if (n == ot::Next::keep) {
            // The 2nd overtime on: the try after a touchdown is a two-point play from the 3.
            if (ot::must_go_for_two(ots, play_type)) gw(rdram, gs_los) = ot::spot_3;
            return false;
        }
        fprintf(stderr, "[ot] OT%d possession %d (%s) over at %s: %s; %s\n", ots.period, ots.poss,
                team_name(rdram, ots.side).c_str(), where, ot::next_name(n), score_line(rdram).c_str());
        if (n == ot::Next::other_team) {
            ots.poss = 2;
            ot_place(rdram, 1 - ots.side);
            std::string them = team_name(rdram, ots.side);
            int lead = total(rdram, 1 - ots.side) - total(rdram, ots.side);
            std::string need = lead > 0 ? "needs " + std::to_string(lead) + " to tie" : lead == 0 ? "a score wins it" : "";
            ot_note(rdram, (ot::shootout(ots) ? "OVERTIME " + std::to_string(ots.period) + ": " + them + "'s two-point play"
                                              : "OVERTIME " + std::to_string(ots.period) + ": " + them + " ball at the 25") +
                               (need.empty() ? std::string() : " (" + need + ")"));
            return true;
        }
        // The period or the game is over: zero the clock (the clock hook ends its process) and make sure no try is due,
        // so the game's end-of-quarter test (0x80301F70) runs now: someone leads, game over; tied, another period.
        ots.poss = 0;
        gw(rdram, gs_clock) = 0;
        if (gw(rdram, gs_play_type) == ot::kind_try) gw(rdram, gs_play_type) = ot::kind_kickoff;
        return false;
    }
}

namespace blitz {
    // adv_engine.cpp: Playoffs only's overtime is college (the league's rule, League Rules on), for its simulated games.
    bool ot_playoff_college() {
        if (league_rules_target().empty()) return false;
        for (const RealismChoice& ch : realism_choices)
            if (std::string(ch.id) == "overtime") return ot_mode_of(realism_value(ch)) == ot::college;
        return false;
    }
    // autopilot.cpp: this game plays college overtime and is in it (the period started, between possessions too).
    bool ot_college_now(uint8_t* rdram) {
        return in_game(rdram) && ot::college_on(ots) && ots.period > 0;
    }
    // cpu_smart.cpp: the college overtime period while a possession is on (0: none, or not college).
    int ot_college_period(uint8_t* rdram) {
        return in_game(rdram) && ot::college_on(ots) && ots.poss > 0 ? ots.period : 0;
    }
    // cpu_smart.cpp: the try that's next must be a two-point play (college, the 2nd overtime on).
    bool ot_force_two(uint8_t* rdram) {
        return in_game(rdram) && ot::must_go_for_two(ots, gw(rdram, gs_play_type));
    }
    // checkpoint.cpp: the overtime with a game's checkpoint, and back from one (version words included).
    std::vector<int32_t> ot_checkpoint_words() {
        std::vector<int32_t> w(sizeof(ot::State) / 4);
        std::memcpy(w.data(), &ots, sizeof(ot::State));
        return w;
    }
    void ot_checkpoint_restore(const std::vector<int32_t>& w) {
        if (w.size() * 4 != sizeof(ot::State)) return;
        std::memcpy(&ots_restored, w.data(), sizeof(ot::State));
        ots_restored_pending = true;
    }
}

// Game init (0x802FF684, after a resumed game's checkpoint): this game's overtime, from the rule fixed at the VS screen.
extern "C" void blitz_ot_game_init(uint8_t* rdram) {
    ots = ot::State{};
    ots.mode = realism.overtime;
    ots.no_ties = realism.no_ties ? 1 : 0;
    ots.first_down = realism.first_down;
    int q = gw(rdram, gs_quarter);
    if (ots_restored_pending) {
        // A resumed game: the overtime as it was (its rule too, so a changed setting waits for the next game).
        ots = ots_restored;
        fprintf(stderr, "[ot] resumed: OT%d, %s, possession %d (side %d)\n", ots.period, ot_mode_name(ots.mode), ots.poss, ots.side);
    }
    else if (q >= ot::quarter_ot1) {
        // A checkpoint from before the overtime block: a timed period as it was saved, numbered by its quarter.
        ots.period = q - ot::quarter_ot1 + 1;
        fprintf(stderr, "[ot] resumed in OT%d without its overtime state: this period plays as saved\n", ots.period);
    }
    ots_restored_pending = false;
    if (in_game(rdram) && ots.mode != ot::blitz) fprintf(stderr, "[ot] game start: overtime %s%s\n", ot_mode_name(ots.mode), ots.no_ties ? ", no ties" : "");
    else if (in_game(rdram) && ots.no_ties) fprintf(stderr, "[ot] game start: overtime up to 3, no ties (playoffs)\n");
}

// ovl_a 0x80302128, end of the 4th quarter or an overtime with nobody ahead: the game plays another overtime unless this
// was the 3rd (quarter word 6). 1 ends the game as a tie now, -1 plays another period whatever the quarter, 0 the game's way.
extern "C" int blitz_rules_end_tied_game(uint8_t* rdram, int32_t quarter) {
    if (gw(rdram, gs_phase) != 2 && gw(rdram, gs_phase) != 3) {  // 0 the title and attract demo, 4 leaving
        if (quarter >= ot::quarter_ot1 - 1)
            fprintf(stderr, "[ot] a tied period's end (quarter %d) with the game in phase %d: the game's own rule\n", quarter, (int)gw(rdram, gs_phase));
        return 0;
    }
    int d = ot::tied_period_end(ots, quarter);
    if (d < 0 && quarter >= ot::quarter_last) ots.clamp = 1;  // the next period is counted to 7: keep it at 6
    if (quarter >= ot::quarter_ot1 || d != 0)
        fprintf(stderr, "[ot] period %d (quarter %d) ends tied (%s): %s\n", ots.period, quarter, score_line(rdram).c_str(),
                d > 0 ? "the game ends tied" : d < 0 ? "another overtime" : quarter >= ot::quarter_last ? "the game ends tied (Blitz's 3)" : "another overtime");
    return d;
}

// ovl_a 80302F80 just after `quarter += 1` (0x80303054): past the 3rd overtime the word stays 6.
extern "C" void blitz_ot_quarter_step(uint8_t* rdram) {
    if (!ots.clamp) return;
    ots.clamp = 0;
    if (gw(rdram, gs_quarter) > ot::quarter_last) gw(rdram, gs_quarter) = ot::quarter_last;
}

// ovl_a 0x80302300 (the game loop, L_803022F0): a new overtime period after the coin toss (v0 = the side that would kick
// off), before `play_type = kickoff`; also the game-over path (phase 4). Nonzero: skip that store (college placed a play).
extern "C" int blitz_ot_period_start(uint8_t* rdram, recomp_context* ctx) {
    if (!in_game(rdram)) return 0;
    ots.period++;
    const int q = gw(rdram, gs_quarter);
    if (q > ot::quarter_last) gw(rdram, gs_quarter) = ot::quarter_last;  // never past 6 (the clamp hook should have done it)
    if (!ot::college_on(ots)) {
        fprintf(stderr, "[ot] OT%d (quarter %d): Blitz's overtime, kickoff%s; %s\n", ots.period, q, ots.no_ties ? ", no ties" : "",
                score_line(rdram).c_str());
        if (ots.period >= 4) ot_note(rdram, "OVERTIME " + std::to_string(ots.period) + ": no ties in the playoffs");
        return 0;
    }
    int coin = (int)ctx->r2 & 1;
    int first = ot::first_side(ots, coin);
    ots.first = first;
    ots.poss = 1;
    ot_place(rdram, first);
    // Hold the clock where the new period's clock process put it (its full length), ticks above zero so a held
    // clock never rolls a second (time of possession counts seconds as they roll).
    int32_t t = gw(rdram, gs_clock);
    ots.frozen = (t & ~0xFF) != 0 ? (t & ~0xFF) | 0x10 : 0x00030010;
    std::string who = team_name(rdram, first);
    std::string msg = "OVERTIME " + std::to_string(ots.period) + ": ";
    if (ot::shootout(ots)) msg += "two-point plays from the 3. " + who + " first";
    else if (ots.period == 2) msg += who + " ball at the 25. A touchdown must go for two";
    else msg += "college rules, no clock. " + who + " ball at the 25";
    fprintf(stderr, "[ot] OT%d (quarter %d) starts: coin %d, %s first%s; %s\n", ots.period, gw(rdram, gs_quarter), coin, who.c_str(),
            ot::shootout(ots) ? " (two-point plays)" : "", score_line(rdram).c_str());
    ot_note(rdram, msg);
    return 1;
}

extern "C" void func_80278088(uint8_t* rdram, recomp_context* ctx);       // deletes sprites by group (a0, mask a1)
extern "C" void func_80275058(uint8_t* rdram, recomp_context* ctx);       // kills processes by id (a0, mask a1)
extern "C" void ovl_a_func_80332B4C(uint8_t* rdram, recomp_context* ctx);
extern "C" void func_80275FC0(uint8_t* rdram, recomp_context* ctx);       // the dispatcher's texture sweep (each tick)

// ovl_a 0x802FFAB0: the offense took the free extra point (play select scored it, or missed it); the game is about to
// set up the kickoff, or go to its end-of-quarter test if the clock is out. Nonzero: the other team's possession is placed,
// so the game loop goes straight to the next play (L_80302304). Play select left its backdrop up behind "KICK WAS GOOD!"
// for the kickoff, whose setup clears it (0x803000D4: sprite groups 0x800-0x80F, processes 0xF10-0xF1F, then
// 80332B4C). College overtime has no kickoff: when the other team's possession is placed here, the same three calls
// run before the loop goes round to play select again; without them the next play select's backdrop (200 KB) doesn't
// fit and the game stops with "Out of Memory" (Arcade test 2026-12-11).
extern "C" int blitz_ot_free_try(uint8_t* rdram, recomp_context* ctx) {
    if (!ot_after_play(rdram, ot::kind_kickoff, "the free extra point")) return 0;
    gpr saved[5] = {ctx->r2, ctx->r4, ctx->r5, ctx->r6, ctx->r7};
    ctx->r4 = 0x800;
    ctx->r5 = -0x10;
    func_80278088(rdram, ctx);
    ctx->r4 = 0xF10;
    ctx->r5 = -0x10;
    func_80275058(rdram, ctx);
    ovl_a_func_80332B4C(rdram, ctx);
    // Released textures go at the dispatcher's sweep two ticks later (a count of 0 turns -1, then the block is freed), and
    // play select is next in this same tick: two sweeps now. The backdrop's block is loaded again straight away (the same
    // picture), so a frame still being drawn from it sees the same thing.
    func_80275FC0(rdram, ctx);
    func_80275FC0(rdram, ctx);
    ctx->r2 = saved[0]; ctx->r4 = saved[1]; ctx->r5 = saved[2]; ctx->r6 = saved[3]; ctx->r7 = saved[4];
    return 1;
}

// The clock process's loop head (0x80303690, after checkpoint.cpp's): college overtime has no clock. The process keeps
// the clock in s0 and stores it each tick it runs; holding s0 keeps the display at the period's length. A zeroed clock
// (the period or game over, ot_after_play) ends the process.
extern "C" void blitz_ot_clock(uint8_t* rdram, recomp_context* ctx) {
    if (!ot::college_on(ots) || ots.period == 0) return;
    if (gw(rdram, gs_clock) == 0) ctx->r16 = 0;
    else if (ots.frozen != 0) ctx->r16 = (gpr)ots.frozen;
}

// Play select (0x8032C444), after it picked the pages' kind: a try that must be a two-point play shows the offense's
// own pages instead of the try's (whose first slot is the FREE kick).
// Play select's free extra point box (0x8032CF60, 0x8032CF90): "KICK WAS GOOD!" (or NO GOOD), then "TEAM n" (the side
// that would receive) and "GET READY FOR KICKOFF". College overtime has no kickoff: the 1st possession's kick says the
// other team's ball is at the 25 ("TEAM 2 / BALL AT THE 25"); the 2nd's says the period is over ("END OF / OVERTIME 1").
// Returns the string to draw (a0), the game's own outside college overtime.
extern "C" int32_t blitz_ot_kick_text(uint8_t* rdram, int32_t text, int line) {
    if (!ot::college_on(ots) || ots.poss == 0 || !in_game(rdram)) return text;
    std::string body;
    if (ots.poss == 1) {
        if (line == 1) return text;  // TEAM n: the other team
        body = "BALL AT THE 25";
    } else {
        body = line == 1 ? std::string("END OF") : "OVERTIME " + std::to_string(ots.period);
    }
    const std::string s = std::string("\x1b%dj\x1b%dc") + body;  // the game's own font and centring codes
    const uint32_t at = line == 1 ? 0x80404200u : 0x80404240u;     // free RDRAM after playoff.cpp's line (0x80404180)
    for (size_t i = 0; i <= s.size(); i++) MEM_B(i, (gpr)(int32_t)at) = (int8_t)s[i];
    return (int32_t)at;
}

extern "C" void blitz_ot_try_page(uint8_t* rdram) {
    if (gw(rdram, page_kind) != 1 || !blitz::ot_force_two(rdram)) return;
    gw(rdram, page_kind) = 0;
    // The first slot's "FREE" label is drawn for any try: blank it (the next play's end writes it back).
    for (int i = 0; i < 4; i++) MEM_B(i, (gpr)(int32_t)pat_label) = (int8_t)' ';
    fprintf(stderr, "[ot] OT%d: two-point try, no FREE kick on the play pages\n", ots.period);
}

// Tests only (live command "OTPERIOD 2", dev_input.cpp): the overtime periods already played, so the next tied
// period's end starts period n + 1 (with CLOCK and POKE32 for the quarter word: OT3's shootout without three overtimes).
extern "C" void blitz_ot_test_period(int n) {
    ots.period = n;
    ots.poss = 0;
    fprintf(stderr, "[ot] test: %d overtime periods played\n", n);
}

// Tests only (live command "OTTRY"): the next college possession starts as a try from the 3, so the 1st overtime's
// extra point (FREE kick or two) can be tried without scoring a touchdown first.
extern "C" void blitz_ot_test_try(void) {
    ot_test_try = true;
    fprintf(stderr, "[ot] test: the next possession starts as a try\n");
}

static void blitz_ot_play_ended(uint8_t* rdram) { ot_after_play(rdram, gw(rdram, gs_play_type), "a play's end"); }
