// Team Select Bar (Settings → Rules → Team Select Bar, on by default; Modern, not Original 1999): a prompt bar along the
// bottom of team select, in the Settings hint row's look (a glyph, then caps), naming what the face buttons do there:
//
//   △ CHANGE UNIFORM      the Uniform Picker (uniform_picker.cpp; N64 C-left), shown while that rule is on
//   ○ RANDOM TEAM         N64 C-right: the choosing side's cursor jumps to a random other team, as a scroll there would
//                         (the QB re-dresses, the logo, list and bars redraw); ✕ still picks it
//   R1 CHANGE DIFFICULTY  N64 C-down, in a 1-player game against the CPU (Arcade, Tournament): a small popup for this
//                         team select's CPU skill. TEAM'S (the CPU team's own skill, the default), EVEN (the CPU plays at
//                         your team's skill) or a level 3-11. The bar then reads DIFFICULTY: EVEN (or TEAM'S, or 8).
//
// The glyphs are player 1's bindings for those N64 buttons (hints.cpp's tokens), so a remapped button shows as itself.
// The game's team select ignores the C buttons (tested 2026-12-06: C-right, C-down and C-up pressed there pick nothing;
// it confirms with its three game buttons, A, B and Z), so nothing of the game's is taken.
//
// How the difficulty reaches the game: each team record's +0x0C is its CPU skill (drone_base; the team store's `cpu`).
// The confirm copy (ovl_b 0x802F5360) puts this game's two teams at 0x802E9408 + side * 0x64, and every play the skill
// function (ovl_a 0x80324660) gives a human side level 5 and a CPU side its copy's +0x0C, then the game's catch-up moves
// them (0x802EA548[2]). The kickoff hook (ovl_a 0x80302F40, uniform_picker.cpp) writes the CPU side's copy +0x0C here, so
// the catch-up still works on top of the level chosen. It lasts for the games started from this team select: the next
// team select starts at TEAM'S again (blitz_opp_reset, the screen's entry). Not in Season (its weekly skill comes from its
// own table, adv_season.cpp, and its team select is only at a new season), so the item isn't shown there.
//
// The popup is its own UI context, which takes the controllers while it's up (the game sees no buttons; team select
// waits under it); the buttons still held when it closes are kept from the game until they're let go, so the ✕ that
// chose doesn't pick a team too.
#if BLITZ_MODERN
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "recomp.h"
#include "recompui/recompui.h"
#include "recompui/config.h"
#include "librecomp/game.hpp"
#include "core/ui_context.h"
#include "elements/ui_element.h"
#include "elements/ui_label.h"
#include "elements/ui_button.h"
#include "elements/ui_modal.h"  // build_hint_row, hint_input_info
#include "ultramodern/ultramodern.hpp"
#include "blitz_savestate.h"
#include "team_store.h"
#include "../main/ui_kit.h"

extern "C" {
    void func_80256580(uint8_t* rdram, recomp_context* ctx);        // a side's QB model: (side, team, set)
    void ovl_b_func_802FA080(uint8_t* rdram, recomp_context* ctx);  // a side's list, logo, ratings, QB record
    void func_8027BF6C(uint8_t* rdram, recomp_context* ctx);        // a sound (the list's move click)
    int blitz_opp_choosing_side();                                  // opponent_select.cpp
    int blitz_opp_choosing_port();
#if BLITZ_ENGINE_ORIGINAL
    void blitz_v32_jumped(int32_t side, int32_t team);              // engine32.cpp: the A-Z list's cursor
    int32_t blitz_v32_count();                                      //   and its teams (a league pak's fewer)
#endif
}

namespace blitz {
    bool original_game();                                   // adv_mode.cpp: Original 1999
    bool get_input(int controller_num, uint16_t* buttons, float* x, float* y);  // dev_input.cpp
    void post_status(const std::string& msg);               // notices.cpp: a toast
    bool uniform_picker_on();                               // uniform_picker.cpp
    std::string hint_token_glyph(const std::string& token, bool& glyph, bool& small);  // hints.cpp
    uint8_t* monitor_rdram();                               // dev_monitor.cpp
}

