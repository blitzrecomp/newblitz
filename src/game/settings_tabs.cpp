// Settings for 1.0.5 (docs/SETTINGS_LAYOUT.md): the layout that keeps General to app-wide things (settings_layout.h),
// the Saves tab, and the Two Screens tab with its built-in modes and Custom Layout (two_screens.h).
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "blitz_media.h"
#include "blitz_platform.h"
#include "recompui/config.h"
#include "settings_layout.h"
#include "two_screens.h"

namespace blitz {
    void tall_set(const std::string& name, float value);  // tall_view.cpp
    void firstrun_settings_row(int which);               // firstrun.cpp
    void settings_hold_redraw();                         // settings_hold.cpp
}

namespace {
    constexpr const char* screens_id = "screens";
    constexpr const char* custom_id = "custom";
    constexpr const char* reset_id = "reset";
    bool screens_found = false;  // two screens in use this run (ds_settings_found)
    bool screens_tab_shown = false;

    recomp::config::Config* screens_config() {
        try {
            return &recompui::config::get_config(screens_id);
        }
        catch (const std::exception&) {
            return nullptr;  // not created yet
        }
    }

    double dial_value(recomp::config::Config& c, const blitz::two_screens::Dial& d) {
        const recomp::config::ConfigValueVariant v = c.get_option_value(d.id);
        if (const double* n = std::get_if<double>(&v)) return *n;
        if (const uint32_t* e = std::get_if<uint32_t>(&v)) return (double)*e;
        return d.builtin;
    }

    void set_dial(recomp::config::Config& c, const blitz::two_screens::Dial& d, double v) {
        if (d.choices != nullptr) c.update_option_value(d.id, (uint32_t)v);
        else c.update_option_value(d.id, v);
    }

    bool custom_on() {
        recomp::config::Config* c = screens_config();
        return c != nullptr && std::get<bool>(c->get_option_value(custom_id));
    }

    uint32_t general_choice(const char* id) {
        return std::get<uint32_t>(recompui::config::get_general_config().get_option_value(id));
    }

    // Custom Layout's rows show with it on; the Field Ahead and Camera Zoom Out presets stay in sight, greyed, as it sets
    // the camera then.
    void screens_visibility() {
        recomp::config::Config* c = screens_config();
        if (c == nullptr) return;
        const bool on = custom_on();
        for (const auto& d : blitz::two_screens::dials()) c->update_option_hidden(d.id, !on);
        c->update_option_hidden(reset_id, !on);
        recomp::config::Config& g = recompui::config::get_general_config();
        g.update_option_disabled("ds_tilt", on);
        g.update_option_disabled("ds_zoom", on);
    }
}

namespace blitz {
    // ---- Saves ----------------------------------------------------------------------------------------------------------
    // Save Sync (branch cloud-sync) and anything else with saves to offer adds its rows here: a function that adds them to
    // the Saves tab's own config (saves.json), registered before Settings is built (a static initializer, as
    // savestate_register does). They're drawn after the save state and Controller Pak rows, before Reset Data.
    std::vector<std::function<void(recomp::config::Config&)>>& saves_entry_adders() {
        static std::vector<std::function<void(recomp::config::Config&)>> adders;
        return adders;
    }
    void saves_tab_add_entries(std::function<void(recomp::config::Config&)> add) { saves_entry_adders().push_back(std::move(add)); }
    void saves_tab_entries(recomp::config::Config& saves) {
        for (auto& add : saves_entry_adders()) add(saves);
    }

    void create_saves_tab() {
        recomp::config::Config& saves = recompui::config::create_config_tab("Saves", "saves", false);
        saves_tab_entries(saves);
    }

