// Creator Mode's bar on a controller (docs/RECORDER.md "The bar"; the team, 2026-12-30), where there's no touch screen for the
// phone's pill: a PS5, a Mac, a PC.
//
// The hotkey + × held 2 s (recorder::hold) turns Creator Mode on: the bar comes up with its shortcuts for a few seconds, then
// just a dot and "Ready". Nothing is recorded yet. Held again it's off, a clip being recorded saved first. While it's on, or a
// clip is being recorded however it was started:
//   R3 held     the shortcuts: D-pad up Record, then Pause and Resume; down Stop and Save; left Throw Away (pressed twice);
//               right the timer hidden or shown (the red dot stays)
//   hotkey held, the right stick flicked: the bar goes to the next spot that way (the corners, and the middle of the top and
//               bottom); where it's left is kept (<app folder>/recorder_bar.txt)
// While it's off R3 is only the game's. The game gets no D-pad and no right stick while R3 is held (controllers.cpp
// read_controller). With R3 as the hotkey (Settings → Controls → Hotkey) it's L3 here instead.
// The bar is UI, so it's never in the clip. Main thread (main.cpp update_gfx).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>

#include "blitz_media.h"
#include "blitz_platform.h"
#include "core/ui_context.h"
#include "elements/ui_element.h"
#include "elements/ui_label.h"
#include "recompinput/promptfont.h"
#include "recompui/recompui.h"
#include "recorder.h"
#include "ui_kit.h"
#include "ultramodern/ultramodern.hpp"
#include "util/file.h"

namespace blitz {
    // controllers.cpp: the bar's stick held on some pad; the D-pad of it (1 up, 2 down, 4 left, 8 right).
    bool recorder_stick(unsigned& dpad);
    bool recorder_move_stick(float& x, float& y);  // the hotkey held on some pad: its right stick
    const char* recorder_stick_name();  // "R3", or "L3" when R3 is the hotkey
    void post_status(const std::string& msg);
    bool replay_is_open();
}

extern "C" const char* blitz_hotkey_name(void);  // controllers.cpp

namespace {
    using Clock = std::chrono::steady_clock;
    using recompui::Color;
    using recompui::Display;
    using recompui::Element;
    using recompui::Label;
    namespace theme = recompui::theme;

    constexpr int hold_ms = 250;     // the stick held this long before it's meant (it clicks in by accident while playing)
    constexpr int confirm_ms = 3000;  // Throw Away's second press
    constexpr int intro_ms = 5000;    // the shortcuts shown this long as Creator Mode comes on

    recompui::ContextId context = recompui::ContextId::null();
    Element* root = nullptr;
    Element* bar = nullptr;
    Element* dot = nullptr;
    Label* clock_label = nullptr;
    Element* keys = nullptr;
    Label* up_label = nullptr;
    Label* left_label = nullptr;
    Label* right_label = nullptr;
    Element* stop_row = nullptr;
    Element* throw_row = nullptr;
    Element* hide_row = nullptr;
    Label* hold_label = nullptr;
    Label* move_label = nullptr;
    bool up = false;

    std::atomic<bool> turned_on{false};  // the hotkey + × (recorder::hold)
    std::atomic<bool> live{false};       // turned on, or a clip's being recorded: R3 is the bar's
    Clock::time_point intro_until{};
    bool stick_home = true;              // the right stick has been back in the middle since the last flick

    float at_x = 1.0f, at_y = 0.0f;  // 0 to 1 across the room there is: 0, 0.5 or 1, and 0 or 1; the top right
    bool timer_hidden = false;
    bool place_loaded = false, place_changed = false;
    Clock::time_point held_since{}, throw_since{};
    bool was_held = false;
    unsigned dpad_before = 0;
    std::string shown_text;  // what's drawn, so the page is only touched when it changes
    float drawn_x = -1, drawn_y = -1;