namespace {
    using Clock = std::chrono::steady_clock;
    int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(); }
    gpr guest(uint32_t a) { return (gpr)(int32_t)a; }

    constexpr uint16_t C_RIGHT = 0x0001, C_DOWN = 0x0004;
    constexpr uint32_t busy = 0x8033BAB0;          // set while team select re-dresses a model
    constexpr uint32_t chosen = 0x802EA434;        // [side] team, -1 while that side is still choosing
    constexpr uint32_t humans = 0x802EA418;        // a bit per port with a human (0-1 left team, 2-3 right)
    constexpr uint32_t phase = 0x802EA420;         // 7 the attract demo
    constexpr uint32_t game_mode = 0x8028B998;     // 0 Arcade, 1 Tournament, 2 Season, 3 Play Editor
    constexpr uint32_t slot_of_pad = 0x8002AD94;   // [controller] the player slot it sits in
    constexpr uint32_t copy_record = 0x802E9408;   // [side * 0x64] this game's copy of the team record; +0x0C drone_base
    constexpr uint32_t level = 0x802EA548;         // [2] each side's drone level, set every play
    // Only Modern on the original game: team+ reads its drone_base elsewhere (blitz2000.toml's note at the skill hook).
    constexpr bool difficulty_built = BLITZ_ENGINE_ORIGINAL != 0;

    enum Mode : int32_t { Teams = 0, Even = 1, Level = 2 };

    // Kept in save states: the choice, and the game it was put into.
    struct State {
        int32_t mode = Teams;
        int32_t level = 7;       // Level's 3..11
        int32_t picked = 0;      // the player chose in the popup this team select (the bar says what)
        int32_t game_cpu = -1;   // the CPU side of the game started (kickoff), -1 none
        int32_t game_level = -1; // the CPU side's base level written there (-1 the team's own, untouched)
        int32_t game_team_skill = -1;  // the CPU team's own, for the log
    } st;
    [[maybe_unused]] const bool registered = blitz::savestate_register_pod("team_select_bar", &st);

    // Game thread -> UI thread.
    std::atomic<int64_t> listening_ms{0};  // the selection loop's last frame with the bar on
    std::atomic<int> cpu_side{-1};          // a 1-player game against the CPU (Arcade, Tournament): the CPU's side
    std::atomic<bool> season{false};
    std::atomic<int> cursor[2] = {-1, -1};  // each side's list cursor (a team), while it chooses
    std::atomic<int> popup_request{-1};     // C-down: the controller that asked
    std::atomic<bool> popup_up{false};
    std::atomic<uint16_t> latch[4] = {0, 0, 0, 0};  // held when the popup closed: kept from the game until let go

    uint16_t held[2] = {0, 0};
    int pending_random[2] = {-1, -1};  // a jump waiting for the other side's re-dress to finish

    bool setting() {
        try {
            return std::get<bool>(recompui::config::get_config("rules").get_option_value("team_select_bar"));
        }
        catch (...) {
            return true;
        }
    }

    // The controller in a player slot (as uniform_picker.cpp: the loop names a slot, not a controller).
    int pad_in_slot(uint8_t* rdram, int slot) {
        for (int c = 0; c < 4; c++) {
            if (MEM_W(0, guest(slot_of_pad + 4 * (uint32_t)c)) == slot) return c;
        }
        return -1;
    }

    // The teams the list cycles through: the A-Z list's on Modern (32, or a league pak's fewer).
    int list_count(uint8_t* rdram) {
#if BLITZ_ENGINE_ORIGINAL
        (void)rdram;
        return std::clamp<int>(blitz_v32_count(), 2, 32);
#elif BLITZ_TEAMPLUS
        int n = (uint8_t)MEM_B(0, guest(0x800248FC));
        return n >= 2 && n <= 64 ? n : 31;
#else
        (void)rdram;
        return 31;
#endif
    }

    std::mt19937& rng() {
        static std::mt19937 r{std::random_device{}()};
        return r;
    }

    // A random team for this side's list: not the one it's on, nor (when there are others) the other side's pick.
    int random_team(uint8_t* rdram, int side, int current) {
        int n = list_count(rdram);
        int other = MEM_W(0, guest(chosen + 4 * (uint32_t)(1 - side)));
        std::vector<int> fits;
        for (int t = 0; t < n; t++) {
            if (t == current % n) continue;
            if (t == other && n > 2) continue;
            fits.push_back(t);
        }
        if (fits.empty()) return -1;
        return fits[std::uniform_int_distribution<size_t>(0, fits.size() - 1)(rng())];
    }

    // The cursor moves to `team` as the game's own move does (ovl_b 0x802F9B74 on): the list's click, the side's QB model
    // in the team's home set (the busy flag set around it), then the redraw (list, logo, ratings, the model's record).
    void jump(uint8_t* rdram, recomp_context* ctx, int side, int team) {
        recomp_context saved = *ctx;
        // The click: func_8027BF6C(0x802BE4A0, 0x57, 0xFF, 0x7F) with s4 as its fifth (stack) argument, as the loop calls it.
        MEM_W(0x10, ctx->r29) = (int32_t)ctx->r20;
        ctx->r4 = (int32_t)0x802BE4A0;
        ctx->r5 = 0x57;
        ctx->r6 = 0xFF;
        ctx->r7 = 0x7F;
        func_8027BF6C(rdram, ctx);
        ctx->r4 = side;
        ctx->r5 = team;
        ctx->r6 = 0;
        MEM_W(0, guest(busy)) = 1;
        func_80256580(rdram, ctx);
        MEM_W(0, guest(busy)) = 0;
        ctx->r4 = team;
        ctx->r5 = side;
        ctx->r6 = 1;
        ovl_b_func_802FA080(rdram, ctx);
        *ctx = saved;
        ctx->r22 = team;  // the loop's cursor (s6)
#if BLITZ_ENGINE_ORIGINAL
        blitz_v32_jumped(side, team);  // the next up / down steps on from here in A-Z order
#endif
    }

    const char* side_name(int s) { return s == 0 ? "left" : "right"; }
}

