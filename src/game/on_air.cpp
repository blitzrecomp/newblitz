// On Air (Settings → Graphics → On Air): a broadcast score bug in place of the game's own score plate. The styles are
// folders of art, assets/on_air/<style>/<W>x<H>/ (tools/on_air/import.py makes them from the design handoff): a
// layout.json that says what goes where, and the pictures it's put together from. Nothing here knows one style from another.
// <W>x<H>/tv/ is the same style where television has it, bottom middle, and that's where it goes. A style without one lives
// top left, where the game has its own score (Arcade: the team, 2026-12-24), and then the turbo is at the bottom. On a phone's touch controls it fits between the stick and JUMP, and the small START moves up beside the menu
// button (touch_controls.cpp). The top left was a setting until the team had the first look at it on a phone (2026-12-24).
//
// Off (the default) nothing here runs but one test a sprite, and the game draws as it always did. On:
//  - The game's own score (sprite groups 0x702, 4, 5, 6 in the top left corner) isn't drawn: its rectangles become no-ops
//    (gfx_ext.cpp's hide_sprite). The game goes on as if it were there, and its own word for whether it's up (0x80367D90,
//    0: shown) says when ours is. Its down and distance (1ST AND 30) goes too, while ours is saying it.
//  - Anything missing (the art, a font, a team's letters), or a picture this can't draw on (two screens' tall view, a clip
//    of both screens), and the game's own score stays. Never both, never neither:
//    `cover` is what the game thread hides by, and the bug is put up or taken down a few frames after it changes, once
//    those frames have reached the screen.
//  - A clip being recorded (Creator Mode) has no menus or overlays in it, but it has the bug: the same one, put together
//    here a second time for the clip's own size and shape, where television has it (none of the touch controls' squeezing),
//    and drawn into each of its frames (recompui::set_clip_pictures).
//  - What the game pops up after a play (14 YARD PASS, FIRST DOWN!, INTERCEPTION) shows on the bug's card instead: its
//    words are read from the very sprites that aren't drawn, so the two can't disagree, and nothing else about them
//    changes (the game still runs them: their sounds, and how long they hold it up). TOUCHDOWN! stays, over the field.
//  - At the bottom, the score panel after a score isn't drawn (it's the same score in the same place), nor are the joining
//    prompts of players who aren't in (START still joins), and the turbo meters go to the top of the picture (team,
//    2026-12-24: beside the bug they made it change its width between plays).
//
// The score, clock, down and team letters are the game's (play_log.cpp's blitz_ds_read_state). Blitz has no timeouts, and
// there's no telling its play clock, so the styles' places for those are left out by the importer.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "json/json.hpp"
#include "SDL2/SDL.h"

#include "../../lib/rt64/src/contrib/stb/stb_image.h"  // declarations only; RT64 builds the decoder
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "../../lib/rt64/src/contrib/stb/stb_truetype.h"  // the words in a clip
#include "recomp.h"
#include "../main/recorder.h"
#include "recompui/recompui.h"
#include "recompui/config.h"
#include "core/ui_context.h"
#include "elements/ui_element.h"
#include "elements/ui_image.h"
#include "elements/ui_label.h"
#include "elements/ui_svg.h"
#include "ultramodern/ultramodern.hpp"
#include "util/file.h"
#include "on_air.h"
#include "team_store.h"

namespace blitz {
    uint8_t* monitor_rdram();                       // dev_monitor.cpp
    float game_picture_ratio(SDL_Window* window);   // widescreen.cpp
    bool replay_is_open();                          // replay_screen.cpp
    bool touch_controls_touch_mode();               // touch_controls.cpp: they have the screen, menus aside
    bool touch_controls_middle(float* left, float* right);  // the bottom of the screen between the stick and JUMP, in the UI's units
    bool touch_controls_under_top_row(float* middle, float* top);  // the room under the phone's save state buttons, in the UI's units
    bool team_logo_pixels(int side, std::vector<uint8_t>& rgba, int& w, int& h, float& aspect);  // ds_view.cpp
    std::string team_primary(int side);             // ds_view.cpp: "#rrggbb", or ""
    bool logo_file_pixels(const std::vector<uint8_t>& file, std::vector<uint8_t>& rgba, int& w, int& h, float& aspect);  // ds_view.cpp
    std::string league_id();                        // season_settings.cpp: "" the NFL
#if BLITZ_MODERN
    bool original_game();                           // adv_mode.cpp: Original 1999
    std::optional<std::vector<uint8_t>> rom_file_at(int32_t index);  // art_dropin.cpp
    std::vector<std::optional<std::vector<uint8_t>>> stored_rom_files(const std::vector<std::string>& names);  // art_dropin.cpp
#else
    static std::optional<std::vector<uint8_t>> rom_file_at(int32_t) { return std::nullopt; }
    static std::vector<std::optional<std::vector<uint8_t>>> stored_rom_files(const std::vector<std::string>& names) { return std::vector<std::optional<std::vector<uint8_t>>>(names.size()); }
    static bool original_game() { return false; }
#endif
}
extern "C" void blitz_ds_read_state(uint8_t* rdram, void* out);  // play_log.cpp
extern "C" int blitz_play_select_on_screen(void);                // gfx_ext.cpp
extern "C" int blitz_savestate_settling(void);                   // savestate.cpp: a state loaded in the last seconds
extern "C" int blitz_ds_active(void);                            // ds_view.cpp
extern "C" volatile int blitz_ds_mode;                           // rt64_present_queue.cpp: 2, the game on the first window

namespace {
    namespace fs = std::filesystem;
    using recompui::Element;
    using recompui::Image;
    using recompui::Label;

    constexpr const char *option_id = "on_air", *camera_id = "on_air_camera", *networks_id = "on_air_networks";
    constexpr const char* own_plate = "_game";     // not a style: a likeness of the game's own score, for the preview of Off
    constexpr bool game_touchdown_stays = true;    // the game's own TOUCHDOWN!, over the field, and no card saying it again
    constexpr float nudge_tall = 0.07f, nudge_low = 0.04f;  // how far up the play goes for a bug that starts above 84% of the way down, and for the others
    constexpr bool score_panel_yields = true;      // the panel after a score isn't drawn while a bug has its place
    const bool logging = getenv("BLITZ_ON_AIR_LOG") != nullptr;

    // ---- A style's files --------------------------------------------------------------------------------------------
    struct Box { int x = 0, y = 0, w = 0, h = 0; };
    struct Rgba { uint8_t r = 0, g = 0, b = 0, a = 255; };
    struct Pixels { int w = 0, h = 0; std::vector<uint8_t> px; };
    struct Layer {
        Box box;
        std::string when, tint;       // a flag's name; a colour's name ("" as it is)
        std::string sprite, runtime;  // a picture; or a team's logo (logoA, logoB)
        std::string field, font, color;
        float px = 0, shadow = 0;
    };
    struct Group { Box box; std::vector<Layer> layers; std::map<std::string, std::string> palette; };
    struct Meter { Box box, fill; std::string fill_sprite; };  // a player's turbo: its picture is a group of its own ("meter1")
    struct Package {
        std::string style, size;
        int w = 0, h = 0;
        std::map<std::string, Group> groups;
        std::map<std::string, Box> event_boxes;  // center, A, B
        std::map<std::string, Pixels> pictures;
        std::vector<Meter> meters;  // none, or players 1 to 4
    };
    struct Font { std::string family; std::array<float, 95> advance{}; };

    fs::path styles_dir() { return recompui::file::get_asset_path("on_air"); }

    Box box_from(const nlohmann::json& j) {
        Box b{j.at(0).get<int>(), j.at(1).get<int>(), j.at(2).get<int>(), j.at(3).get<int>()};
        if (b.w <= 0 || b.h <= 0 || b.w > 4096 || b.h > 4096) throw std::runtime_error("a box with no size");
        return b;
    }

    Pixels read_picture(const fs::path& path) {
        std::ifstream f(path, std::ios::binary);
        std::vector<char> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        Pixels p;
        stbi_uc* rgba = bytes.empty() ? nullptr : stbi_load_from_memory((const stbi_uc*)bytes.data(), (int)bytes.size(), &p.w, &p.h, nullptr, 4);
        if (rgba == nullptr) throw std::runtime_error("can't read " + path.filename().string());
        p.px.assign(rgba, rgba + (size_t)p.w * (size_t)p.h * 4);
        stbi_image_free(rgba);
        return p;
    }

    const std::map<std::string, Font>& fonts() {
        static const std::map<std::string, Font> all = [] {
            std::map<std::string, Font> out;
            try {
                std::ifstream f(styles_dir() / "fonts" / "fonts.json");
                const nlohmann::json j = nlohmann::json::parse(f);
                for (const auto& [key, v] : j.items()) {
                    Font font;
                    font.family = v.at("family").get<std::string>();
                    std::error_code ec;
                    if (!fs::is_regular_file(styles_dir() / "fonts" / (font.family + ".ttf"), ec)) throw std::runtime_error("no " + font.family);
                    for (size_t i = 0; i < font.advance.size(); i++) font.advance[i] = v.at("advance").at(i).get<float>();
                    out[key] = font;
                }
            }
            catch (const std::exception& e) {
                fprintf(stderr, "[on air] fonts: %s\n", e.what());
                out.clear();
            }
            return out;
        }();
        return all;
    }

    // The whole style at one size, or nothing: a style with a part missing isn't drawn at all.
    std::unique_ptr<Package> load_package(const std::string& style, const std::string& size) {
        try {
            const fs::path dir = styles_dir() / style / size;
            std::ifstream f(dir / "layout.json");
            const nlohmann::json j = nlohmann::json::parse(f);
            auto p = std::make_unique<Package>();
            p->style = style;
            p->size = size;
            p->w = j.at("screen").at(0).get<int>();
            p->h = j.at("screen").at(1).get<int>();
            if (p->w <= 0 || p->h <= 0) throw std::runtime_error("no screen size");
            for (const char* k : {"center", "A", "B"}) p->event_boxes[k] = box_from(j.at("eventAnchors").at(k));
            for (const auto& [name, g] : j.at("groups").items()) {
                Group group;
                group.box = box_from(g.at("box"));
                for (const auto& l : g.at("layers")) {
                    Layer layer;
                    layer.box = box_from(l.at("box"));
                    layer.when = l.value("when", "always");
                    layer.tint = l.value("tint", "");
                    layer.sprite = l.value("sprite", "");
                    layer.runtime = l.value("runtime", "");
                    layer.field = l.value("field", "");
                    layer.font = l.value("font", "");
                    layer.color = l.value("color", "#ffffff");
                    layer.px = l.value("px", 0.0f);
                    layer.shadow = l.value("shadowPx", 0.0f);
                    if (!layer.field.empty() && (fonts().count(layer.font) == 0 || layer.px <= 0)) throw std::runtime_error("no font " + layer.font);
                    if (!layer.sprite.empty() && p->pictures.count(layer.sprite) == 0) p->pictures[layer.sprite] = read_picture((dir / layer.sprite).lexically_normal());
                    group.layers.push_back(std::move(layer));
                }
                const nlohmann::json own = g.value("palette", nlohmann::json::object());
                for (const auto& [k, v] : own.items()) group.palette[k] = v.get<std::string>();
                if (name == "bug.turbo") continue;  // a shorter bar with the meters at its ends: they're at the top
                p->groups[name] = std::move(group);
            }
            for (const auto& m : j.value("meters", nlohmann::json::array())) {
                Group group;
                Layer track;
                group.box = box_from(m.at("box"));
                track.box = {0, 0, group.box.w, group.box.h};
                track.when = "always";
                track.sprite = m.at("sprite").get<std::string>();
                Meter meter{group.box, box_from(m.at("fill")), m.at("fillSprite").get<std::string>()};
                for (const std::string& f : {track.sprite, meter.fill_sprite}) p->pictures[f] = read_picture((dir / f).lexically_normal());
                group.layers.push_back(std::move(track));
                p->meters.push_back(std::move(meter));
                p->groups["meter" + std::to_string(p->meters.size())] = std::move(group);
            }
            if (!p->meters.empty() && p->meters.size() != 4) throw std::runtime_error("not four meters");
            for (const char* need : {"bug", "event", "mini"}) if (p->groups.count(need) == 0 && (style != own_plate || need == std::string("bug"))) throw std::runtime_error(std::string("no group ") + need);
            return p;
        }
        catch (const std::exception& e) {
            fprintf(stderr, "[on air] %s %s: %s; the game's own score stays\n", style.c_str(), size.c_str(), e.what());
            return nullptr;
        }
    }

    // ---- What the game says -----------------------------------------------------------------------------------------
    struct LiveState {  // play_log.cpp's
        char team[2][8];
        int points[2];
        int quarter, clock_seconds, offense;
        char clock[24], situation[48];
        int spot, marker, kind;
        int valid;
    };
    constexpr uint32_t gameplay_camera = 0x80318CB0, camera_callback = 0x8002B6A0;
    constexpr uint32_t score_hidden = 0x80367D90;  // the game's own score plate: 0 shown, 1 hidden (ovl_a_func_8030AD64)
    constexpr uint32_t play_phase = 0x802EA4A8;    // 1 at the line, 2 live, 3 after the whistle, 5 a kickoff in the air
    constexpr uint32_t down_at = 0x802EA498, last_kind_at = 0x802EA50C, flags_at = 0x802EA510, result_at = 0x802EA514;
    constexpr uint32_t play_chosen = 0x802EA4AC;   // [side] the play's record, its kind at +4: 2 a punt, 4 a field goal
    constexpr uint32_t pause_menu = 0x8028BFC0, team_slots = 0x802EA434, game_stage = 0x802EA420;

    int32_t rd(uint8_t* rdram, uint32_t a) { return MEM_W(0, (gpr)(int32_t)a); }

    // Punt or field goal (a kicked extra point too) called by the side with the ball: its meter comes up at the line.
    bool kick_called(uint8_t* rdram, int side) {
        const uint32_t play = (uint32_t)rd(rdram, play_chosen + 4 * (uint32_t)side);
        if (play < 0x80000000u || play >= 0x80800000u - 8 || (play & 3) != 0) return false;
        return (rd(rdram, play + 4) & 6) != 0;
    }

    const char* const quarters[] = {"1ST", "2ND", "3RD", "4TH", "OT1", "OT2", "OT3"};