    std::filesystem::path place_file() { return recompui::file::get_app_folder_path() / "recorder_bar.txt"; }

    void load_place() {
        if (place_loaded) return;
        place_loaded = true;
        std::ifstream in(place_file());
        float x, y;
        int hidden;
        if (in >> x >> y >> hidden) {
            at_x = std::round(std::clamp(x, 0.0f, 1.0f) * 2) / 2;
            at_y = std::round(std::clamp(y, 0.0f, 1.0f));
            timer_hidden = hidden != 0;
        }
    }

    void save_place() {
        place_changed = false;
        std::ofstream(place_file()) << at_x << " " << at_y << " " << (timer_hidden ? 1 : 0) << "\n";
    }

    Element* key_row(const char* glyph, const char* text, Label** out) {
        Element* row = context.create_element<Element>(keys);
        row->set_display(Display::Flex);
        row->set_flex_direction(recompui::FlexDirection::Row);
        row->set_align_items(recompui::AlignItems::Center);
        row->set_gap(blitz::ui::px(8));
        Label* g = context.create_element<Label>(row, glyph, theme::Typography::Body);
        g->set_font_family("promptfont");
        g->set_font_style(recompui::FontStyle::Normal);
        g->set_font_weight(400);
        g->set_font_size(blitz::ui::px(30));
        g->set_color(Color{255, 255, 255, 255});
        Label* t = context.create_element<Label>(row, text, theme::Typography::LabelMD);
        t->set_color(Color{242, 242, 242, 255});
        t->set_white_space(recompui::WhiteSpace::Nowrap);
        if (out != nullptr) *out = t;
        return row;
    }

    void build() {
        using namespace recompui;
        context = create_context();
        context.open();
        context.set_captures_input(false);
        context.set_captures_mouse(false);
        root = context.create_element<Element>(context.get_root_element());
        root->set_position(Position::Absolute);
        root->set_inset(0);
        root->set_background_color(theme::color::Transparent);
        root->set_pointer_events(PointerEvents::None);
        bar = context.create_element<Element>(root);
        bar->set_position(Position::Absolute);
        bar->set_pointer_events(PointerEvents::None);
        bar->set_background_color(Color{7, 18, 49, 225});
        bar->set_border_radius(blitz::ui::px(8));
        bar->set_border_width(blitz::ui::px(1));
        bar->set_border_color(Color{143, 239, 245, 90});
        bar->set_padding(blitz::ui::px(14));
        bar->set_display(Display::Flex);
        bar->set_flex_direction(FlexDirection::Column);
        bar->set_gap(blitz::ui::px(7));

        Element* top = context.create_element<Element>(bar);
        top->set_display(Display::Flex);
        top->set_flex_direction(FlexDirection::Row);
        top->set_align_items(AlignItems::Center);
        top->set_gap(blitz::ui::px(8));
        dot = context.create_element<Element>(top);
        dot->set_width(blitz::ui::px(13));
        dot->set_height(blitz::ui::px(13));
        dot->set_border_radius(blitz::ui::px(7));
        clock_label = context.create_element<Label>(top, "", theme::Typography::LabelLG);
        clock_label->set_color(Color{255, 255, 255, 255});
        clock_label->set_white_space(WhiteSpace::Nowrap);

        keys = context.create_element<Element>(bar);
        keys->set_display(Display::Flex);
        keys->set_flex_direction(FlexDirection::Column);
        keys->set_gap(blitz::ui::px(5));
        hold_label = context.create_element<Label>(keys, "", theme::Typography::LabelSM);
        hold_label->set_color(Color{143, 239, 245, 255});
        hold_label->set_white_space(WhiteSpace::Nowrap);
        key_row(PF_DPAD_UP, "Record", &up_label);
        stop_row = key_row(PF_DPAD_DOWN, "Stop and Save", nullptr);
        throw_row = key_row(PF_DPAD_LEFT, "Throw Away", &left_label);
        hide_row = key_row(PF_DPAD_RIGHT, "Hide Timer", &right_label);
        move_label = context.create_element<Label>(keys, "", theme::Typography::LabelSM);
        move_label->set_color(Color{143, 239, 245, 255});
        move_label->set_white_space(WhiteSpace::Nowrap);
        context.close();
    }