namespace blitz {
    // Team select starts (opponent_select.cpp's blitz_opp_reset, the screen's entry): TEAM'S again.
    void tsbar_reset() {
        st = State{};
        held[0] = held[1] = 0;
        pending_random[0] = pending_random[1] = -1;
        cursor[0] = cursor[1] = -1;
        popup_request = -1;
    }

    // Each frame of a side's selection loop (uniform_picker.cpp, ovl_b 0x802F9A10): r21 the side, r23 its player slot,
    // r22 the cursor. Before the uniform picker reads the cursor, so a jump is the team it sees.
    void tsbar_frame(uint8_t* rdram, recomp_context* ctx) {
        int side = (int32_t)ctx->r21;
        if (side < 0 || side > 1 || !setting()) return;
        listening_ms = now_ms();
        int mode = MEM_W(0, guest(game_mode));
        season = mode == 2;
        uint32_t h = (uint32_t)MEM_W(0, guest(humans)) & 0xF;
        bool left = (h & 3) != 0, right = (h & 0xC) != 0;
        bool vs_cpu = left != right && (mode == 0 || mode == 1) && MEM_W(0, guest(phase)) != 7;
        cpu_side = vs_cpu ? (left ? 1 : 0) : -1;
        int opp = blitz_opp_choosing_side();
        bool choosing = MEM_W(0, guest(chosen + 4 * (uint32_t)side)) == -1 || side == opp;
        int team = (int32_t)ctx->r22;
        if (!choosing) {
            cursor[side] = -1;
            pending_random[side] = -1;
            return;
        }
        if (team >= 0) cursor[side] = team;
        int port = side == opp ? blitz_opp_choosing_port() : (int32_t)ctx->r23;
        if (port < 0 || port > 3) return;
        int pad = pad_in_slot(rdram, port);
        uint16_t b = 0;
        float x = 0, y = 0;
        if (pad < 0 || pad > 3 || !blitz::get_input(pad, &b, &x, &y)) return;
        bool random_press = (b & C_RIGHT) && !(held[side] & C_RIGHT);
        bool difficulty_press = (b & C_DOWN) && !(held[side] & C_DOWN);
        held[side] = b;

        if (random_press && team >= 0) pending_random[side] = random_team(rdram, side, team);
        if (pending_random[side] >= 0 && MEM_W(0, guest(busy)) == 0) {  // not over a re-dress still under way
            int to = pending_random[side];
            pending_random[side] = -1;
            jump(rdram, ctx, side, to);
            fprintf(stderr, "[tsbar] random team: %s side %d -> %d (%s)\n", side_name(side), team, to,
                    blitz::teamdata::live::list_name(rdram, to).c_str());
        }
        if (difficulty_press && difficulty_built && vs_cpu && !popup_up.load()) {
            popup_request = pad;
            fprintf(stderr, "[tsbar] difficulty: asked (pad %d)\n", pad + 1);
        }
    }

