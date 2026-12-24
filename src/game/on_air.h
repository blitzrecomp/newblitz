// On Air: the broadcast score bug (on_air.cpp).
#pragma once
#include <string>
#include <vector>

namespace recomp::config { class Config; }
struct SDL_Window;

namespace blitz {
    struct OnAirStyle {
        std::string id;    // its folder under assets/on_air, and what the setting saves
        std::string name;  // as Settings shows it
        std::string network;  // the broadcaster it's modeled on, "" for our own: its name with Network Logos on
    };
    const std::vector<OnAirStyle>& on_air_styles();
    void add_on_air_option(recomp::config::Config& general);  // config.cpp
    void on_air_update(SDL_Window* window);                   // main.cpp, every UI tick
}