    // ---- Shared with the game's thread --------------------------------------------------------------------------------
    std::atomic<bool> cover{false};       // the game's own score isn't drawn: ours is up, or about to be
    std::atomic<bool> cover_down{false};  // and its down and distance: the full bug's up, saying it
    std::atomic<bool> cover_popups{false};  // what it pops up after a play: the card's saying it
    std::atomic<bool> cover_panel{false};   // the score panel after a score: the bug's in its place
    std::atomic<int> rails{0};              // the turbo meters: 0 where they are, 1 beside the bug, 2 over it
    std::atomic<float> rails_up{0.0f};      // 2: this much higher (the game's 384 lines)
    std::atomic<float> rails_size{1.0f};
    std::atomic<bool> meters_ours{false};   // the bug has its own meters, and they're up: the game's aren't drawn
    std::atomic<bool> meters_ok{true};     // the game's could be read
    std::array<std::atomic<float>, 4> meter_now{};  // each player's turbo, 0 to 1; below 0: not playing
    std::atomic<float> nudge_want{0.0f};    // the camera: how far up the picture the play goes, as a share of its height
    std::atomic<uint32_t> plate_seen{0};    // the frame the game last put its own score up
    std::atomic<float> lift{0.0f};          // what the game has at the bottom goes this much higher (its 384 lines), over the bug
    std::atomic<uint32_t> doors_seen{0u - 1000u};  // and its doors, which close over it
    std::atomic<uint32_t> frames{0};      // frames the game has built

    // ---- The drawing --------------------------------------------------------------------------------------------------
    using Flags = std::map<std::string, bool>;
    using Palette = std::map<std::string, Rgba>;

    Rgba hex(const std::string& s) {
        unsigned v = 0;
        if (s.size() < 7 || s[0] != '#' || std::sscanf(s.c_str() + 1, "%6x", &v) != 1) return {255, 255, 255, 255};
        return {(uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, 255};
    }
    Rgba colour(const Palette& pal, const std::string& name) {
        auto it = pal.find(name);
        return it != pal.end() ? it->second : hex(name);
    }

    // A team's colour behind white letters: as its logo has it, darkened until white reads on it (contrast 4.5).
    Rgba plate_colour(const std::string& primary, int side) {
        if (primary.empty()) return side == 0 ? Rgba{0x2a, 0x2f, 0x3a, 255} : Rgba{0x45, 0x4b, 0x57, 255};  // a black and white logo, or none
        Rgba c = hex(primary);
        for (int i = 0; i < 40; i++) {
            auto lin = [](uint8_t v) { const float f = v / 255.0f; return f <= 0.04045f ? f / 12.92f : std::pow((f + 0.055f) / 1.055f, 2.4f); };
            if (0.2126f * lin(c.r) + 0.7152f * lin(c.g) + 0.0722f * lin(c.b) <= 0.183f) break;
            c = {(uint8_t)(c.r * 0.95f), (uint8_t)(c.g * 0.95f), (uint8_t)(c.b * 0.95f), 255};
        }
        return c;
    }

    // The same colour as a light: as bright as it goes at that hue, and never darker than a middling one (a navy glows blue).
    Rgba lit(Rgba c) {
        const float hi = (float)std::max({c.r, c.g, c.b}), lo = (float)std::min({c.r, c.g, c.b}), l = (hi + lo) / 510.0f, want = std::max(l, 0.5f);
        if (hi <= 0.0f) return {150, 158, 170, 255};
        const float s = hi == lo ? 0.0f : (hi - lo) / 255.0f / (1.0f - std::fabs(2.0f * l - 1.0f) + 0.0001f), chroma = std::min(s, 1.0f) * (1.0f - std::fabs(2.0f * want - 1.0f)), base = want - chroma * 0.5f;
        auto up = [&](uint8_t v) { return (uint8_t)std::lround(std::clamp((base + (hi == lo ? 0.0f : ((float)v - lo) / (hi - lo)) * chroma) * 255.0f, 0.0f, 255.0f)); };
        return {up(c.r), up(c.g), up(c.b), 255};
    }

    // The usual two for each of the league's own teams: a logo's commonest colour is often its second one. Any other
    // league's teams, and codes not here, go by the logo.
    struct TeamColours { const char *code, *first, *second; };
    constexpr TeamColours team_colours[] = {
        {"ARI", "#97233f", "#2b2b2f"}, {"ATL", "#a71930", "#26262a"}, {"BAL", "#2b1a7a", "#8a6a14"}, {"BUF", "#00338d", "#c60c30"},
        {"CAR", "#0079b2", "#2a2f36"}, {"CHI", "#0b1f3f", "#c83803"}, {"CIN", "#d24310", "#26262a"}, {"CLE", "#4a2410", "#d63c00"},
        {"DAL", "#003594", "#6c7885"}, {"DEN", "#c9420e", "#002244"}, {"DET", "#0076b6", "#68737b"}, {"GB", "#1c4a37", "#9a7208"},
        {"HOU", "#0a2f45", "#a71930"}, {"IND", "#003a78", "#6b7480"}, {"JAX", "#006778", "#8a6d1c"}, {"KC", "#c8102e", "#a87400"},
        {"LAC", "#0073ae", "#a87a00"}, {"LAR", "#003594", "#a87a00"}, {"LV", "#26282b", "#6d7377"}, {"MIA", "#00808a", "#c94a0a"},
        {"MIN", "#4f2683", "#a87a00"}, {"NE", "#0a2347", "#b8102b"}, {"NO", "#8a7345", "#26262a"}, {"NYG", "#0b2a78", "#a71930"},
        {"NYJ", "#125740", "#3a3f44"}, {"PHI", "#004c54", "#5d666b"}, {"PIT", "#2a2a2c", "#a87a00"}, {"SEA", "#0a2347", "#437a12"},
        {"SF", "#aa0000", "#8a7345"}, {"TB", "#b30a10", "#4a443f"}, {"TEN", "#1f4f8f", "#c8102e"}, {"WAS", "#5a1414", "#a87a00"},
    };
    const TeamColours* own_colours(const std::string& code) {
        if (!blitz::league_id().empty()) return nullptr;
        for (const TeamColours& t : team_colours) if (code == t.code) return &t;
        return nullptr;
    }
    bool alike(Rgba a, Rgba b) { return std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b) < 70; }