    // ovl_a 0x80302F40 (uniform_picker.cpp's kickoff hook): the CPU side's base level into this game's copy of its team.
    void tsbar_kickoff(uint8_t* rdram, int32_t team0, int32_t team1) {
        st.game_cpu = -1;
        st.game_level = -1;
        if (!difficulty_built || blitz::original_game() || !setting() || MEM_W(0, guest(phase)) == 7) return;
        int mode = MEM_W(0, guest(game_mode));
        uint32_t h = (uint32_t)MEM_W(0, guest(humans)) & 0xF;
        bool left = (h & 3) != 0, right = (h & 0xC) != 0;
        if (left == right || (mode != 0 && mode != 1)) return;
        int cpu = left ? 1 : 0;
        int team[2] = {team0, team1};
        uint32_t at = copy_record + 0x64 * (uint32_t)cpu + 0x0C;
        int own = MEM_W(0, guest(at));
        st.game_cpu = cpu;
        st.game_team_skill = own;
        int want = -1;
        if (st.mode == Even && team[1 - cpu] >= 0) want = blitz::teamdata::live::cpu_skill(rdram, team[1 - cpu]);
        else if (st.mode == Level) want = st.level;
        if (want >= 0) {
            want = std::clamp(want, 0, 11);
            MEM_W(0, guest(at)) = want;
            st.game_level = want;
        }
        fprintf(stderr, "[tsbar] kickoff: CPU is the %s side, base level %d (%s; the team's own %d, yours %d)\n", side_name(cpu),
                want >= 0 ? want : own, st.mode == Even ? "Even" : st.mode == Level ? "Level" : "Team's", own,
                team[1 - cpu] >= 0 ? blitz::teamdata::live::cpu_skill(rdram, team[1 - cpu]) : -1);
    }

    // The skill function's exit, every play (autopilot.cpp's blitz_autopilot_skill): the levels the game set, logged when
    // they change in a game started with a CPU side.
    void tsbar_skill_exit(uint8_t* rdram) {
        if (st.game_cpu < 0) return;
        static uint32_t last = 0xFFFFFFFF;
        int l = MEM_W(0, guest(level)), r = MEM_W(4, guest(level));
        uint32_t key = (uint32_t)(st.game_cpu & 1) << 16 | (uint32_t)(l & 0xFF) << 8 | (uint32_t)(r & 0xFF);
        if (key == last) return;
        last = key;
        fprintf(stderr, "[tsbar] play: CPU (%s) level %d, player %d (difficulty %s, base %d; the team's own %d)\n",
                side_name(st.game_cpu), st.game_cpu ? r : l, st.game_cpu ? l : r,
                st.game_level < 0 ? "Team's" : st.mode == Even ? "Even" : "Level",
                st.game_level >= 0 ? st.game_level : st.game_team_skill, st.game_team_skill);
    }

    // Game thread (dev_input.cpp's get_input): the buttons that closed the popup stay its own until they're let go.
    void tsbar_input_filter(int port, uint16_t* buttons) {
        if (port < 0 || port > 3) return;
        uint16_t m = latch[port].load();
        if (m == 0) return;
        uint16_t still = *buttons & m;
        *buttons &= (uint16_t)~m;
        latch[port] = still;
    }
}

// ---- The bar and the popup (main thread) -------------------------------------------------------------------------------