    // ---- Media ----------------------------------------------------------------------------------------------------------
    // Creator Mode's clips and settings (src/main/media.cpp, docs/RECORDER.md "Media tab"). Shown wherever Creator Mode is
    // offered (public as a beta in 1.0.8; media.cpp refresh_tab: elsewhere only with a clip, without the recording rows). The rows feed
    // recorder.cpp's options_from_env; BLITZ_RECORD_* and options.txt still win over them.
    void create_media_tab() {
#if defined(BLITZ_IOS) || defined(__APPLE__)
        const bool apple = true;
#else
        const bool apple = false;
#endif
        const bool camera_roll = media_can_save();
        const char* next = " Takes effect on the next clip.";
        recomp::config::Config& c = recompui::config::create_config_tab("Media", "media", false);
        c.add_bool_option("clips", "Clips", "Your Creator Mode clips.", false);
        recompui::config::set_option_action("media", "clips", "Open");
        c.add_option_change_callback("clips", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                 recomp::config::OptionChangeContext ctx) {
            if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
            recompui::config::get_config("media").update_option_value("clips", false);
            firstrun_settings_row(12);  // done on the UI tick (firstrun.cpp → media.cpp)
        });
        // Screenshots (capture.cpp): how many and where (media.cpp refresh_tab writes the description), the folder opened.
        c.add_bool_option("screenshots", "Screenshots", "Your screenshots.", false);
        recompui::config::set_option_action("media", "screenshots", blitz::platform::desktop ? "Open Folder" : blitz::platform::phone ? "Open" : "Where?");
        c.add_option_change_callback("screenshots", [](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                       recomp::config::OptionChangeContext ctx) {
            if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
            recompui::config::get_config("media").update_option_value("screenshots", false);
            media_open_screenshots();
        });
#if defined(BLITZ_IOS)
        const char* roll = "Clips to Photos";
        const char* roll_desc = "Every finished clip is also put in Photos. The clip stays in Files too.";
#else
        const char* roll = "Clips to Gallery";
        const char* roll_desc = "Every finished clip is also put in the Gallery. The clip stays in New Blitz's folder too.";
#endif
        // Record Reminder (record_reminder.cpp). Shown where Creator Mode is offered (media.cpp refresh_tab); first of the
        // recording rows, so it carries their heading.
        c.add_bool_option("record_reminder", "Record Reminder",
                          "Asks if you want to record each game, if you aren't recording already. It asks on the matchup screen, before the "
                          "kickoff, and the game waits for your answer. Say yes and the clip saves by itself after the final stats.", false);
        c.add_bool_option("auto_save", roll, std::string(roll_desc) + next, true, !camera_roll);
#if defined(BLITZ_IOS)
        const char* isolation = " A long press on Creator Mode's mic button picks Voice Isolation.";
#else
        const char* isolation = "";
#endif
        c.add_bool_option("mic", "Microphone", std::string("Your voice on the clip. Earbuds or a headset keep the game's sound out of "
                          "the mic; AirPods make the game sound like a call until the clip ends.") + isolation + next, false, !apple);
        c.add_bool_option("mic_cleanup", "Mic Cleanup", std::string("Takes out rumble, quiets the room between words and evens out your "
                          "voice.") + next, true, !apple);
        c.add_enum_option("camera", "Camera", std::string("Your face camera: its own clip, or drawn in the picture.") + next,
                          {{0, "off", "Off"}, {1, "clip", "Own clip"}, {2, "pip", "In the picture"}}, 0u, !apple);
        c.add_bool_option("camera_preview", "Camera Bubble", std::string("Shows the camera on screen while recording.") + next, false, !apple);
        c.add_enum_option("camera_corner", "Camera Corner", std::string("Where the camera sits in the picture.") + next,
                          {{0, "br", "Bottom right"}, {1, "bl", "Bottom left"}, {2, "tr", "Top right"}, {3, "tl", "Top left"}}, 0u, !apple);
        // "clip_picture", not "picture": Match the game came in as the default before Picture ever shipped (1.0.8 test builds
        // saved "picture": "fill" as an untouched default), so those installs get it too.
        c.add_enum_option("clip_picture", "Picture", std::string("Match the game: a 4:3 clip when the game is 4:3 (Graphics → Screen Shape), "
                          "nothing cut; a 16:9 clip when it's 16:9 or Full Screen. Fill: always 16:9 and filled; a 4:3 game loses its top "
                          "and bottom. Fit: always 16:9 and whole; bars beside a 4:3 game. Screen shape: the screen's shape; widescreen "
                          "fills it, a 4:3 game has bars beside it.") + next,
                          {{0, "match", "Match the game"}, {1, "fill", "Fill"}, {2, "fit", "Fit"}, {3, "screen", "Screen shape"}}, 0u);
#if defined(BLITZ_SOFT_RECORDER)
        // The software encoder (a PS5): H.264 only, and 4K, the size the game is drawn at there.
        c.add_enum_option("size", "Size", std::string("The clip's picture size. A whole game is about 1 GB at 1080p, and 2 to 5 GB in 4K.") + next,
                          {{0, "720", "720p"}, {1, "1080", "1080p"}, {2, "2160", "4K"}}, 1u);
#else
        c.add_enum_option("size", "Size", std::string("The clip's picture size. 1080p is this device's usual size.") + next,
                          {{0, "720", "720p"}, {1, "1080", "1080p"}}, 1u);
#endif
        // HEVC by default on Apple (team, 2026-11-29: a game was 6 GB+): 5 Mbit/s at 1080p looks like H.264's 8, about a third
        // of the old 16. Not elsewhere: not every Android or Windows machine has an HEVC encoder.
        c.add_enum_option("format", "Format", std::string("HEVC makes smaller clips (about 2.3 GB an hour at 1080p; H.264 about 3.6). H.264 plays on every "
                          "device; some Windows PCs and older phones can't play HEVC.") + next,
                          {{0, "h264", "H.264"}, {1, "hevc", "HEVC"}}, apple ? 1u : 0u, blitz::platform::name == std::string_view("PS5"));
        // The CREATOR MODE heading over the recording rows comes from media.cpp refresh_tab, where Creator Mode is offered.
    }

    // ---- Two Screens ----------------------------------------------------------------------------------------------------
    // Sets tall_view.cpp's dials from the presets or Custom Layout (two_screens.h resolve). `all`: every dial, as when
    // Custom Layout goes on or off; otherwise with it off only the camera's two, as before 1.0.5 (the rest stay at
    // tall_view's own values, or a dev's TALL file).
    void two_screens_apply(bool all) {
        recomp::config::Config* c = screens_config();
        const bool on = custom_on();
        std::map<std::string, double> custom;
        if (c != nullptr && on) {
            for (const auto& d : two_screens::dials()) custom[d.id] = dial_value(*c, d);
        }
        for (const auto& [name, v] : two_screens::resolve(on, general_choice("ds_tilt"), general_choice("ds_zoom"), custom)) {
            if (all || on || name == "tilt" || name == "zoom") tall_set(name, v);
        }
        settings_hold_redraw();  // shown on the held moment if Settings is up
    }

    // Two screens in use (config.cpp ds_settings_found): the dials take hold.
    void two_screens_found() {
        screens_found = true;
        two_screens_apply(custom_on());
        screens_visibility();
    }

    // The tab is only for a device with a second screen (or the Development rows shown).
    void two_screens_tab_visible(bool visible) {
        if (visible == screens_tab_shown) return;
        screens_tab_shown = visible;
        recompui::config::set_tab_visible(screens_id, visible);
    }

    void create_two_screens_tab() {
        recomp::config::Config& c = recompui::config::create_config_tab("DS", screens_id, false);  // "DS" (team, 2026-11-27; was Two Screens)
        c.add_bool_option(custom_id, "Custom Layout",
                          "Your own camera and placement for everything on the two screens, past what the modes above "
                          "offer. It starts from the camera you have now; <b>Reset Custom Layout</b> puts every dial back. "
                          "Saved on this device only. Off: the built-in layout.",
                          false);
        for (const auto& d : two_screens::dials()) {
            if (d.choices != nullptr) {
                std::vector<recomp::config::ConfigOptionEnumOption> opts;
                for (uint32_t i = 0; d.choices[i] != nullptr; i++) opts.emplace_back(i, std::to_string(i), d.choices[i]);
                c.add_enum_option(d.id, d.name, d.desc, opts, (uint32_t)d.builtin);  // hidden by screens_visibility, not for good
            }
            else {
                c.add_number_option(d.id, d.name, d.desc, d.min, d.max, d.step, d.precision, false, d.builtin);
            }
            const two_screens::Dial* dial = &d;
            c.add_option_change_callback(d.id, [dial](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                      recomp::config::OptionChangeContext ctx) {
                if (ctx == recomp::config::OptionChangeContext::Load || !screens_found || !custom_on()) return;
                const double v = std::holds_alternative<double>(cur) ? std::get<double>(cur) : (double)std::get<uint32_t>(cur);
                tall_set(dial->tall, two_screens::to_tall(*dial, v));
                settings_hold_redraw();
            });
        }
        // Not added hidden: an option added hidden is hidden for good (librecomp update_option_hidden ignores it), which kept
        // Custom Layout's rows from ever showing (the team's Duo, 2026-11-27). screens_visibility hides them while it's off.
        c.add_bool_option(reset_id, "Reset Custom Layout", "Every dial back to the built-in layout, the camera to the presets above.",
                          false);
        recompui::config::set_option_action(screens_id, reset_id, "Reset");
        recompui::config::set_option_section(screens_id, custom_id, "CUSTOM LAYOUT");

        // Starts from the presets in use (seed_from_presets), so turning it on changes nothing until a dial moves.
        auto seed = [] {
            recomp::config::Config* sc = screens_config();
            if (sc == nullptr) return;
            const auto values = two_screens::seed_from_presets(general_choice("ds_tilt"), general_choice("ds_zoom"));
            for (const auto& d : two_screens::dials()) set_dial(*sc, d, values.at(d.id));
        };
        c.add_option_change_callback(custom_id, [seed](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                       recomp::config::OptionChangeContext ctx) {
            if (ctx == recomp::config::OptionChangeContext::Load) return;
            if (std::get<bool>(cur)) seed();
            screens_visibility();
            if (screens_found) two_screens_apply(true);
            fprintf(stderr, "[screens] custom layout %s\n", std::get<bool>(cur) ? "on" : "off");
        });
        c.add_option_change_callback(reset_id, [seed](recomp::config::ConfigValueVariant cur, recomp::config::ConfigValueVariant,
                                                      recomp::config::OptionChangeContext ctx) {
            if (ctx != recomp::config::OptionChangeContext::Permanent || !std::get<bool>(cur)) return;
            recompui::config::get_config(screens_id).update_option_value(reset_id, false);
            seed();
            if (screens_found) two_screens_apply(true);
            fprintf(stderr, "[screens] custom layout reset\n");
        });
        // Hidden until a second screen is seen (config.cpp ds_second_seen) or the Development rows are shown.
        recompui::config::set_tab_visible(screens_id, false);
    }

    // After the configs load (config.cpp, after finalize): Custom Layout's rows as saved.
    void two_screens_loaded() { screens_visibility(); }

    // ---- The layout -----------------------------------------------------------------------------------------------------
    void apply_settings_layout() {
        for (const auto& p : settings_layout::placements) {
            recompui::config::place_option(p.config, p.option, p.tab, p.first);
            if (p.section != nullptr) recompui::config::set_option_section(p.config, p.option, p.section);
        }
        // Bracket is on Teams now (its config, party.json, unchanged).
        recompui::config::set_tab_visible("party", false);
        recompui::config::set_tab_visible("playoffs", false);  // Playoffs too
    }
}