    std::string clock_text(double secs) {
        const int s = (int)secs;
        char out[24];
        if (s >= 3600) std::snprintf(out, sizeof out, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
        else std::snprintf(out, sizeof out, "%d:%02d", s / 60, s % 60);
        return out;
    }

    void act(unsigned pressed, bool recording, bool paused) {
        namespace rec = blitz::recorder;
        const auto now = Clock::now();
        if (pressed & 1) {
            if (!recording) {
                rec::Options o = rec::options_from_env();
                fprintf(stderr, "[record] the bar's record\n");
                rec::start(o);  // it says why, if it doesn't
            }
            else if (paused) rec::resume();
            else rec::pause();
        }
        else if ((pressed & 2) && recording) rec::stop("the bar's stop");
        else if ((pressed & 4) && recording) {
            if (throw_since != Clock::time_point{} && now - throw_since < std::chrono::milliseconds(confirm_ms)) {
                throw_since = {};
                rec::discard("the bar's throw away");
            }
            else throw_since = now;
        }
        else if ((pressed & 8) && recording) {
            timer_hidden = !timer_hidden;
            place_changed = true;
        }
    }
}

namespace blitz {
    // recorder::hold (the hotkey + × held, live RECORD hold): any thread. False where the bar isn't used (a touch screen).
    bool recorder_bar_toggle() {
        if (blitz::platform::touch_controls || !recorder::available()) return false;
        const bool was_on = turned_on.load() || recorder::active();
        turned_on = !was_on;
        if (recorder::active()) recorder::stop("Creator Mode turned off");  // it says "Clip saved"
        else if (was_on) blitz::post_status("Creator Mode is off");
        return true;
    }

    // controllers.cpp: R3 and the hotkey's right stick are the bar's now.
    bool recorder_bar_live() { return live.load(); }

    // toast.cpp: the room it takes in the bottom right corner, where the messages come up. 0 when it isn't there.
    float recorder_bar_height() {
        if (!up || bar == nullptr || at_x < 1.0f || at_y < 1.0f) return 0.0f;
        return bar->get_client_height() / std::max(0.01f, bar->get_dp_to_pixel_ratio()) + blitz::ui::px(6);
    }