namespace {
    // A side's team skill now: its pick, else the team its cursor is on; -1 not known yet.
    int skill_of_side(uint8_t* rdram, int side) {
        if (side < 0 || side > 1 || rdram == nullptr) return -1;
        int t = MEM_W(0, guest(chosen + 4 * (uint32_t)side));
        if (t < 0) t = cursor[side].load();
        if (t < 0 || t >= 32) return -1;
        return blitz::teamdata::live::cpu_skill(rdram, t);
    }

    std::string mode_word() {
        if (st.mode == Even) return "Even";
        if (st.mode == Level) return std::to_string(st.level);
        return "Team's";
    }

    bool listening() { return now_ms() - listening_ms.load() < 400; }

    std::string upper(std::string s) {
        for (char& c : s) c = (char)std::toupper((unsigned char)c);
        return s;
    }

    // ---- the bar ----
    struct Bar {
        recompui::ContextId context = recompui::ContextId::null();
        recompui::Element* strip = nullptr;
        recompui::Element* row = nullptr;
        bool shown = false;
        std::string key;  // what's drawn (items, labels, glyphs)
    } bar;

    void build_bar() {
        using namespace recompui;
        blitz::ui::load();
        bar.context = create_context();
        bar.context.open();
        bar.context.set_captures_input(false);
        bar.context.set_captures_mouse(false);
        Element* root = bar.context.create_element<Element>(bar.context.get_root_element());
        root->set_position(Position::Absolute);
        root->set_top(0);
        root->set_left(0);
        root->set_right(0);
        root->set_bottom(0);
        root->set_background_color(theme::color::Transparent);
        root->set_pointer_events(PointerEvents::None);
        // A dark strip along the bottom edge (team select's free band, under the QB's name and the ratings), the flame
        // rule on top, the items centred in it as Settings' hint row has them.
        bar.strip = bar.context.create_element<Element>(root);
        bar.strip->set_position(Position::Absolute);
        bar.strip->set_left(0);
        bar.strip->set_right(0);
        bar.strip->set_bottom(0);
        bar.strip->set_height(64.0f);
        bar.strip->set_background_color(Color{4, 10, 26, 200});
        bar.strip->set_pointer_events(PointerEvents::None);
        Element* rule = bar.context.create_element<Element>(bar.strip, 0, "div", false);
        rule->set_position(Position::Absolute);
        rule->set_left(0);
        rule->set_right(0);
        rule->set_top(0);
        rule->set_height(3.0f);
        blitz::ui::stretch(bar.context, rule, "rule_flame");
        bar.row = bar.context.create_element<Element>(bar.strip);
        bar.row->set_position(Position::Absolute);
        bar.row->set_left(0);
        bar.row->set_right(0);
        bar.row->set_top(3.0f);
        bar.row->set_bottom(0);
        bar.row->set_display(Display::Flex);
        bar.row->set_flex_direction(FlexDirection::Row);
        bar.row->set_justify_content(JustifyContent::Center);
        bar.row->set_align_items(AlignItems::Center);
        bar.row->set_gap(45.0f);
        bar.context.close();
    }

    struct Item { std::string token, label; };

    // One item as build_hint_row draws it: the glyph (PromptFont; shoulders a size up), then the caps label. A button
    // with no glyph (unbound, or a key PromptFont lacks) shows its name in words.
    void add_item(recompui::Element* row, const Item& it) {
        using namespace recompui;
        bool glyph = false, small = false;
        std::string g = blitz::hint_token_glyph(it.token, glyph, small);
        Element* wrap = bar.context.create_element<Element>(row, 0, "span", false);
        wrap->set_display(Display::Flex);
        wrap->set_flex_direction(FlexDirection::Row);
        wrap->set_align_items(AlignItems::Center);
        wrap->set_gap(12.0f);
        wrap->set_color(theme::color::Text);
        Label* gl = bar.context.create_element<Label>(wrap, glyph ? g : upper(g), theme::Typography::LabelSM);
        if (glyph) {
            gl->set_font_family("promptfont");
            gl->set_font_style(FontStyle::Normal);
            gl->set_font_weight(400);
            gl->set_font_size(small ? 60.0f : 48.0f);
            gl->set_letter_spacing(0.0f);
        }
        else {
            gl->set_font_size(26.0f);
            gl->set_color(Color{143, 239, 245, 255});
        }
        Label* l = bar.context.create_element<Label>(wrap, upper(it.label), theme::Typography::LabelSM);
        l->set_font_size(28.0f);
        l->set_white_space(WhiteSpace::Nowrap);
    }