    // The team's name from team select's list ("49ERS"), its letters if that isn't one.
    std::string team_name(uint8_t* rdram, int side, const std::string& code) {
        const int32_t slot = MEM_W(0, (gpr)(int32_t)(0x802EA434u + 4 * (uint32_t)side));
        if (slot < 0 || slot >= 128) return code;
        const std::string name = blitz::teamdata::live::list_name(rdram, slot);
        if (name.size() < 2 || name.size() > 12) return code;
        for (char c : name) if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' || c == '-' || c == '\'' || c == '&')) return code;
        return name;
    }

    void blend(Pixels& out, int x, int y, const float s[4]) {  // straight alpha, source over
        if (x < 0 || y < 0 || x >= out.w || y >= out.h || s[3] <= 0.0f) return;
        uint8_t* d = &out.px[((size_t)y * (size_t)out.w + (size_t)x) * 4];
        const float da = d[3] / 255.0f, a = s[3] + da * (1.0f - s[3]);
        for (int i = 0; i < 3; i++) d[i] = (uint8_t)std::lround(std::clamp((s[i] * s[3] + d[i] * da * (1.0f - s[3])) / a, 0.0f, 255.0f));
        d[3] = (uint8_t)std::lround(std::clamp(a * 255.0f, 0.0f, 255.0f));
    }

    // A picture into a box, each pixel the average of what it covers (the logos are bigger than their boxes).
    void draw(Pixels& out, const Pixels& in, float left, float top, float width, float height, Rgba tint) {
        const int x0 = (int)std::floor(left), y0 = (int)std::floor(top), x1 = (int)std::ceil(left + width), y1 = (int)std::ceil(top + height);
        const bool same = width == (float)in.w && height == (float)in.h && left == (float)x0 && top == (float)y0;
        constexpr int n = 4;
        for (int y = y0; y < y1; y++) {
            for (int x = x0; x < x1; x++) {
                float sum[4] = {};
                for (int k = 0; k < (same ? 1 : n * n); k++) {
                    const float fx = same ? (float)x + 0.5f : (float)x + ((float)(k % n) + 0.5f) / n, fy = same ? (float)y + 0.5f : (float)y + ((float)(k / n) + 0.5f) / n;
                    const int sx = (int)std::floor((fx - left) / width * (float)in.w), sy = (int)std::floor((fy - top) / height * (float)in.h);
                    if (sx < 0 || sy < 0 || sx >= in.w || sy >= in.h) continue;
                    const uint8_t* p = &in.px[((size_t)sy * (size_t)in.w + (size_t)sx) * 4];
                    const float a = p[3] / 255.0f;
                    for (int i = 0; i < 3; i++) sum[i] += p[i] * a;
                    sum[3] += a;
                }
                if (sum[3] <= 0.0f) continue;
                const float s[4] = {sum[0] / sum[3] * tint.r / 255.0f, sum[1] / sum[3] * tint.g / 255.0f, sum[2] / sum[3] * tint.b / 255.0f,
                                    sum[3] / (same ? 1.0f : (float)(n * n)) * tint.a / 255.0f};
                blend(out, x, y, s);
            }
        }
    }

    struct Logo { bool ok = false; Pixels px; float aspect = 1.0f; };

    // Every picture of a group as one, for the renderer to draw in one go.
    Pixels bake(const Package& p, const Group& g, const Flags& flags, const Palette& pal, const std::array<Logo, 2>& logos) {
        Pixels out;
        out.w = g.box.w;
        out.h = g.box.h;
        out.px.assign((size_t)out.w * (size_t)out.h * 4, 0);
        for (const Layer& l : g.layers) {
            auto f = flags.find(l.when);
            if (f == flags.end() || !f->second) continue;
            if (!l.sprite.empty()) {
                draw(out, p.pictures.at(l.sprite), (float)l.box.x, (float)l.box.y, (float)l.box.w, (float)l.box.h, l.tint.empty() ? Rgba{255, 255, 255, 255} : colour(pal, l.tint));
            }
            else if (!l.runtime.empty()) {
                const Logo& logo = logos[l.runtime == "logoB" ? 1 : 0];
                if (!logo.ok) continue;
                const float room_w = (float)l.box.w * 0.92f, room_h = (float)l.box.h * 0.92f;
                float w = room_w, h = w / logo.aspect;
                if (h > room_h) { h = room_h; w = h * logo.aspect; }
                draw(out, logo.px, (float)l.box.x + ((float)l.box.w - w) * 0.5f, (float)l.box.y + ((float)l.box.h - h) * 0.5f, w, h, {255, 255, 255, 255});
            }
        }
        return out;
    }

    // One group on screen: its picture and its words.
    struct Fading {
        bool up = false;      // wanted
        float at = 0.0f;      // 0 away, 1 up
        Uint32 last = 0;
    };
    struct Words { const Layer* layer = nullptr; Label* label = nullptr; Label* shadow = nullptr; std::string text; bool on = true; };
    struct Shown : Fading {
        const Group* group = nullptr;
        Element* holder = nullptr;
        Image* image = nullptr;
        Image* fill = nullptr;    // a turbo meter's
        std::string fill_texture;
        int filled = -1;           // that many pixels across
        std::string texture;  // the queued picture's name
        std::vector<Words> words;
        std::string baked;    // what the picture was made from
        bool displayed = false;
        std::string placed;
    };

    int textures = 0;
    std::vector<std::pair<std::string, Uint32>> old_textures;  // let go of a moment after the last draw with them

    // Somewhere a bug is drawn: the game's, and its preview in Settings.
    struct Stage {
        recompui::ContextId context = recompui::ContextId::null();
        Element* root = nullptr;  // what the groups go in
        bool context_shown = false;
        std::unique_ptr<Package> package;
        std::string failed;       // "style size" that wouldn't load, not tried again
        std::map<std::string, Shown> shown;
        Uint32 last_up = 0;       // a bug was up, whichever: the next takes its place at once
    };
    Stage field, sample;  // the game's; the preview's

    void drop_texture(std::string& name) {
        if (!name.empty()) old_textures.emplace_back(name, SDL_GetTicks());
        name.clear();
    }

    // Context left open.
    void build_context(Stage& st) {
        using namespace recompui;
        st.context = create_context();
        st.context.open();
        st.context.set_captures_input(false);
        st.context.set_captures_mouse(false);
        st.root = st.context.create_element<Element>(st.context.get_root_element());
        st.root->set_position(Position::Absolute);
        st.root->set_inset(0);
        st.root->set_pointer_events(PointerEvents::None);
    }

    // The elements for a style (context open). Placed and filled in by the update.
    void build_groups(Stage& st) {
        using namespace recompui;
        ContextId& context = st.context;
        st.root->clear_children();
        for (auto& [name, s] : st.shown) {
            drop_texture(s.texture);
            drop_texture(s.fill_texture);
        }
        st.shown.clear();
        for (const auto& [name, group] : st.package->groups) {
            Shown s;
            s.group = &group;
            s.holder = context.create_element<Element>(st.root);
            s.holder->set_position(Position::Absolute);
            s.holder->set_pointer_events(PointerEvents::None);
            s.holder->set_display(Display::None);
            s.image = context.create_element<Image>(s.holder, "");
            s.image->set_position(Position::Absolute);
            s.image->set_left(0);
            s.image->set_top(0);
            s.image->set_width(100.0f, Unit::Percent);
            s.image->set_height(100.0f, Unit::Percent);
            s.image->set_pointer_events(PointerEvents::None);
            if (name.rfind("meter", 0) == 0) {
                s.fill = context.create_element<Image>(s.holder, "");
                s.fill->set_position(Position::Absolute);
                s.fill->set_pointer_events(PointerEvents::None);
            }
            for (const Layer& l : group.layers) {
                if (l.field.empty()) continue;
                Words w;
                w.layer = &l;
                auto make = [&] {
                    Label* label = context.create_element<Label>(s.holder, "", theme::Typography::LabelSM);
                    label->set_font_family(fonts().at(l.font).family);
                    label->set_font_weight(400);
                    label->set_letter_spacing(0);
                    label->set_white_space(WhiteSpace::Nowrap);
                    label->set_text_align(TextAlign::Center);
                    label->set_position(Position::Absolute);
                    label->set_pointer_events(PointerEvents::None);
                    return label;
                };
                if (l.shadow > 0) {
                    w.shadow = make();
                    w.shadow->set_color(Color{0, 0, 0, 207});
                }
                w.label = make();
                s.words.push_back(w);
            }
            st.shown.emplace(name, std::move(s));
        }
    }

    // Where the picture is in the window, and the layout's pixels in the UI's units.
    struct Place {
        float left = 0, top = 0, scale = 1, ratio = 1;
        std::string size;
        float x = 0, y = 0, w = 0, h = 0;  // the picture itself, in the UI's units
        float whole = 1;                   // scale, before a bug at the bottom is made to fit its room
    };
    // The game's picture, that shape, in the middle of w x h (the window, or a clip).
    bool place_in(int w, int h, float ratio, bool tv, Place& out) {
        if (w <= 0 || h <= 0) return false;
        const float dp = 1080.0f / (float)h;
        if (!std::isfinite(ratio) || ratio < 1.0f) return false;
        float pw = (float)w, ph = (float)h;
        if (pw / ph > ratio) pw = ph * ratio;
        else ph = pw / ratio;
        out.left = ((float)w - pw) * 0.5f * dp;
        out.top = ((float)h - ph) * 0.5f * dp;
        if (ratio < 1.55f) {
            out.size = "1280x960";
            out.scale = pw / 1280.0f * dp;
        }
        else {
            const bool big = ph >= 900.0f;
            out.size = big ? "1920x1080" : "1280x720";
            out.scale = ph / (big ? 1080.0f : 720.0f) * dp;
        }
        out.ratio = ratio;
        out.x = out.left;
        out.y = out.top;
        out.w = pw * dp;
        out.h = ph * dp;
        out.whole = out.scale;
        if (tv) out.size += "/tv";
        return true;
    }
    bool place_for(SDL_Window* window, bool tv, Place& out) {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        return place_in(w, h, blitz::game_picture_ratio(window), tv, out);
    }

    // A layout for the bottom of the screen in the picture's middle, whatever the picture's shape (they're drawn for 16:9 and
    // 4:3); on a phone's touch controls, small enough for the room between them.
    void place_bottom(Place& place, const Package& p, bool touch) {
        int left = p.w, right = 0;
        for (const char* name : {"bug", "mini"}) {
            auto g = p.groups.find(name);
            if (g == p.groups.end()) continue;
            left = std::min(left, g->second.box.x);
            right = std::max(right, g->second.box.x + g->second.box.w);
        }
        const float wide = (float)(right - left);
        if (wide <= 0.0f) return;
        float middle = place.x + place.w * 0.5f, scale = std::min(place.scale, place.w * 0.98f / wide);
        float a = 0, b = 0;
        if (touch && blitz::touch_controls_middle(&a, &b) && b - a > 100.0f) {
            constexpr float least = 0.6f;  // any smaller and it can't be read: then it goes under the buttons' edges
            const float centred = 2.0f * std::min(middle - a, b - middle) / wide;
            if (centred >= 0.68f * place.scale) scale = std::min(scale, centred);
            else {  // a screen not so wide: in the middle of the room instead
                middle = (a + b) * 0.5f;
                scale = std::min(scale, std::max((b - a) / wide, least * place.scale));
                const float half = wide * scale * 0.5f;
                middle = std::clamp(middle, place.x + half, std::max(place.x + half, place.x + place.w - half));
            }
        }
        place.left = middle - (float)(left + right) * 0.5f * scale;
        place.top = place.y + place.h - (float)p.h * scale;
        place.scale = scale;
    }

    // A player's turbo meter, in a corner of the picture: 1 over 2 at the left, 3 over 4 at the right. At the top for a bug at
    // the bottom: the bugs' own marks have the top right corner; with touch controls up, ☰ and START have the left one and
    // the save state buttons the right. At the bottom for a bug in the top left corner: beside the stick and JUMP on touch.
    struct MeterPlace { float left, top, scale; };
    MeterPlace meter_place(const Package& p, const Place& place, size_t player, bool touch, bool tv, const std::array<float, 4>& in) {
        const Box& m = p.meters[player].box;
        const float k = place.whole * 1.2f, w = (float)m.w * k, h = (float)m.h * k;
        if (!tv) {
            float a = place.x + 60.0f, b = place.x + place.w - 60.0f, l = 0, r = 0;
            if (touch && blitz::touch_controls_middle(&l, &r) && r - l > 2.0f * w) { a = l; b = r; }
            const bool over = player % 2 == 0 && in[player + 1] >= 0.0f;  // the lower place is the first's if he's alone
            return {player < 2 ? a : b - w, place.y + place.h - 45.0f - h - (over ? h + 8.0f : 0.0f), k};
        }
        const auto mark = p.groups.find("station");
        const float left = touch ? 0.225f * 1080.0f : 60.0f;
        const float right = touch ? 0.58f * 1080.0f : mark != p.groups.end() ? (float)(p.w - mark->second.box.x) * place.whole + 24.0f : 60.0f;
        return {player < 2 ? place.x + left : place.x + place.w - right - w, place.y + 45.0f + (player % 2 == 1 ? h + 8.0f : 0.0f), k};
    }

    // How far a word must be squeezed to fit its box (1: not).
    float squeeze(const Layer& l, const std::string& text) {
        const Font& f = fonts().at(l.font);
        float width = 0;
        for (char c : text) if (c >= 32 && c < 127) width += f.advance[(size_t)(c - 32)];
        width *= l.px;
        const float room = (float)l.box.w - 2.0f;
        return width > room && width > 0 ? room / width : 1.0f;
    }

    // ---- What the game pops up ----------------------------------------------------------------------------------------
    // Read off its sprites on the game's thread (the end of this file), a frame at a time.
    enum class Tone { Neutral, Team, Good, Bad, Turnover };  // Team: the scoring card, in its colour
    struct Popup {
        std::string text;
        Tone tone = Tone::Neutral;
        bool operator==(const Popup&) const = default;
    };
    std::mutex popup_mutex;
    Popup popup;  // up in the game's last frame

    struct Card { Popup what; int side = -1; Uint32 since = 0, seen = 0; } card;
    constexpr Uint32 card_least = 1400;  // ms: a word the game only flashes can still be read

    std::string down_text(const LiveState& l, int down, int phase) {
        if (l.kind == 4) return phase == 1 || phase == 2 ? "2-PT TRY" : "CONVERSION";
        if (l.kind == 1) return "KICKOFF";
        if (l.kind != 0 || down < 1 || down > 4) return "";
        const char* const names[] = {"1ST", "2ND", "3RD", "4TH"};
        const int to_go = l.marker - l.spot;
        if (l.marker < 100 && to_go <= 0) return "";
        return std::string(names[down - 1]) + " & " + (l.marker >= 100 ? std::string("GOAL") : std::to_string(to_go));
    }

    std::string setting() {
        const std::string v = std::get<std::string>(recompui::config::get_general_config().get_option_value(option_id));
        for (const auto& s : blitz::on_air_styles()) if (s.id == v) return v;
        return "";
    }

    // Where television has it: every style but one that has no layout for it.
    bool at_the_bottom(const std::string& style) {
        static std::map<std::string, bool> has;
        auto it = has.find(style);
        std::error_code ec;
        if (it == has.end()) it = has.emplace(style, fs::is_regular_file(styles_dir() / style / "1920x1080" / "tv" / "layout.json", ec)).first;
        return it->second;
    }

    // The turbo meters' new places, from the bug's own box: in the corners beside it where they fit (a little smaller if
    // they nearly do), else over it. A meter is 111 of the game's 512 across.
    void place_rails(const Package& p, const Place& place) {
        const Box& b = p.groups.at("bug").box;
        const float ratio = place.ratio, room = (place.left + (float)b.x * place.scale - place.x) / place.w - 0.022f, width = 111.0f / 512.0f * (4.0f / 3.0f) / ratio;
        const float size = std::min(1.0f, room / width);
        rails_size = size >= 0.8f ? size : 1.0f;
        rails_up = 384.0f * (0.973f - (place.top + (float)b.y * place.scale - place.y) / place.h);
        rails = size >= 0.8f ? 1 : 2;
    }

    void hide_clip();

    // Everything off the screen (context closed).
    void hide_all() {
        if (field.context_shown) {
            recompui::hide_context(field.context);
            field.context_shown = false;
        }
        for (auto& [name, s] : field.shown) { s.at = 0.0f; s.up = false; }
        hide_clip();
    }

    // The teams' marks and colours.
    struct Marks {
        std::array<Logo, 2> logos;
        std::array<uint32_t, 2> ids{0, 0};
        std::array<std::string, 2> primaries;
    };
    Marks marks;  // the game's own two
    float height_now = 0.0f;  // on_air_height
    std::atomic<bool> at_bottom{false};  // on_air_at_bottom

    // Read again when a team changes.
    void read_marks(uint8_t* rdram) {
        for (int side = 0; side < 2; side++) {
            const uint32_t id = (uint32_t)rd(rdram, 0x802E9408u + (uint32_t)side * 0x64 + 0x5C);
            if (id == marks.ids[side] && id != 0) continue;
            marks.ids[side] = id;
            Logo l;
            l.ok = blitz::team_logo_pixels(side, l.px.px, l.px.w, l.px.h, l.aspect) && l.px.w > 0 && l.px.h > 0 && l.aspect > 0.1f;
            marks.logos[side] = std::move(l);
            marks.primaries[side] = blitz::team_primary(side);
        }
    }

    // What a bug says and how, for one drawing of it.
    struct Scene {
        bool up = false, tv = false, full = true, own_meters = false;
        bool alone = false;  // the bug itself, without a style's mark in a corner (the preview)
        bool touch = false;  // the touch controls are up: their buttons have the top right corner, so no mark there
        float corner = 0;    // the preview: how far right a style's mark goes
        std::string look;  // the event group that's up ("" none)
        int side = -1;     // whose card
        std::array<float, 4> meters{-1.0f, -1.0f, -1.0f, -1.0f};
        Place place;
        Palette pal;
        Flags flags;
        std::map<std::string, std::string> data;
        const Marks* marks = nullptr;
    };

    Palette palette_for(const std::string codes[2], const Marks& m, int off, Tone tone, int side) {
        Palette pal;
        const TeamColours *own_a = own_colours(codes[0]), *own_b = own_colours(codes[1]);
        pal["teamA"] = plate_colour(own_a ? own_a->first : m.primaries[0], 0);
        pal["teamB"] = plate_colour(own_b ? own_b->first : m.primaries[1], 1);
        if (alike(pal["teamA"], pal["teamB"])) pal["teamB"] = plate_colour(own_b ? own_b->second : "", 1);
        pal["possession"] = off == 0 ? pal["teamA"] : pal["teamB"];
        pal["glowA"] = lit(pal["teamA"]);
        pal["glowB"] = lit(pal["teamB"]);
        pal["glowBall"] = off == 0 ? pal["glowA"] : pal["glowB"];
        pal["eventInk"] = {255, 255, 255, 255};
        pal["eventTone"] = tone == Tone::Turnover ? hex("#bf122c") : side == 0 ? pal["teamA"] : side == 1 ? pal["teamB"] : hex("#162436");
        return pal;
    }
    // Settings → Graphics → Network Logos: each style goes by its broadcaster's name and wears its mark.
    bool networks_on() {
        const auto v = recompui::config::get_general_config().get_option_value(networks_id);
        return std::holds_alternative<bool>(v) && std::get<bool>(v);
    }
    // The styles as Settings shows them: by the name they go by.
    const std::vector<blitz::OnAirStyle>& listed_styles() {
        static const std::array<std::vector<blitz::OnAirStyle>, 2> all = [] {
            std::array<std::vector<blitz::OnAirStyle>, 2> out{blitz::on_air_styles(), blitz::on_air_styles()};
            for (auto& s : out[1]) if (!s.network.empty()) s.name = s.network;
            std::stable_sort(out[1].begin(), out[1].end(), [](const auto& a, const auto& b) { return a.name < b.name; });
            return out;
        }();
        return all[networks_on() ? 1 : 0];
    }

    Flags flags_for(bool down, bool kick, int off, const Marks& m) {
        Flags flags{{"always", true}, {"down", down}, {"ownerA", !kick && off == 0}, {"ownerB", !kick && off == 1}};
        flags["callA"] = down && off == 0;
        flags["callB"] = down && off == 1;
        flags["restA"] = !flags["ownerA"];
        flags["restB"] = !flags["ownerB"];
        flags["bareA"] = !m.logos[0].ok;  // no logo to show: a style with only that has the letters
        flags["bareB"] = !m.logos[1].ok;
        flags["network"] = networks_on();
        flags["ours"] = !flags["network"];
        return flags;
    }

    // Is a group up? player: whose turbo meter it is, or -1.
    bool wanted(const Scene& sc, const std::string& name, int player) {
        const auto net = sc.flags.find("network");
        const bool network = net != sc.flags.end() && net->second;
        return sc.up && (name.rfind("event", 0) == 0 ? name == sc.look
                         : player >= 0 ? sc.own_meters && sc.meters[(size_t)player] >= 0.0f
                         : sc.alone && name != "bug" ? name == "station" && network
                         : name == "mini" ? !sc.full
                         : name == "bug" ? sc.full
                         : sc.full && (!sc.touch || network));
    }

    // On its way there or away. was_up: a bug was up a moment ago, so another takes its place at once.
    void fade(Fading& s, const std::string& name, bool want, const Scene& sc, bool was_up, Uint32 now) {
        if (want != s.up) { s.up = want; s.last = now; }
        const bool event = name.rfind("event", 0) == 0;
        const float rate = event ? (want ? 110.0f : 90.0f) : (want ? 150.0f : 100.0f);
        const float step = (float)(now - s.last) / rate;
        s.last = now;
        s.at = std::clamp(s.at + (want ? step : -step), 0.0f, 1.0f);
        // The bug and its small version change places at once: no moment with neither.
        if (name == "bug" || name == "mini") {
            if (sc.up && !want) s.at = 0.0f;
            if (want && was_up) s.at = 1.0f;
        }
        // The game cuts to play select, a pause or its doors, and its own score goes at once: so does the bug.
        if (!sc.up && !sc.alone) s.at = 0.0f;
    }

    // One frame of a bug on its stage: whether any of it's up.
    bool draw(Stage& st, const Scene& sc, Uint32 now) {
        st.context.open();
        bool any = false;
        for (auto& [name, s] : st.shown) {
            const bool event = name.rfind("event", 0) == 0, meter = s.fill != nullptr;
            const size_t player = meter ? (size_t)(name.back() - '1') : 0;
            const bool want = wanted(sc, name, meter ? (int)player : -1);
            fade(s, name, want, sc, st.context_shown && now - st.last_up < 400, now);
            const bool display = s.at > 0.0f;
            any = any || display;
            if (display != s.displayed) {
                s.displayed = display;
                s.holder->set_display(display ? recompui::Display::Block : recompui::Display::None);
            }
            if (!display) continue;

            Box box = s.group->box;
            if (event) {
                const Box& b = st.package->event_boxes.at(sc.side == 0 ? "A" : sc.side == 1 ? "B" : "center");
                box.x = b.x;
                box.y = b.y;
            }
            float x = sc.place.left + (float)box.x * sc.place.scale, y = sc.place.top + (float)box.y * sc.place.scale, k = sc.place.scale;
            if (meter) {
                const MeterPlace at = meter_place(*st.package, sc.place, player, sc.touch, sc.tv, sc.meters);
                x = at.left;
                y = at.top;
                k = at.scale;
            }
            else if (sc.tv && name == "station") {  // the picture's own corner, however wide it is
                k = sc.place.whole;
                x = sc.place.x + sc.place.w - (float)(st.package->w - box.x) * k;
                y = sc.place.y + (float)box.y * k;
                if (sc.alone) {  // the preview: the strip's corner
                    k *= 0.8f;
                    x = sc.corner - (float)box.w * k;
                    y = 14.0f;
                }
                else if (sc.touch) {  // tucked under the buttons there, on their middle (team, 2026-12-28)
                    float middle = 0, top = 0;
                    const float w = (float)box.w * k, edge = sc.place.x + sc.place.w - 24.0f;
                    if (blitz::touch_controls_under_top_row(&middle, &top) && middle < edge && top < sc.place.y + sc.place.h * 0.4f) {
                        x = std::min(middle - w * 0.5f, edge - w);
                        y = std::max(top, sc.place.y);
                    }
                    else y = sc.place.y + sc.place.h * 0.2f;
                }
            }
            char where[120];
            snprintf(where, sizeof(where), "%.2f %.2f %.4f", x, y, k);
            const bool moved = s.placed != where && (want || !event || s.placed.empty());  // a card leaves from where it was
            if (moved) {
                s.placed = where;
                s.holder->set_left(x);
                s.holder->set_top(y);
                s.holder->set_width((float)box.w * k);
                s.holder->set_height((float)box.h * k);
            }
            s.holder->set_opacity(s.at);
            const float away = 1.0f - s.at;
            if (event) s.holder->set_translate_2D(0, (sc.tv ? 6.0f : -6.0f) * away);
            else if (meter) s.holder->set_translate_2D(0, -12.0f * away);
            else if (sc.tv) s.holder->set_translate_2D(0, (want ? 20.0f : 12.0f) * away);
            else s.holder->set_translate_2D((want ? -20.0f : -12.0f) * away, 0);

            // Leaving: as it was.
            if (!want && !s.baked.empty()) continue;
            if (meter) {
                // What's left of the turbo, cut to the pixel: a picture of its own, since a clip in RmlUi has no effect here.
                const Meter& m = st.package->meters[player];
                const Pixels& full = st.package->pictures.at(m.fill_sprite);
                const int part = (int)std::lround((float)full.w * std::clamp(sc.meters[player], 0.0f, 1.0f));
                if (moved) {
                    s.fill->set_left((float)m.fill.x * k);
                    s.fill->set_top((float)m.fill.y * k);
                    s.fill->set_width((float)m.fill.w * k);
                    s.fill->set_height((float)m.fill.h * k);
                }
                if (part != s.filled) {
                    s.filled = part;
                    std::vector<char> px(full.px.begin(), full.px.end());
                    for (int y = 0; y < full.h; y++) std::fill(px.begin() + (y * full.w + part) * 4, px.begin() + (y + 1) * full.w * 4, 0);
                    drop_texture(s.fill_texture);
                    s.fill_texture = "?/onair/" + std::to_string(++textures);
                    recompui::queue_image_from_bytes_rgba32(s.fill_texture, px, (uint32_t)full.w, (uint32_t)full.h);
                    s.fill->set_src(s.fill_texture);
                }
            }
            Palette pal = sc.pal;
            for (const auto& [k, v] : s.group->palette) pal[k] = hex(v);
            std::string key;
            for (const Layer& l : s.group->layers) {
                if (l.sprite.empty() && l.runtime.empty()) continue;
                auto f = sc.flags.find(l.when);
                key += f != sc.flags.end() && f->second ? '1' : '0';
                if (!l.tint.empty()) {
                    const Rgba c = colour(pal, l.tint);
                    char t[12];
                    snprintf(t, sizeof(t), "%02x%02x%02x", c.r, c.g, c.b);
                    key += t;
                }
                if (!l.runtime.empty()) key += std::to_string(sc.marks->ids[l.runtime == "logoB" ? 1 : 0]);
            }
            if (key != s.baked) {
                s.baked = key;
                const Pixels px = bake(*st.package, *s.group, sc.flags, pal, sc.marks->logos);
                drop_texture(s.texture);
                s.texture = "?/onair/" + std::to_string(++textures);
                recompui::queue_image_from_bytes_rgba32(s.texture, std::vector<char>(px.px.begin(), px.px.end()), (uint32_t)px.w, (uint32_t)px.h);
                s.image->set_src(s.texture);
            }
            for (Words& w : s.words) {
                const Layer& l = *w.layer;
                auto f = sc.flags.find(l.when);
                auto d = sc.data.find(l.field);
                const std::string text = f != sc.flags.end() && f->second && d != sc.data.end() ? d->second : "";
                if (text == w.text && !moved) continue;
                w.text = text;
                const float fit = squeeze(l, text);
                const Rgba ink = colour(pal, l.color);
                for (Label* label : {w.shadow, w.label}) {
                    if (label == nullptr) continue;
                    // Three boxes wide, so a word longer than its box still has its middle in the box's.
                    label->set_left((float)(l.box.x - l.box.w) * k);
                    label->set_width((float)l.box.w * 3.0f * k);
                    label->set_top(((float)l.box.y + (label == w.shadow ? l.shadow : 0.0f)) * k);
                    label->set_height((float)l.box.h * k);
                    label->set_line_height((float)l.box.h * k);
                    label->set_font_size(l.px * k);
                    label->set_scale_2D(fit, 1.0f);
                    label->set_text(text);
                }
                w.label->set_color(recompui::Color{ink.r, ink.g, ink.b, 255});
            }
        }
        if (sc.up) st.last_up = now;
        st.context.close();
        return any;
    }
    // ---- In a clip (Creator Mode) ---------------------------------------------------------------------------------------
    // The bug again for the clip being recorded, whose frames have none of the UI: laid out for the clip's own size and
    // shape, each group one picture with its words in it, drawn over the game's by the recorder.
    struct ClipPart : Fading {
        std::string plate_key, key;  // what they were made from
        Pixels plate;                // the group without its words
        uint64_t id = 0;
        std::shared_ptr<const std::vector<uint8_t>> rgba;
    };
    struct Clip {
        std::unique_ptr<Package> package;
        std::string failed;
        std::map<std::string, ClipPart> parts;
        Uint32 last_up = 0;
        bool shown = false;
    } clip;

    void hide_clip() {
        if (!clip.shown) return;
        clip.shown = false;
        for (auto& [name, s] : clip.parts) { s.at = 0.0f; s.up = false; }
        recompui::set_clip_pictures({});
    }

    const stbtt_fontinfo* font_file(const std::string& key) {
        struct File { std::vector<uint8_t> bytes; stbtt_fontinfo info{}; bool ok = false; };
        static std::map<std::string, File> files;
        auto [it, fresh] = files.try_emplace(key);
        File& file = it->second;
        if (fresh) {
            std::ifstream f(styles_dir() / "fonts" / (fonts().at(key).family + ".ttf"), std::ios::binary);
            file.bytes.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            file.ok = !file.bytes.empty() && stbtt_InitFont(&file.info, file.bytes.data(), stbtt_GetFontOffsetForIndex(file.bytes.data(), 0)) != 0;
            if (!file.ok) fprintf(stderr, "[on air] clip: can't read the font %s\n", key.c_str());
        }
        return file.ok ? &file.info : nullptr;
    }

    // A layer's words, in the middle of its box as the screen's label has them (a line as high as the box), down by dy.
    void write_words(Pixels& out, const Layer& l, const std::string& text, Rgba ink, float dy) {
        const stbtt_fontinfo* font = font_file(l.font);
        if (font == nullptr || text.empty()) return;
        const float em = stbtt_ScaleForMappingEmToPixels(font, l.px), fit = squeeze(l, text);
        int ascent = 0, descent = 0, gap = 0;
        stbtt_GetFontVMetrics(font, &ascent, &descent, &gap);
        const float a = std::ceil((float)ascent * em), d = std::ceil((float)-descent * em);
        const float base = std::round((float)l.box.y + ((float)l.box.h - (a + d)) * 0.5f + a + dy);
        float width = 0;
        for (unsigned char c : text) {
            int advance = 0, bearing = 0;
            stbtt_GetCodepointHMetrics(font, c, &advance, &bearing);
            width += (float)advance * em * fit;
        }
        float pen = (float)l.box.x + ((float)l.box.w - width) * 0.5f;
        std::vector<uint8_t> mask;
        for (unsigned char c : text) {
            int advance = 0, bearing = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            stbtt_GetCodepointHMetrics(font, c, &advance, &bearing);
            const float left = std::floor(pen), part = pen - left;
            stbtt_GetCodepointBitmapBoxSubpixel(font, c, em * fit, em, part, 0, &x0, &y0, &x1, &y1);
            const int w = x1 - x0, h = y1 - y0;
            if (w > 0 && h > 0) {
                mask.assign((size_t)w * (size_t)h, 0);
                stbtt_MakeCodepointBitmapSubpixel(font, mask.data(), w, h, w, em * fit, em, part, 0, c);
                for (int y = 0; y < h; y++) {
                    for (int x = 0; x < w; x++) {
                        const uint8_t m = mask[(size_t)y * (size_t)w + (size_t)x];
                        if (m == 0) continue;
                        const float s[4] = {(float)ink.r, (float)ink.g, (float)ink.b, (float)m / 255.0f * (float)ink.a / 255.0f};
                        blend(out, (int)left + x0 + x, (int)base + y0 + y, s);
                    }
                }
            }
            pen += (float)advance * em * fit;
        }
    }

    // A group's picture, made again only when something in it changed.
    void paint_clip_part(ClipPart& s, const Package& p, const Group& g, const Scene& sc, int player) {
        Palette pal = sc.pal;
        for (const auto& [k, v] : g.palette) pal[k] = hex(v);
        const auto on = [&](const Layer& l) { auto f = sc.flags.find(l.when); return f != sc.flags.end() && f->second; };
        const auto named = [](Rgba c) { char t[12]; snprintf(t, sizeof(t), "%02x%02x%02x", c.r, c.g, c.b); return std::string(t); };
        std::string plate_key, key;
        for (const Layer& l : g.layers) {
            if (l.sprite.empty() && l.runtime.empty()) {
                auto d = sc.data.find(l.field);
                if (on(l) && d != sc.data.end()) key += d->second + named(colour(pal, l.color));
                key += '|';
                continue;
            }
            plate_key += on(l) ? '1' : '0';
            if (!l.tint.empty()) plate_key += named(colour(pal, l.tint));
            if (!l.runtime.empty()) plate_key += std::to_string(sc.marks->ids[l.runtime == "logoB" ? 1 : 0]);
        }
        const Meter* m = player >= 0 ? &p.meters[(size_t)player] : nullptr;
        const Pixels* full = m != nullptr ? &p.pictures.at(m->fill_sprite) : nullptr;
        const int part = full != nullptr ? (int)std::lround((float)full->w * std::clamp(sc.meters[(size_t)player], 0.0f, 1.0f)) : 0;
        key += std::to_string(part);
        if (s.rgba != nullptr && plate_key == s.plate_key && key == s.key) return;
        if (s.plate.px.empty() || plate_key != s.plate_key) s.plate = bake(p, g, sc.flags, pal, sc.marks->logos);
        s.plate_key = plate_key;
        s.key = key;
        Pixels px = s.plate;
        if (part > 0) {
            Pixels left = *full;
            for (int y = 0; y < left.h; y++) std::fill(left.px.begin() + (y * left.w + part) * 4, left.px.begin() + (y + 1) * left.w * 4, 0);
            draw(px, left, (float)m->fill.x, (float)m->fill.y, (float)m->fill.w, (float)m->fill.h, {255, 255, 255, 255});
        }
        for (const Layer& l : g.layers) {
            auto d = sc.data.find(l.field);
            if (l.field.empty() || !on(l) || d == sc.data.end()) continue;
            if (l.shadow > 0) write_words(px, l, d->second, {0, 0, 0, 207}, l.shadow);
            write_words(px, l, d->second, colour(pal, l.color), 0);
        }
        static uint64_t made = 0;
        s.id = ++made;
        s.rgba = std::make_shared<const std::vector<uint8_t>>(std::move(px.px));
    }

    // w x h: the clip (0: none's being recorded). ratio: the game's picture fitted whole in it, that shape; 0: it covers it.
    void draw_clip(Scene sc, int w, int h, float ratio, Uint32 now) {
        if (w <= 0 || h <= 0 || field.package == nullptr) return hide_clip();
        Place place;
        if (!place_in(w, h, ratio > 0.0f ? ratio : (float)w / (float)h, sc.tv, place)) return hide_clip();
        const std::string want = field.package->style + " " + place.size;
        if (clip.package == nullptr || clip.package->style + " " + clip.package->size != want) {
            if (clip.failed == want) return hide_clip();
            auto p = load_package(field.package->style, place.size);
            if (p == nullptr) {
                clip.failed = want;
                return hide_clip();
            }
            clip.parts.clear();
            clip.package = std::move(p);
            clip.failed.clear();
            fprintf(stderr, "[on air] in the clip, %dx%d: %s\n", w, h, want.c_str());
        }
        const Package& p = *clip.package;
        if (sc.tv) place_bottom(place, p, false);
        sc.touch = false;
        sc.place = place;
        const float dots = (float)h / 1080.0f;  // the clip's pixels in one of the UI's units
        const bool was_up = clip.shown && now - clip.last_up < 400;
        std::vector<recompui::ClipPicture> pictures;
        for (const auto& [name, group] : p.groups) {
            ClipPart& s = clip.parts[name];
            const bool event = name.rfind("event", 0) == 0;
            const int player = name.rfind("meter", 0) == 0 ? name.back() - '1' : -1;
            const bool want_it = wanted(sc, name, player);
            fade(s, name, want_it, sc, was_up, now);
            if (s.at <= 0.0f) continue;
            if (want_it || s.rgba == nullptr) paint_clip_part(s, p, group, sc, player);  // leaving: as it was
            const Box& at = event ? p.event_boxes.at(sc.side == 0 ? "A" : sc.side == 1 ? "B" : "center") : group.box;
            float k = place.scale, x = place.left + (float)at.x * k, y = place.top + (float)at.y * k;
            const float away = 1.0f - s.at;
            if (player >= 0) {
                const MeterPlace m = meter_place(p, place, (size_t)player, false, sc.tv, sc.meters);
                x = m.left;
                y = m.top - 12.0f * away;
                k = m.scale;
            }
            else if (sc.tv && name == "station") {
                k = place.whole;
                x = place.x + place.w - (float)(p.w - at.x) * k;
                y = place.y + (float)at.y * k + (want_it ? 20.0f : 12.0f) * away;
            }
            else if (event) y += (sc.tv ? 6.0f : -6.0f) * away;
            else if (sc.tv) y += (want_it ? 20.0f : 12.0f) * away;
            else x -= (want_it ? 20.0f : 12.0f) * away;
            recompui::ClipPicture one;
            one.id = s.id;
            one.width = group.box.w;
            one.height = group.box.h;
            one.rgba = s.rgba;
            one.x = std::round(x * dots);
            one.y = std::round(y * dots);
            one.w = (float)group.box.w * k * dots;
            one.h = (float)group.box.h * k * dots;
            one.alpha = s.at;
            pictures.push_back(std::move(one));
        }
        if (sc.up) clip.last_up = now;
        clip.shown = !pictures.empty();
        recompui::set_clip_pictures(std::move(pictures));
    }

    // A style at a size on a stage, if it isn't there already; false if it can't be.
    bool stage_style(Stage& st, const std::string& style, const std::string& size) {
        if (st.package != nullptr && st.package->style == style && st.package->size == size) return true;
        const std::string want = style + " " + size;
        if (st.failed == want) return false;
        auto p = load_package(style, size);
        if (p == nullptr) {
            st.failed = want;
            return false;
        }
        if (st.context == recompui::ContextId::null()) build_context(st);
        else st.context.open();
        st.package = std::move(p);
        st.failed.clear();
        build_groups(st);
        st.context.close();
        return true;
    }

    // ---- The preview in Settings ---------------------------------------------------------------------------------------
    // While the On Air row looks through the styles, a strip of field with the one it's on comes up from the bottom of the
    // page, over its last rows and Apply and just above the button prompts: the real bug, drawn as in a game, with the game's own teams and score if there's one on. The list
    // gets shorter meanwhile, so the row stays in sight.
    constexpr float preview_high = 236.0f, preview_ms = 220.0f, preview_linger = 2500.0f, arrow_size = 120.0f, note_wide = 440.0f;
    struct Preview {
        Element* window = nullptr;  // the strip; the stage's root is in it
        std::vector<Element*> lines;
        Label* note = nullptr;      // beside one that lives in the top left corner, the game's own (Off) too: it says so
        Element* arrows[2] = {};    // big ones for a finger or a mouse
        Label* close = nullptr;     // "Tap to close"
        int drawn_pointer = -1;     // whose they were drawn for
        bool pointed = false;       // opened by a tap or a click: up until something else is tapped
        std::string seen;           // the setting a moment ago, to see it change
        int networks = -1;          // Network Logos a moment ago
        bool open = false, shortened = false;
        float at = 0.0f;            // 0 down, 1 up
        Uint32 last = 0, browsed = 0;
        std::string style, before;  // what it shows ("off"); the setting as it opened
        std::string placed;
        recompui::config::OptionsPagePlace page;
        Marks example;
        std::string codes[2], names[2];
        bool example_read = false;
    } preview;

    bool settings_up() {
        try {
            const recompui::ContextId s = recompui::config::get_config_context_id();
            return s != recompui::ContextId::null() && recompui::is_context_shown(s);
        }
        catch (...) {  // not built yet
            return false;
        }
    }

    bool letters(const std::string& s, size_t least, size_t most) {
        if (s.size() < least || s.size() > most) return false;
        for (char c : s) if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' || c == '-' || c == '\'' || c == '&')) return false;
        return true;
    }

    // Two teams of the league that's loaded, for a preview with no game on: Green Bay and Chicago, or its first two.
    void read_example(uint8_t* rdram) {
        namespace live = blitz::teamdata::live;
        Preview& p = preview;
        p.example = {};
        int slots[2] = {-1, -1};
        if (rdram != nullptr && ultramodern::is_game_started()) {
            for (int i = 0; i < 32; i++) {
                const std::string code = live::abbr(rdram, i);
                if (code == "GB") slots[0] = i;
                if (code == "CHI") slots[1] = i;
            }
            if (slots[0] < 0 || slots[1] < 0) { slots[0] = 0; slots[1] = 1; }
        }
        const char* const usual[2][2] = {{"GB", "PACKERS"}, {"CHI", "BEARS"}};
        bool ok = slots[0] >= 0;
        for (int side = 0; side < 2 && ok; side++) {
            p.codes[side] = live::abbr(rdram, slots[side]);
            p.names[side] = live::list_name(rdram, slots[side]);
            ok = letters(p.codes[side], 2, 4);
            if (!letters(p.names[side], 2, 12)) p.names[side] = p.codes[side];
        }
        std::vector<std::optional<std::vector<uint8_t>>> files(2);
        if (!ok) files = blitz::stored_rom_files({"l_packers.wms", "l_bears.wms"});  // before the game starts: the ROM's own
        for (int side = 0; side < 2; side++) {
            uint32_t id = 0x10000u + (uint32_t)side;
            if (!ok) {
                p.codes[side] = usual[side][0];
                p.names[side] = usual[side][1];
                p.example.primaries[side] = side == 0 ? "#1c4a37" : "#0b1f3f";
            }
            else if (id = live::art(rdram, slots[side], blitz::teamdata::Art::Logo); id != 0) files[(size_t)side] = blitz::rom_file_at((int32_t)id);
            Logo l;
            l.ok = files[(size_t)side] && blitz::logo_file_pixels(*files[(size_t)side], l.px.px, l.px.w, l.px.h, l.aspect) && l.px.w > 0 && l.px.h > 0 && l.aspect > 0.1f;
            p.example.ids[side] = id;
            p.example.logos[side] = std::move(l);
        }
        p.example_read = true;
    }

    void build_preview() {
        using namespace recompui;
        Preview& p = preview;
        build_context(sample);
        ContextId& c = sample.context;
        c.get_document()->SetProperty("z-index", "1");  // Settings comes to the front whenever its focus moves
        p.window = c.create_element<Element>(sample.root);  // cuts off what's below the page
        p.window->set_position(Position::Absolute);
        p.window->set_overflow(Overflow::Hidden);
        p.window->set_pointer_events(PointerEvents::None);
        Element* grass = c.create_element<Element>(p.window);
        grass->set_position(Position::Absolute);
        grass->set_inset(0);
        grass->set_background_color(Color{54, 110, 48, 255});
        grass->set_pointer_events(PointerEvents::None);
        for (int i = 0; i < 9; i++) {  // the lines every five yards, and the hashes' row
            Element* line = c.create_element<Element>(p.window);
            line->set_position(Position::Absolute);
            line->set_background_color(Color{255, 255, 255, 60});
            line->set_pointer_events(PointerEvents::None);
            p.lines.push_back(line);
        }
        for (int i = 0; i < 2; i++) {
            Element* a = c.create_element<Element>(p.window);
            a->set_position(Position::Absolute);
            a->set_top((preview_high - arrow_size) * 0.5f);
            if (i == 0) a->set_left(28.0f); else a->set_right(28.0f);
            a->set_width(arrow_size);
            a->set_height(arrow_size);
            a->set_border_radius(arrow_size * 0.5f);
            a->set_border_width(3.0f);
            a->set_border_color(Color{255, 255, 255, 190});
            a->set_background_color(Color{10, 12, 24, 190});
            a->set_display(Display::None);
            a->set_pointer_events(PointerEvents::None);
            Svg* icon = c.create_element<Svg>(a, i == 0 ? "icons/ChevronLeft.svg" : "icons/ChevronRight.svg");
            icon->set_position(Position::Absolute);
            icon->set_left(arrow_size * 0.2f);
            icon->set_top(arrow_size * 0.2f - 3.0f);
            icon->set_width(arrow_size * 0.55f);
            icon->set_height(arrow_size * 0.55f);
            icon->set_pointer_events(PointerEvents::None);
            p.arrows[i] = a;
        }
        p.close = c.create_element<Label>(p.window, "", theme::Typography::LabelXS);
        p.close->set_position(Position::Absolute);
        p.close->set_left(0);
        p.close->set_width(100.0f, Unit::Percent);
        p.close->set_top(preview_high - 34.0f);
        p.close->set_text_align(TextAlign::Center);
        p.close->set_color(Color{255, 255, 255, 230});
        p.close->set_pointer_events(PointerEvents::None);
        p.note = c.create_element<Label>(p.window, "", theme::Typography::LabelMD);
        p.note->set_position(Position::Absolute);
        p.note->set_width(note_wide);
        p.note->set_text_align(TextAlign::Left);
        p.note->set_white_space(WhiteSpace::Prewrap);
        p.note->set_pointer_events(PointerEvents::None);
        sample.root = c.create_element<Element>(p.window);  // build_groups' own
        sample.root->set_position(Position::Absolute);
        sample.root->set_inset(0);
        sample.root->set_pointer_events(PointerEvents::None);
        c.close();
    }

    // A tap or a click on the strip: its arrows, each with the end of the strip it's in, and the middle closes it.
    void preview_tapped(float x, float) {
        Preview& p = preview;
        if (!p.open) return;
        if (x >= 0.24f && x <= 0.76f) {
            p.open = p.pointed = false;
            recompui::config::set_option_browse("general", option_id, std::nullopt);
            return;
        }
        std::vector<std::string> ids{"off"};
        for (const auto& s : listed_styles()) ids.push_back(s.id);
        auto& general = recompui::config::get_general_config();
        const std::string from = recompui::config::get_option_browse("general", option_id).value_or(std::get<std::string>(general.get_option_value(option_id)));
        const int n = (int)ids.size(), at = (int)(std::find(ids.begin(), ids.end(), from) - ids.begin()) % n;
        recompui::config::set_option_browse("general", option_id, std::nullopt);
        general.update_option_value(option_id, ids[(size_t)((at + (x < 0.5f ? n - 1 : 1)) % n)]);
        general.save_config();
    }

    void preview_update(SDL_Window* window, Uint32 now) {
        using namespace recompui;
        Preview& p = preview;
        const bool settings = window != nullptr && settings_up();
        auto browse = config::get_option_browse("general", option_id);
        if (!settings && browse) {  // Settings closed on it: not chosen
            config::set_option_browse("general", option_id, std::nullopt);
            browse.reset();
        }
        const config::Pointer pointer = config::pointer_in_use();
        const std::string chosen = settings ? std::get<std::string>(config::get_general_config().get_option_value(option_id)) : "";
        if (chosen != p.seen) {  // a tap on an arrow has set it
            if (settings && !p.seen.empty() && pointer != config::Pointer::None && !browse) p.open = p.pointed = true;
            p.seen = chosen;
        }
        const int networks = settings ? networks_on() : -1;
        if (networks >= 0 && p.networks >= 0 && networks != p.networks && !browse && chosen != "off") {  // Network Logos: a look at it
            p.open = true;
            p.pointed = false;
            p.before = chosen;
            p.style = chosen;
            p.browsed = now;
        }
        p.networks = networks;
        if (!settings) p.pointed = false;
        if (!settings || (!browse && !p.open && p.at <= 0.0f)) {
            p.open = false;
            p.at = 0.0f;
            p.example_read = false;
            if (sample.context_shown) {
                hide_context(sample.context);
                sample.context_shown = false;
            }
            if (p.shortened) {  // Settings closed under it: the list has its length back for the next time
                ContextId menu = config::get_config_context_id();
                menu.open();
                config::set_options_page_end(0.0f);
                menu.close();
                p.shortened = false;
            }
            return;
        }

        config::OptionsPagePlace page;
        {
            ContextId menu = config::get_config_context_id();
            menu.open();
            const bool there = config::get_options_page(page);
            // Up while it's being changed. Back on the one that's set there's no browse: a moment more, for the next step.
            const std::string set = std::get<std::string>(config::get_general_config().get_option_value(option_id));
            if (browse) {
                if (!p.open || p.pointed) p.before = set;
                p.pointed = false;
                p.open = there;
                p.style = *browse;
                p.browsed = now;
            }
            else if (p.open && p.pointed) {
                p.style = set;
                if (!there || page.option != std::string("general/") + option_id) p.open = p.pointed = false;
            }
            else if (p.open) {
                if (set == p.before) p.style = set;
                if (!there || set != p.before || (page.option != std::string("general/") + option_id && page.option != std::string("general/") + networks_id) || (float)(now - p.browsed) > preview_linger) p.open = false;
            }
            if (there) config::set_options_page_end(p.open ? page.top + page.height - preview_high : 0.0f);
            p.shortened = p.open;
            menu.close();
            if (!there || page.width < 100.0f || page.height < preview_high * 1.5f) {  // no room for it
                p.open = false;
                p.at = 0.0f;
                if (sample.context_shown) {
                    hide_context(sample.context);
                    sample.context_shown = false;
                }
                return;
            }
            p.page = page;
        }
        const float step = p.at <= 0.0f && p.open ? 0.02f : (float)std::min<Uint32>(now - p.last, 50) / preview_ms;
        p.last = now;
        p.at = std::clamp(p.at + (p.open ? step : -step), 0.0f, 1.0f);

        if (p.window == nullptr) build_preview();
        Scene sc;
        Place place;
        const bool off = p.style == "off";
        const bool tv = !off && at_the_bottom(p.style);
        const bool drawn = place_for(window, tv, place) && stage_style(sample, off ? own_plate : p.style, place.size);
        const float eased = 1.0f - (1.0f - p.at) * (1.0f - p.at);
        const bool pointed_at = pointer != config::Pointer::None;  // room for the arrows, and the words under it
        {
            sample.context.open();
            char where[96];
            snprintf(where, sizeof(where), "%.1f %.1f %.1f %.1f %.3f", p.page.left, p.page.top, p.page.width, p.page.height, eased);
            if (p.placed != where) {
                p.placed = where;
                const float up = preview_high * eased;
                p.window->set_left(p.page.left);
                p.window->set_width(p.page.width);
                p.window->set_top(p.page.top + p.page.height - up);
                p.window->set_height(up);
                for (size_t i = 0; i < p.lines.size(); i++) {
                    if (i == 0) {
                        p.lines[i]->set_left(0);
                        p.lines[i]->set_top(0);
                        p.lines[i]->set_width(p.page.width);
                        p.lines[i]->set_height(3.0f);
                        p.lines[i]->set_background_color(Color{255, 255, 255, 170});
                        continue;
                    }
                    p.lines[i]->set_left(p.page.width * (float)i / (float)p.lines.size());
                    p.lines[i]->set_top(0);
                    p.lines[i]->set_width(3.0f);
                    p.lines[i]->set_height(preview_high);
                }
            }
            p.note->set_display(tv ? Display::None : Display::Block);
            if (!tv) p.note->set_text(off ? "Off: the game's own score,\nat the top left of the screen" : "At the top left of the screen,\nwith the turbo at the bottom");
            if (p.drawn_pointer != (int)pointer) {
                p.drawn_pointer = (int)pointer;
                for (Element* a : p.arrows) a->set_display(pointed_at ? Display::Block : Display::None);
                p.close->set_display(pointed_at ? Display::Block : Display::None);
                p.close->set_text(pointer == config::Pointer::Touch ? "TAP HERE TO CLOSE" : "CLICK HERE TO CLOSE");
            }
            sample.context.close();
        }

        // The game's own teams and score if there's one on.
        uint8_t* rdram = blitz::monitor_rdram();
        LiveState live{};
        if (rdram != nullptr && ultramodern::is_game_started()) blitz_ds_read_state(rdram, &live);
        const int stage = live.valid ? rd(rdram, game_stage) : 0;
        const bool in_game = live.valid && (stage == 2 || stage == 3) && live.team[0][0] != 0 && live.team[1][0] != 0;
        if (in_game) {
            read_marks(rdram);
            sc.marks = &marks;
            const std::string codes[2] = {live.team[0], live.team[1]};
            const int ball = live.offense & 1;
            std::string down = down_text(live, rd(rdram, down_at), 1);
            if (down.empty() || live.kind != 0) down = "1ST & 30";
            sc.pal = palette_for(codes, marks, ball, Tone::Neutral, -1);
            sc.flags = flags_for(true, false, ball, marks);
            char clock[12];
            snprintf(clock, sizeof(clock), "%d:%02d", live.clock_seconds / 60, live.clock_seconds % 60);
            sc.data = {{"teamA", codes[0]}, {"teamB", codes[1]}, {"nameA", team_name(rdram, 0, codes[0])}, {"nameB", team_name(rdram, 1, codes[1])},
                       {"scoreA", std::to_string(live.points[0])}, {"scoreB", std::to_string(live.points[1])},
                       {"quarter", quarters[std::clamp(live.quarter, 0, 6)]}, {"down", down}, {"series", "BLITZ"}, {"clock", clock}};
        }
        else {
            if (!p.example_read) read_example(rdram);
            sc.marks = &p.example;
            sc.pal = palette_for(p.codes, p.example, 0, Tone::Neutral, -1);
            sc.flags = flags_for(true, false, 0, p.example);
            sc.data = {{"teamA", p.codes[0]}, {"teamB", p.codes[1]}, {"nameA", p.names[0]}, {"nameB", p.names[1]}, {"scoreA", "21"}, {"scoreB", "17"},
                       {"quarter", "4TH"}, {"down", "3RD & 8"}, {"series", "BLITZ"}, {"clock", "1:42"}};
        }
        if (sample.package != nullptr) {
            // Its own size where it fits, in the middle of the strip.
            sc.up = drawn;
            sc.alone = true;
            sc.tv = tv;
            sc.corner = p.page.width - 24.0f;
            const Box& b = sample.package->groups.at("bug").box;
            sc.place = place;
            sc.place.scale = std::min({place.scale, (p.page.width * 0.95f - (pointed_at ? 2.0f * (arrow_size + 40.0f) : 0.0f)) / (float)b.w, (pointed_at ? preview_high - 72.0f : preview_high * 0.8f) / (float)b.h});
            const float gap = 44.0f, whole = (float)b.w * sc.place.scale + (tv ? 0.0f : gap + note_wide), from = (p.page.width - whole) * 0.5f;
            sc.place.left = from - (float)b.x * sc.place.scale;
            sc.place.top = (preview_high - (pointed_at ? 30.0f : 0.0f) - (float)b.h * sc.place.scale) * 0.5f - (float)b.y * sc.place.scale;
            draw(sample, sc, now);
            if (!tv) {
                sample.context.open();
                p.note->set_left(from + whole - note_wide);
                p.note->set_top((preview_high - (pointed_at ? 30.0f : 0.0f)) * 0.5f - 34.0f);
                sample.context.close();
            }
        }
        const bool show = p.at > 0.0f;
        if (show && !sample.context_shown) {
            show_context(sample.context, "");
            sample.context_shown = true;
        }
        else if (!show && sample.context_shown) {
            hide_context(sample.context);
            sample.context_shown = false;
        }
    }
}

