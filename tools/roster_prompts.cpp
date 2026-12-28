// Prints the Roster Editor's ready-made AI prompts as the app copies them (make roster-prompts), for the website and for
// trying them on an AI. The words are src/game/custom_roster.h's; the club names come from NAMES.json, {"BUF": "Buffalo ..."}.
//   roster_prompts NAMES.json league alltime | league season YEAR (oneleague: all in one answer) | alltime TEAM | season YEAR TEAM | game GAME | photos | ID   (an id alone keeps its {blanks})
#include <cstdio>
#include <fstream>
#include "custom_roster.h"

int main(int argc, char** argv) {
    using namespace blitz::custom;
    if (argc < 3) return std::fprintf(stderr, "roster_prompts NAMES.json alltime|season|game [values]\n"), 2;
    std::ifstream in(argv[1]);
    json names = json::parse(in, nullptr, false);
    if (!names.is_object()) return std::fprintf(stderr, "%s isn't a list of names\n", argv[1]), 2;
    std::vector<std::pair<std::string, std::string>> list;
    for (const auto& [code, name] : names.items()) list.emplace_back(code, name.get<std::string>());
    const std::string id = argv[2];
    if (id == "league" || id == "oneleague") {  // every team at once
        for (const Ready& r : ready)
            if (argc > 3 && *r.league && argv[3] == std::string(r.id))
                return std::printf("%s", chat_text("", fill_in(r.league, argc > 4 ? std::map<std::string, std::string>{{"year", argv[4]}} : std::map<std::string, std::string>{}), id == "league" ? team_steps(list) : team_codes(list), true, id == "league").c_str()), 0;
        return std::fprintf(stderr, "league alltime, or league season YEAR\n"), 2;
    }
    if (id == "photos") return std::printf("%s", photos_text("", team_codes(list)).c_str()), 0;
    for (const Ready& r : ready) {
        if (id != r.id) continue;
        std::vector<std::string> values(argv + 3, argv + argc);
        std::map<std::string, std::string> fill;
        if (id == "alltime" && values.size() > 0) fill["team"] = values[0];
        if (id == "season" && values.size() > 1) fill = {{"year", values[0]}, {"team", values[1]}};
        if (id == "game" && values.size() > 0) fill["game"] = values[0];
        std::printf("%s", chat_text("", fill_in(r.text, fill), team_codes(list)).c_str());
        return 0;
    }
    return std::fprintf(stderr, "no prompt called %s\n", id.c_str()), 2;
}