    std::vector<Item> bar_items() {
        std::vector<Item> out;
        if (blitz::uniform_picker_on()) out.push_back({"CLEFT", "Change Uniform"});
        out.push_back({"CRIGHT", "Random Team"});
        if (difficulty_built && cpu_side.load() >= 0 && !season.load()) {
            out.push_back({"CDOWN", st.picked ? "Difficulty: " + mode_word() : std::string("Change Difficulty")});
        }
        return out;
    }

    void bar_update() {
        bool want = setting() && listening() && ultramodern::is_game_started() && !blitz::original_game() &&
                    !recompui::is_context_capturing_input() && !blitz::ui::touch_only();
        if (want) {
            if (bar.context == recompui::ContextId::null()) build_bar();
            std::vector<Item> items = bar_items();
            auto [device, profile] = recompui::hint_input_info();
            std::string key = std::to_string((int)device) + "/" + std::to_string(profile);
            for (const Item& it : items) key += "|" + it.token + ":" + it.label;
            if (key != bar.key) {
                bar.key = key;
                bar.context.open();
                bar.row->clear_children();
                for (const Item& it : items) add_item(bar.row, it);
                bar.context.close();
            }
        }
        if (want == bar.shown) return;
        bar.shown = want;
        if (want) recompui::show_context(bar.context, "");
        else recompui::hide_context(bar.context);
    }

    // ---- the popup ----
    struct Choice {
        int mode, level;
        recompui::Button* button;
    };
    struct Popup {
        recompui::ContextId context = recompui::ContextId::null();
        recompui::Element* body = nullptr;
        recompui::Label* title = nullptr;
        std::vector<Choice> choices;
        bool shown = false;
        int pad = 0;
    } pp;

    void popup_close(bool chose);

    class Root : public recompui::Element {
    protected:
        std::string_view get_type_name() override { return "TeamSelectBarRoot"; }
        void process_event(const recompui::Event& e) override {
            if (e.type == recompui::EventType::MenuAction &&
                std::get<recompui::EventMenuAction>(e.variant).action == recompui::MenuAction::Back) {
                popup_close(false);
            }
        }
    public:
        Root(recompui::ResourceId rid, recompui::Element* parent)
            : Element(rid, parent, recompui::Events(recompui::EventType::MenuAction), "div", false) {}
    };

    class Hints : public recompui::Element {
        recompinput::InputDevice shown_device = recompinput::InputDevice::COUNT;
        int shown_profile = -2;
    protected:
        std::string_view get_type_name() override { return "TeamSelectBarHints"; }
        void process_event(const recompui::Event& e) override {
            if (e.type != recompui::EventType::Update) return;
            auto [device, profile] = recompui::hint_input_info();
            if (device != shown_device || profile != shown_profile) {
                shown_device = device;
                shown_profile = profile;
                recompui::build_hint_row(recompui::get_current_context(), this, {
                    {{recompui::MenuAction::Accept}, "Choose"},
                    {{recompui::MenuAction::Back}, "Back"},
                }, device, profile);
            }
            queue_update();
        }
    public:
        Hints(recompui::ResourceId rid, recompui::Element* parent)
            : Element(rid, parent, recompui::Events(recompui::EventType::Update), "div", false) {
            using namespace recompui;
            set_position(Position::Absolute);
            set_left(0);
            set_right(0);
            set_bottom(0);
            set_height(64.0f);
            set_display(Display::Flex);
            set_justify_content(JustifyContent::Center);
            set_align_items(AlignItems::Center);
            set_gap(45.0f);
            queue_update();
        }
    };

    // Season's pre-game screen's look (season_pregame.cpp): navy cards, a yellow rim on the one in force.
    void mark_chosen(recompui::Button* b, bool on) {
        b->set_background_color(on ? recompui::Color{58, 50, 8, 235} : recompui::Color{7, 15, 34, 235});
        b->set_border_color(on ? recompui::Color{246, 212, 0, 255} : recompui::Color{143, 239, 245, 70});
    }