namespace blitz {
    const std::vector<OnAirStyle>& on_air_styles() {
        static const std::vector<OnAirStyle> all = [] {
            std::vector<OnAirStyle> out;
            std::error_code ec;
            for (const auto& e : fs::directory_iterator(styles_dir(), ec)) {
                const std::string id = e.path().filename().string();
                if (id == own_plate) continue;
                std::ifstream f(e.path() / "1920x1080" / "layout.json");
                if (!f) continue;
                try {
                    out.push_back({id, nlohmann::json::parse(f).at("style").get<std::string>(), ""});
                    if (std::ifstream tv(e.path() / "1920x1080" / "tv" / "layout.json"); tv) out.back().network = nlohmann::json::parse(tv).value("network", "");
                }
                catch (const std::exception& ex) {
                    fprintf(stderr, "[on air] %s: %s\n", id.c_str(), ex.what());
                }
            }
            for (OnAirStyle& s : out) if (s.id == "snowfall") s.name = "Christmas Classic";
            std::sort(out.begin(), out.end(), [](const OnAirStyle& a, const OnAirStyle& b) { return a.name < b.name; });
            return out;
        }();
        return all;
    }

    void add_on_air_option(recomp::config::Config& general) {
        const bool none = on_air_styles().empty();
        general.add_string_option(option_id, "On Air",
                                  "A TV-style score bug in place of the game's own score. Most sit at the bottom, as on TV; Arcade has the top left corner."
                                  "<br /><br />"
                                  "<b>In a game</b>, it can take a moment: the new one takes over as soon as you're back, even mid-play."
                                  "<br /><br />"
                                  "Creator Mode clips keep the game's own score.",
                                  "off", none);
        recompui::config::set_option_cycle("general", option_id, [] {
            std::vector<recompui::config::CycleChoice> out{{"off", "Off"}};
            for (const OnAirStyle& s : listed_styles()) out.push_back({s.id, s.name});
            return out;
        }, true, true);  // browse, then ×; a tap or a click on an arrow has it at once
        recompui::config::set_options_page_strip(preview_tapped);
        general.add_bool_option(camera_id, "On Air Camera",
                                "The camera looks down a little further, so the play stands above the score bug. "
                                "One screen only; kicks keep the game's own view. A change waits for the end of the play.",
                                true, none);
        const bool marks_there = std::any_of(on_air_styles().begin(), on_air_styles().end(), [](const OnAirStyle& s) { return !s.network.empty(); });
        general.add_bool_option(networks_id, "Network Logos",
                                "The score bugs with the names and logos of the TV networks they're modeled on, instead of New Blitz's. "
                                "Just for fun: New Blitz has no connection to any network. The logos belong to their owners.",
                                false, !marks_there);
        std::vector<recomp::config::ConfigValueVariant> off{std::string("off")};
        for (const OnAirStyle& s : on_air_styles()) if (!at_the_bottom(s.id)) off.push_back(s.id);  // nor for one in the corner
        general.add_option_hidden_dependency(camera_id, option_id, off);  // no score bug, no camera
    }

