// make test-custom: Custom Rosters' document, checks and lineup (src/game/custom_roster.h). Made-up names only.
#include <cstdio>
#include <string>
#include <vector>

#include "../src/game/custom_roster.h"

namespace {
    using namespace blitz::custom;
    int failed = 0, checks = 0;
    void check(bool ok, const std::string& what) {
        checks++;
        if (!ok) {
            failed++;
            std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        }
    }
    const std::vector<std::string> teams = {"BUF", "KC"};
    Parsed teams_doc(const std::string& inside) { return parse("{\"format\":\"blitz-custom-roster/1\",\"teams\":" + inside + "}", teams); }
    bool says(const std::vector<Note>& notes, const std::string& where, const std::string& text = "") {
        for (const Note& n : notes) if (n.where == where && n.text.find(text) != std::string::npos) return true;
        return false;
    }
    Player P(const char* name, int number, int skin = 3, const char* image = "") { return {name, number, skin, image}; }
}

int main() {
    // A good document.
    {
        auto d = teams_doc(R"({"BUF":{"QB":{"name":"Doe","number":7,"skin":"darker"},"K":null},"KC":{"WR2":{"name":"O'Roe Jr.","number":0,"skin":"Light-Medium"}}})");
        check(d.ok() && d.edits.size() == 3 && d.warnings.empty(), "a good document reads");
        check(d.edits[0].team == "BUF" && d.edits[0].slot == 3 && *d.edits[0].player == P("Doe", 7, 0), "the quarterback");
        check(d.edits[1].slot == 14 && !d.edits[1].player, "null goes back to the lineup");
        check(d.edits[2].slot == 6 && *d.edits[2].player == P("O'Roe Jr.", 0, 2), "skin in any case, number 0");
    }
    // What an AI sends: words and a code fence around it, numbers as text, accents.
    {
        auto d = parse("Here you go!\n```json\n{\"format\":\"blitz-custom-roster/1\",\"teams\":{\"BUF\":{\"QB\":{\"name\":\"  Mu\u00f1oz\u2019s  Son \",\"number\":\"07\",\"skin\":\"medium\"}}}}\n```\nEnjoy.", teams);
        check(d.ok() && d.edits.size() == 1 && *d.edits[0].player == P("Munoz's Son", 7, 3), "fence, accent, curly quote, text number");
        check(plain_name("\u0158\u00ed\u0161\u017e \u011b \u0142\u015f\u0131") == "Risz e lsi", "more accents: " + plain_name("\u0158\u00ed\u0161\u017e \u011b \u0142\u015f\u0131"));
        check(plain_name("Jose\u0301") == "Jose", "a loose accent");
        for (uint32_t cp = 0xC0; cp <= 0x17F; cp++) {  // every accented letter gives letters, or stays to be named in the error
            std::string u{(char)(0xC0 | (cp >> 6)), (char)(0x80 | (cp & 63))};
            std::string n = plain_name(u);
            check(n == u || name_problem(n).empty(), "U+" + std::to_string(cp) + " -> " + n);
        }
        check(plain_name("\u0160") == "S" && plain_name("\u0118") == "E" && plain_name("\u0179") == "Z" && plain_name("\u0147") == "N" && plain_name("\u0170") == "U" && plain_name("\u0178") == "Y", "the second table lines up");
    }
    // Everything wrong is listed, by place; nothing is kept from it.
    {
        auto d = teams_doc(R"({"XYZ":{},"BUF":{"QB1":{"name":"A","number":1},"QB":{"name":"Player 9","number":100,"skin":"green"},"RB":{"number":3.5},"WR1":7,"WR2":{"name":"Abcdefghijklmnop","number":-1,"skin":2}}})");
        check(!d.ok(), "a bad document is refused");
        check(says(d.errors, "XYZ", "BUF, KC"), "an unknown team, with the ones there are");
        check(says(d.errors, "BUF.QB1", "slots"), "an unknown slot");
        check(says(d.errors, "BUF.QB.name", "letters") && says(d.errors, "BUF.QB.number", "0 to 99") && says(d.errors, "BUF.QB.skin", "lighter"), "all three of one player's");
        check(says(d.errors, "BUF.RB.name") && says(d.errors, "BUF.RB.number"), "no name, not a whole number");
        check(says(d.errors, "BUF.WR1") && says(d.errors, "BUF.WR2.name", "16 characters") && says(d.errors, "BUF.WR2.number") && says(d.errors, "BUF.WR2.skin"), "the rest");
        check(!parse("no json here", teams).ok() && !parse("", teams).ok() && !parse("[1]", teams).ok() && !parse("{\"teams\":{}}", teams).ok(), "not a document");
        check(!parse("{\"format\":\"blitz-custom-roster/1\",\"teams\":{\"BUF\":", teams).ok(), "cut short");
        check(!teams_doc(R"({"BUF":{"QB":{"name":"A","number":99999999999999999999}}})").ok() && !teams_doc(R"({"BUF":{"QB":{"name":"A","number":18446744073709551615}}})").ok(), "huge numbers");
        check(!teams_doc(R"({"BUF":{"QB":{"name":"..","number":1}}})").ok(), "a name with no letter");
    }
    // Warnings don't stop it.
    {
        auto d = teams_doc(R"({"BUF":{"QB":{"name":"Abcdefghijklm","number":5,"rating":99},"RB":{"name":"B","number":5,"skin":"light"}}})");
        check(d.ok() && says(d.warnings, "BUF.QB.name", "12") && says(d.warnings, "BUF.QB.rating") && says(d.warnings, "BUF.QB.skin") && says(d.warnings, "BUF.RB.number", "BUF.QB"), "long, unused, no skin, twice the number");
    }
    // The bench: nine more slots, for Pick Your Crew only.
    {
        for (int i = 0; i < slots_all; i++) check(slot_of(slot_names[(size_t)i]) == i && std::string(slot_names[(size_t)i]).rfind(slot_pos(i), 0) == 0, "slot " + std::to_string(i));
        blitz::Lineup l;
        l.teams["BUF"][3] = blitz::LineupPlayer{"Arm", 1, 0, 2};
        Roster r = {{"BUF", {{15, P("Backup", 12)}, {19, P("Big", 70)}, {21, P("Wall", 55)}}}};
        lay(l, r);
        check(l.teams["BUF"][3]->last == "Arm" && !l.teams["BUF"][14], "the bench doesn't play");
        check(whole(&l, r)["BUF"].size() == 4, "but it's in the roster sent out");
        auto qb = roster_player("BUF", 15, P("Backup", 12)), ol = roster_player("BUF", 19, P("Big", 70));
        check(qb.pos == "QB" && qb.depth == "qb2" && qb.heavy == 0 && ol.pos == "OL" && ol.depth == "ol4" && ol.heavy == 1, "where Pick Your Crew has them");
        const Team& t = r["BUF"];
        check(bench_covers(t, "QB") && bench_covers(t, "OT") && bench_covers(t, "MLB") && bench_covers(t, "OLB"), "today's backups there go");
        check(!bench_covers(t, "WR") && !bench_covers(t, "CB") && !bench_covers(t, "DE") && !bench_covers({}, "QB"), "and stay elsewhere");
        Team full;
        for (int i = 0; i < starters; i++) full[i] = P("Man", i);
        check(bench_covers(full, "WR") && bench_covers(full, "PK"), "15 of your own: nobody of today's");
        full.erase(6);
        check(!bench_covers(full, "WR"), "14 aren't all");
        // A new whole team takes the old one's bench away; a few players don't.
        std::string all;
        for (int i = 0; i < starters; i++) all += (i ? ",\"" : "\"") + std::string(slot_names[(size_t)i]) + "\":[\"New\"," + std::to_string(i) + ",\"light\"]";
        auto d = teams_doc("{\"BUF\":{" + all + "}}");
        check(d.ok() && apply(r, d.edits, false)["BUF"].size() == 15, "a new team's bench is empty");
        d = teams_doc("{\"BUF\":{" + all + ",\"QB2\":[\"Sub\",9,\"light\"]}}");
        check(apply(r, d.edits, false)["BUF"].size() == 16, "or its own");
        d = teams_doc(R"({"BUF":{"QB":["New",8,"light"]}})");
        check(apply(r, d.edits, false)["BUF"].size() == 4, "one player leaves the bench alone");
        d = teams_doc(R"({"BUF":{"QB2":{"name":"Arm","number":1,"skin":"light-medium"}}})");
        check(keep_weekly(d.edits, l, {}).empty(), "a bench player is never this week's");
    }
    // The short form, and a league in several parts.
    {
        auto d = teams_doc(R"({"BUF":{"QB":["Doe",7,"darker"],"RB":["Roe","22"],"K":["Poe"],"WR1":["Moe",5,"light",1]}})");
        check(says(d.errors, "BUF.K") && says(d.errors, "BUF.WR1") && d.errors.size() == 2, "a short player is two or three things");
        d = teams_doc(R"({"BUF":{"QB":["Doe",7,"darker"],"RB":["Roe","22"]}})");
        check(d.ok() && *d.edits[0].player == P("Doe", 7, 0) && *d.edits[1].player == P("Roe", 22) && says(d.warnings, "BUF.RB.skin"), "the short form");
        const std::string f = "{\"format\":\"blitz-custom-roster/1\",\"keep\":true,\"teams\":{";
        const std::string buf = "\"BUF\":{\"QB\":[\"Doe\",7,\"light\"]}", kc = "\"KC\":{\"QB\":[\"Poe\",8,\"light\"],\"K\":[\"Toe\",3,\"light\"]}";
        d = parse("Part 1:\n```json\n" + f + buf + "}}\n```\nSay \"next\" {for more}.\n```json\n" + f + kc + "}}\n```\nThat's all :{", teams);
        check(d.ok() && d.keep && d.edits.size() == 3 && d.warnings.empty(), "two parts are one roster");
        d = parse(f + buf + "}}\n{\"teams\":{" + kc + "}}", teams);
        check(d.ok() && d.edits.size() == 3, "the second part without its first line");
        for (const std::string& cut : {std::string(",\"KC\":{\"QB\":[\"Po"), std::string(",\"KC\":{"), std::string(","), std::string("")}) {
            d = parse("Here:\n" + f + buf + cut, teams);
            check(d.ok() && d.edits.size() == 1 && says(d.warnings, "", "BUF is the last whole team"), "stopped partway: " + cut);
            d = parse(f + buf + cut + "\n```\nGoing on:\n```json\n" + f + kc + "}}\n```", teams);
            check(d.ok() && d.edits.size() == 3 && says(d.warnings, "", "BUF is"), "and the rest after it: " + cut);
        }
        check(!parse(f + "\"BUF\":{\"QB\":[\"Do", teams).ok(), "nothing whole in it");
        d = parse(f + buf + "}}\n" + f + "\"BUF\":{\"QB\":[\"Doe\",700,\"light\"]}}}", teams);
        check(!d.ok() && says(d.errors, "BUF.QB.number"), "a mistake in the second part");
        d = parse(f + buf + "}}\n" + f + "\"BUF\":{\"QB\":[\"Hoe\",9,\"light\"]}}}", teams);
        check(d.ok() && apply({}, d.edits, false)["BUF"][3].name == "Hoe", "said twice, the last counts");
        Roster r = {{"BUF", {{3, P("Doe", 7)}, {15, P("O'Roe", 9, 0)}}}, {"KC", {{14, P("Toe", 3)}}}};
        d = parse(compact(to_json(r, no_image)), teams);
        check(d.ok() && d.keep && apply({}, d.edits, true) == r, "the short form there and back");
    }
    // Pictures.
    {
        for (const std::string& s : {std::string(""), std::string("a"), std::string("ab"), std::string("abc"), std::string("\0\xff\x80z", 4)})
            check(unbase64(base64(s)) == s, "base64 there and back");
        check(!unbase64("ab$d") && !unbase64("ab=d"), "bad base64");
        auto d = teams_doc(R"({"BUF":{"QB":{"name":"A","number":1,"skin":"light","image":"data:image/png;base64,aGVsbG8="},"RB":{"name":"B","number":2,"skin":"light","image":"stored:0123456789abcdef"},"K":{"name":"C","number":3,"skin":"light","image":null}}})");
        check(d.ok() && d.edits[0].image_data == "hello" && d.edits[0].image_given, "a picture inside");
        check(d.edits[1].player->image == "0123456789abcdef" && d.edits[2].image_given && d.edits[2].player->image.empty(), "a stored one, and none");
        for (const char* bad : {"https://example.com/a.png", "stored:../../etc/passwd", "stored:0123456789ABCDEF", "file:///a.png", "data:text/html;base64,aGk="})
            check(!teams_doc(std::string("{\"BUF\":{\"QB\":{\"name\":\"A\",\"number\":1,\"skin\":\"light\",\"image\":\"") + bad + "\"}}}").ok(), std::string("refused: ") + bad);
    }
    // Into the roster.
    {
        Roster now = {{"BUF", {{3, P("Doe", 7, 3, "0123456789abcdef")}, {4, P("Roe", 22)}}}, {"KC", {{14, P("Poe", 4)}}}};
        auto d = teams_doc(R"({"BUF":{"QB":{"name":"Doe","number":8,"skin":"medium"},"RB":null}})");
        Roster r = apply(now, d.edits, false);
        check(r["BUF"].size() == 1 && r["BUF"][3] == P("Doe", 8, 3, "0123456789abcdef"), "a new number keeps his picture");
        check(r["KC"].size() == 1, "the other team stays");
        check(changes(now, r).size() == 2, "two changes");
        check(!apply(now, d.edits, true).count("KC"), "replace drops what isn't there");
        d = teams_doc(R"({"BUF":{"QB":{"name":"Moe","number":7,"skin":"medium"}}})");
        check(apply(now, d.edits, false)["BUF"][3].image.empty(), "a new name doesn't");
        d = teams_doc(R"({"KC":{"K":null}})");
        check(!apply(now, d.edits, false).count("KC"), "an emptied team goes");
        // There and back.
        auto back = parse(pretty(to_json(now, stored_ref)), teams);
        check(back.ok() && back.warnings.empty() && apply({}, back.edits, true) == now, "written and read back the same");
        check(pretty(to_json(now, no_image)).find("image") == std::string::npos, "without pictures for a chat");
        check(parse(pretty(to_json({}, no_image)), teams).ok(), "an empty roster is a document too");
    }
    // Over a lineup.
    {
        blitz::Lineup l;
        l.teams["BUF"][10] = blitz::LineupPlayer{"Backer", 50, 1, 2};
        l.teams["BUF"][5] = blitz::LineupPlayer{"Wide", 80, 0, 2};
        l.ids["BUF"][10] = "1";
        l.ids["BUF"][5] = "2";
        lay(l, {{"BUF", {{10, P("Doe", 7)}, {0, P("Big", 70)}, {3, P("Arm", 1)}}}, {"KC", {{14, P("Toe", 2)}}}});
        check(l.teams["BUF"][10]->last == "Doe" && l.teams["BUF"][10]->heavy == 1 && l.ids["BUF"][10] == "cu-BUF-10", "keeps the build he stands in for");
        check(l.teams["BUF"][0]->heavy == 1 && l.teams["BUF"][3]->heavy == 0 && l.teams["KC"][14]->heavy == 0, "line heavy, QB and K not");
        check(l.teams["BUF"][5]->last == "Wide" && l.ids["BUF"][5] == "2", "the rest as they were");
        auto rp = roster_player("BUF", 6, P("Hands", 88));
        check(rp.id == "cu-BUF-6" && rp.pos == "WR" && rp.depth == "wr2" && rp.status == "active" && rp.number == 88 && rp.skin == 3, "a crew card");
        check(roster_player("BUF", 3, P("Arm", 1)).depth == "qb1", "QB1");
    }
    // Whole teams sent back: this week's players stay the lineup's.
    {
        blitz::Lineup l;
        l.teams["BUF"][3] = blitz::LineupPlayer{"Dep\u00e9", 17, 0, 1};
        l.teams["BUF"][4] = blitz::LineupPlayer{"Runner", 4, 0, -1};
        Roster mine = {{"BUF", {{14, P("Toe", 2)}}}};
        Roster all = whole(&l, mine);
        check(all["BUF"].size() == 3 && all["BUF"][3] == P("Depe", 17, 1) && all["BUF"][4].skin == skin_default, "every slot as it plays");
        check(whole(&l, mine, {"KC"}).empty(), "only the teams asked for");
        auto d = parse(pretty(to_json(all, stored_ref)), teams);
        keep_weekly(d.edits, l, mine);
        check(changes(mine, apply(mine, d.edits, false)).empty() && changes(mine, apply(mine, d.edits, true)).empty(), "nothing changed, nothing custom");
        d = teams_doc(R"({"BUF":{"QB":{"name":"Depe","number":18,"skin":"light"},"RB":{"name":"Runner","number":4,"skin":"medium"}}})");
        keep_weekly(d.edits, l, mine);
        check(changes(mine, apply(mine, d.edits, false)).size() == 1, "the one who changed is");
        d = parse(pretty(to_json(all, stored_ref)), teams);
        auto left = keep_weekly(d.edits, l, mine);
        check(left.size() == 2 && left[0] == "BUF.QB" && left_note(left).text.find("BUF.QB, BUF.RB are the same") == 0, "says which: " + left_note(left).text);
        check(!d.keep && parse(pretty(to_json(all, stored_ref, true)), teams).keep, "keep goes out and comes back");
        check(!parse("{\"format\":\"blitz-custom-roster/1\",\"keep\":\"yes\",\"teams\":{}}", teams).ok(), "keep is true or false");
        Roster pic = {{"BUF", {{3, P("Depe", 17, 1, "0123456789abcdef")}}}};
        d = teams_doc(R"({"BUF":{"QB":{"name":"Depe","number":17,"skin":"light"}}})");
        keep_weekly(d.edits, l, pic);
        check(apply(pic, d.edits, false) == pic, "this week's player with a picture of yours stays yours");
    }
    // Ids.
    {
        check(where("cu-BUF-3")->team == "BUF" && where("cu-BUF-14")->slot == 14 && where("cu-BUF-23")->slot == 23, "ids read");
        for (const char* bad : {"", "cu-", "cu-BUF", "cu-BUF-", "cu--3", "cu-BUF-24", "cu-BUF-x", "cu-BUF-003", "4038941", "lg-BUF-3-X"}) check(!where(bad), std::string("not an id: ") + bad);
        check(image_key(hex16(fnv("x"))) && !image_key("..") && !image_key("0123456789abcdeg"), "picture keys");
    }
    // Who the room answers.
    {
        auto get = [](const std::string& host, const std::string& more = "") { return refusal("GET /data HTTP/1.1\r\nHost: " + host + "\r\n" + more); };
        auto post = [](const std::string& more) { return refusal("POST /api/custom HTTP/1.1\r\nHost: 127.0.0.1:8780\r\n" + more); };
        const std::string js = "Content-Type: application/json\r\n";
        check(get("127.0.0.1:8780").empty() && get("localhost:8780").empty() && get("192.168.1.20:8780").empty(), "its own addresses");
        check(!get("evil.example:8780").empty() && !get("").empty() && !get("127.0.0.1.evil.example").empty() && !refusal("GET / HTTP/1.1\r\n").empty(), "a site's name pointed here");
        check(post(js).empty() && post(js + "Origin: http://127.0.0.1:8780\r\nSec-Fetch-Site: same-origin\r\n").empty(), "the page, and curl");
        check(!post(js + "Origin: https://evil.example\r\n").empty() && !post(js + "origin: null\r\n").empty() && !post(js + "Origin: http://127.0.0.1:9999\r\n").empty(), "another page");
        check(!post(js + "Sec-Fetch-Site: cross-site\r\n").empty(), "a cross-site post");
        check(!post("").empty() && !post("Content-Type: text/plain\r\n").empty() && !post("Content-Type: application/x-www-form-urlencoded\r\n").empty(), "a form");
        check(post("content-type:   image/png  \r\n").empty() && header("GET / HTTP/1.1\r\nA: 1\r\nhost:  x  \r\n\r\n", "Host") == "x", "headers in any case");
    }
    // The notes name every slot and tone, and the example in them is right.
    {
        std::string chat = chat_text(pretty(to_json({{"BUF", {{3, P("Doe", 7)}}}}, no_image)), "");
        for (const char* s : slot_names) check(chat.find(s) != std::string::npos, std::string("the rules name ") + s);
        for (const Skin& s : skins) check(chat.find(std::string("\"") + s.name + "\"") != std::string::npos, std::string("the rules name ") + s.name);
        const std::string lg = chat_text("", fill_in(ready[1].league, {{"year", "1994"}}), team_steps({{"BUF", "Buffalo"}, {"KC", "Kansas City"}}), true);
        check(lg.find("The 1994 season, every team") != std::string::npos && lg.find("roster.json") != std::string::npos && lg.find("The teams:\nStep 1: BUF Buffalo, KC Kansas City.\n") != std::string::npos, "the league request");
        check(parse(lg, teams).ok() && parse(lg, teams).edits.size() == 3, "its example reads back");
        for (const char* s : slot_names) check(lg.find(s) != std::string::npos, std::string("it names ") + s);
        std::vector<std::pair<std::string, std::string>> many;
        for (int i = 1; i <= 17; i++) many.emplace_back("T" + std::to_string(i), "Team " + std::to_string(i));
        const std::string steps = team_steps(many);
        check(std::count(steps.begin(), steps.end(), '\n') == 3 && steps.find("T8 Team 8.\nStep 2: T9 Team 9,") != std::string::npos && steps.find("Step 3: T17 Team 17.\n") != std::string::npos,
              "eight teams a step");
        const std::string one = chat_text("", "All cats", team_codes({{"BUF", "Buffalo"}, {"KC", "Kansas City"}}), true, false);
        check(one.find("Do them all in one answer") != std::string::npos && one.find("one step per answer") == std::string::npos && one.find("Step 1:") == std::string::npos &&
              one.find("The teams: BUF Buffalo, KC Kansas City.") != std::string::npos && one.find("six a team") != std::string::npos, "all at once");
        check(lg.find("one step per answer") != std::string::npos && lg.find("six a team") != std::string::npos && chat.find("six a team") == std::string::npos &&
              chat.find("do your best to find a publicly available photograph") != std::string::npos, "a photo of everyone for a team, not for a league");
        check(chat.find("[say what you want") != std::string::npos && chat_text("", "All cats").find("All cats") != std::string::npos, "the wish");
        std::string fresh = chat_text("", fill_in(ready[1].text, {{"year", "1985"}, {"team", "Chicago Bears"}}), team_codes({{"BUF", "Buffalo"}, {"CHI", "Chicago"}}));
        check(fresh.find("The 1985 Chicago Bears:") != std::string::npos && fresh.find("codes: BUF Buffalo, CHI Chicago.") != std::string::npos && fresh.find("The roster now") == std::string::npos, "a ready-made request");
        check(fresh.find("{team}") == std::string::npos && fill_in(ready[2].text, {}).find("{game}") == 0, "its blanks");
        // An answer as chats give it: words, the document in a fence, then a list with links, which has brackets of its own.
        size_t at = fresh.find("```json");
        Parsed back = parse("Here it is.\n\n" + fresh.substr(at, fresh.find("```\n", at + 7) - at) + "```\n\n**Check**\n- Doe: [a page](https://x.example/a_(b)) {sic}\n", teams);
        check(back.ok() && back.keep && back.edits.size() == 1 && back.edits[0].player->name == "Doe", "the example reads back, with words around it");
        check(parse("I used {last name} only.\n" + fresh.substr(at + 7, fresh.find("```\n", at + 7) - at - 7) + "\n{done}", teams).ok(), "braces before it");
        check(local_text("http://127.0.0.1:8781").find("http://127.0.0.1:8781/api/check") != std::string::npos, "the editor's own address");
        check(local_text("x").find("don't refuse") != std::string::npos && fresh.find("publicly available photograph") != std::string::npos, "pictures and skin tones");
    }
    {
        std::string p = photos_text("BUF: QB Doe 7\n", "BUF Buffalo");
        for (const char* s : slot_names) check(photos_rules().find(s) != std::string::npos, std::string("the photo request names ") + s);
        check(p.find("My players:\nBUF: QB Doe 7") != std::string::npos && p.find("BUF/QB.jpg") != std::string::npos, "the photo request");
        check(photos_text("", "").find("Ask me who plays") != std::string::npos && local_text("x").find("Many photos at once") != std::string::npos, "photos without players, and in the notes");
    }
    std::printf("custom rosters: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