    void build_popup() {
        using namespace recompui;
        blitz::ui::load();
        pp.context = create_context();
        pp.context.open();
        Element* root = pp.context.create_element<Root>(pp.context.get_root_element());
        root->set_position(Position::Absolute);
        root->set_top(0);
        root->set_left(0);
        root->set_right(0);
        root->set_bottom(0);
        root->set_display(Display::Flex);
        root->set_align_items(AlignItems::Center);
        root->set_justify_content(JustifyContent::Center);
        root->set_background_color(Color{4, 10, 26, 150});
        root->set_padding_bottom(64.0f);
        Element* card = pp.context.create_element<Element>(root);
        card->set_position(Position::Relative);
        card->set_width(blitz::ui::px(560));
        card->set_max_width(96.0f, Unit::Percent);
        card->set_display(Display::Flex);
        card->set_flex_direction(FlexDirection::Column);
        blitz::ui::PanelOptions o;
        o.corners = true;
        Element* content = blitz::ui::panel(pp.context, card, o);
        content->set_display(Display::Flex);
        content->set_flex_direction(FlexDirection::Column);
        content->set_gap(blitz::ui::px(10));
        content->set_padding(blitz::ui::px(18));
        content->set_as_navigation_container(NavigationType::Vertical);
        Label* eyebrow = pp.context.create_element<Label>(content, "TEAM SELECT · THIS GAME", theme::Typography::LabelXS);
        eyebrow->set_color(Color{143, 239, 245, 255});
        pp.title = pp.context.create_element<Label>(content, "CPU DIFFICULTY", theme::Typography::Header2);
        pp.title->set_color(theme::color::SecondaryL);
        Element* rule = pp.context.create_element<Element>(content, 0, "div", false);
        rule->set_height(blitz::ui::px(4));
        rule->set_flex_shrink(0);
        rule->set_position(Position::Relative);
        blitz::ui::stretch(pp.context, rule, "rule_flame");
        pp.body = pp.context.create_element<Element>(content);
        pp.body->set_display(Display::Flex);
        pp.body->set_flex_direction(FlexDirection::Column);
        pp.body->set_gap(blitz::ui::px(10));
        pp.body->set_as_navigation_container(NavigationType::GridCol);
        pp.context.create_element<Hints>(root);
        pp.context.close();
    }

    recompui::Element* grid_row(recompui::Element* parent) {
        using namespace recompui;
        Element* row = pp.context.create_element<Element>(parent);
        row->set_display(Display::Flex);
        row->set_flex_direction(FlexDirection::Row);
        row->set_flex_wrap(FlexWrap::Wrap);
        row->set_gap(blitz::ui::px(8));
        row->set_as_navigation_container(NavigationType::GridRow);
        return row;
    }

    void choose(int mode, int lvl) {
        st.mode = mode;
        if (mode == Level) st.level = lvl;
        st.picked = 1;
        popup_close(true);
    }