    // A game's on with its bug at the bottom of the screen, whether or not it's showing just now: START's out of its way.
    bool on_air_at_bottom() { return at_bottom.load(); }

    // How much of the bottom of the screen the bug has, in the UI's units (0: none's up there): the app's notices go above.
    float on_air_height() { return height_now; }

    // Main thread, every UI tick (main.cpp).
    void on_air_update(SDL_Window* window) {
        const Uint32 now = SDL_GetTicks();
        static Uint32 last_tick = 0;
        if (now - last_tick < 8) return;
        last_tick = now;
        for (size_t i = 0; i < old_textures.size();) {
            if (now - old_textures[i].second < 1000) { i++; continue; }
            recompui::release_image(old_textures[i].first);
            old_textures.erase(old_textures.begin() + (long)i);
        }
        preview_update(window, now);

        // Is it on, and can it draw here?
        static uint32_t changed_at = 0;
        uint8_t* rdram = monitor_rdram();
        const std::string style = window != nullptr && rdram != nullptr && ultramodern::is_game_started() ? setting() : "";
        LiveState live{};
        if (!style.empty()) blitz_ds_read_state(rdram, &live);
        Place place;
        const bool tv = !style.empty() && at_the_bottom(style);
        const int stage = live.valid ? rd(rdram, game_stage) : 0;  // 2 a game, 3 between quarters: not the attract demo (7)
        int clip_w = 0, clip_h = 0;  // a clip being recorded has the bug too
        bool clip_fill = false;
        bool can = (stage == 2 || stage == 3) && !style.empty() && live.valid && !original_game() && live.team[0][0] != 0 && live.team[1][0] != 0 && (!recorder::active() || recorder::game_clip(clip_w, clip_h, clip_fill)) &&
                   (!blitz_ds_active() || blitz_ds_mode == 2) && place_for(window, tv, place);
        // Turned on in Settings: it waits for them to close, so as not to come up over them.
        if (can && !field.context_shown && recompui::is_context_capturing_input()) can = false;
        static Uint32 swapped = 0;
        if (can) {
            const Package* had = field.package.get();
            can = stage_style(field, style, place.size);
            if (can && field.package.get() != had) {
                swapped = now;
                fprintf(stderr, "[on air] %s %s: read in %u ms\n", style.c_str(), place.size.c_str(), SDL_GetTicks() - now);
                if (cover.load()) changed_at = frames.load() - 3;
            }
            if (can && tv) place_bottom(place, *field.package, touch_controls_touch_mode());
            else if (can && touch_controls_touch_mode()) place.left += 150.0f - (float)field.package->groups.at("bug").box.x * place.scale;  // clear of ☰
        }
        at_bottom = can && tv;
        const Package* package = field.package.get();
        const bool& context_shown = field.context_shown;

        // Cover the game's own first and draw ours once those frames are on screen; the other way round to stop.
        if (!can) nudge_want = 0.0f;
        const uint32_t frame = frames.load();
        if (can != cover.load()) {
            cover = can;
            changed_at = frame;
            if (logging) fprintf(stderr, "[on air] cover %d\n", can ? 1 : 0);
        }
        const bool settled = frame - changed_at >= 3;
        if (!can) height_now = 0.0f;
        if (!can && (settled || package == nullptr || !live.valid || !context_shown)) {
            cover_down = cover_popups = cover_panel = false;
            rails = 0;
            lift = 0.0f;
            card = {};
            if (context_shown) hide_all();
            return;
        }
        if (can && !settled && !context_shown) return;

        // When the game would show its own.
        const bool gameplay = (uint32_t)rd(rdram, camera_callback) == gameplay_camera;
        const bool up = gameplay && rd(rdram, score_hidden) == 0 && (int32_t)(frame - plate_seen.load()) <= 3 && (int32_t)(frame - doors_seen.load()) > 3 && !blitz_play_select_on_screen() && !replay_is_open();
        const int phase = rd(rdram, play_phase), off = live.offense & 1;
        const bool kick = live.kind == 1 || kick_called(rdram, off) || (phase == 2 && (rd(rdram, flags_at) & 0x300) != 0);  // to the end of its return

        // The card: what the game has up, for as long as it does, and long enough to read. Not into the next play, nor
        // after a state's loaded.
        {
            Popup p;
            {
                std::lock_guard lock{popup_mutex};
                p = popup;
            }
            // The game has FUMBLE and the play's yards up at once: the fumble's read first.
            if (card.what.text.rfind("FUMBLE", 0) == 0 && phase == 3 && now - card.since < card_least && !p.text.empty() && p.tone != Tone::Turnover && p.tone != Tone::Team) p = card.what;
            const bool stale = !up || (p.text.empty() && blitz_savestate_settling());
            if (!p.text.empty() && up) {
                if (logging && !(p == card.what)) fprintf(stderr, "[on air card] %s (%d)\n", p.text.c_str(), (int)p.tone);
                if (!(p == card.what)) card = {p, p.tone == Tone::Team || p.tone == Tone::Good ? off : -1, now, now};
                card.seen = now;
            }
            else if (stale || phase == 1 || phase == 2 || (now - card.seen > 120 && now - card.since > card_least)) card = {};
        }
        const bool card_up = !card.what.text.empty();
        // It's the whole bug all the time, kicks too (team, 2026-12-24); the game's kick meter goes up over it.
        // Its down
        // stays as it was at the line while a punt or a field goal is up, and then it's a return: the game's own changes midway.
        const bool full = true;
        static std::string at_line;
        static int kicking = 0;  // the side that had it there
        std::string down = !full ? "" : live.kind == 4 && kick && (phase == 1 || phase == 2) ? "EXTRA POINT" : down_text(live, rd(rdram, down_at), phase);
        if (phase == 1) {
            at_line = down;
            kicking = off;
        }
        else if (kick && phase == 2 && live.kind != 1 && !at_line.empty()) down = off == kicking ? at_line : "RETURN";
        cover_down = can && up && full && (tv || !down.empty());  // at the bottom it has the banner's place
        cover_popups = can && up && context_shown;
        // Meters of the bug's own: every player who's in, wherever the game says how much turbo he has.
        const bool own_meters = can && package != nullptr && !package->meters.empty() && meters_ok.load();
        meters_ours = own_meters && up && context_shown;
        static int snapped = 0;      // whose ball it was at the line
        if (phase == 1) snapped = off;
        const char* look = "event";
        switch (card.what.tone) {
            case Tone::Good: look = "event.good"; break;
            case Tone::Bad: look = "event.bad"; break;
            case Tone::Turnover: look = "event.turnover"; break;
            default: break;
        }
        if (card.what.text.rfind("FUMBLE", 0) == 0) look = off != snapped ? "event.turnover" : "event";
        if (package != nullptr && package->groups.count(look) == 0) look = "event";
        cover_panel = can && up && context_shown && tv && score_panel_yields;
        // The camera, for a bug that would stand on the players: as far as its size asks for. Not for a kick.
        if (!can || !tv || package == nullptr || !std::get<bool>(recompui::config::get_general_config().get_option_value(camera_id))) nudge_want = 0.0f;
        else if (up) nudge_want = kick ? 0.0f : package->groups.at("bug").box.y * 100 < package->h * 84 ? nudge_tall : nudge_low;
        if (can && tv && package != nullptr) {
            place_rails(*package, place);
            const float top = place.top + (float)package->groups.at("bug").box.y * place.scale;  // the lowest of the game's pieces ends about 14 up
            lift = up ? std::max(0.0f, 384.0f * (place.y + place.h - top) / place.h + 6.0f - 14.0f) : 0.0f;
        }
        else {
            rails = own_meters ? 1 : 0;  // 1: the game's are looked at, and not drawn
            lift = 0.0f;
        }
        if (logging) {  // how far down the picture the players come: the ball carrier's feet, and the lowest of all
            static uint32_t last = 0;
            if ((phase == 1 || phase == 2) && gameplay && frame - last >= 10) {
                last = frame;
                const int owner = rd(rdram, 0x80364D20);
                float feet = 0, low = 0;
                for (int i = 0; i < 14; i++) {
                    const uint32_t r = 0x802D1590u + (uint32_t)i * 0xB98;
                    float y, z;
                    const int32_t yb = rd(rdram, r + 0x754), zb = rd(rdram, r + 0x758);
                    std::memcpy(&y, &yb, 4);
                    std::memcpy(&z, &zb, 4);
                    y = y * 1.44f / 384.0f;
                    if (z <= 28.0f || y > 1.05f) continue;
                    if (i == owner) feet = y;
                    low = std::max(low, y);
                }
                fprintf(stderr, "[on air feet] phase %d kind %d spot %d off %d owner %d %.3f low %.3f\n", phase, live.kind, live.spot, off, owner, feet, low);
            }
        }
        if (logging) {
            static std::string was;
            char line[240];
            snprintf(line, sizeof(line), "up %d hidden %d phase %d kind %d last %d down %d spot %d marker %d off %d kick %d flags %X result %d points %d-%d", up, rd(rdram, score_hidden), phase,
                     live.kind, rd(rdram, last_kind_at), rd(rdram, down_at), live.spot, live.marker, off, kick, rd(rdram, flags_at), rd(rdram, result_at), live.points[0], live.points[1]);
            if (was != line) {
                was = line;
                fprintf(stderr, "[on air] %s | %s frame %u\n", line, live.clock, frame);
            }
        }

        read_marks(rdram);
        Scene scene;
        scene.up = up;
        height_now = 0.0f;
        if (up && tv) {  // to the top of the highest of its parts, whichever are up, so nothing over it moves with the cards
            int top = package->h;
            for (const auto& [name, group] : package->groups) if (name.rfind("event", 0) != 0) top = std::min(top, group.box.y);
            for (const auto& [side, box] : package->event_boxes) top = std::min(top, box.y);
            height_now = 1080.0f - place.top - (float)top * place.scale;
        }
        scene.tv = tv;
        scene.touch = touch_controls_touch_mode();
        scene.full = full;
        scene.own_meters = own_meters;
        scene.look = card_up ? look : "";
        scene.side = card.side;
        for (size_t i = 0; i < 4; i++) scene.meters[i] = meter_now[i].load();
        scene.place = place;
        const std::string codes[2] = {live.team[0], live.team[1]};
        scene.pal = palette_for(codes, marks, off, card.what.tone, card.side);
        scene.flags = flags_for(!down.empty(), kick, off, marks);
        scene.marks = &marks;
        char clock[12];
        snprintf(clock, sizeof(clock), "%d:%02d", live.clock_seconds / 60, live.clock_seconds % 60);
        scene.data = {
            {"teamA", codes[0]}, {"teamB", codes[1]}, {"nameA", team_name(rdram, 0, codes[0])}, {"nameB", team_name(rdram, 1, codes[1])},
            {"scoreA", std::to_string(live.points[0])}, {"scoreB", std::to_string(live.points[1])},
            {"quarter", quarters[std::clamp(live.quarter, 0, 6)]}, {"down", down}, {"event", card.what.text}, {"series", "BLITZ"}, {"clock", clock}};

        const bool any = draw(field, scene, now);
        draw_clip(scene, clip_w, clip_h, clip_fill ? 0.0f : place.ratio, now);
        if (swapped != 0 && any) {
            if (logging) fprintf(stderr, "[on air] up %u ms after the change\n", SDL_GetTicks() - swapped);
            swapped = 0;
        }
        if (any && !field.context_shown) {
            recompui::show_context(field.context, "");
            field.context_shown = true;
        }
        else if (!any && field.context_shown) {
            recompui::hide_context(field.context);
            field.context_shown = false;
        }
    }
}