    // Every UI tick.
    void recorder_bar_update() {
        namespace rec = blitz::recorder;
        if (blitz::platform::touch_controls || !rec::available()) return;
        load_place();
        const auto now = Clock::now();

        double secs = 0;
        bool paused = false;
        const bool recording = rec::clip_clock(secs, paused);
        const bool on = turned_on.load();
        static bool was_on = false;
        if (on && !was_on) intro_until = now + std::chrono::milliseconds(intro_ms);
        if (!on) intro_until = {};
        was_on = on;
        live = on || recording;

        // Not under a menu: its D-pad is the menu's. A clip goes on being shown there.
        const bool ours = live.load() && ultramodern::is_game_started() && !recompui::is_context_capturing_input() && !replay_is_open();
        unsigned dpad = 0;
        const bool stick = ours && recorder_stick(dpad);
        if (stick && !was_held) {
            held_since = now;
            dpad_before = dpad;
        }
        was_held = stick;
        // A direction pressed after the stick went in is meant, however soon it comes.
        if (stick && (dpad & ~dpad_before)) held_since = now - std::chrono::milliseconds(hold_ms);
        const bool held = stick && now - held_since >= std::chrono::milliseconds(hold_ms);
        if (held) act(dpad & ~dpad_before, recording, paused);
        if (stick) dpad_before = dpad;
        else throw_since = {};
        if (held) intro_until = {};  // they've found it

        // The hotkey held and the right stick flicked: the next spot that way.
        float x = 0, y = 0;
        if (ours && recorder_move_stick(x, y)) {
            if (std::max(std::fabs(x), std::fabs(y)) < 0.3f) stick_home = true;
            else if (stick_home && std::max(std::fabs(x), std::fabs(y)) > 0.6f) {
                stick_home = false;
                if (std::fabs(x) > 0.5f) at_x = std::clamp(at_x + std::copysign(0.5f, x), 0.0f, 1.0f);
                if (std::fabs(y) > 0.5f) at_y = y > 0 ? 1.0f : 0.0f;
                place_changed = true;
            }
        }
        else stick_home = true;
        if (!stick && place_changed) save_place();

        if (!live.load()) {
            if (up) recompui::hide_context(context);
            up = false;
            return;
        }
        if (context == recompui::ContextId::null()) build();
        if (!up) {
            recompui::show_context(context, "");
            up = true;
            shown_text.clear();
            drawn_x = -1;
        }

        const bool intro = !held && now < intro_until;
        const bool listed = held || intro;
        const bool asking = throw_since != Clock::time_point{} && now - throw_since < std::chrono::milliseconds(confirm_ms);
        const bool blink = paused && std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() / 500 % 2 == 0;
        const std::string line = recording ? (paused ? "Paused " : "") + clock_text(secs) : listed ? "Creator Mode" : "Ready";
        const std::string text = line + (held ? "|held" : intro ? "|intro" : "|") + (recording ? "r" : "-") + (paused ? "p" : "-") + (asking ? "a" : "-") + (blink ? "b" : "-") + (timer_hidden ? "h" : "-") + recorder_stick_name() + blitz_hotkey_name();
        if (text != shown_text) {
            shown_text = text;
            context.open();
            const bool bare = recording && timer_hidden && !listed && !paused;  // the dot alone; a pause always says so
            clock_label->set_text(line);
            clock_label->set_display(bare ? Display::None : Display::Block);
            dot->set_background_color(!recording ? Color{120, 134, 160, 255} : paused ? Color{246, 212, 0, (uint8_t)(blink ? 90 : 255)} : Color{232, 36, 52, 255});
            keys->set_display(listed ? Display::Flex : Display::None);
            // Coming on: all of it, with the button to hold. R3 held: what can be done now.
            hold_label->set_display(intro ? Display::Block : Display::None);
            hold_label->set_text(std::string("Hold ") + recorder_stick_name() + " and press");
            up_label->set_text(!recording ? "Record" : paused ? "Resume" : "Pause");
            left_label->set_text(asking ? "Press Again to Throw Away" : "Throw Away");
            left_label->set_color(asking ? Color{246, 212, 0, 255} : Color{242, 242, 242, 255});
            right_label->set_text(timer_hidden ? "Show Timer" : "Hide Timer");
            for (Element* e : {stop_row, throw_row, hide_row}) e->set_display(recording || intro ? Display::Flex : Display::None);
            move_label->set_text(std::string(blitz_hotkey_name()) + " + right stick moves this");
            context.close();
            drawn_x = -1;  // its size has changed: placed again
        }

        const float dp = std::max(0.01f, bar->get_dp_to_pixel_ratio());
        const float margin = blitz::ui::px(20);
        const float room_w = root->get_client_width() / dp - bar->get_client_width() / dp - 2 * margin;
        const float room_h = root->get_client_height() / dp - bar->get_client_height() / dp - 2 * margin;
        const float left = margin + std::max(0.0f, room_w) * at_x, top = margin + std::max(0.0f, room_h) * at_y;
        if (std::fabs(left - drawn_x) > 0.4f || std::fabs(top - drawn_y) > 0.4f) {
            drawn_x = left;
            drawn_y = top;
            context.open();
            bar->set_left(left);
            bar->set_top(top);
            context.close();
        }
    }
}