    // The page, with the context open: the values as they are now.
    void build_page(uint8_t* rdram) {
        using namespace recompui;
        pp.choices.clear();
        pp.body->clear_children();
        int cpu = cpu_side.load();
        int theirs = skill_of_side(rdram, cpu), yours = skill_of_side(rdram, 1 - cpu);
        Element* modes = grid_row(pp.body);
        auto card_button = [&](Element* row, const std::string& text, int mode, int lvl, float min_w) {
            Button* b = pp.context.create_element<Button>(row, text, ButtonStyle::Secondary, ButtonSize::Card);
            b->hide_focus_ring();
            b->set_min_width(blitz::ui::px(min_w));
            b->add_pressed_callback([mode, lvl] { choose(mode, lvl); });
            pp.choices.push_back({mode, lvl, b});
            return b;
        };
        card_button(modes, theirs >= 0 ? "TEAM'S · " + std::to_string(theirs) : std::string("TEAM'S"), Teams, 0, 200);
        card_button(modes, yours >= 0 ? "EVEN · " + std::to_string(yours) : std::string("EVEN"), Even, 0, 200);
        Label* or_level = pp.context.create_element<Label>(pp.body, "OR A LEVEL (3 EASIEST, 11 HARDEST)", theme::Typography::LabelSM);
        or_level->set_color(Color{143, 239, 245, 255});
        or_level->set_letter_spacing(blitz::ui::px(1.0f));
        Element* levels = grid_row(pp.body);
        for (int n = 3; n <= 11; n++) card_button(levels, std::to_string(n), Level, n, 40);
        std::string note = "TEAM'S: the CPU team plays at its own skill";
        note += theirs >= 0 ? " (" + std::to_string(theirs) + "), the game's default. " : ", the game's default. ";
        note += "EVEN: at your team's skill";
        note += yours >= 0 ? " (" + std::to_string(yours) + "), " : ", ";
        note += "for a fair fight. For the games from this team select; the game's catch-up still plays on top.";
        Label* l = pp.context.create_element<Label>(pp.body, note, theme::Typography::Body);
        l->set_white_space(WhiteSpace::Normal);
        l->set_color(Color{184, 196, 218, 255});
        Button* focus = nullptr;
        for (const Choice& c : pp.choices) {
            bool on = c.mode == st.mode && (c.mode != Level || c.level == st.level);
            mark_chosen(c.button, on);
            if (on && focus == nullptr) focus = c.button;
        }
        if (focus == nullptr) focus = pp.choices.front().button;
        pp.context.set_autofocus_element(focus);
        focus->focus();
    }

    void popup_open(int pad) {
        uint8_t* rdram = blitz::monitor_rdram();
        if (pp.context == recompui::ContextId::null()) build_popup();
        pp.pad = pad;
        pp.context.open();
        build_page(rdram);
        pp.context.close();
        recompui::show_context(pp.context, "");
        pp.shown = true;
        popup_up = true;
        fprintf(stderr, "[tsbar] difficulty: open (now %s)\n", mode_word().c_str());
    }

    void popup_close(bool chose) {
        if (!pp.shown) return;
        recompui::hide_context(pp.context);
        pp.shown = false;
        popup_up = false;
        for (auto& l : latch) l = 0xFFFF;  // whatever's held as it closes stays the popup's
        if (chose) {
            std::string what = st.mode == Level ? "Level " + std::to_string(st.level) : mode_word();
            blitz::post_status("CPU Difficulty: " + what);
            fprintf(stderr, "[tsbar] difficulty: %s\n", what.c_str());
        }
        else fprintf(stderr, "[tsbar] difficulty: closed (still %s)\n", mode_word().c_str());
    }
}

namespace blitz {
    // The bar's height while it's up (toast.cpp lifts its cards above it), else 0.
    float team_select_bar_height() { return bar.shown ? 64.0f : 0.0f; }

    // Main thread, with the other screens' updates (main.cpp).
    void team_select_bar_update() {
        bar_update();
        if (pp.shown) {
            // Team select went (or the rule went off): the popup with it.
            if (!listening() || !setting()) popup_close(false);
            return;
        }
        int pad = popup_request.exchange(-1);
        if (pad >= 0 && listening() && cpu_side.load() >= 0 && !recompui::is_context_capturing_input() && !recompui::is_prompt_open()) {
            popup_open(pad);
        }
    }

    // Touch controls (touch_controls.cpp): which of RANDOM (1) and DIFFICULTY (2) show at team select now.
    int team_select_bar_touch_items() {
        if (!setting() || !listening() || blitz::original_game()) return 0;
        int m = 1;
        if (difficulty_built && cpu_side.load() >= 0 && !season.load()) m |= 2;
        return m;
    }
}
#else
#include <cstdint>
#include "recomp.h"
namespace blitz {
    void tsbar_reset() {}
    void tsbar_frame(uint8_t*, recomp_context*) {}
    void tsbar_kickoff(uint8_t*, int32_t, int32_t) {}
    void tsbar_skill_exit(uint8_t*) {}
    void tsbar_input_filter(int, uint16_t*) {}
    float team_select_bar_height() { return 0.0f; }
    void team_select_bar_update() {}
    int team_select_bar_touch_items() { return 0; }
}
#endif