// ---- The game's thread ------------------------------------------------------------------------------------------------

namespace {
    bool plates_now = false, plates_last = false;  // the after-score panel's own plates were drawn
    Popup popup_now;                               // this frame's, so far
    bool big_now = false;                          // from a big message: it goes before a box's words
    int gained = 0;                                // the yards of the play a FIRST DOWN! is for
    std::array<uint32_t, 4> asked{};               // the frame each player's place last asked them to join
    std::array<float, 4> meter_next{-1.0f, -1.0f, -1.0f, -1.0f};  // the turbo meters, this frame's
    bool meter_bad = false;                        // one couldn't be read
    std::array<uint32_t, 4> playing{};             // and last had their own meter
    int32_t moved_obj = 0;
    float moved_up = 0.0f;                         // by raise()
    int32_t moved_from[4];                         // its x, y and scales

    bool starts(uint8_t* rdram, int32_t at, const char* want) {
        for (int i = 0; want[i]; i++) {
            char c = (char)MEM_B(i, at);
            if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            if (c != want[i]) return false;
        }
        return true;
    }

    float get(uint8_t* rdram, int32_t at) {
        const int32_t bits = MEM_W(0, at);
        float f;
        std::memcpy(&f, &bits, 4);
        return f;
    }
    void put(uint8_t* rdram, int32_t at, float f) {
        int32_t bits;
        std::memcpy(&bits, &f, 4);
        MEM_W(0, at) = bits;
    }

    // The words of a text piece: past its font and colour ("\x1b" "10j-256c3RD DOWN AND 9").
    std::string words(uint8_t* rdram, int32_t name) {
        std::string t;
        for (int i = 0; i < 16; i++) {
            const char c = (char)MEM_B(i, name);
            if (c == 0) break;
            t += c;
        }
        size_t i = 0;
        for (int code = 0; code < 3; code++) {  // where it's set and its colours, each "<escape><number><letter>"
            size_t k = i;
            const char end = code == 0 ? 'j' : 'c';
            if (k < t.size() && t[k] == '\x1b') i = ++k;
            if (k < t.size() && t[k] == '-') k++;
            const size_t digits = k;
            while (k < t.size() && t[k] >= '0' && t[k] <= '9') k++;
            if (k > digits && k < t.size() && t[k] == end) i = k + 1;
        }
        t = t.substr(i);
        while (!t.empty() && t.back() == ' ') t.pop_back();
        return t;
    }

    // A result's words as the card has them: the sprite's name holds 14 letters of them ("15 YARD RET"). "" for any the
    // game's own result box doesn't say: that box stays then.
    std::string whole(const std::string& t) {
        const size_t yard = t.find(" YARD ");
        const std::string start = yard != std::string::npos ? t.substr(0, yard + 6) : "", what = t.substr(start.size());
        const auto from = [&](std::initializer_list<const char*> all, size_t least) -> std::string {
            for (const char* full : all) if (what.size() >= least && std::string(full).rfind(what, 0) == 0) return start + full;
            return "";
        };
        return start.empty() ? from({"INCOMPLETE", "NO GAIN", "TOUCHBACK", "TIME EXPIRED", "FUMBLE"}, 5) : from({"PASS", "RUN", "LOSS", "RETURN"}, 1);
    }
    Tone tone_of(const std::string& t) {
        auto has = [&](const char* w) { return t.find(w) != std::string::npos; };
        if (has("LOSS") || has("INCOMPLETE") || has("NO GAIN") || has("SACK")) return Tone::Bad;
        if (has("YARD PASS") || has("YARD RUN")) return Tone::Good;
        if (has("INTERCEPT")) return Tone::Turnover;
        return Tone::Neutral;
    }

    struct Big { const char *image, *text; Tone tone; };
    constexpr Big bigs[] = {
        {"MSG_TDN.", "TOUCHDOWN", Tone::Team}, {"MSG_GD.", "IT'S GOOD", Tone::Team}, {"MSG_1DN.", "FIRST DOWN", Tone::Good},
        {"MSG_2PT.", "2 POINTS", Tone::Team}, {"MSG_INT.", "INTERCEPTION", Tone::Turnover}, {"MSG_OND.", "TURNOVER ON DOWNS", Tone::Turnover}, {"MSG_TRN.", "TURNOVER", Tone::Turnover},
        {"MSG_SAF.", "SAFETY", Tone::Neutral}, {"MSG_NGD.", "NO GOOD", Tone::Bad}, {"MSG_4D2.", "4TH DOWN", Tone::Neutral},
    };

    // A piece of what the game has low on the screen, up over a bug that's there.
    void raise(uint8_t* rdram, int32_t obj) {
        const float by = lift.load(std::memory_order_relaxed);
        if (by <= 0.0f) return;
        moved_obj = obj;
        moved_up = by;
        for (int i = 0; i < 4; i++) moved_from[i] = MEM_W(i < 2 ? 0x24 + 4 * i : 0x54 + 4 * (i - 2), obj);
        put(rdram, obj + 0x28, get(rdram, obj + 0x28) + by);
    }

    // A pop-up's sprite: noted for the card, and 1 if it isn't to be drawn. END OF 1ST QUARTER and anything not known stay.
    int popup_sprite(uint8_t* rdram, uint32_t group, int32_t obj) {
        const int32_t piece = MEM_W(0x0C, obj);
        if (piece == 0) return 0;
        const int32_t name = piece + 0x0E;
        const bool hide = cover_popups.load(std::memory_order_relaxed);
        static uint32_t big_hidden = 0;  // the frame a big message last wasn't drawn: its sparks go with it
        const bool high = get(rdram, obj + 0x28) >= 300.0f;  // the result's box, top right: the rules and tips are lower
        static uint32_t unknown = 0;  // the frame a result's words last couldn't be told
        const bool known = frames.load() - unknown > 2;
        if (group == 0x34) {
            const std::string t = words(rdram, name);
            const bool fumble = t.rfind("FUMBLE", 0) == 0;
            if (t.empty()) return 0;
            if (!high && !fumble) {  // RECEIVES BALL, OFFENSE, how to play
                raise(rdram, obj);
                return 0;
            }
            const bool down = t.size() >= 3 && t[0] >= '1' && t[0] <= '4' && (t.compare(1, 2, "ST") == 0 || t.compare(1, 2, "ND") == 0 || t.compare(1, 2, "RD") == 0 || t.compare(1, 2, "TH") == 0);
            // TOUCHBACK's second line, BALL GOES TO THE 20 YARD LINE: the bug's down line says it next. After its font and
            // colour the sprite's name has room for only the first few letters ("BALL"), so as many as there are.
            const bool where = t.size() >= 4 && std::string("BALL GOES TO THE").rfind(t, 0) == 0;
            if (!down && !where && !big_now) {
                const std::string all = fumble ? t : whole(t);
                if (all.empty()) {
                    unknown = frames.load();
                    if (logging) fprintf(stderr, "[on air] can't tell \"%s\"\n", t.c_str());
                }
                else popup_now = {all, tone_of(all)};
            }
            return hide && known && unknown != frames.load() ? 1 : 0;
        }
        if (group == 0x802) return hide ? 1 : 0;  // FUMBLE's box
        if (starts(rdram, name, "SPARK")) return hide && frames.load() - big_hidden <= 2 ? 1 : 0;
        if (!starts(rdram, name, "MSG_")) {
            if (!high) raise(rdram, obj);  // those words' box
            return hide && high && known ? 1 : 0;
        }
        for (const Big& b : bigs) {
            if (!starts(rdram, name, b.image)) continue;
            if (game_touchdown_stays && &b == &bigs[0]) return 0;  // the card's free for the play that did it (45 YARD PASS)
            if (&b == &bigs[2]) gained = rd(rdram, 0x802EA48C) - rd(rdram, 0x802EA490);  // where it is now and where it was snapped, from the offense's goal line
            if (!big_now || b.tone != Tone::Turnover || popup_now.text == "TURNOVER") popup_now = {b.text, b.tone};  // TURNOVER! and ON DOWNS are up together
            big_now = true;
            if (!hide) return 0;
            big_hidden = frames.load();
            return 1;
        }
        if (logging) {
            static std::string last;
            std::string n;
            for (int i = 0; i < 12 && MEM_B(i, name) > 32; i++) n += (char)MEM_B(i, name);
            if (n != last) fprintf(stderr, "[on air] no card for %s\n", (last = n).c_str());
        }
        return 0;
    }

    // A player's meter (group 0x708; TB_ its bar, FIRBAR the flames), at one of four places across: 1 if it isn't to be
    // drawn, else moved. Players 1 and 2 are the left team, 3 and 4 the right: each pair in its corner, 1 over 2 and 3 over 4.
    int rail_sprite(uint8_t* rdram, int32_t obj) {
        const int mode = rails.load(std::memory_order_relaxed);
        const int32_t piece = MEM_W(0x0C, obj);
        if (mode == 0 || piece == 0) return 0;
        const float x = get(rdram, obj + 0x24);
        if (!starts(rdram, piece + 0x0E, "TB_") && !starts(rdram, piece + 0x0E, "FIR")) {  // the ball carrier's name is in this group too
            if (logging) {
                static std::string last;
                const std::string n = words(rdram, piece + 0x0E);
                if (n != last) fprintf(stderr, "[on air] with the meters: %s\n", (last = n).c_str());
            }
            return 0;
        }
        const int slot = std::clamp((int)std::lround((x - 66.0f) / 128.0f), 0, 3);
        const int32_t name = piece + 0x0E;
        const uint32_t frame = frames.load();
        const bool prompt = starts(rdram, name, "TB_JOIN") || starts(rdram, name, "TB_PRESS");
        if (prompt) asked[(size_t)slot] = frame;
        else if (starts(rdram, name, "TB_") && !starts(rdram, name, "TB_EMPTY")) playing[(size_t)slot] = frame;
        auto in = [&](int s) { return asked[(size_t)s] == 0 || playing[(size_t)s] > asked[(size_t)s] || frame - asked[(size_t)s] > 90; };
        if (!prompt && starts(rdram, name, "TB_") && !starts(rdram, name, "TB_EMPTY")) {
            // The bar is drawn as wide as what's left: its width in the object's window, over the picture's own (111).
            const int whole_width = (uint16_t)MEM_H(0xA4, obj), left_width = (uint16_t)MEM_H(0xB6, obj);
            if (whole_width > 0 && left_width <= whole_width) meter_next[(size_t)slot] = (float)left_width / (float)whole_width;
            else meter_bad = true;
            static std::array<int, 4> logged{};
            if (logging && logged[(size_t)slot] != left_width) fprintf(stderr, "[on air turbo] %d: %d of %d (%08X)\n", slot + 1, logged[(size_t)slot] = left_width, whole_width, (uint32_t)obj);
        }
        if (prompt || !in(slot)) return 1;
        static const bool both = getenv("BLITZ_ON_AIR_BOTH") != nullptr;  // to check ours against the game's
        if (meters_ours.load(std::memory_order_relaxed)) return both ? 0 : 1;
        const bool above = (slot == 0 && in(1)) || (slot == 2 && in(3));  // player 1 over 2, 3 over 4
        const bool under = (slot == 1 && in(0)) || (slot == 3 && in(2));
        if (under && starts(rdram, name, "FIRBAR")) return 1;  // the flames would hide the meter over it
        moved_obj = obj;
        const float size = rails_size.load(), centre = slot < 2 ? 66.0f + (size - 1.0f) * 55.0f : 446.0f - (size - 1.0f) * 55.0f;
        const float offset = x - (66.0f + 128.0f * (float)slot);
        for (int i = 0; i < 4; i++) moved_from[i] = MEM_W(i < 2 ? 0x24 + 4 * i : 0x54 + 4 * (i - 2), obj);
        put(rdram, obj + 0x24, centre + offset * size);
        put(rdram, obj + 0x28, get(rdram, obj + 0x28) + (mode == 2 ? rails_up.load() : 0.0f) + (above ? 30.0f : 0.0f));
        put(rdram, obj + 0x54, get(rdram, obj + 0x54) * size);
        put(rdram, obj + 0x58, get(rdram, obj + 0x58) * size);
        return 0;
    }
}

// ---- The camera (one screen) ------------------------------------------------------------------------------------------
// A bug at the bottom stands where the nearest players do. The view is turned down a little, from where the game's camera
// is, so everything goes up the picture by the same share of its height (nearly: it's a turn, not a slide). Only a turn: a
// spot on the game's picture then has one place on ours however far away it is, so what's drawn flat over the players (the
// numbered arrows, the receivers' buttons) can be carried over. Eased, and never during a play.
namespace {
    float nudge = 0.0f;                     // now
    std::atomic<float> nudge_now{0.0f};     // for the other threads
    std::atomic<float> half_tan{0.0f};      // of the game's field of view, up and down
}

extern "C" float blitz_on_air_nudge(void) { return nudge_now.load(std::memory_order_relaxed); }

extern "C" void blitz_on_air_fov(uint32_t fov_bits) {
    float fov;
    std::memcpy(&fov, &fov_bits, 4);
    if (fov > 1.0f && fov < 170.0f) half_tan = std::tan(fov * 3.14159265f / 360.0f);
}

// A point of the game's picture, each way -1 to 1, up positive: where it is now.
extern "C" int blitz_on_air_carry(float nx, float ny, float* x, float* y) {
    const float share = blitz_on_air_nudge(), t = half_tan.load();
    if (share <= 0.0f || t <= 0.0f) return 0;
    const float slope = 2.0f * share * t, depth = 1.0f - ny * t * slope;
    if (depth < 0.1f) return 0;
    *x = nx * std::sqrt(1.0f + slope * slope) / depth;
    *y = (ny + 2.0f * share) / depth;
    return 1;
}

// tall_view.cpp, from the game's camera set-up: cam is {eye, at, up} on its stack, for the picture only.
extern "C" void blitz_on_air_camera(uint8_t* rdram, int32_t cam) {
    static uint32_t stepped = 0;
    const uint32_t frame = frames.load();
    const bool field = (uint32_t)rd(rdram, camera_callback) == gameplay_camera;
    if (frame != stepped) {
        stepped = frame;
        const float want = nudge_want.load();
        if (!field || blitz_play_select_on_screen() || blitz_savestate_settling()) nudge = want;  // out of sight, or a new scene
        else if (rd(rdram, play_phase) != 2) nudge += std::clamp(want - nudge, -0.003f, 0.003f);
        nudge_now = field ? nudge : 0.0f;
    }
    const float share = blitz_on_air_nudge(), t = half_tan.load();
    if (share <= 0.0f || t <= 0.0f) return;
    float eye[3], f[3];
    for (int i = 0; i < 3; i++) {
        eye[i] = get(rdram, cam + 4 * i);
        f[i] = get(rdram, cam + 12 + 4 * i) - eye[i];
    }
    const float reach = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]), flat = std::sqrt(f[0] * f[0] + f[2] * f[2]);
    if (!(reach > 0.001f) || flat < 0.05f * reach) return;
    // Up on the picture: square to the view, in the upright plane it's in.
    const float up[3] = {-f[1] * f[0] / (flat * reach), flat / reach, -f[1] * f[2] / (flat * reach)}, slope = 2.0f * share * t;
    float to[3], length = 0.0f;
    for (int i = 0; i < 3; i++) {
        to[i] = f[i] / reach - up[i] * slope;
        length += to[i] * to[i];
    }
    length = std::sqrt(length);
    for (int i = 0; i < 3; i++) put(rdram, cam + 12 + 4 * i, eye[i] + to[i] / length * reach);
}

// tall_view.cpp, after each sprite: a moved one back where the game has it.
extern "C" void blitz_on_air_sprite_end(uint8_t* rdram) {
    if (moved_obj == 0) return;
    for (int i = 0; i < 4; i++) MEM_W(i < 2 ? 0x24 + 4 * i : 0x54 + 4 * (i - 2), moved_obj) = moved_from[i];
    moved_obj = 0;
    moved_up = 0.0f;
}

// gfx_ext.cpp: how much higher the sprite being drawn is than the game has it. Where across the screen a piece goes is by how
// high the game has it: raised past that line, half of the RULES box went to the right edge and left its words behind (the team's
// iPhone, 2026-12-24).
extern "C" float blitz_on_air_raised(void) { return moved_up; }

// gfx_ext.cpp, as the game starts a frame.
extern "C" void blitz_on_air_frame(void) {
    frames.fetch_add(1);
    plates_last = plates_now;
    plates_now = false;
    if (cover.load(std::memory_order_relaxed)) {
        // FIRST DOWN! takes the place of the result's box (14 YARD PASS), so the card says how far too: "14 YARD FIRST DOWN" (team, 2026-12-30).
        if (big_now && popup_now.text == "FIRST DOWN") {
            if (gained > 0 && gained < 100) popup_now.text = std::to_string(gained) + " YARD FIRST DOWN";
            if (logging) {
                static std::string was;
                if (was != popup_now.text) fprintf(stderr, "[on air] first down: \"%s\"\n", (was = popup_now.text).c_str());
            }
        }
        std::lock_guard lock{popup_mutex};
        popup = popup_now;
    }
    // The rails are up from the line to the end of the play; a bug's meters with them.
    static std::array<int, 4> gone{};
    for (size_t i = 0; i < 4; i++) {
        gone[i] = meter_next[i] >= 0.0f ? 0 : std::min(gone[i] + 1, 100);
        if (gone[i] == 0 || gone[i] > 3) meter_now[i] = meter_next[i];
        meter_next[i] = -1.0f;
    }
    if (meter_bad && meters_ok.exchange(false)) fprintf(stderr, "[on air] the turbo can't be read: the game's own meters stay\n");
    popup_now = {};
    big_now = false;
}

// gfx_ext.cpp, each sprite: 1 if On Air has taken its place. Groups 4-6 are the score's words, 0x702 its plate; the down and
// distance (1ST AND 30) shares group 0x701, 9 and the plate SP_ALL with the panel after a score, which stays: told apart as
// tall_view.cpp does, by the words' font (10j) and by whether the panel's own plates were drawn.
static int hides(uint8_t* rdram, int32_t node);

// The name under the player with the ball ("5-KINCHENS"): a line of text by him, in the same groups as the plates.
static bool ball_name(uint8_t* rdram, int32_t name) {
    if (MEM_B(0, name) != 0x1B) return false;
    const std::string t = words(rdram, name);
    size_t i = 0;
    while (i < t.size() && i < 3 && t[i] >= '0' && t[i] <= '9') i++;
    return i > 0 && i + 1 < t.size() && t[i] == '-' && ((t[i + 1] >= 'A' && t[i + 1] <= 'Z') || (t[i + 1] >= 'a' && t[i + 1] <= 'z'));
}

extern "C" int blitz_on_air_hides(uint8_t* rdram, int32_t node) {
    const int hide = hides(rdram, node);
    if (hide == 0) return 0;
    const int32_t obj = MEM_W(0x08, node), piece = obj != 0 ? MEM_W(0x0C, obj) : 0;
    if (piece == 0 || !ball_name(rdram, piece + 0x0E)) return hide;
    if (logging) {
        static uint32_t last = 0;
        if (last != (uint32_t)MEM_W(0x14, node)) fprintf(stderr, "[on air] a name in group %X\n", last = (uint32_t)MEM_W(0x14, node));
    }
    return 0;
}

static int hides(uint8_t* rdram, int32_t node) {
    if (node == 0) return 0;
    if (blitz_on_air_nudge() > 0.0f) {  // a player's numbered arrow goes with him, and the ball carrier's name
        const int32_t it = MEM_W(0x08, node), picture = it != 0 ? MEM_W(0x0C, it) : 0;
        float x, y;
        if (picture != 0 && (starts(rdram, picture + 0x0E, "ARROW_") || ball_name(rdram, picture + 0x0E)) && blitz_on_air_carry((get(rdram, it + 0x24) - 256.0f) / 256.0f, (get(rdram, it + 0x28) - 192.0f) / 192.0f, &x, &y)) {
            moved_obj = it;
            for (int i = 0; i < 4; i++) moved_from[i] = MEM_W(i < 2 ? 0x24 + 4 * i : 0x54 + 4 * (i - 2), it);
            put(rdram, it + 0x24, 256.0f + 256.0f * x);
            put(rdram, it + 0x28, 192.0f + 192.0f * std::min(y, 0.9f));
            return 0;
        }
    }
    if (!cover.load(std::memory_order_relaxed)) return 0;
    if ((uint32_t)rd(rdram, camera_callback) != gameplay_camera) return 0;
    const uint32_t group = (uint32_t)MEM_W(0x14, node);
    const int32_t obj = MEM_W(0x08, node);
    if (group == 0x702) plate_seen = frames.load();
    if (group == 0x7000) doors_seen = frames.load();
    {   // a player's kick: its meter (ACCURACY, or a punt's) has the bottom of the screen
        const int32_t piece = obj != 0 ? MEM_W(0x0C, obj) : 0;
        if (group == 0x32B || (piece != 0 && starts(rdram, piece + 0x0E, "K_"))) {
            if (obj != 0) raise(rdram, obj);
            if (logging) {
                static uint32_t last = 0;
                std::string n;
                for (int i = 0; piece != 0 && i < 15 && MEM_B(i, piece + 0x0E) > 32; i++) n += (char)MEM_B(i, piece + 0x0E);
                const uint32_t key = (uint32_t)std::hash<std::string>{}(n);
                if (key != last && frames.load() % 16 == 0) fprintf(stderr, "[on air] kick meter %s group %X at %.0f,%.0f\n", n.c_str(), group, get(rdram, obj + 0x24), get(rdram, obj + 0x28));
                last = key;
            }
        }
    }
    if (group == 0x702 || group == 4 || group == 5 || group == 6) {
        float x, y;
        const uint32_t xb = (uint32_t)MEM_W(0x24, obj), yb = (uint32_t)MEM_W(0x28, obj);
        std::memcpy(&x, &xb, 4);
        std::memcpy(&y, &yb, 4);
        if (logging) {
            static std::map<uint32_t, std::pair<int, int>> at;
            auto& a = at[group];
            if (std::abs(a.first - (int)x) > 60 || std::abs(a.second - (int)y) > 20) {
                a = {(int)x, (int)y};
                fprintf(stderr, "[on air] group %X at %.0f,%.0f\n", group, x, y);
            }
        }
        return x < 200.0f && y > 300.0f ? 1 : 0;
    }
    if (group == 0x708) return rail_sprite(rdram, obj);
    if (group == 0x810 && obj != 0) raise(rdram, obj);  // PLAYER 1 HAS BALL's box, at the first kickoff: its words are in 0x34
    if (group == 0x800 || group == 0x802 || group == 0x34) return popup_sprite(rdram, group, obj);
    if (group != 0x701 && group != 9) return 0;
    const int panel = cover_panel.load(std::memory_order_relaxed) ? 1 : 0, banner = cover_down.load(std::memory_order_relaxed) ? 1 : 0;
    const int32_t piece = MEM_W(0x0C, obj);
    if (piece == 0) return 0;
    const int32_t name = piece + 0x0E;
    if (group == 0x701) {
        if (starts(rdram, name, "SP_LOGO") || starts(rdram, name, "SP_QTR") || starts(rdram, name, "SP_CLOCK")) plates_now = true;
        return starts(rdram, name, "SP_ALL") && !plates_last && !plates_now ? banner : panel;
    }
    return starts(rdram, name + ((uint8_t)MEM_B(0, name) == 0x1B ? 1 : 0), "10J") ? banner : panel;
}
